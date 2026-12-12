#!/usr/bin/env sh
# Unified Linux (tio/VTE + native) and macOS (native) acceptance.
# Usage: sh tests/acceptance.sh [--no-build] [build-directory [native-directory]]
# Supply already resolved MYGIT_* task paths; CI supplies them under RUNNER_TEMP.
set -u
export LC_ALL=C GTK_IM_MODULE=simple GTK_A11Y=none PYTHONDONTWRITEBYTECODE=1 TIO_GUI_HEADLESS=1
repo=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$repo" || exit 1
system=$(uname -s)
case "$system" in Linux|Darwin) ;; *) echo "FAIL: unsupported platform: $system"; exit 1 ;; esac
no_build=0
if [ "${1:-}" = --no-build ]; then no_build=1; shift; fi
if [ "$#" -gt 2 ]; then echo 'FAIL: expected at most two build directories'; exit 1; fi
command -v python3 >/dev/null 2>&1 || { echo 'FAIL: python3 is required'; exit 1; }
paths=$(python3 packaging/build-paths.py --environment) || exit 1
eval "$paths"
work=${MYGIT_WORK_DIR:-$TIO_WORK_DIR}
cache=${MYGIT_CACHE_DIR:-$TIO_CACHE_DIR}
fixtures=${MYGIT_TESTS_DIR:-$TIO_TESTS_DIR}
build=$(python3 packaging/build-paths.py --check "${1:-$work/cmake.noindex}") || exit 1
native=$build
if [ "$system" = Linux ]; then
    native=$(python3 packaging/build-paths.py --check "${2:-$work/native.noindex}") || exit 1
    [ "$build" != "$native" ] || { echo 'FAIL: Linux editions need separate build directories'; exit 1; }
elif [ "$#" -gt 1 ]; then
    echo 'FAIL: macOS takes one native build directory'; exit 1
