# Frame Blending for OBS on Linux

An OBS source that captures your monitor at its full refresh rate and blends those pictures into each OBS frame. A 240 Hz screen streamed at 60 fps then shows motion as blur, where OBS normally keeps one picture in four and drops the rest.

This is an unofficial Linux port of HasteClip's [obs-frame-blending](https://github.com/HasteClip/obs-frame-blending), which is Windows only.

> [!IMPORTANT]
> This is a temporary solution for Linux until HasteClip's plugin officially supports it. Once it does, this repo will be archived.
>
> This project is 100% vibecoded and tested on one PC. There is no guarantee it will work on yours.

![One frame of osu! gameplay in four panels. With normal capture the cursor is a single dot. With Soft at 100%, 150% and 200% strength it leaves a longer and longer blurred trail.](linux/images/strength.png)

*One frame from a 60 fps OBS recording of a 240 Hz screen, with normal capture and three blur strengths recorded side by side.*

The same recording in motion, slowed to quarter speed:

[![Slow-motion osu! gameplay in the same four panels, with the blurred trails getting longer as the strength goes up.](linux/images/comparison.gif)](linux/images/comparison.mp4)

**[Watch the full gameplay video](linux/images/comparison.mp4)** (23 seconds, normal speed, 60 fps, no sound)

## Specs

| | Windows original | This Linux port |
| --- | --- | --- |
| **Type** | Filter you add to a capture | Its own source |
| **Captures** | Games, windows and displays | Displays only |
| **Capture rate** | Up to 2000 fps for games, refresh rate for windows and displays | The monitor's refresh rate |
| **Capture method** | OBS's game hook, Windows' capture | `ext-image-copy-capture` on Wayland |
| **Blending** | Even or Soft, in linear light, 16-bit float | Same, plus a blur strength slider |
| **Graphics API** | Direct3D 11 | OpenGL, with DMA-BUFs kept on the graphics card |
| **OBS** | 30 or later | Built for 30 or later, tested on 32.2.2 |
| **Written in** | Rust | C |

The PC it was tested on:

| | |
| --- | --- |
| **GPU** | NVIDIA RTX 3050 6GB Laptop, driver 595.112.07 |
| **CPU** | AMD Ryzen 5 7535HS |
| **RAM** | 32 GB |
| **Monitor** | 1920x1080 at 240 Hz, 8-bit SDR |
| **System** | NixOS 26.11, kernel 7.3.4-cachyos |
| **Compositor** | Hyprland 0.57.1 |
| **OBS** | 32.2.2 from nixpkgs, 60 fps |

## Performance

0.3.0 is much lighter on the graphics card than 0.2.0. The blurred picture stays within 1/255 of what it was.

Recording osu! with three captures at once (Soft at 100%, 150% and 200%), 1080p 60 fps, one run of each on the PC above:

| | 0.2.0 | 0.3.0 |
| --- | --- | --- |
| **Graphics card use, whole PC** (median) | 65% | 55% |
| **Graphics memory, whole PC** | 2516 MiB | 2248 MiB |

