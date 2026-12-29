#!/usr/bin/env bash
# Run inside the builder after portable runtime validation.
set -euo pipefail
arch=$(uname -m)
case "$arch" in
  x86_64|aarch64) ;;
  *) echo "Unsupported Linux packaging architecture: $arch" >&2; exit 2 ;;
esac
export TMPDIR=/work/tmp ARCH="$arch"
version=$(tr -d '\n' </source/VERSION)
python3 /source/packaging/linux/portable.py static-notices /work/AppDir /work/cache
chmod +x /work/cache/appimagetool /work/cache/appimage-runtime
extract_root=$(mktemp -d /work/tmp/appimagetool-XXXXXXXX)
flatpak_stage=$(mktemp -d /work/tmp/flatpak-XXXXXXXX)
trap 'rm -rf -- "$extract_root" "$flatpak_stage"' EXIT
python3 /source/packaging/linux/extract.py /work/cache/appimagetool "$extract_root/runtime"
(cd /work/dist && "$extract_root/runtime/AppRun" --runtime-file /work/cache/appimage-runtime \
  -u "gh-releases-zsync|keithxc|tio-gui|latest|tio-gui-*-linux-${arch}.AppImage.zsync" \
  /work/AppDir "/work/dist/tio-gui-$version-linux-${arch}.AppImage")
tar -cJf "/work/dist/tio-gui-$version-linux-${arch}.tar.xz" -C /work AppDir
python3 /source/packaging/linux/portable.py native /work/AppDir /work/cache/nfpm /work/dist
python3 /source/packaging/linux/flatpak.py /work/AppDir "$flatpak_stage" "$version" --arch "$arch"
mv -f -- "$flatpak_stage/tio-gui-$version-linux-${arch}.flatpak" /work/dist/
