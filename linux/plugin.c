/* Frame Blended Display Capture for OBS on Linux.
 *
 * Every picture a monitor shows is copied by the compositor into DMA-BUFs on
 * the graphics card (ext-image-copy-capture), and each OBS frame is the
 * average light of the pictures in its time. After HasteClip's frame blending
 * for Windows (../src). It's a source, not a filter: OBS's own Linux capture
 * doesn't tell a filter which monitor it shows.
 *
 * Lock order: OBS's graphics, then `lock`. */
#include <obs-module.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>

#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <poll.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>

#include "ext-image-capture-source-v1.h"
#include "ext-image-copy-capture-v1.h"
#include "linux-dmabuf-v1.h"
#include "weights.h"

OBS_DECLARE_MODULE()

#define LOG(level, fmt, ...) blog(level, "[frame-blending] " fmt, ##__VA_ARGS__)

/* The most pictures held. They're made as they're needed: about 12 for Soft at
 * 240 Hz and 60 fps, 64 for Soft at 200% strength at 30 fps. */
#define BUFFERS 80
#define FIRST_BUFFERS 4
/* Pictures read in one pass (OBS's GS_MAX_TEXTURES). */
#define PER_PASS 8
/* Hidden for this long, the buffers are given back. */
#define KEEP_HIDDEN_NS 5000000000ull
#define MAX_OUTPUTS 16
#define MAX_MODIFIERS 64
#define MAX_PLANES 4
#define FORMATS 4
/* A picture reaches us a moment after its time and must still get into its
 * frame, so frames are blended this far behind OBS's clock. */
#define LATE_NS 8000000ull

static const struct {
	uint32_t drm;
	enum gs_color_format gs;
} formats[FORMATS] = {
	{GBM_FORMAT_XRGB8888, GS_BGRX},
	{GBM_FORMAT_ARGB8888, GS_BGRA},
	{GBM_FORMAT_XBGR8888, GS_RGBA},
	{GBM_FORMAT_ABGR8888, GS_RGBA},
};

/* Techniques: "Add" adds PER_PASS pictures to the sum, "LastN" makes the frame
 * of N pictures, and "MoreN" of the sum and N more (or none). Most frames take one pass,
 * without the sum. What it costs is reading the pictures from the card's
 * memory: the curves are next to free. */
static const char *effect_head =
	"uniform float4x4 ViewProj;\n"
	"uniform texture2d sum;\n"
	"uniform float4 wa;\n"
	"uniform float4 wb;\n"
	"sampler_state s { Filter = Point; AddressU = Clamp; AddressV = Clamp; };\n"
	"struct V { float4 pos : POSITION; float2 uv : TEXCOORD0; };\n"
	"V vs(V v) { V o; o.pos = mul(float4(v.pos.xyz, 1.0), ViewProj); o.uv = v.uv; return o; }\n"
	"float to_linear1(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }\n"
	"float3 to_linear(float3 c) { return float3(to_linear1(c.r), to_linear1(c.g), to_linear1(c.b)); }\n"
	"float to_srgb(float c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }\n"
	"float4 resolve(float3 l) { float3 c = saturate(l); return float4(to_srgb(c.r), to_srgb(c.g), to_srgb(c.b), 1.0); }\n";

static void add_technique(struct dstr *text, const char *kind, int n)
{
	const bool more = *kind == 'M', add = *kind == 'A';
	dstr_catf(text, "float4 ps%s%d(V v) : TARGET { float3 l = %s;\n", kind, n,
		  more ? "sum.Sample(s, v.uv).rgb" : "float3(0.0, 0.0, 0.0)");
	for (int i = 0; i < n; i++)
		dstr_catf(text, "l += to_linear(p%d.Sample(s, v.uv).rgb) * w%c.%c;\n", i, "ab"[i / 4], "xyzw"[i % 4]);
	dstr_catf(text, "return %s; }\n", add ? "float4(l, 1.0)" : "resolve(l)");
	dstr_catf(text, "technique %s%d { pass { vertex_shader = vs(v); pixel_shader = ps%s%d(v); } }\n", kind, n, kind, n);
}

