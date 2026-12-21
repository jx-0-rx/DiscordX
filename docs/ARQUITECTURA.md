[Español](ARQUITECTURA.es.md) · **English**

# Architecture

DiscordX is a single native C++17/Win32 executable. It does not use Electron, .NET or Node. This document summarizes the main pieces and where everything lives.

## Overview

```text
DiscordX.exe
├── Installer (self-copy, shortcuts, uninstall)
├── Discord launcher (own instance + Job Object)
├── DXA governor (memory, CPU, pages)
├── Updater (GitHub check, SHA-256 verification, self-replace)
├── Tray and monitor
└── Local log (%APPDATA%\DiscordX)
```

## Installation

- The first time, `DiscordX.exe` offers to install itself; it can also be forced with `--instalar` (install).
- It is copied to `%LOCALAPPDATA%\Programs\DiscordX\DiscordX.exe`.
- It creates Desktop and Start Menu shortcuts and an uninstall entry in `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\DiscordX`.
- If Discord is missing, it downloads the official installer from `discord.com`, checks its signature and runs it.
- `--desinstalar` (uninstall) removes shortcuts and the registry entry. `--portable` skips installation. `--silent` skips messages.

## Two instances

- DiscordX's instance is launched with `--multi-instance` and `DISCORD_USER_DATA_DIR=%APPDATA%\DiscordX\DiscordData`.
- Discord creates its data there (`...\DiscordData\discord`), separate from the official Discord's `%APPDATA%\discord`.
- The Discord process and its children are assigned to a Job Object. DXA only sees the processes in that Job.
- The official Discord is opened from its own shortcut and does not enter the Job: DXA does not touch it.
- From the tray, **Open official Discord (without DiscordX)** launches the usual Discord with its own data.

## DXA

- It measures the cost of leaving memory occupied and the cost of freeing it and reading it back.
- It frees Discord pages when it pays off; it does not use fixed MB thresholds or polling timers.
- It keeps region selection and per-process learning.
- The goal is to free RAM, not to improve ping, smoothness or call quality.

## Tray and monitor

- The tray shows the state, estimated RAM, the monitor, shortcuts and installation options.
- The monitor shows private RAM, commit, DiscordX's own RAM and the compressor total.
- **Close DiscordX's Discord** only closes the governed instance.

## Updates

- The background check reads `https://api.github.com/repos/jx-0-rx/DiscordX/releases/latest` (15 s after startup and then every 24 h). The setting, last check and last notified version live in `%APPDATA%\DiscordX\update.txt`; automatic checks can be disabled from the tray. The check can also be run manually from the tray or with `--actualizar` / `--comprobar-actualizacion`.
- An available release is compared by numeric version (`vMAJOR.MINOR.PATCH`); only a newer version is offered.
- On install it downloads `DiscordX.exe` and `SHA256SUMS.txt` from the release over HTTPS (WinHTTP, system TLS validation, HTTPS-to-HTTP redirects disallowed). It checks the SHA-256 from `SHA256SUMS.txt`, cross-checks GitHub's asset `digest` when present, and verifies the downloaded file's `ProductName` is `DiscordX` and its `ProductVersion` matches the release tag. Nothing is executed or replaced before all checks pass.
- The verified file is copied to `DiscordX.exe.new` next to the running executable. A temporary helper copy (`%TEMP%\DiscordX-updater-*.exe`) waits for DiscordX to exit, atomically replaces the executable, updates `DisplayVersion` in the uninstall registry entry when installed, restarts DiscordX with the preserved flags and deletes itself (stale helpers are cleaned on later starts). If replacement fails, the old executable is relaunched and an error is shown.
- Download and verification run in a worker thread behind a cancellable progress window; logs go to the `actualizacion` event in `dxa-log.csv`.

## Language

The UI is in Spanish and English. At startup it detects the Windows language; the choice is saved in `%APPDATA%\DiscordX\lang.txt`. `--lang=es|en` forces the language for that run and the tray has **Idioma / Language** to change it.

## Data and privacy

- Logs, learning data and update preferences: `%APPDATA%\DiscordX`.
- Governed Discord instance data: `%APPDATA%\DiscordX\DiscordData`.
- No telemetry is sent and no data is uploaded. If automatic updates are enabled, the only automatic network request is the version check to `api.github.com`; it can be turned off in the tray.

## Version

- `package.json` and `src/launcher/discordx.rc` carry the same version.
- The executable includes `VERSIONINFO`; the tray, monitor and `--version` read that version.
- CI fails if the exe's `ProductVersion` does not match `package.json`.

## Build and publish

```powershell
npm run build:native
```

- `.github/workflows/comprobar.yml` builds, checks the version and checks that there are no external DLLs.
- `.github/workflows/publicar.yml` runs on a `v*` tag: it builds, verifies and attaches `DiscordX.exe` and `SHA256SUMS.txt` to the release. `SHA256SUMS.txt` is also what the built-in updater checks before installing a release.
- The release publishes the executable's SHA-256.

## Security

- The executable is not signed; Windows may show SmartScreen.
- Each release includes the SHA-256. Check it with `Get-FileHash`.
- For vulnerabilities, follow [`SECURITY.md`](../SECURITY.md).
