#!/usr/bin/env bash
# Run inside the builder after portable runtime validation.
set -euo pipefail
export TMPDIR=/work/tmp ARCH=x86_64
version=$(tr -d '\n' </source/VERSION)
python3 /source/packaging/linux/portable.py static-notices /work/AppDir /work/cache
chmod +x /work/cache/appimagetool /work/cache/appimage-runtime
extract_root=$(mktemp -d /work/tmp/appimagetool-XXXXXXXX)
source_stage=$(mktemp -d /work/tmp/sources-XXXXXXXX)
trap 'rm -rf -- "$extract_root" "$source_stage"' EXIT
python3 /source/packaging/linux/extract.py /work/cache/appimagetool "$extract_root/runtime"
(cd /work/dist && "$extract_root/runtime/AppRun" --runtime-file /work/cache/appimage-runtime \
  -u 'gh-releases-zsync|keithxc|tio-gui|latest|tio-gui-*-linux-x86_64.AppImage.zsync' \
  /work/AppDir "/work/dist/tio-gui-$version-linux-x86_64.AppImage")
tar -cJf "/work/dist/tio-gui-$version-linux-x86_64.tar.xz" -C /work AppDir
python3 /source/packaging/linux/portable.py native /work/AppDir /work/cache/nfpm /work/dist
# Retain corresponding Ubuntu sources with patches and upstream tool sources.
sed -i 's/Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources
apt-get update
mkdir -p "$source_stage/runtime-sources/tio-gui"
cp /work/cache/{tio,quickjs,libfuse}.tar.xz "$source_stage/runtime-sources/"
cp /work/cache/{type2-runtime,squashfuse}.tar.gz "$source_stage/runtime-sources/"
cp /work/cache/{musl.COPYRIGHT,mimalloc.LICENSE,zlib.LICENSE,zstd.LICENSE} "$source_stage/runtime-sources/"
tar -xf /release-source.tar -C "$source_stage/runtime-sources/tio-gui"
python3 /source/packaging/linux/portable.py sources /work/AppDir "$source_stage/runtime-sources"
tar -cJf "/work/dist/tio-gui-$version-linux-runtime-sources.tar.xz" -C "$source_stage" runtime-sources