static gs_effect_t *make_effect(void)
{
	struct dstr text = {0};
	dstr_copy(&text, effect_head);
	for (int i = 0; i < PER_PASS; i++)
		dstr_catf(&text, "uniform texture2d p%d;\n", i);
	add_technique(&text, "Add", PER_PASS);
	for (int n = 1; n <= PER_PASS; n++)
		add_technique(&text, "Last", n);
	for (int n = 0; n < PER_PASS; n++)
		add_technique(&text, "More", n);
	char *error = NULL;
	gs_effect_t *effect = gs_effect_create(text.array, "frame-blending.effect", &error);
	if (!effect)
		LOG(LOG_ERROR, "shader: %s", error ? error : "unknown error");
	bfree(error);
	dstr_free(&text);
	return effect;
}

struct output {
	struct wl_output *wl;
	char name[64];
	char description[192];
};

struct wayland {
	struct wl_display *display;
	struct wl_registry *registry;
	struct ext_output_image_capture_source_manager_v1 *sources;
	struct ext_image_copy_capture_manager_v1 *copies;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	struct output outputs[MAX_OUTPUTS];
	int n_outputs;
};

struct modifiers {
	uint64_t list[MAX_MODIFIERS];
	size_t n;
};

struct buffer {
	struct gbm_bo *bo;
	struct wl_buffer *wl;
	gs_texture_t *texture;
	uint64_t time;
};

struct capture {
	obs_source_t *source;
	pthread_t thread;
	bool threaded;
	atomic_bool stop;
	char *monitor;
	bool cursor;
	atomic_int shape;
	atomic_int strength;

	gs_effect_t *effect;
	gs_eparam_t *p_sum, *p_picture[PER_PASS], *p_weights[2];
	gs_texrender_t *sum, *frame;
	struct modifiers ours[FORMATS]; /* What OBS's renderer takes in. */

	pthread_mutex_t lock;
	struct buffer buffers[BUFFERS];
	/* Buffer numbers: free ones, longest free first (so the card is long
	 * done reading one when it's written again), and pictures by time. */
	int free[BUFFERS], n_free;
	int ready[BUFFERS], n_ready;
	int n_buffers;
	uint32_t width, height;
	bool drawn;
	/* The time of the picture the last frame was all of, if just one. */
	uint64_t only;

	/* Capture thread only. */
	struct wayland w;
	struct gbm_device *gbm;
	int drm_fd;
	uint32_t want_width, want_height;
	dev_t device;
	struct modifiers theirs[FORMATS];
	bool offered[FORMATS];
	int format; /* The buffers', and its modifiers. */
	struct modifiers both;
	bool full; /* No memory for more buffers. */
	bool changed, settled, ended, frame_done, frame_failed;
	uint64_t frame_time;

	/* Counted over 5 seconds for the log. */
	atomic_uint pictures;
	uint32_t blended, frames, stolen;
	uint64_t lag_sum, lag_max, said;
};

/* ---- Wayland ---- */

static void nothing() {}

static void output_name(void *data, struct wl_output *o, const char *name)
{
	UNUSED_PARAMETER(o);
	snprintf(((struct output *)data)->name, 64, "%s", name);
}

static void output_description(void *data, struct wl_output *o, const char *text)
{
	UNUSED_PARAMETER(o);
	snprintf(((struct output *)data)->description, 192, "%s", text);
}

static const struct wl_output_listener output_listener = {
	.geometry = (void *)nothing,
	.mode = (void *)nothing,
	.done = (void *)nothing,
	.scale = (void *)nothing,
	.name = output_name,
	.description = output_description,
};

static void global(void *data, struct wl_registry *r, uint32_t id, const char *interface, uint32_t version)
{
	struct wayland *w = data;
	if (!strcmp(interface, wl_output_interface.name) && version >= 4 && w->n_outputs < MAX_OUTPUTS) {
		struct output *o = &w->outputs[w->n_outputs++];
		o->wl = wl_registry_bind(r, id, &wl_output_interface, 4);
		wl_output_add_listener(o->wl, &output_listener, o);
	} else if (!strcmp(interface, ext_output_image_capture_source_manager_v1_interface.name)) {
		w->sources = wl_registry_bind(r, id, &ext_output_image_capture_source_manager_v1_interface, 1);
	} else if (!strcmp(interface, ext_image_copy_capture_manager_v1_interface.name)) {
		w->copies = wl_registry_bind(r, id, &ext_image_copy_capture_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwp_linux_dmabuf_v1_interface.name) && version >= 3) {
		w->dmabuf = wl_registry_bind(r, id, &zwp_linux_dmabuf_v1_interface, 3);
	}
}

