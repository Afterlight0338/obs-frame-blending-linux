#!/bin/sh
# Builds the plugin for the Flatpak OBS in the freedesktop SDK, and installs it
# for this user with `./build.sh install`.
set -e
cd "$(dirname "$0")"
if [ -z "$IN_SDK" ]; then
	# Copied, as the SDK's sandbox can't see Flatpak's own folder.
	obs=$(flatpak info -l com.obsproject.Studio)/files
	rm -rf build/obs && mkdir -p build/obs/lib
	cp -rL "$obs/include/obs" build/obs/include
	cp -L "$obs/lib/libobs.so" build/obs/lib/
	chmod -R u+w build/obs
	# libobs's headers want simde, which on x86-64 is just the compiler's SSE2.
	mkdir -p build/obs/include/simde/x86
	echo '#include <emmintrin.h>' >build/obs/include/simde/x86/sse2.h
	sdk=$(flatpak list --runtime --columns=ref | grep '^org.freedesktop.Sdk/' | sort -V | tail -1)
	flatpak run --filesystem=host --env=IN_SDK=1 --cwd="$PWD" --command=sh "$sdk" ./build.sh
	if [ "$1" = install ]; then
		to=$HOME/.var/app/com.obsproject.Studio/config/obs-studio/plugins/frame-blending/bin/64bit
		mkdir -p "$to"
		install build/frame-blending.so "$to/"
		echo "installed to $to"
	fi
	exit
fi
mkdir -p build
protocols=/usr/share/wayland-protocols
for p in staging/ext-image-capture-source/ext-image-capture-source-v1 \
	staging/ext-image-copy-capture/ext-image-copy-capture-v1 \
	staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1 \
	stable/linux-dmabuf/linux-dmabuf-v1; do
	n=build/$(basename $p)
	wayland-scanner client-header $protocols/$p.xml $n.h
	wayland-scanner private-code $protocols/$p.xml $n.c
done
flags="-O2 -g -Wall -Wextra -std=gnu17 -Ibuild -Ibuild/obs/include $(pkg-config --cflags libdrm gbm wayland-client)"
gcc $flags test_weights.c -o build/test_weights -lm && build/test_weights
gcc $flags -fPIC -shared plugin.c build/*-v1.c -o build/frame-blending.so \
	-Lbuild/obs/lib -Wl,--allow-shlib-undefined -lobs $(pkg-config --libs libdrm gbm wayland-client) -lm
gcc $flags try.c -o build/try -Lbuild/obs/lib -Wl,--allow-shlib-undefined -lobs $(pkg-config --libs wayland-client) -lm
