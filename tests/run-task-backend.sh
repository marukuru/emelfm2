#!/bin/sh
# Copying, moving, linking and renaming of items, especially when existing
# items are replaced.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-task-backend.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/task-backend.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_TASK_BACKEND_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_USE_VFS=local dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_TASK_BACKEND_TEST'])
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'))
result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root), '-2', str(root),
    '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
    env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log, 'exit code %d\n%s' % (result.returncode, log)
assert 'task backend checks passed' in log, log
print(log, end='')
PY
