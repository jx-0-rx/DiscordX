[Español](ARQUITECTURA.es.md) · **English**

# Architecture

DiscordX is a single native C++17/Win32 executable. It does not use Electron, .NET or Node. This document summarizes the main pieces and where everything lives.

## Overview

```text
DiscordX.exe
├── Installer (self-copy, shortcuts, uninstall)
├── Discord launcher (own instance + Job Object)
├── DXA governor (memory, CPU, pages)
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
- The Discord process and its children are assigned to a Job Object. If DiscordX restarts while its Discord is still open, it reattaches through its own PID/profile and ignores the official Discord.
- The official Discord is opened from its own shortcut and does not enter the Job: DXA does not touch it.
- From the tray, **Open official Discord (without DiscordX)** launches the usual Discord with its own data.

## DXA

- It measures the cost of leaving memory occupied and the cost of freeing it and reading it back.
- It frees Discord pages when the measured cost of keeping them exceeds the measured cost of freeing and reloading them; it has no fixed MB threshold or fixed pass cadence. The next wake is adaptive.
- It tracks trimmed pages per region and keeps per-process learning (UCB1) saved in `dxa-aprendizaje.txt`.
- The goal is to free RAM, not to improve ping, smoothness or call quality.

## Tray and monitor

- The tray shows the state, estimated RAM, the monitor, shortcuts and installation options.
- The monitor shows private RAM, commit, DiscordX's own RAM and the compressor total.
- **Close DiscordX's Discord** only closes the governed instance.

## Language

The UI is in Spanish and English. At startup it detects the Windows language; the choice is saved in `%APPDATA%\DiscordX\lang.txt`. `--lang=es|en` forces the language for that run and the tray has **Idioma / Language** to change it.

## Data and privacy

- Logs and learning data: `%APPDATA%\DiscordX`.
- Governed Discord instance data: `%APPDATA%\DiscordX\DiscordData`.
- No telemetry is sent and no data is uploaded.

## Version

- `package.json` and `src/launcher/discordx.rc` carry the same version.
- The executable includes `VERSIONINFO`; the tray, monitor and `--version` read that version.
- CI fails if the exe's `ProductVersion` does not match `package.json`.

## Build and publish

```powershell
npm run build:native
```

- `.github/workflows/comprobar.yml` builds, checks the version and checks that there are no external DLLs.
- `.github/workflows/publicar.yml` runs on a `v*` tag: it builds, verifies and attaches `DiscordX.exe` and `SHA256SUMS.txt` to the release.
- The release publishes the executable's SHA-256.

## Security

- The executable is not signed; Windows may show SmartScreen.
- Each release includes the SHA-256. Check it with `Get-FileHash`.
- For vulnerabilities, follow [`SECURITY.md`](../SECURITY.md).
