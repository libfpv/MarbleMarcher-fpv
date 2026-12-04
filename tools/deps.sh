#!/usr/bin/env bash
# Builds the libraries the game needs that a system can't give it, into deps/<target>:
#
#   tools/deps.sh linux   AntTweakBar (static). SFML 2.5+, GLEW, Eigen and GLM come from the
#                         system: sudo apt install libsfml-dev libglew-dev libeigen3-dev libglm-dev
#   tools/deps.sh win64   everything for a MinGW-w64 cross build from Linux: SFML 2.6.1 (static,
#                         with its bundled OpenAL, FreeType, FLAC, Vorbis), GLEW (static), Eigen,
#                         GLM, and AntTweakBar's own prebuilt 64-bit DLL
#   tools/deps.sh mac     AntTweakBar (static). The rest: brew install sfml@2 glew eigen glm
#
# Then configure with -DMM_DEPS=deps/<target> (see FPV_DRONE.md, "Building").
set -euo pipefail

target=${1:-}
case "$target" in linux | win64 | mac) ;; *)
    echo "usage: $0 linux|win64|mac" >&2
    exit 1
    ;;
esac

root=$(cd "$(dirname "$0")/.." && pwd)
prefix="$root/deps/$target"
work="$root/deps/src"
mkdir -p "$prefix/include" "$prefix/lib" "$prefix/bin" "$work"
jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

fetch() { # url file
    [ -s "$work/$2" ] || curl -fsSL -o "$work/$2.part" "$1" && { [ -s "$work/$2" ] || mv "$work/$2.part" "$work/$2"; }
}

# --- AntTweakBar 1.16 ------------------------------------------------------------------------
fetch https://sourceforge.net/projects/anttweakbar/files/AntTweakBar_116.zip/download AntTweakBar_116.zip
rm -rf "$work/AntTweakBar"
(cd "$work" && unzip -q -o AntTweakBar_116.zip)
atb="$work/AntTweakBar"
cp "$atb/include/AntTweakBar.h" "$prefix/include/"
if [ "$target" = win64 ]; then
    # its own MSVC build: a plain C API, which MinGW links through the import library
    cp "$atb/lib/AntTweakBar64.dll" "$prefix/bin/"
    cp "$atb/lib/AntTweakBar64.lib" "$prefix/lib/"
else
    # only the OpenGL backends the game draws with, as a static library
    flags=(-O2 -fPIC -fno-strict-aliasing -w -D__PLACEMENT_NEW_INLINE -I"$atb/include")
    if [ "$target" = mac ]; then flags+=(-D_MACOSX -ObjC++); else flags+=(-D_UNIX); fi
    objs=()
    for f in TwColors TwFonts TwOpenGL TwOpenGLCore TwBar TwMgr TwPrecomp LoadOGL LoadOGLCore; do
        c++ -std=gnu++98 "${flags[@]}" -c "$atb/src/$f.cpp" -o "$atb/src/$f.o"
        objs+=("$atb/src/$f.o")
    done
    rm -f "$prefix/lib/libAntTweakBar.a"
    ar rcs "$prefix/lib/libAntTweakBar.a" "${objs[@]}"
fi
echo "AntTweakBar: $prefix"

[ "$target" = win64 ] || exit 0

cross=x86_64-w64-mingw32
command -v $cross-g++ >/dev/null || { echo "$cross-g++ not found (sudo apt install mingw-w64)" >&2; exit 1; }

# --- Eigen and GLM (headers) -----------------------------------------------------------------
fetch https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz eigen-3.4.0.tar.gz
fetch https://github.com/g-truc/glm/archive/refs/tags/0.9.9.8.tar.gz glm-0.9.9.8.tar.gz
tar -xzf "$work/eigen-3.4.0.tar.gz" -C "$work"
tar -xzf "$work/glm-0.9.9.8.tar.gz" -C "$work"
rm -rf "$prefix/include/eigen3" "$prefix/include/glm"
mkdir -p "$prefix/include/eigen3"
cp -r "$work/eigen-3.4.0/Eigen" "$work/eigen-3.4.0/unsupported" "$prefix/include/eigen3/"
cp -r "$work/glm-0.9.9.8/glm" "$prefix/include/"
echo "Eigen, GLM: $prefix/include"

# --- GLEW 2.2.0 (static) ---------------------------------------------------------------------
fetch https://github.com/nigels-com/glew/releases/download/glew-2.2.0/glew-2.2.0.tgz glew-2.2.0.tgz
tar -xzf "$work/glew-2.2.0.tgz" -C "$work"
mkdir -p "$prefix/include/GL"
cp "$work"/glew-2.2.0/include/GL/*.h "$prefix/include/GL/"
$cross-gcc -O2 -DGLEW_STATIC -DGLEW_NO_GLU -I"$work/glew-2.2.0/include" -c "$work/glew-2.2.0/src/glew.c" \
    -o "$work/glew-2.2.0/glew.o"
rm -f "$prefix/lib/libglew32s.a"
$cross-ar rcs "$prefix/lib/libglew32s.a" "$work/glew-2.2.0/glew.o"
echo "GLEW: $prefix/lib/libglew32s.a"

# --- SFML 2.6.1 (static) ---------------------------------------------------------------------
fetch https://github.com/SFML/SFML/archive/refs/tags/2.6.1.tar.gz SFML-2.6.1.tar.gz
tar -xzf "$work/SFML-2.6.1.tar.gz" -C "$work"
cat >"$work/mingw64.cmake" <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_C_COMPILER $cross-gcc)
set(CMAKE_CXX_COMPILER $cross-g++)
set(CMAKE_RC_COMPILER $cross-windres)
set(CMAKE_FIND_ROOT_PATH /usr/$cross)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH) # SFML's bundled extlibs are outside the root
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
EOF
cmake -S "$work/SFML-2.6.1" -B "$work/SFML-build-win64" -DCMAKE_TOOLCHAIN_FILE="$work/mingw64.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DSFML_BUILD_EXAMPLES=OFF -DSFML_BUILD_DOC=OFF \
    -DSFML_BUILD_NETWORK=OFF -DSFML_USE_STATIC_STD_LIBS=ON -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DOPENAL_LIBRARY="$work/SFML-2.6.1/extlibs/libs-mingw/x64/libopenal32.a" >/dev/null # FindOpenAL's names differ in case
cmake --build "$work/SFML-build-win64" -j"$jobs" >/dev/null
cmake --install "$work/SFML-build-win64" >/dev/null
# the bundled dependencies of a static SFML, and OpenAL's DLL for the game's folder
cp "$work"/SFML-2.6.1/extlibs/libs-mingw/x64/*.a "$prefix/lib/"
cp "$work/SFML-2.6.1/extlibs/bin/x64/openal32.dll" "$prefix/bin/"
# SFML's package links "OpenGL32", MinGW ships libopengl32.a: on a case-sensitive file system
# the linker needs that name too
cp "/usr/$cross/lib/libopengl32.a" "$prefix/lib/libOpenGL32.a"
echo "SFML: $prefix"
