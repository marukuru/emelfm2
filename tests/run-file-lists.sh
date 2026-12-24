#!/bin/sh
# State of the file lists after switching panes, sorting and refreshing.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-file-lists.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/file-lists.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_FILE_LISTS_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_USE_VFS=local dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_FILE_LISTS_TEST'])
for name in ('one', 'two', 'slow', 'one/a.dir', 'one/b', 'one/c.dir'):
    (root/name).mkdir()
(root/'slow'/'two.txt').write_text('two.txt')
for name in ('none', 'one.txt', 'two.txt', 'a.zip'):
    (root/'one'/name).write_text(name)
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'),
    E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'one'), '-2', str(root/'two'),
    '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
    env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log, 'exit code %d\n%s' % (result.returncode, log)
assert 'file list checks passed' in log, log
print(log, end='')
PY
