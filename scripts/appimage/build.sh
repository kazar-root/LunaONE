#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds LunaONE-V<version>-Linux-x86_64.AppImage (Steam Deck and Linux PCs).
#
# Usage, on Debian 12 x86_64 (the file then needs glibc 2.35 and GCC 12's libstdc++):
#   scripts/appimage/build.sh <work folder> <output folder>
# The packages it needs are listed in docs/STEAMDECK.md. FFmpeg, curl and
# GDK-Pixbuf come from Debian's source packages (a deb-src line in
# sources.list), cut down to what LunaONE uses; SDL2 from third_party/sdl2.
set -euo pipefail

[[ $# -eq 2 ]] || { echo "usage: $0 <work folder> <output folder>" >&2; exit 2; }
project=$(cd "$(dirname "$0")/../.." && pwd)
here="$project/scripts/appimage"
mkdir -p "$1" "$2"
work=$(cd "$1" && pwd)
output=$(cd "$2" && pwd)
prefix="$work/prefix"
jobs=$(nproc)
version=$(sed -n 's/^project(LunaONE VERSION \([0-9.]*\).*/\1/p' "$project/CMakeLists.txt")
# https://github.com/AppImage/type2-runtime/releases/tag/20251108
runtime_url=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
runtime_sha256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
mkdir -p "$work/sources" "$prefix"

fetch_source() {
    local package=$1
    [[ -n $(find "$work/sources" -maxdepth 1 -type d -name "$package-*") ]] ||
        (cd "$work/sources" && apt-get source -qq "$package") >&2
    find "$work/sources" -maxdepth 1 -type d -name "$package-*" | head -1
}

# Only the H.264 decoder and the color conversion, as shared libraries (LGPL).
build_ffmpeg() {
    [[ -f "$prefix/lib/libavcodec.so" ]] && return
    local source
    source=$(fetch_source ffmpeg)
    mkdir -p "$work/ffmpeg"
    cd "$work/ffmpeg"
    "$source/configure" --prefix="$prefix" --enable-shared --disable-static --disable-everything --disable-autodetect \
        --disable-programs --disable-doc --disable-network --disable-avformat --disable-avdevice --disable-avfilter \
        --disable-swresample --disable-postproc --disable-debug --enable-decoder=h264 --enable-pthreads
    make -j"$jobs"
    make install
}

# Sound and controllers. ALSA, PulseAudio, PipeWire and udev are opened when
# the system has them.
build_sdl2() {
    [[ -f "$prefix/lib/libSDL2.so" ]] && return
    mkdir -p "$work/sources/sdl2"
    tar -xzf "$project/third_party/sdl2/SDL2-2.32.10.tar.gz" -C "$work/sources/sdl2" --strip-components=1
    cmake -S "$work/sources/sdl2" -B "$work/sdl2" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_INSTALL_LIBDIR=lib -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL2_DISABLE_SDL2MAIN=ON \
        -DSDL_VIDEO=OFF -DSDL_RENDER=OFF -DSDL_HAPTIC=OFF -DSDL_POWER=OFF \
        -DSDL_ALSA=ON -DSDL_PULSEAUDIO=ON -DSDL_PIPEWIRE=ON
    cmake --build "$work/sdl2" --parallel "$jobs"
    cmake --install "$work/sdl2"
}

# HTTPS only. The certificates are OpenSSL's default ones: AppRun names them.
build_curl() {
    [[ -f "$prefix/lib/libcurl.so" ]] && return
    local source
    source=$(fetch_source curl)
    cmake -S "$source" -B "$work/curl" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=ON -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DHTTP_ONLY=ON \
        -DCURL_USE_OPENSSL=ON -DUSE_NGHTTP2=ON -DCURL_ZLIB=ON -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF \
        -DCURL_USE_LIBSSH2=OFF -DUSE_LIBIDN2=OFF -DCURL_USE_GSSAPI=OFF -DENABLE_MANUAL=OFF \
        -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DCURL_CA_FALLBACK=ON
    cmake --build "$work/curl" --parallel "$jobs"
    cmake --install "$work/curl"
}

# PNG and JPEG built in, recognized without the system's MIME database, which a
# minimal system may not have.
build_pixbuf() {
    [[ -f "$prefix/lib/libgdk_pixbuf-2.0.so" ]] && return
    local source
    source=$(fetch_source gdk-pixbuf)
    meson setup "$work/pixbuf" "$source" --prefix="$prefix" --libdir=lib --buildtype=release \
        -Dgio_sniffing=false -Dbuiltin_loaders=png,jpeg -Dpng=enabled -Djpeg=enabled -Dtiff=disabled \
        -Dintrospection=disabled -Dman=false -Dgtk_doc=false -Dtests=false -Dinstalled_tests=false
    meson install -C "$work/pixbuf"
}

pids=()
for name in ffmpeg sdl2 curl pixbuf; do
    (set -e; "build_$name") > "$work/$name.log" 2>&1 &
    pids+=($!)
done
failed=0
for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
[[ $failed == 0 ]] || { tail -n 15 "$work"/{ffmpeg,sdl2,curl,pixbuf}.log >&2; exit 1; }

export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
cmake -S "$project" -B "$work/lunaone" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLUNACORE_BUILD_LINUX_APP=ON \
    -DCMAKE_PREFIX_PATH="$prefix" > "$work/lunaone.log"
cmake --build "$work/lunaone" --parallel "$jobs" >> "$work/lunaone.log" || { tail -n 30 "$work/lunaone.log" >&2; exit 1; }
LD_LIBRARY_PATH="$prefix/lib" ctest --test-dir "$work/lunaone" --output-on-failure --parallel "$jobs" | tail -n 4

appdir="$work/AppDir"
rm -rf "${appdir:?}"
mkdir -p "$appdir"/usr/{bin,lib/gio-modules,share/lunaone,share/doc/lunaone,share/applications} \
    "$appdir/usr/share/icons/hicolor/256x256/apps"
cp "$work/lunaone/LunaONE" "$project"/app/resources/{LunaONE.png,LunaONEIcon.png} "$appdir/usr/bin/"
install -m 755 "$here/AppRun" "$appdir/AppRun"
cp "$here/lunaone.desktop" "$appdir/"
cp "$here/lunaone.desktop" "$appdir/usr/share/applications/"
convert "$project/app/resources/LunaONEIcon.png" -resize 256x256 -strip "$appdir/lunaone.png"
cp "$appdir/lunaone.png" "$appdir/usr/share/icons/hicolor/256x256/apps/"
ln -s lunaone.png "$appdir/.DirIcon"
cp /etc/ssl/certs/ca-certificates.crt "$appdir/usr/share/lunaone/"

# No plug-ins: the picture loaders and the simple input method are built in.
: > "$appdir/usr/lib/loaders.cache"
: > "$appdir/usr/lib/immodules.cache"

# Every library the program needs, but the system's.
mapfile -t system < <(grep -v '^#' "$here/system-libraries.txt")
declare -A seen=()
for name in "${system[@]}"; do seen[$name]=1; done
queue=("$appdir/usr/bin/LunaONE")
while ((${#queue[@]})); do
    file=${queue[0]}
    queue=("${queue[@]:1}")
    [[ -f $file ]] || continue
    libraries=$(LD_LIBRARY_PATH="$prefix/lib" ldd "$file")
    # Its own needs only: those of the system's libraries stay the system's.
    for name in $(objdump -p "$file" | awk '$1 == "NEEDED" { print $2 }'); do
        [[ -z ${seen[$name]:-} ]] || continue
        path=$(awk -v name="$name" '$1 == name && $3 ~ /^\// { print $3 }' <<< "$libraries")
        [[ -n $path ]] || { echo "$file: $name not found" >&2; exit 1; }
        seen[$name]=1
        cp -L "$path" "$appdir/usr/lib/$name"
        queue+=("$path")
        # Its license, from the Debian package it comes from.
        package=$(dpkg -S "$(readlink -f "$path")" 2>/dev/null || dpkg -S "*/$(basename "$(readlink -f "$path")")" 2>/dev/null || true)
        package=${package%%:*}
        if [[ -n $package && -f /usr/share/doc/$package/copyright ]]; then
            mkdir -p "$appdir/usr/share/doc/$package"
            cp -L "/usr/share/doc/$package/copyright" "$appdir/usr/share/doc/$package/"
        fi
    done
done
if LD_LIBRARY_PATH="$prefix/lib" ldd "$appdir/usr/bin/LunaONE" | grep 'not found'; then exit 1; fi
for source in ffmpeg curl gdk-pixbuf; do
    mkdir -p "$appdir/usr/share/doc/$source"
    cp "$(fetch_source "$source")/debian/copyright" "$appdir/usr/share/doc/$source/"
done
cp "$project"/{LICENSE,NOTICE,THIRD_PARTY_NOTICES.md} "$appdir/usr/share/doc/lunaone/"
cp -r "$project/licenses" "$appdir/usr/share/doc/lunaone/"

# RPATH rather than RUNPATH: it goes before LD_LIBRARY_PATH and also serves
# the libraries that GTK opens while it runs.
for file in "$appdir/usr/bin/LunaONE" "$appdir"/usr/lib/*.so*; do
    strip --strip-unneeded "$file"
    if [[ $file == */bin/* ]]; then origin='$ORIGIN/../lib'; else origin='$ORIGIN'; fi
    patchelf --force-rpath --set-rpath "$origin" "$file"
done
chmod -R u=rwX,go=rX "$appdir"
desktop-file-validate "$appdir/lunaone.desktop"

runtime="$work/runtime-x86_64"
[[ -f $runtime ]] || curl -fsSL -o "$runtime" "$runtime_url"
echo "$runtime_sha256  $runtime" | sha256sum --check --quiet
image="$output/LunaONE-V$version-Linux-x86_64.AppImage"
rm -f "$work/image.squashfs"
mksquashfs "$appdir" "$work/image.squashfs" -root-owned -noappend -no-xattrs -comp zstd -Xcompression-level 19 \
    -b 256K -quiet -no-progress
cat "$runtime" "$work/image.squashfs" > "$image"
chmod 755 "$image"
glibc=$(objdump -T "$appdir/usr/bin/LunaONE" "$appdir"/usr/lib/*.so* | grep -o 'GLIBC_2[0-9.]*' | sort -uV | tail -1)
echo "$image: $(stat -c %s "$image") bytes, needs $glibc, $(find "$appdir/usr/lib" -name '*.so*' | wc -l) libraries"