static const struct wl_registry_listener registry_listener = {.global = global, .global_remove = (void *)nothing};
static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener = {.format = (void *)nothing, .modifier = (void *)nothing};

static void wayland_close(struct wayland *w)
{
	/* The display takes its objects with it on the compositor's side; the
	 * proxies are ours to free. */
	for (int i = 0; i < w->n_outputs; i++)
		wl_output_destroy(w->outputs[i].wl);
	if (w->sources)
		ext_output_image_capture_source_manager_v1_destroy(w->sources);
	if (w->copies)
		ext_image_copy_capture_manager_v1_destroy(w->copies);
	if (w->dmabuf)
		zwp_linux_dmabuf_v1_destroy(w->dmabuf);
	if (w->registry)
		wl_registry_destroy(w->registry);
	if (w->display)
		wl_display_disconnect(w->display);
	memset(w, 0, sizeof(*w));
}

static bool wayland_open(struct wayland *w)
{
	memset(w, 0, sizeof(*w));
	w->display = wl_display_connect(NULL);
	if (!w->display)
		return false;
	w->registry = wl_display_get_registry(w->display);
	wl_registry_add_listener(w->registry, &registry_listener, w);
	if (wl_display_roundtrip(w->display) < 0)
		return false;
	if (w->dmabuf)
		zwp_linux_dmabuf_v1_add_listener(w->dmabuf, &dmabuf_listener, NULL);
	return wl_display_roundtrip(w->display) >= 0 && w->sources && w->copies && w->dmabuf;
}

/* Handle events, waiting at most `ms` for some. False if the connection broke. */
static bool wayland_wait(struct wl_display *d, int ms)
{
	while (wl_display_prepare_read(d) != 0)
		if (wl_display_dispatch_pending(d) < 0)
			return false;
	if (wl_display_flush(d) < 0 && errno != EAGAIN) {
		wl_display_cancel_read(d);
		return false;
	}
	struct pollfd p = {.fd = wl_display_get_fd(d), .events = POLLIN};
	if (poll(&p, 1, ms) > 0) {
		if (wl_display_read_events(d) < 0)
			return false;
	} else {
		wl_display_cancel_read(d);
	}
	return wl_display_dispatch_pending(d) >= 0;
}

/* ---- The capture session ---- */

typedef struct ext_image_copy_capture_session_v1 session_t;
typedef struct ext_image_copy_capture_frame_v1 frame_t;

static void session_size(void *data, session_t *s, uint32_t width, uint32_t height)
{
	UNUSED_PARAMETER(s);
	struct capture *c = data;
	c->want_width = width;
	c->want_height = height;
}

static void session_device(void *data, session_t *s, struct wl_array *device)
{
	UNUSED_PARAMETER(s);
	if (device->size == sizeof(dev_t))
		memcpy(&((struct capture *)data)->device, device->data, sizeof(dev_t));
}

static void session_format(void *data, session_t *s, uint32_t format, struct wl_array *modifiers)
{
	UNUSED_PARAMETER(s);
	struct capture *c = data;
	/* The first of a new set (they come in any order, up to `done`). */
	if (c->settled)
		memset(c->offered, 0, sizeof(c->offered));
	c->settled = false;
	for (int f = 0; f < FORMATS; f++) {
		if (formats[f].drm != format)
			continue;
		size_t n = modifiers->size / sizeof(uint64_t);
		c->offered[f] = true;
		c->theirs[f].n = n < MAX_MODIFIERS ? n : MAX_MODIFIERS;
		memcpy(c->theirs[f].list, modifiers->data, c->theirs[f].n * sizeof(uint64_t));
	}
}

static void session_done(void *data, session_t *s)
{
	UNUSED_PARAMETER(s);
	((struct capture *)data)->changed = ((struct capture *)data)->settled = true;
}

static void session_stopped(void *data, session_t *s)
{
	UNUSED_PARAMETER(s);
	((struct capture *)data)->ended = true;
}

static const struct ext_image_copy_capture_session_v1_listener session_listener = {
	.buffer_size = session_size,
	.shm_format = (void *)nothing,
	.dmabuf_device = session_device,
	.dmabuf_format = session_format,
	.done = session_done,
	.stopped = session_stopped,
};

static void frame_time(void *data, frame_t *f, uint32_t hi, uint32_t lo, uint32_t ns)
{
	UNUSED_PARAMETER(f);
	((struct capture *)data)->frame_time = (((uint64_t)hi << 32) | lo) * 1000000000ull + ns;
}

