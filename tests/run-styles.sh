#!/bin/sh
# Fonts and colors from the configuration.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-styles.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/styles.c \
    $(pkg-config --libs "$gtk_package") -o "$test_dir/test.so"
mkdir "$test_dir/one"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    G_SLICE=always-malloc MALLOC_PERTURB_=165 LD_PRELOAD_TEST="$test_dir/test.so" \
    timeout 60 dbus-run-session -- xvfb-run -a sh -c 'LD_PRELOAD="$LD_PRELOAD_TEST" exec ./emelfm2 -c "$1/config" \
    -1 "$1/one" -2 "$1/one" -s single-instance=false -s session-end-warning=false' sh "$test_dir" \
    > "$test_dir/log" 2>&1 || { cat "$test_dir/log"; exit 1; }
if ! grep -q 'style checks passed' "$test_dir/log" || grep -q 'CRITICAL\|WARNING' "$test_dir/log"; then
    cat "$test_dir/log"
    exit 1
fi
echo 'style checks passed'
