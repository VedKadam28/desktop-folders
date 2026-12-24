#!/bin/sh
# Builds the app and, if NSIS is installed, the installer. Works on Linux, WSL and MSYS2.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
command -v "$WINDRES" >/dev/null || WINDRES=windres
mkdir -p build
"$WINDRES" -I src src/app.rc -O coff -o build/app.o
"$CXX" -std=c++17 -O2 -s -municode -mwindows -static src/main.cpp build/app.o -o build/DesktopFolders.exe \
  -lgdiplus -lole32 -luuid -lshell32 -lshlwapi -ldwmapi -lgdi32 -loleaut32
cp build/DesktopFolders.exe build/DesktopFolders-SelfTest.exe   # the name switches on test mode
if command -v makensis >/dev/null; then
  VERSION=$(sed -n 's/.*VERSION_TEXT "\(.*\)"/\1/p' src/version.h)
  makensis -V2 -DVERSION="$VERSION" installer/setup.nsi
fi
ls -l build
