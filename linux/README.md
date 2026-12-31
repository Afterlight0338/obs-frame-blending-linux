# How the Linux plugin works

For installing and using it, see the [main README](../README.md). This page is for building, testing and changing it.

## The idea

OBS draws a source once per frame, so a normal capture never sees the pictures the monitor showed in between. This plugin collects them itself:

1. A capture thread asks the compositor for every new picture through `ext-image-copy-capture`. The compositor copies each one into a DMA-BUF, so pictures stay on the graphics card.
2. On each OBS frame, every picture is weighted by how long it was on screen during that frame's time. The weights add up to 1 for any refresh rate and any OBS frame rate.
3. The pictures are added up as linear light in 16-bit float, then converted back to sRGB.

**Even** covers one frame's time. **Soft** covers two, with a raised cosine that favours the middle. Blur strength stretches either one, up to twice as long.

Frames are blended 8 ms behind OBS's clock (`LATE_NS`), so that late pictures still land in the right frame. Buffers are made as they're needed, up to 80 (`BUFFERS`), and given back once the capture has been hidden for 5 seconds. If they run out, the oldest picture is dropped.

Up to 8 pictures are blended in one pass, straight into the frame. More than that go through a 16-bit float sum, 8 at a time. When nothing on the screen moved, the last frame is kept and nothing is drawn.

Measured on an RTX 3050 6GB Laptop, with a 1080p 240 Hz screen in full motion and OBS at 60 fps, against 0.2.0. Times are the graphics card's, for one frame's blend:

| | 0.2.0 | 0.3.0 |
| --- | --- | --- |
| Even | 0.37 to 0.44 ms | 0.11 to 0.12 ms |
| Soft | 0.59 to 0.67 ms | 0.16 to 0.17 ms |
| Soft, 200% | 1.3 to 2.6 ms | 0.3 to 0.4 ms |
| Nothing moving | 0.14 to 0.15 ms | 0.001 ms |
| Graphics memory, Even / Soft / Soft 200% | 369 / 369 / 379 MiB | 140 / 163 / 269 MiB |
| Graphics memory, hidden | 336 MiB | 49 MiB |

The memory is how much the card's total use grew with one capture. Soft at 200% and 30 fps needs more buffers than 0.2.0 had, so it takes more there: 463 MiB.

It is a source and not a filter like the Windows version, because OBS's own Linux capture doesn't tell a filter which monitor it shows.

## Files

| File | What it is |
| --- | --- |
| `plugin.c` | The plugin: capture, buffers, blending and settings |
| `weights.h` | How much each picture counts |
| `test_weights.c` | Test for the weights |
| `try.c` | Runs the plugin without the OBS window and saves a frame |
| `default.nix` | Nix build |
| `build.sh` | Build against Flatpak OBS |
| `install.sh` | Installer that ships with the prebuilt plugin |

## Building

With Nix, from this folder:

```sh
nix-build              # OBS with the plugin, in result/bin/obs
nix-build -A plugin    # just the plugin
```

### Building without Nix

The prebuilt plugin is built on Ubuntu 24.04 by [`linux.yml`](../.github/workflows/linux.yml), which has the exact commands. You need:

- a C compiler, `pkg-config` and `wayland-scanner`
- headers for libobs, wayland-client, gbm, libdrm and simde
- wayland-protocols, recent enough to have `ext-image-copy-capture-v1`

`buildPhase` in [`default.nix`](default.nix) does the same: generate code for four Wayland protocols, then compile it with `plugin.c` into `frame-blending.so`. Run `./install.sh` next to the result to install it.

### Releasing

Push a tag `linux-vX.Y.Z`. The workflow builds the plugin, runs the weights test, tries the installer and publishes the release. Tags `vX.Y.Z` belong to the Windows workflow.

### Flatpak

`./build.sh` builds inside the freedesktop SDK, and `./build.sh install` also installs it for Flatpak OBS. On Hyprland it loads but can't capture, because Hyprland hides the capture protocols from sandboxed apps.

## Testing

The weights test needs no graphics card or compositor, and `nix-build` runs it too:

```sh
gcc -O2 -std=gnu17 test_weights.c -o test_weights -lm && ./test_weights
```

It prints `weights ok`.

`try.c` needs a real Wayland session. `./build.sh` builds it as `build/try`, set up for the Flatpak's file paths:

```
build/try MODULE.so SECONDS OUT.ppm [monitor] [even|soft] [strength %]
```

While the source is showing, it writes a debug line every 5 seconds with pictures per second, pictures per frame, lateness and drops. Start OBS with `--verbose` to see it.
