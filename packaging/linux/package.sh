#!/usr/bin/env bash
# Run on a native x86_64 or aarch64 Linux builder; keep generated files in the chosen root.
set -euo pipefail
source_root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
work_root=${1:?Usage: package.sh /absolute/build/root}
arch=$(uname -m)
if [[ $(uname -s) != Linux ]] || [[ "$arch" != x86_64 && "$arch" != aarch64 ]]; then
  echo "Run Linux packaging on a native x86_64 or aarch64 Linux builder (found $(uname -s)/$arch)." >&2
  exit 1
fi
work_root=$(python3 "$source_root/packaging/build-paths.py" --check "$work_root")
exports=$(python3 "$source_root/packaging/build-paths.py" --platform "linux-$arch" --environment)
eval "$exports"
case "$work_root" in /*) ;; *) echo 'Build root must be absolute' >&2; exit 2 ;; esac
# The whole invocation owns shared cache/publication, and each container gets
# fresh sources, objects and AppDir. A retry never bundles over an old runtime.
mkdir -p "$work_root"
[ ! -L "$work_root/.package.lock" ] || { echo 'Linked package lock' >&2; exit 1; }
exec 9>"$work_root/.package.lock"
flock -x 9
run_root=$(mktemp -d "$work_root/run-XXXXXXXX")
mkdir -p "$run_root"/{cache,dist,logs,tmp}
# Archive only the release commit. Require the binary's tracked inputs to agree.
git -C "$source_root" diff --quiet HEAD -- .
git -C "$source_root" archive --format=tar --output="$run_root/release-source.tar" HEAD
mkdir "$run_root/source"
tar -xf "$run_root/release-source.tar" -C "$run_root/source"
name="tio-gui-package-$(id -u)-$$"
trap 'podman stop --time 10 "$name" >/dev/null 2>&1 || true' EXIT INT TERM
podman run --rm --name "$name" --security-opt label=disable \
  -e TIO_GUI_SKIP_FINALIZE="${TIO_GUI_SKIP_FINALIZE:-0}" \
  -v "$run_root/source:/source:ro" -v "$run_root:/work:rw" \
  -v "$run_root/release-source.tar:/release-source.tar:ro" \
  "${TIO_GUI_BUILD_IMAGE:-docker.io/library/ubuntu@sha256:224a1869083a311ef3f13648a154ba79832fbef6364d31493642ca03082da254}" \
  bash /source/packaging/linux/package-container.sh
python3 "$source_root/packaging/build-paths.py" --check "$work_root/dist" >/dev/null
mkdir -p "$work_root/dist"
for artifact in "$run_root"/dist/*; do
  [ -f "$artifact" ] || continue
  mv -f -- "$artifact" "$work_root/dist/"
done
printf 'Build workspace: %s\n' "$run_root"
