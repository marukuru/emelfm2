#!/bin/sh
# Items which are dragged into a file pane.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-drop.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/drop.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_DROP_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_DROP_TEST'])
for name in ('one', 'two', 'home'):
    (root/name).mkdir()
# GTK 2 complains sometimes when items are added to an empty list.
for name in ('one', 'two'):
    (root/name/'start').write_text(name)
for name in ('dir1', 'dir2', 'dir3'):
    (root/'one'/name).mkdir()
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'one'), '-2', str(root/'two'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false', '-s', 'confirm-overwrite=false',
        '-s', 'usage-help-doc=/nonexistent/USAGE'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'drop checks passed' in log, log
print(log, end='')
PY
