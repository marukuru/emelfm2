#!/bin/sh
# Reading and writing of the cache file, with unusual and with damaged content.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-cache.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/cache.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_CACHE_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_USE_VFS=local dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, re, subprocess
root = pathlib.Path(os.environ['E2_CACHE_TEST'])
crafted = root/'x\n>\ninjected=<\nitem\n>\ny=<'
crafted.mkdir()
(crafted/'sub').mkdir()

def run(phase, *args):
    env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), E2_CACHE_PHASE=phase)
    result = subprocess.run(['./emelfm2', '-c', str(root/'config'), '-s', 'single-instance=false',
        '-s', 'session-end-warning=false', *args], env=env,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    log = result.stdout.decode(errors='replace')
    assert result.returncode == 0 and 'CRITICAL' not in log, 'exit code %d\n%s' % (result.returncode, log)
    assert 'cache checks passed: ' + phase in log, log

run('write', '-1', str(crafted/'sub'), '-2', str(root))
cache = root/'config'/'cache'
run('read')

# as left by an interrupted write, a bad disk, or another version
text = cache.read_text()
def damage(name, value):
    global text
    text, count = re.subn('^%s=.*$' % name, lambda match: name + '=' + value, text, flags=re.M)
    assert count == 1, name
for pane in ('pane1', 'pane2'):
    damage(pane + '-sort-column', '99')
    damage(pane + '-sort-direction', '-1')
    damage(pane + '-filter-sizerel', '3')
    damage(pane + '-filter-daterel', 'x')
    damage(pane + '-filter-datetype', '1000000')
    damage(pane + '-current', '12345')
order = re.search('^columns-order=(.*)$', text, re.M).group(1).split(',')
damage('columns-order', ','.join(['1'] + order[1:len(order) // 2] + ['-1'] + order[len(order) // 2 + 1:]))
cache.write_text(text + 'test-unterminated=<\none\ntwo\n')
run('damaged')
print('cache checks passed')
PY
