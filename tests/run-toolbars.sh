#!/bin/sh
# Toolbars, with buttons which have an icon, a label, both or none.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-toolbars.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/toolbars.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
mkdir "$test_dir/config" "$test_dir/files"
# The last toggle has no counterpart.
cat > "$test_dir/config/config-test" <<'CONFIG'
# emelFM2 (v 0.9.1.2)
commandbar=<
Full|gtk-zoom-fit|Maximize output pane|toggle.off|output.expand
Shrink|gtk-zoom-out|Un-maximize output pane|toggle.on|output.expand
On||Label only|toggle.on|true
Off||Label only|toggle.off|false
|gtk-clear|Icon only|toggle.on|true 1
|gtk-quit|Icon only|toggle.off|false 1
|||toggle.on|true 2
|||toggle.off|false 2
Label||Different|toggle.on|true 3
|gtk-quit|Different icon|toggle.off|false 3
_Quit|gtk-quit|Close this program|command.quit|
Single|gtk-quit|Single toggle|toggle.on|true 4
>
CONFIG
export E2_TOOLBARS_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_TOOLBARS_TEST'])
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), LC_MESSAGES='test', HOME=str(root),
    G_SLICE='always-malloc', MALLOC_PERTURB_='165')
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'files'), '-2', str(root/'files'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'toolbar checks passed' in log, log
print(log, end='')
PY
