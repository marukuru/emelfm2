#!/bin/sh
# Run commands: input, output, results and internal variables.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-commands.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/commands.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_COMMANDS_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import concurrent.futures, os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_COMMANDS_TEST'])
for name in ('one', 'two', 'home'):
    (root/name).mkdir()
# GTK 2 complains sometimes when items are added to an empty list.
for name in ('one', 'two'):
    (root/name/'start').write_text(name)
(root/'killed.sh').write_text('kill -9 $$\n')
# Characters of three bytes, at each possible position relative to the end of a buffer
(root/'bytes.py').write_text('''import os
os.write(1, b'before\\0-aft\\0\\0er\\n')
text = ('x' + '\u20ac' * 10000 + '\\nxx' + '\u20ac' * 10000).encode()
os.write(1, b'<<<' + text + b'>>>\\n')
os.write(1, b'an \\xc3')
import time
time.sleep(.3)
os.write(1, b'\\xa4\\n')
os.write(1, b'tail:\\xe2\\x82')
''')
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
def check(part):
    try:
        result = subprocess.run(['./emelfm2', '-c', str(root/('config-' + part)), '-1', str(root/'one'), '-2', str(root/'two'),
            '-s', 'single-instance=false', '-s', 'session-end-warning=false',
            '-s', 'usage-help-doc=/nonexistent/USAGE'],
            env=dict(env, E2_COMMANDS_CHECK=part), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    except subprocess.TimeoutExpired as stopped:
        return part + ': timeout\n' + (stopped.output or b'').decode(errors='replace')
    log = result.stdout.decode(errors='replace')
    if result.returncode != 0 or 'CRITICAL' in log or 'WARNING' in log or f'commands: {part} passed' not in log:
        return f'{part}: exit code {result.returncode}\n{log}'
    print(f'commands: {part} passed')
parts = os.environ.get('E2_COMMANDS_CHECK', 'input,variables,output,results').split(',')
with concurrent.futures.ThreadPoolExecutor() as pool:
    failures = [text for text in pool.map(check, parts) if text]
if failures:
    raise SystemExit('\n'.join(failures))
PY
