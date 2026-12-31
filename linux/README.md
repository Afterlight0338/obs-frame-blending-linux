# How the Linux plugin works

For installing and using it, see the [main README](../README.md). This page is for building, testing and changing it.

## The idea

OBS draws a source once per frame, so a normal capture never sees the pictures the monitor showed in between. This plugin collects them itself:

1. A capture thread asks the compositor for every new picture through `ext-image-copy-capture`. The compositor copies each one into a DMA-BUF, so pictures stay on the graphics card.
2. On each OBS frame, every picture is weighted by how long it was on screen during that frame's time. The weights add up to 1 for any refresh rate and any OBS frame rate.
3. The pictures are added up as linear light in 16-bit float, then converted back to sRGB.

**Even** covers one frame's time. **Soft** covers two, with a raised cosine that favours the middle. Blur strength stretches either one, up to twice as long.

Frames are blended 8 ms behind OBS's clock (`LATE_NS`), so that late pictures still land in the right frame. There are 32 buffers (`BUFFERS`). If they run out, the oldest picture is dropped, which can happen at a very high refresh rate with a low OBS frame rate, Soft and a high blur strength.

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
