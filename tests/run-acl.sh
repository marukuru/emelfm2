#!/bin/sh
# Copying of access control lists.
set -eu
cd "$(dirname "$0")/.."
if [ ! -f objs/plugins/optional/e2p_acl.so ]; then
    echo 'skipped, the plugin is only built with WITH_ACL=1'
    exit 0
fi
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-acl.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
if ! setfacl -m u:nobody:r "$test_dir" 2>/dev/null; then
    echo 'skipped, access control lists cannot be set here'
    exit 0
fi
setfacl -b "$test_dir"
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/acl.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_ACL_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_ACL_TEST'])
(root/'home').mkdir()
def acl(path, default=False):
    output = subprocess.run(['getfacl', '-cpdE' if default else '-cpaE', str(path)], check=True, stdout=subprocess.PIPE)
    return output.stdout.decode().split()
def set_acl(path, *arguments):
    subprocess.run(['setfacl', *arguments, str(path)], check=True)
# The same items in both panes, and others which may not be changed.
for pane in ('one', 'two'):
    (root/pane/'old'/'sub').mkdir(parents=True)
    for name in ('old/file', 'old/sub/file', 'old.txt', 'target'):
        (root/pane/name).write_text(pane)
    (root/pane/'old.link').symlink_to('target')
(root/'one'/'old'/'missing').mkdir()
(root/'one'/'old'/'missing'/'file').write_text('')
(root/'two'/'file').write_text('')
(root/'two'/'sub').mkdir()
(root/'one'/'new'/'sub').mkdir(parents=True)
for name in ('new/file', 'new/sub/file', 'new.sh'):
    (root/'one'/name).write_text(name)
for name in ('old', 'new'):
    set_acl(root/'one'/name/'file', '-m', 'u:nobody:rw')
    set_acl(root/'one'/name/'sub'/'file', '-m', 'u:nobody:r')
    set_acl(root/'one'/name/'sub', '-m', 'u:nobody:rx,d:u:nobody:rx')
    # This directory isn't writable.
    set_acl(root/'one'/name, '-m', 'u::rx,u:nobody:x,d:g::-')
set_acl(root/'one'/'old.txt', '-m', 'u:nobody:rw')
set_acl(root/'one'/'target', '-m', 'u:nobody:rw')
(root/'one'/'new.sh').chmod(0o4751)
everything = sorted(path for path in root.rglob('*') if not path.is_symlink()) + [root/'one', root/'two']
before = {path: (acl(path), acl(path, True)) for path in everything}
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), E2_PLUGINS_DIR=os.path.abspath('objs/plugins/optional'))
try:
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-1', str(root/'one'), '-2', str(root/'two'),
        '-s', 'single-instance=false', '-s', 'session-end-warning=false',
        '-s', 'usage-help-doc=/nonexistent/USAGE'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100)
except subprocess.TimeoutExpired as stopped:
    raise SystemExit('timeout\n' + (stopped.output or b'').decode(errors='replace'))
log = result.stdout.decode(errors='replace')
assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
    'exit code %d\n%s' % (result.returncode, log)
assert 'acl actions finished' in log, log
changed = ['old', 'old/file', 'old/sub', 'old/sub/file', 'old.txt']
for path in everything:
    now = (acl(path), acl(path, True))
    name = str(path.relative_to(root))
    expected = before[root/'one'/name[4:]] if name.startswith('two/') and name[4:] in changed else before[path]
    assert now == expected, '%s has %s instead of %s\n%s' % (name, now, expected, log)
for name in ('new', 'new/file', 'new/sub', 'new/sub/file', 'new.sh'):
    now = (acl(root/'two'/name), acl(root/'two'/name, True))
    assert now == before[root/'one'/name], '%s has %s instead of %s\n%s' % (name, now, before[root/'one'/name], log)
mode = (root/'two'/'new.sh').stat().st_mode & 0o7777
assert mode == 0o4751, oct(mode)
print('acl checks passed')
PY
