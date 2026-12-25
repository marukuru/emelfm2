#!/bin/sh
# Unpacking of archives into temporary directories, and packing them again.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-archives.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/unpack.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_UNPACK_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    SHELL=/bin/sh dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, shutil, subprocess
root = pathlib.Path(os.environ['E2_UNPACK_TEST'])
name = 'a%d $HOME;touch injected; $(touch injected)'
work = root/'work'
one = root/'one $HOME %d'
for path in (work/'control', work/'data', one, root/'two', root/'tmp', root/'home'):
    path.mkdir(parents=True)
(work/'file.txt').write_text('text\n')
(work/'control'/'control.txt').write_text('control\n')
(work/'data'/'data.txt').write_text('data\n')
def run(*command, cwd=work):
    subprocess.run(command, cwd=cwd, check=True, stdout=subprocess.DEVNULL)
for base in (name, 'incomplete'):
    archive = str(one/base)
    run('tar', '-cf', archive + '.tar', 'file.txt')
    run('tar', '-czf', archive + '.tar.gz', 'file.txt')
    run('tar', '-cjf', archive + '.tar.bz2', 'file.txt')
    run('tar', '-cJf', archive + '.tar.xz', 'file.txt')
    run('tar', '--lzma', '-cf', archive + '.tar.lzma', 'file.txt')
    run('zip', '-q', archive + '.zip', 'file.txt')
    run('7za', 'a', archive + '.7z', 'file.txt')
    run('tar', '-cf', 'x.tar', 'file.txt')
    run('7za', 'a', archive + '.tar.7z', 'x.tar')
# A package, with something in it whose name is dangerous for the later steps.
control = 'control.tar.gz'
run('tar', '-czf', '../' + control, 'control.txt', cwd=work/'control')
if shutil.which('zstd') is not None:
    # like in the packages of newer versions of Ubuntu
    run('tar', '-cf', '../control.tar', 'control.txt', cwd=work/'control')
    run('zstd', '-q', '--rm', 'control.tar')
    control = 'control.tar.zst'
run('tar', '-cJf', '../data.tar.xz', 'data.txt', cwd=work/'data')
(work/name).write_text('special\n')
run('gzip', name)
(work/'debian-binary').write_text('2.0\n')
run('ar', 'qc', str(one/(name + '.deb')), 'debian-binary', control, 'data.tar.xz', name + '.gz')
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), TMPDIR=str(root/'tmp'), E2_UNPACK_NAME=name, E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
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
assert 'unpack checks passed' in log, log
if 'archives: checked' in log:
    check = root/'check'
    for extension, command in (('.tar', 'tar -xf'), ('.tar.gz', 'tar -xzf'), ('.tar.bz2', 'tar -xjf'), ('.tar.xz', 'tar -xJf'),
            ('.tar.lzma', 'tar --lzma -xf'), ('.zip', 'unzip -q'), ('.7z', '7za x'), ('.tar.7z', None)):
        directory = root/('check' + extension)
        directory.mkdir()
        archive = str(one/(name + extension))
        if command is not None:
            run(*command.split(), archive, cwd=directory)
        else:
            content = subprocess.run(['7za', 'x', '-so', archive], check=True, stdout=subprocess.PIPE).stdout
            subprocess.run(['tar', '-xf', '-'], cwd=directory, input=content, check=True)
        assert (directory/'file.txt').read_text() == 'text\n' and (directory/'added.txt').read_text() == 'added\n', extension
print(log, end='')
PY
