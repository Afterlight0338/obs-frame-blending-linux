# Frame blending on Linux

An OBS source, **Display Capture (Frame Blending)**. The compositor copies every picture the monitor shows into DMA-BUFs (`ext-image-copy-capture`), and each OBS frame is their average light, each weighted by how long it was on screen in that frame's time. The amount of blur follows the monitor's refresh rate: about 4 pictures a frame at 240 Hz and 60 fps.

- Tried on Hyprland 0.57.1 with NVIDIA 595 and libobs 32.2.2. It needs a compositor with `ext-image-copy-capture` and OBS on the same graphics card.
- `nix-build && result/bin/obs` runs OBS with it. `nix-build -A plugin` is just the plugin.
- `./build.sh install` builds and installs it for the Flatpak OBS. **It can't capture there on Hyprland:** Hyprland hides its capture protocols from sandboxed apps.
- `try.c` runs the plugin in libobs without OBS's window and saves a frame.

## Tested

- Tested on my machine: NixOS (unstable 26.11), kernel 7.3.4-cachyos, Hyprland 0.57.1, NVIDIA 595, libobs 32.2.2. A live viewer confirmed the blur in a stream.
- Not tested on other distros, X11, AMD or Intel.

## Tests

- `gcc -O2 -std=gnu17 test_weights.c -o test_weights -lm && ./test_weights` checks the blend weights. It prints `weights ok`. Needs no GPU or compositor.
- `nix-build && result/bin/obs` for a live check, or `./build.sh` then `build/try MODULE.so SECONDS OUT.ppm` to save a frame headless. `try.c` needs the compositor and a monitor.

Not done: single windows, HDR/10-bit, rotated monitors. Frames run at least 8 ms behind the screen, plus their own time.