The blending step alone takes 3.5 to 6 times less graphics card time, and next to none when nothing on the screen moves. The details are in [linux/README.md](linux/README.md#how-it-works).

## Will it work on my PC?

You need:

- **A Wayland compositor with `ext-image-copy-capture`.** X11 won't work. To check, run `wayland-info` (from wayland-utils):

  ```sh
  wayland-info | grep -E 'ext_image_copy_capture_manager_v1|ext_output_image_capture_source_manager_v1'
  ```

  Both names should come up.
- **OBS running on the same graphics card as the compositor.**
- **A monitor that refreshes faster than your OBS frame rate.** At 60 Hz and 60 fps there is nothing extra to blend.

AMD and Intel graphics, other compositors and other distros are untested.

**Flatpak OBS doesn't work on Hyprland**, because Hyprland hides its capture protocols from sandboxed apps. Use a native OBS.

## Install

### Prebuilt (most distros)

For x86_64 with a native OBS 30 or later and glibc 2.34 or later. Not for NixOS or Flatpak OBS.

1. Download `obs-frame-blending-linux-x86_64.tar.gz` from the [latest release](https://github.com/Afterlight0338/obs-frame-blending-linux/releases/latest).
2. Extract it and run the installer, without sudo:

   ```sh
   tar xzf obs-frame-blending-linux-x86_64.tar.gz
   cd obs-frame-blending-linux-x86_64
   ./install.sh
   ```

3. Restart OBS.

It installs one file into `~/.config/obs-studio/plugins/frame-blending`, and warns you if your compositor can't do the capture (when `wayland-info` is installed). To uninstall, run `./install.sh remove`.

The prebuilt file loads and captures on the test PC, but hasn't been tried on another distro yet.

### Try it with Nix

This builds OBS with the plugin included and leaves your installed OBS alone. It does use your normal OBS settings.

```sh
git clone https://github.com/Afterlight0338/obs-frame-blending-linux
cd obs-frame-blending-linux/linux
nix-build && result/bin/obs
```

### NixOS

Clone the repo, then add the plugin to your configuration with the path to your clone:

```nix
programs.obs-studio = {
  enable = true;
  plugins = [
    (import /path/to/obs-frame-blending-linux/linux { inherit pkgs; }).plugin
  ];
};
```

With flakes, put the `linux` folder inside your flake and import it from there.

### From source

See [linux/README.md](linux/README.md#building-without-nix).

## Use it

1. In OBS, under **Sources**, press **+** and pick **Display Capture (Frame Blending)**.
2. Choose your monitor and a blend.
3. Hide or remove your old display capture, so you don't capture the screen twice.

| Setting | What it does |
| --- | --- |
| **Display** | The monitor to capture. |
| **Blend: Even** | Every moment of the frame counts the same. This is the default. |
| **Blend: Soft (blurrier)** | Reaches into the frames either side and fades out, so one frame flows into the next. |
| **Blur strength** | 100% to 200%. Makes the blur up to twice as long. 100% is the default. |
| **Show cursor** | Includes the mouse cursor. |

The number of pictures per frame is your refresh rate divided by your OBS frame rate. Soft uses twice as many, and 200% strength doubles it again. With strong blur, fast things can look like separate copies instead of a smooth trail.

**If the sound feels early:** blended video sits slightly behind the screen. At 60 fps that works out to about 16 ms with Even and 25 ms with Soft, or 25 ms and 41 ms at 200% strength. Add a Sync Offset to your audio in **Edit → Advanced Audio Properties**.

## If the source stays black

Look in the OBS log (**Help → Log Files**) for lines starting with `[frame-blending]`.

| Log message | Meaning |
| --- | --- |
| `the compositor doesn't offer ext-image-copy-capture` | Your compositor doesn't support it, or OBS is sandboxed. |
| `share no 8-bit buffer format` | OBS and the compositor are on different graphics cards, or the monitor is in HDR. |
| `couldn't open the compositor's graphics card` | OBS can't access the card the compositor uses. |

## Problems

If something goes wrong with this Linux port, [open an issue here](https://github.com/Afterlight0338/obs-frame-blending-linux/issues). Please don't report it to HasteClip's repo: they didn't make this port and can't fix it.

Include your distro, compositor, graphics card, OBS version, how you installed the plugin, and the `[frame-blending]` lines from the OBS log.

## Not supported yet

- Capturing a single window or game
- HDR and 10-bit monitors
- Rotated monitors

## About this repo

The Linux plugin is all in [`linux/`](linux/), and [its README](linux/README.md) covers how it works and how to test it. It is new C code, not a build of the Windows plugin.

`src/`, `installer/` and the Cargo files are HasteClip's Windows plugin, unchanged. For Windows, get it from [hasteclip.com/obs](https://hasteclip.com/obs).

## Licence

GPL-3.0-or-later, the same as the original. See [LICENSE](LICENSE).

The original plugin is HasteClip's work. This port isn't made or endorsed by them, and the HasteClip name and icon aren't covered by the licence: see [TRADEMARKS.md](TRADEMARKS.md).
