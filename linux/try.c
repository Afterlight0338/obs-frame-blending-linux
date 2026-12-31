/* Runs the plugin in libobs without OBS's window, and saves a frame:
 * try MODULE.so SECONDS OUT.ppm [monitor] [even|soft] [strength %] */
#include <obs.h>
#include <obs-nix-platform.h>
#include <util/platform.h>
#include <wayland-client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *out;
static volatile bool save;

static void on_frame(void *param, struct video_data *f)
{
	(void)param;
	if (!save)
		return;
	save = false;
	FILE *file = fopen(out, "wb");
	fprintf(file, "P6\n1920 1080\n255\n");
	for (int y = 0; y < 1080; y++)
		for (int x = 0; x < 1920; x++)
			fwrite(f->data[0] + y * f->linesize[0] + x * 4, 1, 3, file);
	fclose(file);
}

int main(int argc, char **argv)
{
	if (argc < 4)
		return 2;
	out = argv[3];
	obs_set_nix_platform(OBS_NIX_PLATFORM_WAYLAND);
	obs_set_nix_platform_display(wl_display_connect(NULL));
	if (!obs_startup("en-US", NULL, NULL))
		return 1;
	obs_add_data_path("/app/share/obs/libobs/");
	struct obs_video_info v = {.graphics_module = "libobs-opengl", .fps_num = 60, .fps_den = 1,
		.base_width = 1920, .base_height = 1080, .output_width = 1920, .output_height = 1080,
		.output_format = VIDEO_FORMAT_RGBA, .gpu_conversion = true, .colorspace = VIDEO_CS_SRGB,
		.range = VIDEO_RANGE_FULL, .scale_type = OBS_SCALE_BILINEAR};
	int r = obs_reset_video(&v);
	if (r) {
		fprintf(stderr, "obs_reset_video: %d\n", r);
		return 1;
	}
	obs_module_t *m;
	if (obs_open_module(&m, argv[1], "/tmp") || !obs_init_module(m))
		return 1;
	obs_data_t *s = obs_data_create();
	if (argc > 4)
		obs_data_set_string(s, "monitor", argv[4]);
	obs_data_set_int(s, "blend", argc > 5 && !strcmp(argv[5], "soft"));
	if (argc > 6)
		obs_data_set_int(s, "strength", atoi(argv[6]));
	obs_source_t *source = obs_source_create("frame_blended_display_capture", "t", s, NULL);
	obs_data_release(s);
	obs_properties_destroy(obs_source_properties(source));
	obs_set_output_source(0, source);
	obs_add_raw_video_callback(NULL, on_frame, NULL);
	os_sleep_ms(atoi(argv[2]) * 1000);
	save = true;
	os_sleep_ms(200);
	printf("%ux%u, OBS frames %u, lagged %u\n", obs_source_get_width(source), obs_source_get_height(source),
	       obs_get_total_frames(), obs_get_lagged_frames());
	obs_remove_raw_video_callback(on_frame, NULL);
	obs_set_output_source(0, NULL);
	obs_source_release(source);
	obs_shutdown();
	printf("leaks %ld\n", bnum_allocs());
}