static void frame_ready(void *data, frame_t *f)
{
	UNUSED_PARAMETER(f);
	((struct capture *)data)->frame_done = true;
}

static void frame_failed(void *data, frame_t *f, uint32_t reason)
{
	UNUSED_PARAMETER(f);
	struct capture *c = data;
	c->frame_failed = true;
	if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED)
		c->ended = true;
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
	.transform = (void *)nothing,
	.damage = (void *)nothing,
	.presentation_time = frame_time,
	.ready = frame_ready,
	.failed = frame_failed,
};

/* ---- Buffers ---- */

static void free_buffers(struct capture *c)
{
	obs_enter_graphics();
	pthread_mutex_lock(&c->lock);
	for (int i = 0; i < BUFFERS; i++) {
		struct buffer *b = &c->buffers[i];
		if (b->texture)
			gs_texture_destroy(b->texture);
		if (b->wl)
			wl_buffer_destroy(b->wl);
		if (b->bo)
			gbm_bo_destroy(b->bo);
		memset(b, 0, sizeof(*b));
	}
	c->n_free = c->n_ready = c->n_buffers = 0;
	c->only = 0;
	pthread_mutex_unlock(&c->lock);
	obs_leave_graphics();
}

static bool make_buffer(struct capture *c, struct buffer *b)
{
	const int f = c->format;
	const struct modifiers *m = &c->both;
	const uint32_t w = c->want_width, h = c->want_height;
	b->bo = gbm_bo_create_with_modifiers2(c->gbm, w, h, formats[f].drm, m->list, (unsigned)m->n, GBM_BO_USE_RENDERING);
	if (!b->bo) {
		LOG(LOG_ERROR, "no %ux%u buffer from the graphics card: %s", w, h, strerror(errno));
		return false;
	}
	int planes = gbm_bo_get_plane_count(b->bo), fds[MAX_PLANES];
	uint32_t strides[MAX_PLANES], offsets[MAX_PLANES];
	uint64_t mods[MAX_PLANES], mod = gbm_bo_get_modifier(b->bo);
	if (planes < 1 || planes > MAX_PLANES)
		return false;
	bool ok = true;
	struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(c->w.dmabuf);
	for (int p = 0; p < planes; p++) {
		fds[p] = gbm_bo_get_fd_for_plane(b->bo, p);
		strides[p] = gbm_bo_get_stride_for_plane(b->bo, p);
		offsets[p] = gbm_bo_get_offset(b->bo, p);
		mods[p] = mod;
		if (fds[p] < 0)
			ok = false;
		else
			zwp_linux_buffer_params_v1_add(params, fds[p], p, offsets[p], strides[p], mod >> 32, mod & 0xffffffff);
	}
	if (ok) {
		b->wl = zwp_linux_buffer_params_v1_create_immed(params, w, h, formats[f].drm, 0);
		b->texture = gs_texture_create_from_dmabuf(w, h, formats[f].drm, formats[f].gs, planes, fds, strides,
							   offsets, mods);
		wl_display_flush(c->w.display);
	}
	zwp_linux_buffer_params_v1_destroy(params);
	for (int p = 0; p < planes; p++)
		if (fds[p] >= 0)
			close(fds[p]);
	if (!b->texture)
		LOG(LOG_ERROR, "OBS couldn't take in the graphics card's buffer (modifier 0x%llx)", (unsigned long long)mod);
	return b->wl && b->texture;
}

/* One more free buffer. With OBS's graphics and the lock. */
static bool add_buffer(struct capture *c)
{
	if (!make_buffer(c, &c->buffers[c->n_buffers]))
		return false;
	c->free[c->n_free++] = c->n_buffers++;
	return true;
}

static bool open_gbm(struct capture *c)
{
	if (c->gbm)
		return true;
	drmDevice *device = NULL;
	if (drmGetDeviceFromDevId(c->device, 0, &device) != 0 || !device)
		return false;
	if (device->available_nodes & (1 << DRM_NODE_RENDER))
		c->drm_fd = open(device->nodes[DRM_NODE_RENDER], O_RDWR | O_CLOEXEC);
	drmFreeDevice(&device);
	if (c->drm_fd >= 0)
		c->gbm = gbm_create_device(c->drm_fd);
	return c->gbm != NULL;
}

