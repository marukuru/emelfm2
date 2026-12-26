#!/bin/sh
# Packing of items into archives.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-pack.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/pack.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_PACK_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    SHELL=/bin/sh dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_PACK_TEST'])
one = root/'one $HOME %d'
for path in (one/'directory', root/'two', root/'out', root/'home'):
    path.mkdir(parents=True)
names = ['plain', 'two words', '100%d', 'a$HOME;touch injected; $(touch injected)', "it's", '@plain',
    '--checkpoint=1', '--checkpoint-action=exec=touch injected']
for name in names:
    (one/name).write_text(name)
(one/'directory'/'inside').write_text('inside')
(root/'two'/'wrong').write_text('wrong')
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(one), '-2', str(root/'two'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
injected = [str(path) for path in root.rglob('injected*')]
assert not injected, 'a part of a name was run as a command\n%s' % log
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'pack checks passed' in log, log
def names_in(directory):
    return sorted(str(path.relative_to(directory)) for path in directory.rglob('*') if path.is_file())
for index, (extension, command) in enumerate((('.tar', 'tar -xf'), ('.tar.gz', 'tar -xzf'), ('.tar.bz2', 'tar -xjf'),
        ('.tar.xz', 'tar -xJf'), ('.tar.lzma', 'tar --lzma -xf'), ('.zip', 'unzip -q'), ('.7z', '7za x'))):
    directory = root/('check%d' % index)
    directory.mkdir()
    subprocess.run([*command.split(), str(root/'out'/('100%d $HOME' + extension))], cwd=directory, check=True,
        stdout=subprocess.DEVNULL)
    assert names_in(directory) == sorted(names + ['directory/inside']), (extension, names_in(directory))
print(log, end='')
PY
