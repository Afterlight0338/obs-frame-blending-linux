#!/bin/sh
# Installs the prebuilt plugin for this user's native OBS. No root needed.
#   ./install.sh           install
#   ./install.sh remove    uninstall
set -eu
to=${XDG_CONFIG_HOME:-$HOME/.config}/obs-studio/plugins/frame-blending
so=$(dirname "$0")/frame-blending.so

if [ "${1:-}" = remove ]; then
	rm -f "$to/bin/64bit/frame-blending.so"
	rmdir "$to/bin/64bit" "$to/bin" "$to" 2>/dev/null || true
	echo "Removed. Restart OBS."
	exit
fi
[ $# -eq 0 ] || { echo "usage: $0 [remove]" >&2; exit 2; }

if [ -e /etc/NIXOS ]; then
	echo "The prebuilt plugin isn't for NixOS. Use the Nix install in the README." >&2
	exit 1
fi
if [ "$(uname -m)" != x86_64 ]; then
	echo "The prebuilt plugin is only for x86_64. Build it from source instead." >&2
	exit 1
fi
[ -f "$so" ] || { echo "frame-blending.so should be next to this script." >&2; exit 1; }
missing=$(ldd "$so" 2>&1 | grep 'not found' || true)
if [ -n "$missing" ]; then
	echo "This system is missing something the plugin needs, or is too old for it:" >&2
	echo "$missing" >&2
	exit 1
fi

command -v obs >/dev/null || echo "Warning: no native OBS found. This doesn't install into Flatpak OBS."
if command -v wayland-info >/dev/null; then
	globals=$(wayland-info 2>/dev/null || true)
	for p in ext_image_copy_capture_manager_v1 ext_output_image_capture_source_manager_v1; do
		case $globals in
		*"$p"*) ;;
		*) echo "Warning: your compositor doesn't offer $p, so the plugin can't capture here." ;;
		esac
	done
fi

mkdir -p "$to/bin/64bit"
install -m 755 "$so" "$to/bin/64bit/frame-blending.so"
echo "Installed to $to"
echo "Restart OBS, then add the source: Display Capture (Frame Blending)."
