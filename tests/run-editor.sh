#!/bin/sh
# Files which are changed and saved by the internal editor.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-editor.XXXXXX")
trap 'chmod -R u+rwX "$test_dir" 2>/dev/null || :; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/editor.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_EDITOR_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory GTK_IM_MODULE=gtk-im-context-simple \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_EDITOR_TEST'])
for name in ('one', 'two'):
    (root/name).mkdir()
os.umask(0o027)
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165')
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'one'), '-2', str(root/'two'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
# GTK 3 complains about menus which aren't opened by an event, as in this test.
log = '\n'.join(line for line in result.stdout.decode(errors='replace').splitlines()
    if 'no trigger event for menu popup' not in line)
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'editor checks passed' in log, log
if 'closing: checked' in log:
    assert (root/'one'/'closing').read_text() == 'new text', 'not saved when quitting'
print(log, end='')
PY
