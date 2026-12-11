#!/usr/bin/env bash
# Use disposable containers, never install a candidate on the runner host.
set -euo pipefail
root=${1:?absolute package workspace}
source_root=$(pwd -P)
# Validate the tar runtime and the actual AppImage payload independently.
podman run --rm --security-opt label=disable \
  -v "$source_root:/source:ro" -v "$root:/work:rw" \
  docker.io/library/ubuntu:24.04 bash -euc '
    apt-get update
    apt-get install -y --no-install-recommends python3 xz-utils squashfs-tools ca-certificates
    version=$(cat /source/VERSION)
    mkdir -p /work/qa/portable /work/qa/appimage
    tar -xJf "/work/dist/tio-gui-$version-linux-x86_64.tar.xz" -C /work/qa/portable
    test "$(/work/qa/portable/AppDir/AppRun --version)" = "tio-gui $version"
    python3 /source/packaging/linux/extract.py "/work/dist/tio-gui-$version-linux-x86_64.AppImage" /work/qa/appimage
    test "$(/work/qa/appimage/AppRun --version)" = "tio-gui $version"
    tar -tJf "/work/dist/tio-gui-$version-linux-runtime-sources.tar.xz" >/work/qa/source-files
    test -s /work/qa/source-files
  '
for format in deb rpm archlinux; do
  case "$format" in
    deb) image=docker.io/library/ubuntu:24.04; prepare='apt-get update && apt-get install -y --no-install-recommends ca-certificates' ;;
    rpm) image=registry.fedoraproject.org/fedora:43; prepare='dnf install -y ca-certificates' ;;
    archlinux) image=docker.io/library/archlinux:base; prepare='pacman -Sy --noconfirm ca-certificates' ;;
  esac
  podman run --rm --security-opt label=disable \
    -v "$source_root:/source:ro" -v "$root:/work:rw" "$image" \
    bash -euc "$prepare; bash /source/packaging/linux/test-native.sh '$format'"
done
