#!/bin/sh
# Dialogs, and names in them.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-dialogs.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/dialogs.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_DIALOGS_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_DIALOGS_TEST'])
for name in ('one', 'two'):
    (root/name).mkdir()
(root/'one'/'.hidden').mkdir()
(root/'one'/'100%s & <b>%n.txt').write_text('text')
# Overwrite freed memory, to detect use of that also in the libraries. Daylight saving time is always in effect.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    E2_PLUGINS_DIR=os.path.abspath('objs/plugins'), TZ='XST-1XDT,0/0,J365/25')
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'one'), '-2', str(root/'two'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'dialog checks passed' in log, log
print(log, end='')
PY