else
    case "$build/" in *.noindex/*) ;; *) echo 'FAIL: macOS build needs a .noindex ancestor'; exit 1 ;; esac
fi
# Each run owns its GTK preferences; children can still locate the original
# standalone cache after XDG_CACHE_HOME is redirected.
export MYGIT_ORIGINAL_CACHE_HOME="${MYGIT_ORIGINAL_CACHE_HOME:-${XDG_CACHE_HOME:-$HOME/.cache}}"
export XDG_CACHE_HOME="$cache/xdg" PYTHONPYCACHEPREFIX="$cache/pycache"
mkdir -p "$fixtures" "$XDG_CACHE_HOME" "$work/tmp" || exit 1
fixture=$(mktemp -d "$fixtures/acceptance.XXXXXXXX") || exit 1
trap 'rm -rf -- "$fixture"' 0
export XDG_CONFIG_HOME="$fixture/config" XDG_DATA_HOME="$fixture/data"
# Reuse a short bind mount of our task tmp when the host provides one.
if [ -z "${TMPDIR:-}" ] || [ ! "$TMPDIR" -ef "$work/tmp" ]; then TMPDIR=$work/tmp; fi
if [ "$system" = Linux ] && [ "${#TMPDIR}" -gt 70 ]; then
    # Relative to this live shell, the fd still points to the task directory
    # when a child changes cwd or closes its inherited descriptors.
    exec 9<"$TMPDIR"
    if [ "/proc/$$/fd/9" -ef "$TMPDIR" ]; then TMPDIR=/proc/$$/fd/9; fi
fi
export TMPDIR TMP="$TMPDIR" TEMP="$TMPDIR"
passed=0 failed=0 skipped=0
skip() { printf 'SKIP: %s\n' "$*"; skipped=$((skipped + 1)); }
run() {
    label=$1; shift
    printf '\nRUN: %s\n' "$label"
    if "$@"; then
        printf 'PASS: %s\n' "$label"; passed=$((passed + 1)); return 0
    else
        status=$?
        if [ "$status" -eq 77 ]; then skip "$label (runner reported an unavailable dependency)"; return 0; fi
        printf 'FAIL: %s (exit %s)\n' "$label" "$status" >&2
        failed=$((failed + 1)); return 1
    fi
}
have_tools() {
    absent=
    for tool in "$@"; do command -v "$tool" >/dev/null 2>&1 || absent="${absent}${absent:+, }$tool"; done
    [ -z "$absent" ]
}
gui_ready=1
if [ "$system" = Linux ]; then
    export GDK_BACKEND=x11 GSK_RENDERER="${GSK_RENDERER:-cairo}" TIO_GUI_NON_UNIQUE=1
    if have_tools Xvfb; then gui_mode=xvfb
    elif [ -n "${DISPLAY:-}" ]; then gui_mode=desktop
    else gui_ready=0; gui_reason='no X11 display or Xvfb'; fi
elif ! launchctl print "gui/$(id -u)" >/dev/null 2>&1; then
    gui_ready=0; gui_reason='no macOS GUI login session'
fi
gui_command() {
    if [ "$system" = Linux ]; then
        if [ "$gui_mode" = xvfb ]; then set -- python3 tests/headless.py "$@"; fi
        if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ] && command -v dbus-run-session >/dev/null; then set -- dbus-run-session -- "$@"; fi
    fi
    "$@"
}
gui_test() {
    gui_label=$1; shift
    if [ "$gui_ready" -eq 1 ]; then run "$gui_label" gui_command "$@"; else skip "$gui_label ($gui_reason)"; fi
}
optional() {
    optional_label=$1; mode=$2; tools=$3; shift 3
    # Fixed internal command names, not user-supplied shell fragments.
    # shellcheck disable=SC2086
    if ! have_tools $tools; then skip "$optional_label (missing optional dependencies: $absent)"
    elif [ "$mode" = gui ]; then gui_test "$optional_label" "$@" || :
    else run "$optional_label" "$@" || :; fi
}
ctest_suite() {
    suite_label=$1; suite_build=$2; suite_native=$3; exclude='^ui-adaptive-matrix$'
    if [ "$suite_native" -eq 1 ]; then
        if ! have_tools rz sz; then
            skip "$suite_label/native-transfer (missing optional dependencies: $absent)"
            exclude="$exclude|^native-transfer$"
        fi
        plugin_tools='lua qjs bwrap'
        [ "$system" != Darwin ] || plugin_tools='lua qjs /usr/bin/sandbox-exec'
        # shellcheck disable=SC2086
        if ! have_tools $plugin_tools; then
            skip "$suite_label/native-plugin (missing optional dependencies: $absent)"
            exclude="$exclude|^native-plugin$"
        fi
    fi
    if [ "$gui_ready" -eq 1 ]; then
        run "$suite_label/ui-adaptive-matrix" gui_command ctest --test-dir "$suite_build" \
            --output-on-failure --no-tests=error -R '^ui-adaptive-matrix$' || :
        # The remaining CTest suite replaces LastTest.log. Preserve every
        # measured allocation and ratio for the CI diagnostic artifact.
        matrix_log="$suite_build/Testing/Temporary/LastTest.log"
        if [ -f "$matrix_log" ]; then
            cp "$matrix_log" "$suite_build/Testing/Temporary/ui-adaptive-matrix.log" || return 1
        fi
        run "$suite_label" gui_command ctest --test-dir "$suite_build" --output-on-failure --no-tests=error -E "$exclude" || :
    else
        printf 'FAIL: %s/ui-adaptive-matrix (%s)\n' "$suite_label" "$gui_reason" >&2
        failed=$((failed + 1))
        if [ "$system" = Darwin ]; then
            skip "$suite_label/serial-ui, native-tools-ui, native-terminal ($gui_reason)"
            exclude="$exclude|^(serial-ui|native-tools-ui|native-terminal)$"
        elif [ "$suite_native" -eq 0 ]; then
            skip "$suite_label/session-restore ($gui_reason)"
            exclude="$exclude|^session-restore$"
        fi
        run "$suite_label" ctest --test-dir "$suite_build" --output-on-failure --no-tests=error -E "$exclude" || :
    fi
}
configure_build() {
    target=$1; serial_only=$2
    run "configure $target" cmake -S "$repo" -B "$target" -G Ninja \
        -DCMAKE_BUILD_TYPE=Debug -DTIO_GUI_SERIAL_ONLY="$serial_only" \
        -DTIO_GUI_BUILD_AGENT=ON -DBUILD_TESTING=ON || return 1
    run "build $target" cmake --build "$target" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
}
prepare_build() {
    if [ "$no_build" -eq 0 ]; then configure_build "$1" "$2"
    else
        # Do not accidentally accept the other edition from a reused cache.
        run "configured edition $1 ($2)" grep -q "^TIO_GUI_SERIAL_ONLY:BOOL=$2$" "$1/CMakeCache.txt"
    fi
}
vte_ready=0 native_ready=0
if [ "$system" = Linux ]; then
    if prepare_build "$build" OFF; then vte_ready=1; fi
    if [ "$no_build" -eq 0 ] && have_tools pkg-config && ! pkg-config --exists 'vterm >= 0.3'; then
        skip "Linux/native build and tests (requires libvterm >= 0.3)"
    elif prepare_build "$native" ON; then native_ready=1; fi
else
    if prepare_build "$native" ON; then native_ready=1; fi
    skip "Linux/VTE CLI, GUI and tio PTY suites including search-zoom (requires Linux VTE build)"
fi
if [ "$vte_ready" -eq 1 ]; then
    ctest_suite Linux/VTE-CTest "$build" 0
    if have_tools tio; then gui_test Linux/quick-editor "$build/quick-editor-test" || :
    else
        skip 'Linux/quick-editor/about-version-diagnostics (missing optional dependency: tio)'
        gui_test Linux/quick-editor "$build/quick-editor-test" -x /about/version-diagnostics || :
    fi
    for test in analyzer-test scroll-test; do gui_test "Linux/$test" "$build/$test" || :; done
    optional Linux/plugin plain 'lua qjs bwrap' "$build/plugin-test"
    optional Linux/plugin-ui gui 'qjs bwrap' "$build/plugin-ui-test"
    optional Linux/keyboard gui 'python3 xdotool' python3 tests/keyboard_acceptance.py "$build/keyboard-test"
    optional Linux/socket gui 'python3 tio' python3 tests/socket_acceptance.py "$build/quick-editor-test"
    optional Linux/serial-lines gui 'python3 tio' python3 tests/serial_line_acceptance.py "$build"
    optional Linux/reconnect gui 'python3 tio' python3 tests/reconnect_acceptance.py "$build"
    optional Linux/transfer plain 'python3 tio rz sz' python3 tests/transfer_acceptance.py "$build/transfer-test"
    optional Linux/modbus plain 'python3 tio' python3 tests/modbus_acceptance.py "$build/modbus-test"
    optional Linux/modbus-ui gui 'python3 tio' python3 tests/modbus_acceptance.py "$build/modbus-ui-test"
    run Linux/modbus-failure python3 tests/modbus_failure_acceptance.py "$build/modbus-test" || :
    optional Linux/search-zoom gui 'python3 xdotool' python3 tests/search_zoom_acceptance.py "$build/quick-editor-test"
    run Linux/version "$build/tio-gui" --version || :
    run Linux/help "$build/tio-gui" --help || :
fi
if [ "$native_ready" -eq 1 ]; then
    ctest_suite "$system/native-CTest" "$native" 1
    if [ "$system" = Linux ]; then
        # Native Linux GUI/PTYS binaries are intentionally not CTest entries.
        for test in serial-ui-test native-tools-ui-test native-terminal-test; do
            gui_test "Linux/native/$test" "$native/$test" || :
        done
        executable=$native/tio-gui
    else executable=$native/tio-gui.app/Contents/MacOS/tio-gui; fi
    run "$system/native-version" "$executable" --version || :
    run "$system/native-help" "$executable" --help || :
fi
if [ "$vte_ready" -eq 1 ] || [ "$native_ready" -eq 1 ]; then
    shell_build=$native
    [ "$vte_ready" -eq 0 ] || shell_build=$build
    run "$system/shell-edit" python3 tests/shell_edit_acceptance.py "$shell_build/highlighter-test" || :
fi
for language in zh_CN zh_TW ja de ko; do
    optional "translations/$language" plain msgfmt msgfmt --check --statistics -o /dev/null "po/$language.po"
done
printf '\nAcceptance: %s PASS, %s FAIL, %s SKIP\n' "$passed" "$failed" "$skipped"
[ "$failed" -eq 0 ]
