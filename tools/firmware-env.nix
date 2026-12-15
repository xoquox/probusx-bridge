# Projektlokaler Aufruf der generischen ESP32-Werkzeuge unter NixOS.
{ pkgs ? import <nixpkgs> {} }:
pkgs.buildFHSEnv {
  name = "probusx-firmware-env";
  targetPkgs = p: [ p.python312 p.cmake p.ninja p.gnumake p.git p.gcc
    p.zlib p.libffi p.openssl p.stdenv.cc.cc.lib ];
  runScript = "bash";
}
