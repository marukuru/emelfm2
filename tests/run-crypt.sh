#!/bin/sh
# Encryption and decryption of files. Set E2_CRYPT_CHECK to run only one of the checks.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-crypt.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/crypt.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_CRYPT_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    SHELL=/bin/sh dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_CRYPT_TEST'])
for name in ('files', 'home'):
    (root/name).mkdir()
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'files'), '-2', str(root/'home'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'crypt checks passed' in log, log
print(log, end='')
PY