static bool make_buffers(struct capture *c)
{
	free_buffers(c);
	if (!open_gbm(c)) {
		LOG(LOG_ERROR, "couldn't open the compositor's graphics card");
		return false;
	}
	int f = 0;
	struct modifiers both = {0};
	for (; f < FORMATS; f++) {
		if (!c->offered[f])
			continue;
		for (size_t i = 0; i < c->theirs[f].n; i++)
			for (size_t j = 0; j < c->ours[f].n; j++)
				if (c->theirs[f].list[i] == c->ours[f].list[j])
					both.list[both.n++] = c->theirs[f].list[i];
		if (both.n)
			break;
	}
	if (f == FORMATS) {
		LOG(LOG_ERROR, "the compositor and OBS share no 8-bit buffer format (different graphics cards, or an HDR monitor?)");
		return false;
	}
	c->full = false;
	c->format = f;
	c->both = both;
	bool ok = true;
	obs_enter_graphics();
	pthread_mutex_lock(&c->lock);
	while (ok && c->n_buffers < FIRST_BUFFERS)
		ok = add_buffer(c);
	c->width = c->want_width;
	c->height = c->want_height;
	pthread_mutex_unlock(&c->lock);
	obs_leave_graphics();
	if (ok)
		LOG(LOG_INFO, "capturing %s at %ux%u, format %.4s, modifier 0x%llx", c->monitor, c->want_width,
		    c->want_height, (const char *)&formats[f].drm,
		    (unsigned long long)gbm_bo_get_modifier(c->buffers[0].bo));
	return ok;
}

/* Whether OBS can still want the oldest picture: not when it stalled and they
 * piled up. With the lock. */
static bool oldest_wanted(struct capture *c)
{
	const uint64_t period = obs_get_frame_interval_ns();
	return c->n_ready < 2 || c->buffers[c->ready[1]].time + LATE_NS + window_length(c->shape, c->strength, period) +
						 2 * period > os_gettime_ns();
}

static int take_buffer(struct capture *c)
{
	pthread_mutex_lock(&c->lock);
	if (!c->n_free && c->n_buffers < BUFFERS && !c->full && oldest_wanted(c)) {
		pthread_mutex_unlock(&c->lock);
		obs_enter_graphics();
		pthread_mutex_lock(&c->lock);
		if (!c->n_free && !add_buffer(c)) {
			/* Out of graphics memory: make do with these. */
			struct buffer *b = &c->buffers[c->n_buffers];
			if (b->texture)
				gs_texture_destroy(b->texture);
			if (b->wl)
				wl_buffer_destroy(b->wl);
			if (b->bo)
				gbm_bo_destroy(b->bo);
			memset(b, 0, sizeof(*b));
			c->full = true;
		}
		pthread_mutex_unlock(&c->lock);
		obs_leave_graphics();
		pthread_mutex_lock(&c->lock);
	}
	int *from = c->free, *n = &c->n_free;
	if (!c->n_free) {
		from = c->ready;
		n = &c->n_ready;
		c->stolen++;
	}
	int i = from[0];
	memmove(from, from + 1, sizeof(int) * --*n);
	pthread_mutex_unlock(&c->lock);
	return i;
}

static void put_buffer(struct capture *c, int i, bool picture)
{
	uint64_t now = os_gettime_ns();
	pthread_mutex_lock(&c->lock);
	if (picture) {
		struct buffer *b = &c->buffers[i];
		b->time = c->frame_time && c->frame_time < now ? c->frame_time : now;
		if (c->n_ready && b->time <= c->buffers[c->ready[c->n_ready - 1]].time)
			b->time = c->buffers[c->ready[c->n_ready - 1]].time + 1;
		c->ready[c->n_ready++] = i;
		uint64_t lag = now > b->time ? now - b->time : 0;
		c->lag_sum += lag;
		if (lag > c->lag_max)
			c->lag_max = lag;
		c->pictures++;
	} else {
		c->free[c->n_free++] = i;
	}
	pthread_mutex_unlock(&c->lock);
}

/* ---- The capture thread ---- */

