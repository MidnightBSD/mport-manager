# mport-manager contributor guide

## Project map

`mport-manager` is a GTK 4 graphical frontend for MidnightBSD's `libmport`.
Most application behavior is in [mport-manager.c](mport-manager.c); avoid
splitting it into new files unless the requested change clearly warrants it.
For `libmport` API or implementation details not evident locally, use the
[upstream mport repository](https://github.com/MidnightBSD/mport).
On MidnightBSD hosts, the installed library is `/usr/lib/libmport.so`; when
the operating-system source tree is present, its local source is in
`/usr/src/contrib/mport`.

The installed application changes packages and therefore runs through Polkit:

- `mport-manager.desktop` launches `pkexec /usr/local/bin/mport-manager`.
- `org.midnightbsd.mport-manager.policy` authorizes that exact executable.
- `mport-manager-polkit-agent.desktop` starts the graphical Polkit agent in
  Midnight Workspace.
- `icon.png` is installed both as the application asset and in the hicolor
  icon theme.

Keep these files consistent whenever installation paths, executable names, or
desktop integration change.

## Build and test

The project is compiled with `clang`, C99, `-Wall`, and `-pedantic`. The
Makefile obtains GTK 4 flags through `pkg-config` and links against `libmport`
and its system dependencies.

```sh
make          # clean, then build mport-manager
make test     # run the Kyua/ATF regression tests
make clean    # remove build artifacts
```

`make all` is the Jenkins CI command and is equivalent to the normal build.
The tests build in a clean temporary tree, stage `make install`, and check the
dependency-recursion guard. They require `kyua` and ATF. For packaging or
desktop-integration changes, run `make test`; otherwise, at minimum run
`make` after C or Makefile edits.

To inspect an install without changing the live system, stage it instead of
using a privileged install:

```sh
make DESTDIR=/tmp/mport-manager-stage install
```

## Runtime requirements

- GTK 4
- `libmport` 2.7.4 or newer (0.3.0 was primarily tested with 2.7.9);
  target libmport 2.8.x or newer for all new work going forward
- Polkit/pkexec; `polkit-gnome` is used for graphical authentication in
  Midnight Workspace

Launch the installed app from the application menu or with:

```sh
pkexec /usr/local/bin/mport-manager
```

Do not run package-mutating UI flows as part of routine verification. They
affect the host package database. This also applies to Maintenance actions:
autoremove, cache cleanup, package import/export, and fastest-mirror selection
(which writes the `mirror_region` setting). A graphical run also needs an
active Polkit login session; see the README for plain-X11/ConsoleKit details.

## Architecture and editing guidance

`main` creates one process-lifetime `mportInstance`, registers the GTK
message, confirmation, selection, and progress callbacks, and loads the
package index. If index loading fails, the application deliberately falls back
to installed-package-only mode.

Before creating the mport instance, `main` sets `MPORT_GUI=1`. This is a
libmport GUI-context hint used to avoid stopping services until triggers are
implemented; preserve it unless the corresponding libmport behavior is changed
and verified. When investigating libmport behavior, compare the installed
library and headers with the matching local source revision when available.

The `GtkStack` currently provides five views: Available Software, Installed
Software, Updates, Stats, and Maintenance. Installed-package actions share
`selectedInstalled` and `selectedInstalledVersion`; update both selection and
action paths together when changing installed-list behavior.

Use the existing libmport wrappers and error-reporting style. Important
operations include index lookup, `mport_install`, `mport_delete_primative`,
package locking, and `mport_audit`. Preserve callback registration and progress
handling for any operation that can prompt or take noticeable time. Do not
silently ignore libmport failures.

`#ifdef DISPATCH` retains compatibility with older MidnightBSD environments
whose libdispatch lacks blocks support. Keep such guards intact unless the
supported-platform policy changes.

## Change discipline

- Inspect the target code and relevant call sites before editing; make the
  smallest change that satisfies the request.
- Treat package names, versions, paths, and UI text from external metadata as
  untrusted until they are safely handled by the established APIs.
- Preserve existing tests and add focused coverage when behavior changes.
- Do not weaken checks or skip validation merely to obtain a passing result.
- Do not expose credentials, alter the live package set, or perform
  destructive cleanup without explicit authorization.
- Do not commit, push, or use `--no-verify` unless explicitly requested.

When reporting completion, state the files changed, commands actually run,
their outcomes, and any verification that could not be performed.
