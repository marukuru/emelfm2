#!/bin/sh
# Printing of files from the viewer, into PDF files.
set -eu
cd "$(dirname "$0")/.."
if ! command -v pdftotext > /dev/null; then
    echo 'skipped, pdftotext is needed'
    exit 0
fi
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-print.XXXXXX")
trap 'chmod -R u+rwX "$test_dir"; rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/print.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_PRINT_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_PRINT_TEST'])
for name in ('one', 'two', 'home'):
    (root/name).mkdir()
# GTK 2 complains sometimes when items are added to an empty list.
for name in ('one', 'two'):
    (root/name/'start').write_text(name)
# An empty line must not repeat the next one, and there's no line-break at the end.
(root/'lines.txt').write_text('first\n\nafter empty\n\tafter tab\nlast')
(root/'many.txt').write_text(''.join('line %04d\n' % i for i in range(1, 501)))
wrapped = ['words'] + ['w%d-%d' % (i, j) for i in range(30) for j in range(100)]
(root/'wrapped.txt').write_text('words\n' + '\n'.join(' '.join('w%d-%d' % (i, j) for j in range(100)) for i in range(30)) + '\n')
(root/'empty.txt').write_text('')
# Overwrite freed memory, to detect use of that also in the libraries.
env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), G_SLICE='always-malloc', MALLOC_PERTURB_='165',
    HOME=str(root/'home'), E2_PLUGINS_DIR=os.path.abspath('objs/plugins'))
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
assert 'printing finished' in log, log
# Without the header of each page, and trailing empty lines.
def pages(name):
    text = subprocess.run(['pdftotext', '-layout', str(root/name), '-'], check=True, stdout=subprocess.PIPE).stdout.decode()
    result = []
    for number, page in enumerate(text.split('\f')[:-1], 1):
        header, *lines = page.rstrip().split('\n')
        assert '.txt' in header, (name, number, page)
        result.append((header, lines))
    for number, (header, lines) in enumerate(result, 1):
        assert len(result) == 1 or header.endswith('%d / %d' % (number, len(result))), (name, number, len(result), header)
    return result
def lines(name):
    return [line.strip() for header, page in pages(name) for line in page if line.strip()]
def check(name, found, expected):
    if found != expected:
        wrong = next(i for i, (a, b) in enumerate(zip(found + [None], expected + [None])) if a != b)
        raise SystemExit('%s: %d instead of %d lines, first difference at %d: %s instead of %s' % (name, len(found),
            len(expected), wrong, found[wrong:wrong + 3], expected[wrong:wrong + 3]))
numbered = ['line %04d' % i for i in range(1, 501)]
check('lines', lines('lines.pdf'), ['first', 'after empty', 'after tab', 'last'])
check('many', lines('many.pdf'), numbered)
check('wrapped', ' '.join(lines('wrapped.pdf')).split(), wrapped)
check('selection', lines('selection.pdf'), ['ine 0003'] + numbered[3:199] + ['line 02'])
check('part', lines('part.pdf'), ['ine 00'])
check('empty', lines('empty.pdf') if (root/'empty.pdf').exists() else [], [])
check('closed', lines('closed.pdf'), numbered)
counts = [len(page) for header, page in pages('many.pdf')]
assert len(counts) > 3 and min(counts[:-1]) == max(counts[:-1]) > 30, counts
print('print checks passed')
PY