static void capture_run(struct capture *c)
{
	struct wl_output *output = NULL;
	if (!wayland_open(&c->w)) {
		LOG(LOG_ERROR, "the compositor doesn't offer ext-image-copy-capture");
		return;
	}
	for (int i = 0; i < c->w.n_outputs; i++)
		if (!strcmp(c->w.outputs[i].name, c->monitor) || (!*c->monitor && !output))
			output = c->w.outputs[i].wl;
	if (!output)
		return; /* Unplugged: tried again in a while. */

	c->changed = c->ended = false;
	c->settled = true;
	struct ext_image_capture_source_v1 *source =
		ext_output_image_capture_source_manager_v1_create_source(c->w.sources, output);
	session_t *session = ext_image_copy_capture_manager_v1_create_session(
		c->w.copies, source, c->cursor ? EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS : 0);
	ext_image_copy_capture_session_v1_add_listener(session, &session_listener, c);

	frame_t *frame = NULL;
	int at = -1;
	bool usable = false;
	uint64_t seen = os_gettime_ns();
	while (!c->stop && !c->ended && wayland_wait(c->w.display, 100)) {
		if (frame && (c->frame_done || c->frame_failed)) {
			ext_image_copy_capture_frame_v1_destroy(frame);
			frame = NULL;
			put_buffer(c, at, c->frame_done);
			if (c->frame_failed && !c->changed)
				os_sleep_ms(5);
		}
		/* Copying every picture costs the graphics card: not unless seen. */
		if (obs_source_showing(c->source)) {
			seen = os_gettime_ns();
		} else {
			if (usable && os_gettime_ns() - seen > KEEP_HIDDEN_NS) {
				/* On a still screen, one is still waited for. */
				if (frame)
					ext_image_copy_capture_frame_v1_destroy(frame);
				frame = NULL;
				free_buffers(c);
				usable = false;
				c->changed = true;
			}
			continue;
		}
		if (frame)
			continue;
		if (c->changed) {
			c->changed = false;
			usable = make_buffers(c);
			if (!usable)
				break;
		}
		if (!usable)
			continue;
		at = take_buffer(c);
		c->frame_done = c->frame_failed = false;
		c->frame_time = 0;
		frame = ext_image_copy_capture_session_v1_create_frame(session);
		ext_image_copy_capture_frame_v1_add_listener(frame, &frame_listener, c);
		ext_image_copy_capture_frame_v1_attach_buffer(frame, c->buffers[at].wl);
		ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0, c->want_width, c->want_height);
		ext_image_copy_capture_frame_v1_capture(frame);
	}
	if (frame)
		ext_image_copy_capture_frame_v1_destroy(frame);
	ext_image_copy_capture_session_v1_destroy(session);
	ext_image_capture_source_v1_destroy(source);
}

static void *capture_thread(void *data)
{
	struct capture *c = data;
	os_set_thread_name("frame-blending");
	while (!c->stop) {
		capture_run(c);
		free_buffers(c);
		wayland_close(&c->w);
		if (c->gbm)
			gbm_device_destroy(c->gbm);
		if (c->drm_fd >= 0)
			close(c->drm_fd);
		c->gbm = NULL;
		c->drm_fd = -1;
		for (int i = 0; i < 20 && !c->stop; i++)
			os_sleep_ms(100);
	}
	return NULL;
}

static void capture_stop(struct capture *c)
{
	if (!c->threaded)
		return;
	c->stop = true;
	pthread_join(c->thread, NULL);
	c->threaded = false;
}

/* ---- Blending, on OBS's graphics thread ---- */

/* `n` pictures from `at` on, by their `weights`, in one pass. */
static void draw(struct capture *c, const char *kind, const int *at, const float *weights, int n)
{
	char technique[16];
	struct vec4 w[2] = {0};
	snprintf(technique, sizeof(technique), "%s%d", kind, n);
	for (int i = 0; i < n; i++) {
		gs_effect_set_texture(c->p_picture[i], c->buffers[at[i]].texture);
		w[i / 4].ptr[i % 4] = weights[i];
	}
	if (n > 0)
		gs_effect_set_vec4(c->p_weights[0], &w[0]);
	if (n > 4)
		gs_effect_set_vec4(c->p_weights[1], &w[1]);
	while (gs_effect_loop(c->effect, technique))
		gs_draw_sprite(NULL, 0, c->width, c->height);
}

static bool begin(struct capture *c, gs_texrender_t *to)
{
	gs_texrender_reset(to);
	if (!gs_texrender_begin(to, c->width, c->height))
		return false;
	gs_ortho(0.0f, (float)c->width, 0.0f, (float)c->height, -100.0f, 100.0f);
	return true;
}

