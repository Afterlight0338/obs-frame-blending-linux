# Handoff: Linux frame blending

Repo: ~/obs-frame-blending, branch `linux`, pushed to fork https://github.com/Afterlight0338/obs-frame-blending-linux (main). `origin` = HasteClip upstream (Windows), don't push there.

State:
- Linux source plugin in `linux/` (Display Capture (Frame Blending), ext-image-copy-capture). Read linux/README.md first.
- Tested by the user on NixOS, Hyprland 0.57.1, NVIDIA 595, libobs 32.2.2; a live viewer confirmed the blur. `linux/test_weights.c` passes.
- Root README rewritten Linux-first (f7f303f). Windows source (`src/`, `installer/`) left as upstream.
- Live OBS install: nixpkgs OBS 32.2.2 with the plugin in ~/my-nix-setup (pkgs/obs-frame-blending, modules/apps.nix). Rebuild by the user; not confirmed installed in /run/current-system.

Open:
- Decide whether to keep the Windows files in the fork or remove them.
- Blend limits are in the Windows code only (MAX_BLEND 2000 fps, MAX_LOOKS 16 pictures); Linux port's equivalent unchecked.
- Not done: single windows, HDR/10-bit, rotated monitors.
- Licence: GPL-3.0-or-later; keep notices.
