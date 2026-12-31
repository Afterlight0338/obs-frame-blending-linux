# OBS with this plugin in it: `nix-build && result/bin/obs`. Just the plugin:
# `nix-build -A plugin`, or add it to `programs.obs-studio.plugins`.
{ pkgs ? import <nixpkgs> { } }:
let
  plugin = pkgs.stdenv.mkDerivation {
    pname = "obs-frame-blending-linux";
    version = "0.3.0";
    src = pkgs.lib.cleanSourceWith {
      src = ./.;
      filter = path: _: !(builtins.elem (baseNameOf path) [ "build" "result" ]);
    };
    nativeBuildInputs = with pkgs; [ pkg-config wayland-scanner ];
    buildInputs = with pkgs; [ obs-studio wayland libgbm libdrm simde ];
    buildPhase = ''
      p=${pkgs.wayland-protocols}/share/wayland-protocols
      for x in staging/ext-image-capture-source/ext-image-capture-source-v1 \
        staging/ext-image-copy-capture/ext-image-copy-capture-v1 \
        staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1 \
        stable/linux-dmabuf/linux-dmabuf-v1; do
        wayland-scanner client-header $p/$x.xml $(basename $x).h
        wayland-scanner private-code $p/$x.xml $(basename $x).c
      done
      flags="-O2 -Wall -std=gnu17 -I. -I${pkgs.obs-studio}/include/obs $(pkg-config --cflags libdrm gbm wayland-client)"
      $CC $flags -fPIC -shared plugin.c *-v1.c -o frame-blending.so \
        -L${pkgs.obs-studio}/lib -lobs $(pkg-config --libs libdrm gbm wayland-client) -lm
      $CC $flags test_weights.c -o test_weights -lm
    '';
    doCheck = true;
    checkPhase = "./test_weights";
    installPhase = "install -Dt $out/lib/obs-plugins frame-blending.so";
  };
in
(pkgs.wrapOBS { plugins = [ plugin ]; }) // { inherit plugin; }
