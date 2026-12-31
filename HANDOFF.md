# Handoff: Linux frame blending

Repo: ~/obs-frame-blending, branch `linux`, pushed to fork https://github.com/Afterlight0338/obs-frame-blending-linux (main). `origin` = HasteClip upstream (Windows), don't push there.

State:
- Linux source plugin in `linux/` (Display Capture (Frame Blending), ext-image-copy-capture). Read linux/README.md first.
- Tested by the user on NixOS, Hyprland 0.57.1, NVIDIA 595, libobs 32.2.2; a live viewer confirmed the blur. `linux/test_weights.c` passes.
- GitHub page redone 2026-12-31: root README = install and use, linux/README.md = how it works, building, tests. linux/images/strength.png, comparison.gif and comparison.mp4 (music removed) are cut from the user's 2026-12-31 18-12-52 recording (normal, Soft 100, 150, 200%). Windows source (`src/`, `installer/`) left as upstream.
- Live OBS install: nixpkgs OBS 32.2.2 with the plugin in ~/my-nix-setup (pkgs/obs-frame-blending, modules/apps.nix). Installed: frame-blending.so is in /run/current-system.
- Prebuilt: tag `linux-vX.Y.Z` runs .github/workflows/linux.yml (Ubuntu 24.04, OBS 30 headers) and publishes a tarball with linux/install.sh. The CI build was checked headless against libobs 32.2.2 here; never tried on a non-NixOS desktop.
- linux-v0.2.0 (2026-12-31): Blur strength slider (100 to 200%), tried by the user in OBS; duplicated captures are independent.

Open:
- Decide whether to keep the Windows files in the fork or remove them.
- Linux port makes buffers as needed, up to 80 (BUFFERS), frees them after 5 s hidden, oldest picture dropped when they run out. Windows has MAX_BLEND 2000 fps, MAX_LOOKS 16.
- Not done: single windows, HDR/10-bit, rotated monitors.
- Licence: GPL-3.0-or-later; keep notices.

## 2026-12-31: Linux optimisation (released as linux-v0.3.0)
- Real OBS A/B by the user, 3 Soft captures, NVENC: GPU median 65% to 55%, whole-PC VRAM 2516 to 2248 MiB, osu! 237 fps both, 0 and 1 lagged frames.
- Up to 8 pictures per pass, no blend when nothing moved, buffers on demand. Numbers in linux/README.md. Output within 1/255 of 0.2.0's, still pictures identical.
- Tried and dropped: a polynomial instead of pow() for sRGB. No faster, the cost is reading the pictures from memory.
- Not done: damage-only copies. Hyprland 0.57.1 always reports and copies the whole screen.
- Measured in a hidden headless sway at 1080p 240 Hz with an animated client, gs_timer around the tick.
- Capture CPU did not change measurably (about 3% of a core).