static void blend(struct capture *c)
{
	const int shape = c->shape;
	const uint64_t now = obs_get_video_frame_time();
	const uint64_t length = window_length(shape, c->strength, obs_get_frame_interval_ns());
	const uint64_t start = now - LATE_NS - length;

	/* Pictures gone from the screen before the window opened. */
	while (c->n_ready > 1 && c->buffers[c->ready[1]].time <= start) {
		c->free[c->n_free++] = c->ready[0];
		memmove(c->ready, c->ready + 1, sizeof(int) * --c->n_ready);
	}
	if (!c->n_ready)
		return;

	int used[BUFFERS], n = 0;
	float weights[BUFFERS];
	double total = 0;
	for (int i = 0; i < c->n_ready; i++) {
		uint64_t to = i + 1 < c->n_ready ? c->buffers[c->ready[i + 1]].time : UINT64_MAX;
		double weight = picture_weight(shape, c->buffers[c->ready[i]].time, to, start, length);
		if (weight < 1e-4)
			continue;
		used[n] = c->ready[i];
		weights[n++] = (float)weight;
		total += weight;
	}
	c->frames++;
	c->blended += n;
	/* None yet (just started), or nothing moved: the last frame stays. */
	const uint64_t only = n == 1 ? c->buffers[used[0]].time : 0;
	if (!n || (only && only == c->only))
		return;
	for (int i = 0; i < n; i++)
		weights[i] /= (float)total;

	gs_blend_state_push();
	gs_enable_framebuffer_srgb(false);
	int done = 0;
	bool ok = true;
	if (n > PER_PASS) {
		ok = begin(c, c->sum);
		if (ok) {
			gs_blend_function(GS_BLEND_ONE, GS_BLEND_ONE);
			/* The first covers what was there, the others add to it. */
			for (; n - done >= PER_PASS; done += PER_PASS) {
				gs_enable_blending(done > 0);
				draw(c, "Add", used + done, weights + done, PER_PASS);
			}
			gs_texrender_end(c->sum);
		}
	}
	gs_enable_blending(false);
	if (ok && begin(c, c->frame)) {
		if (done)
			gs_effect_set_texture(c->p_sum, gs_texrender_get_texture(c->sum));
		draw(c, done ? "More" : "Last", used + done, weights + done, n - done);
		gs_texrender_end(c->frame);
		c->drawn = true;
		c->only = only;
	}
	gs_blend_state_pop();
}

static void source_tick(void *data, float seconds)
{
	UNUSED_PARAMETER(seconds);
	struct capture *c = data;
	if (!c->effect || !obs_source_showing(c->source))
		return;
	obs_enter_graphics();
	pthread_mutex_lock(&c->lock);
	bool srgb = gs_framebuffer_srgb_enabled();
	blend(c);
	gs_enable_framebuffer_srgb(srgb);
	uint64_t now = os_gettime_ns();
	if (now - c->said > 5000000000ull) {
		uint32_t pictures = c->pictures;
		if (c->said && pictures)
			LOG(LOG_DEBUG, "%.1f pictures/s, %.2f a frame, %.2f ms late (most %.2f), %u dropped",
			    pictures * 1e9 / (now - c->said), (double)c->blended / (c->frames ? c->frames : 1),
			    c->lag_sum / 1e6 / pictures, c->lag_max / 1e6, c->stolen);
		c->said = now;
		c->pictures = c->blended = c->frames = c->stolen = 0;
		c->lag_sum = c->lag_max = 0;
	}
	pthread_mutex_unlock(&c->lock);
	obs_leave_graphics();
}

static void source_render(void *data, gs_effect_t *unused)
{
	UNUSED_PARAMETER(unused);
	struct capture *c = data;
	gs_texture_t *texture = c->drawn ? gs_texrender_get_texture(c->frame) : NULL;
	if (!texture)
		return;
	gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_OPAQUE);
	gs_eparam_t *image = gs_effect_get_param_by_name(effect, "image");
	const bool linear = gs_get_linear_srgb(), before = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(linear);
	if (linear)
		gs_effect_set_texture_srgb(image, texture);
	else
		gs_effect_set_texture(image, texture);
	while (gs_effect_loop(effect, "Draw"))
		gs_draw_sprite(texture, 0, 0, 0);
	gs_enable_framebuffer_srgb(before);
}

/* ---- The source ---- */

static const char *source_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Display Capture (Frame Blending)";
}

