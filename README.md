> [!NOTE]
> **AI assistance**
> Code changes were developed with assistance from OpenAI Codex using the **GPT-6 Astra** model.

emelFM2 is a file manager that implements the popular two-pane design. It features a simple Gtk interface, a flexible filetyping scheme, and capacity for executing commands without opening a terminal-emulator application. It's designed to be small, and as fast as possible. For users so inclined, it's extensively customizable.

emelFM2 works on Gtk from 2.6 to 3.22. Some aspects of the design of Gtk3 and/or Gtk3 themes are 'unfriendly' (not only to emelFM2).
#### LICENSE
emelFM2 is licensed under the [GNU General Public License V.3](./docs/GPL).
#### INTERNATIONALISATION
User-interface-string translations exist for
 * japanese
 * simplified chinese
 * french
 * german
 * russian
 * polish

Feel free to do another language. Start by asking on the mailing list if anybody else is already doing the same. The 'make' targets are i18n and [un]install_i18n.

The help documents [USAGE](./docs/USAGE) and [CONFIGURATION](./docs/CONFIGURATION) might well be translated at some future time, but they are not yet mature. Probably not worth translating yet.
#### BUILD, COMPILE
The internal viewer includes automatic syntax highlighting, controlled by
Configuration → interface → file viewer → syntax highlighting. Building with
GTK 2 requires `libsource-highlight-dev` and a C++ compiler; GTK 3 requires
`libgtksourceview-4-dev`. The remaining application code is built as C.

See files [CONSTRUCT](./docs/CONSTRUCT) and [Makefile.config](./Makefile.config).
#### INSTALL, UNINSTALL
See the [INSTALL](./docs/INSTALL) file.

Optional embedded terminals for GTK 2 and GTK 3 are available with explicit
`WITH_VTE=1`. The existing command panel remains the default. See
[terminal build, usage and validation instructions](docs/TERMINAL).

An optional flat appearance is included with `WITH_MODERN_UI=1` (the default,
including Debian packages). Enable **Use modern flat appearance (restart required)**
in Configuration → interface → miscellaneous, then restart emelFM2. It is off by
default and retains the current theme colors, file/output colors, fonts, custom
icons, and layout. Build with `WITH_MODERN_UI=0` to omit this support and setting.
See [appearance settings and validation](docs/MODERN_UI).

#### Changes in this fork
- Crash prevention and memory hardening in file lists, dialogs, and filesystem operations.
- Safer background directory reads, refresh handling, and child-process cleanup.
- More robust file I/O, atomic saves, and error handling for deletion and encryption.
- Configurable tray icons with desktop indicators, deferred questions, and optional notifications.
- Optional embedded VTE terminals for GTK 2 and GTK 3, supporting interactive tools such as `htop`.
- Dynamic file-pane column sizing, column header menus, and an equal panel sizes option.
- Custom icons, configurable regular-file colors, and extended command-output colors.
- Date-variable expansion when opening bookmarks.
- Tabs and single-instance mode.
- Updated compiler compatibility, Debian packaging, and automated DEB/AppImage releases.
- Regression tests for command parsing, wildcard expansion, tray behavior, and terminals.

#### GitHub Actions artifact storage
Release builds and manual VTE validation runs clean up temporary artifacts before
uploading new ones. Cleanup removes copies from successful releases and keeps
failed builds and validation binaries for one day. Published DEBs and AppImages
remain available on GitHub Releases.

If uploads hit the quota, run **Actions → Clean up workflow artifacts → Run workflow**.
[GitHub can take 6–12 hours to update usage](https://docs.github.com/en/billing/concepts/product-billing/github-actions).
If a release's artifacts have expired, use **Re-run all jobs** to rebuild them.
