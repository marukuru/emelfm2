#!/bin/sh
# Commands for items, and opening of directories, whose names contain special characters.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-item-names.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/item-names.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
mkdir "$test_dir/files" "$test_dir/executables" "$test_dir/directories" "$test_dir/other" \
    "$test_dir/home" "$test_dir/config"
E2_ITEM_NAMES_CREATE="$test_dir" LD_PRELOAD="$test_dir/test.so" ./emelfm2 --version
cat > "$test_dir/capture" <<'CAPTURE'
for argument; do printf '<%s>' "$argument"; done > "$E2_ITEM_NAMES_TEST/output.new"
mv "$E2_ITEM_NAMES_TEST/output.new" "$E2_ITEM_NAMES_TEST/output"
CAPTURE
cat > "$test_dir/config/config-test" <<CONFIG
# emelFM2 (v 0.9.1.2)
use-external-viewer=true
command-viewer=sh $test_dir/capture
use-external-editor=true
command-editor=sh $test_dir/capture %p
filetypes=<
directories||
	|extensions|
		|<directory>|
	|commands|
		|Open|cd %%f
path||
	|extensions|
		|path|
	|commands|
		|Open|sh $test_dir/capture %p
name||
	|extensions|
		|name|
	|commands|
		|Open|sh $test_dir/capture %f
added||
	|extensions|
		|added|
	|commands|
		|Open|sh $test_dir/capture
shell||
	|extensions|
		|shell|
	|commands|
		|Open|true && sh $test_dir/capture %p \| cat
>
CONFIG
export E2_ITEM_NAMES_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    HOME="$test_dir/home" SHELL=/bin/sh dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_ITEM_NAMES_TEST'])
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), LC_MESSAGES='test')
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'other'), '-2', str(root/'other'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
injected = [str(path) for path in root.rglob('injected*')]
assert not injected, 'a part of a name was run as a command\n%s' % log
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'item name checks passed' in log, log
print(log, end='')
PY
