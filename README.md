# Frame Blending for OBS on Linux

An OBS source, **Display Capture (Frame Blending)**, that gives a display [HasteClip](https://github.com/HasteClip/hasteclip)'s frame blending: the monitor is captured several times per OBS frame and the pictures are blended into it, for smooth motion like motion blur. It's a port of HasteClip's Windows [obs-frame-blending](https://github.com/HasteClip/obs-frame-blending). The source code is in [`linux/`](linux/).

See [linux/README.md](linux/README.md) for how it works, how to build it, and the tests.

## Quick start

```
cd linux
nix-build && result/bin/obs
```

`nix-build -A plugin` builds just the plugin. It needs a Wayland compositor with `ext-image-copy-capture` (tested on Hyprland) and OBS on the same graphics card as the monitor. Flatpak OBS can't capture there, so use the nixpkgs build.

## Tests

```
cd linux
gcc -O2 -std=gnu17 test_weights.c -o test_weights -lm && ./test_weights
```

## Tested

Tested on NixOS, Hyprland 0.57.1, NVIDIA 595, libobs 32.2.2. Other setups are untested.

## Windows

The Windows plugin lives upstream at HasteClip/obs-frame-blending, with its installer at [hasteclip.com/obs](https://hasteclip.com/obs). The Windows source in this repo (`src/`, `installer/`) is kept as it was upstream.

## Licence

GPL-3.0-or-later, as HasteClip. OBS Studio is GPL-2.0-or-later. The HasteClip name and icon aren't part of the licence: see [TRADEMARKS.md](TRADEMARKS.md).