static void source_update(void *data, obs_data_t *settings)
{
	struct capture *c = data;
	c->shape = (int)obs_data_get_int(settings, "blend");
	int strength = (int)obs_data_get_int(settings, "strength");
	c->strength = strength < 100 ? 100 : strength > 200 ? 200 : strength;
	const char *monitor = obs_data_get_string(settings, "monitor");
	bool cursor = obs_data_get_bool(settings, "cursor");
	if (c->threaded && !strcmp(monitor, c->monitor) && cursor == c->cursor)
		return;
	capture_stop(c);
	bfree(c->monitor);
	c->monitor = bstrdup(monitor);
	c->cursor = cursor;
	c->stop = false;
	c->threaded = pthread_create(&c->thread, NULL, capture_thread, c) == 0;
}

static void source_destroy(void *data)
{
	struct capture *c = data;
	capture_stop(c);
	obs_enter_graphics();
	gs_effect_destroy(c->effect);
	gs_texrender_destroy(c->sum);
	gs_texrender_destroy(c->frame);
	obs_leave_graphics();
	pthread_mutex_destroy(&c->lock);
	bfree(c->monitor);
	bfree(c);
}

static void *source_create(obs_data_t *settings, obs_source_t *source)
{
	struct capture *c = bzalloc(sizeof(*c));
	c->source = source;
	c->drm_fd = -1;
	pthread_mutex_init(&c->lock, NULL);
	obs_enter_graphics();
	c->effect = make_effect();
	if (c->effect) {
		c->p_sum = gs_effect_get_param_by_name(c->effect, "sum");
		c->p_weights[0] = gs_effect_get_param_by_name(c->effect, "wa");
		c->p_weights[1] = gs_effect_get_param_by_name(c->effect, "wb");
		for (int i = 0; i < PER_PASS; i++) {
			char name[] = {'p', (char)('0' + i), 0};
			c->p_picture[i] = gs_effect_get_param_by_name(c->effect, name);
		}
	}
	c->sum = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	c->frame = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	for (int f = 0; f < FORMATS; f++) {
		uint64_t *list = NULL;
		size_t n = 0;
		if (gs_query_dmabuf_modifiers_for_format(formats[f].drm, &list, &n)) {
			c->ours[f].n = n < MAX_MODIFIERS ? n : MAX_MODIFIERS;
			memcpy(c->ours[f].list, list, c->ours[f].n * sizeof(uint64_t));
		}
		bfree(list);
	}
	obs_leave_graphics();
	source_update(c, settings);
	return c;
}

static uint32_t source_width(void *data)
{
	return ((struct capture *)data)->width;
}

static uint32_t source_height(void *data)
{
	return ((struct capture *)data)->height;
}

static void source_defaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, "cursor", true);
	obs_data_set_default_int(settings, "blend", BLEND_EVEN);
	obs_data_set_default_int(settings, "strength", 100);
}

static obs_properties_t *source_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p = obs_properties_add_list(props, "monitor", "Display", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "First display", "");
	struct wayland w;
	if (wayland_open(&w))
		for (int i = 0; i < w.n_outputs; i++) {
			char label[272];
			snprintf(label, sizeof(label), "%s (%s)", w.outputs[i].name, w.outputs[i].description);
			obs_property_list_add_string(p, label, w.outputs[i].name);
		}
	else
		obs_properties_add_text(props, "unsupported", "This desktop doesn't offer ext-image-copy-capture.", OBS_TEXT_INFO);
	wayland_close(&w);
	p = obs_properties_add_list(props, "blend", "Blend", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, "Even", BLEND_EVEN);
	obs_property_list_add_int(p, "Soft (blurrier)", BLEND_SOFT);
	p = obs_properties_add_int_slider(props, "strength", "Blur strength", 100, 200, 10);
	obs_property_int_set_suffix(p, "%");
	obs_properties_add_bool(props, "cursor", "Show cursor");
	return props;
}

static struct obs_source_info source_info = {
	.id = "frame_blended_display_capture",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB,
	.icon_type = OBS_ICON_TYPE_DESKTOP_CAPTURE,
	.get_name = source_name,
	.create = source_create,
	.destroy = source_destroy,
	.update = source_update,
	.get_defaults = source_defaults,
	.get_properties = source_properties,
	.get_width = source_width,
	.get_height = source_height,
	.video_tick = source_tick,
	.video_render = source_render,
};

bool obs_module_load(void)
{
	obs_register_source(&source_info);
	return true;
}
