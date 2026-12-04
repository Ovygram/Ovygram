# Releasing Ovygram

Publish the reviewed source revision with the artifacts produced for that release.

| Asset | Made by |
| --- | --- |
| Windows x64 ZIP, Setup EXE and their `.sha256` files | GitHub Actions, `ovygram-windows.yml` in `plugins` mode |
| `ovygram-<version>-linux-x86_64.tar.xz` and `.sha256` | `tools/ovygram/package_linux.py` on Arch Linux |

Set the Ovygram version in `OvygramVersionStr` in
[`Telegram/SourceFiles/core/version.h`](../Telegram/SourceFiles/core/version.h).
The About box, updater and packaging read this value. `CLIENT_VERSION` in
`tools/ovygram/baseline.py` tracks the pinned Telegram release.

Ovygram uses its own signed manifest and Windows updater. The Windows Setup
EXE provides installation for the current user.

## Linux

The Linux build links the system libraries of the machine it is built on
(Qt 6, FFmpeg and the others from the Arch repositories), so the archive is
meant for Arch Linux and the `ovygram-bin` package.

1. Stage the Python bundle (`tools/ovygram/python_bundle.py`, it includes
   the pip wheel) and build Release as in
   [building-ovygram.md](building-ovygram.md#linux-x64).
2. Pack: `python tools/ovygram/package_linux.py --build out/Release`. The
   script checks the Python bundle and widget helper, strips the Ovygram
   binary and writes the archive and its `.sha256` to `dist/`.
3. If the build machine's libraries changed, refresh the dependencies:
   `python tools/ovygram/arch_depends.py out/Release` and update `depends`
   in `packaging/arch/ovygram-bin/PKGBUILD` (keep the runtime-only ones:
   `hicolor-icon-theme`, `pipewire`, `qt6-imageformats`).

The application ID is `io.github.maxutka00.Ovygram`: the `.desktop` file,
the icons, the Wayland app ID and the D-Bus name. Ovygram keeps its data in
`~/.local/share/Ovygram` and never reads `~/.TelegramDesktop`, so it runs
next to the official Telegram Desktop.

## Windows

Run `ovygram-windows.yml` with `mode: plugins` on the commit being released.
The repository's GitHub Actions secrets `TDESKTOP_API_ID` and
`TDESKTOP_API_HASH` configure the Telegram API for the release build.

The `ovygram-<run_id>-with-setup` artifact includes a portable ZIP, a per-user
Inno Setup installer and a SHA-256 file for each. The installer stages the same
binaries, modules and Python bundle as the ZIP. It installs to
`%APPDATA%\Ovygram` by default and preserves user data during uninstall.

Open `/updates` in the admin bot, select the run and channel, and confirm
publication. The bot verifies the checksums and publishes both files on the
same GitHub Release. The signed auto-update manifest points to the ZIP.

## Publishing

1. Run the [client checklist](ui-checklist.md) on the target platforms and
   verify the archive and installer checksums.
2. Publish the artifacts with release notes for the tested revision. Include
   links to the corresponding source and [build instructions](building-ovygram.md).
3. For AUR updates, refresh the archive checksum in
   `packaging/arch/ovygram-bin/PKGBUILD`, build it with `makepkg`, and regenerate
   `.SRCINFO` before publishing the package.
