#!/bin/sh
# Reading, updating and importing of configuration files.
set -eu
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/emelfm2-config.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
gtk_package=${GTK_PACKAGE:-gtk+-2.0}
${CC:-cc} -shared -fPIC -Wno-deprecated-declarations -fcommon -D_FILE_OFFSET_BITS=64 \
    -Isrc -Isrc/actions -Isrc/build -Isrc/command -Isrc/command/complete \
    -Isrc/config -Isrc/dialogs -Isrc/filesystem -Isrc/utils \
    $(pkg-config --cflags "$gtk_package") tests/config-files.c \
    $(pkg-config --libs "$gtk_package") -ldl -o "$test_dir/test.so"
export E2_CONFIG_TEST="$test_dir"
LC_ALL=C.UTF-8 GDK_BACKEND=x11 NO_AT_BRIDGE=1 GIO_MODULE_DIR="$test_dir" GSETTINGS_BACKEND=memory \
    dbus-run-session -- xvfb-run -a python3 - <<'PY'
import os, pathlib, subprocess
root = pathlib.Path(os.environ['E2_CONFIG_TEST'])
name = 'config-test'
plugins = os.path.abspath('objs/plugins')
(root/'one').mkdir()
only = os.environ.get('E2_CONFIG_CHECK')

def run(phase, text, directory='config'):
    if only not in (None, phase):
        return ''
    # a name which has to be quoted for the shell
    config = root/phase/directory
    config.mkdir(parents=True)
    (config/name).write_text(text)
    env = dict(os.environ, LD_PRELOAD=str(root/'test.so'), LC_MESSAGES='test', E2_CONFIG_PHASE=phase,
        E2_CONFIG_NAME=name, E2_PLUGINS_DIR=plugins,
        G_SLICE='always-malloc', MALLOC_PERTURB_='165')
    result = subprocess.run(['./emelfm2', '-c', str(config), '-1', str(root/'one'), '-2', str(root/'one'),
        '-a', '/nonexistent', '-s', 'single-instance=false', '-s', 'session-end-warning=false'], env=env,
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    log = result.stdout.decode(errors='replace')
    # GTK 3 wants to know the event for a menu, but an action doesn't have any
    log = '\n'.join(line for line in log.split('\n') if 'no trigger event for menu popup' not in line)
    assert result.returncode == 0 and 'CRITICAL' not in log and 'WARNING' not in log, \
        'exit code %d\n%s' % (result.returncode, log)
    assert 'config checks passed: ' + phase in log, log
    print(log, end='')
    return (config/name).read_text()

current = '# emelFM2 (v 0.9.1.2)\n'
run('lines', current + '''bookmarks=<
one|||/first
>
command-xterm=after-bookmarks
command-aliases=<
a|true|true
>
command-viewer=after-aliases
unknown-tree=<
\tpart|a=b
>
command-editor=after-unknown
commandbar-style=unknown
taskbar-style=icon beside label
''')
run('truncated', current + 'command-xterm=before-tree\nbookmarks=<\none|||/first\ntwo|||/second')
run('truncated-unknown', current + 'command-xterm=before-tree\nunknown-tree=<\none|||/first\n')
run('categories', current + '''keybindings=<
general||false||
\tmain||false||
\t\t|F2|false|file.rename|
>
''')

date = '''advanced-config=true
date-string=strftime() format provided below
custom-date-format=%Y
'''
old = '''# emelFM2 (v 0.9.0)
DATEusage-help-doc=/usr/share/doc/emelfm2-0.9.0/USAGE
command-xterm=imported
# bookmarks
bookmarks=<
one|||/src/foo-0.3.1
two|||/media/192.0.2.1
three|||/src/plugin_foo-0.5.3
>
# aliases
command-aliases=<
server|true|ssh 10.0.0.5
>
# plugins
plugins=<
true|true|For _each..||tip|e2p_for_each.so|PLUGINS|for_each0.9.0
true|true|_Disk usage||tip|e2p_du.so|PLUGINS|du0.9.0
>
# panebar1
panebar1=<
_Own|/icons/own_48.png|tip|cd|/own
_Marks|bookmark_48.png|tip|cd|/marks
_Usage|plugin_du_48.png|tip|file.du|
>
# keybindings
keybindings=<
general||false||
\tmain||false||
\t\t|F2|false|file.rename|
\t\t|<Control>r|false|panes.refresh|
\t\t|<Control>l|false|file.view|
>
'''.replace('PLUGINS', plugins).replace('DATE', date)
text = run('update', old, 'the "user\'s" $(config)')
assert not text or text.startswith('# emelFM2 (v 0.9.1.2)\n'), text[:100]
ancient = '# emelFM2 (v 0.3.9)\ncommand-xterm=imported\n'
text = run('defaults', ancient)
assert not text or text.startswith('# emelFM2 (v 0.9.1.2)\n'), text[:100]

(root/'old').write_text(old)
(root/'ancient').write_text(ancient)
(root/'partial').write_text(current + '''command-xterm=imported
unknown=<
\tpart=a
>
bookmarks=<
one|||/src/foo-0.3.1
>
command-aliases=<
last|true|true''')
run('import', current)
run('reload', current + date)
run('dialogs', current)
run('nested', current)
run('menus', current)
run('renewal', current)
run('full', current)
run('texts', current)
run('rows', current + '''panebar1=<
_Own||tip|cd|/own
>
panebar2=<
_Back||tip|pane.go_back|2
_Year||tip|cd|/disk2/2025
_Filters||tip|pane2.set_filters|
>
''')
run('keys', current + '''action-search-binding-added=true
keybindings=<
general||false||
\t|F10|true|test.reset|reset
\t|F10|true|test.count|count
\t|F11|true|test.count|count
\t|F11|false|test.count|count
\t|F12|false|test.count|count
\t\t|F11|false|test.count|count
\tmain||false||
>
''')
run('edits', current + '''command-aliases=<
a|true|true
>
action-search-binding-added=true
keybindings=<
general||false||
\t|F10|false|file.rename|
\t|F11|false|file.view|
>
''')
run('aliases', current)
print('config file checks passed')
PY
