# Frame blending on Linux

An OBS source, **Display Capture (Frame Blending)**. The compositor copies every picture the monitor shows into DMA-BUFs (`ext-image-copy-capture`), and each OBS frame is their average light, each weighted by how long it was on screen in that frame's time. The amount of blur follows the monitor's refresh rate: about 4 pictures a frame at 240 Hz and 60 fps.

- Tried on Hyprland 0.57.1 with NVIDIA 595 and libobs 32.2.2. It needs a compositor with `ext-image-copy-capture` and OBS on the same graphics card.
- `nix-build && result/bin/obs` runs OBS with it. `nix-build -A plugin` is just the plugin.
- `./build.sh install` builds and installs it for the Flatpak OBS. **It can't capture there on Hyprland:** Hyprland hides its capture protocols from sandboxed apps.
- `try.c` runs the plugin in libobs without OBS's window and saves a frame.

Not done: single windows, HDR/10-bit, rotated monitors. Frames run at least 8 ms behind the screen, plus their own time.
