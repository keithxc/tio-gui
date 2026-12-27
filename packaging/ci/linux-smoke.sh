#!/usr/bin/env bash
# Use disposable containers, never install a candidate on the runner host.
set -euo pipefail
root=${1:?absolute package workspace}
source_root=$(pwd -P)
arch=$(uname -m)
case "$arch" in
  x86_64|aarch64) ;;
  *) echo "Unsupported Linux smoke architecture: $arch" >&2; exit 2 ;;
esac
# Validate the tar runtime, Flatpak bundle and actual AppImage payload independently.
podman run --rm --security-opt label=disable \
  -e TIO_SMOKE_ARCH="$arch" \
  -v "$source_root:/source:ro" -v "$root:/work:rw" \
  docker.io/library/ubuntu:24.04 bash -euc '
    apt-get update
    apt-get install -y --no-install-recommends python3 xz-utils squashfs-tools flatpak ostree ca-certificates
    version=$(cat /source/VERSION)
    arch="$TIO_SMOKE_ARCH"
    mkdir -p /work/qa/portable /work/qa/appimage /work/qa/flatpak-repo
    tar -xJf "/work/dist/tio-gui-$version-linux-$arch.tar.xz" -C /work/qa/portable
    test "$(/work/qa/portable/AppDir/AppRun --version)" = "tio-gui $version"
    python3 /source/packaging/linux/extract.py "/work/dist/tio-gui-$version-linux-$arch.AppImage" /work/qa/appimage
    test "$(/work/qa/appimage/AppRun --version)" = "tio-gui $version"
    ostree init --mode=archive --repo=/work/qa/flatpak-repo
    flatpak build-import-bundle /work/qa/flatpak-repo "/work/dist/tio-gui-$version-linux-$arch.flatpak"
    ostree refs --repo=/work/qa/flatpak-repo | grep -Fxq "app/io.github.keithxc.tio_gui/$arch/stable"
    tar -tJf "/work/dist/tio-gui-$version-linux-$arch-runtime-sources.tar.xz" >/work/qa/source-files
    test -s /work/qa/source-files
  '
for format in deb rpm archlinux; do
  case "$format" in
    deb) image=docker.io/library/ubuntu:24.04; prepare='apt-get update && apt-get install -y --no-install-recommends ca-certificates' ;;
    rpm) image=registry.fedoraproject.org/fedora:43; prepare='dnf install -y ca-certificates' ;;
    archlinux)
      if [ "$arch" = aarch64 ]; then
        image=docker.io/menci/archlinuxarm:latest
        prepare='pacman --disable-sandbox -Sy --noconfirm ca-certificates'
      else
        image=docker.io/library/archlinux:base
        prepare='pacman -Sy --noconfirm ca-certificates'
      fi ;;
  esac
  podman run --rm --security-opt label=disable \
    -v "$source_root:/source:ro" -v "$root:/work:rw" "$image" \
    bash -euc "$prepare; bash /source/packaging/linux/test-native.sh '$format'"
done
