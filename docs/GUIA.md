[Español](GUIA.es.md) · **English**

# Guide

## Using it

Open `DiscordX.exe`. The first time it offers to install itself: it copies DiscordX to `%LOCALAPPDATA%\Programs\DiscordX`, creates shortcuts and installs Discord if missing. You can also run `DiscordX.exe --instalar` (install).

DiscordX opens its own Discord instance with separate data in `%APPDATA%\DiscordX\DiscordData`. You can open the official Discord from its own shortcut at the same time: they are two different apps and DXA only acts on DiscordX's. The first time you will need to sign in to DiscordX's instance.

If you do not want to install anything, use `DiscordX.exe --portable`.

The red tray icon has the rest: see how much memory it uses, pause DXA, start with Windows or install the shortcuts.

**Windows may show a warning** the first time because the program is not signed. You can [verify the download](../SECURITY.md#verify-the-download) or [build it yourself](#build-it).

## Updates

DiscordX checks GitHub for a newer release about once a day (first 15 seconds after it starts, then every 24 hours). If there is one, a notification appears and the tray menu shows **Install update vX.Y.Z** and **View release notes**. You can also use **Check for updates** at any time, or **Check for updates automatically** to turn automatic checks off or on.

From a terminal you can use:

- `DiscordX.exe --actualizar` (or `--update`): check and, if there is a newer version, offer to install it and restart DiscordX. If DiscordX is already running, the running instance is asked to do it.
- `DiscordX.exe --comprobar-actualizacion` (or `--check-update`): only check and report the result.
- Add `--silent` to either one to skip the messages.

When you install an update, DiscordX downloads `DiscordX.exe` and `SHA256SUMS.txt` from the latest GitHub release over HTTPS. It verifies the SHA-256 against `SHA256SUMS.txt` (and against GitHub's asset digest when present) and checks that the downloaded executable is `DiscordX` with the expected version. Only then does it copy the file next to the current executable, start a small helper in `%TEMP%`, exit, replace `DiscordX.exe` and restart DiscordX. If anything fails, the current version is kept.

- Automatic checks only contact `api.github.com`; no usage data is sent. The choice and the last check are saved in `%APPDATA%\DiscordX\update.txt`.
- Updates work for installed and portable copies as long as DiscordX's folder is writable. The installed copy also updates the version shown in Windows' installed apps list.
- `--hidden`, `--portable`, `--no-wincomp` and the language are kept when DiscordX restarts after an update.

## Questions

**Why doesn't it install Discord?**
Some work or school networks block or intercept the connection to Discord. Try another network.

**Does it modify Discord?**
It does not change its programs. It adjusts the `settings.json` of its own instance (`%APPDATA%\DiscordX\DiscordData\discord\settings.json`) so it does not get stuck checking for updates. The official Discord is not touched.

**Can my account be sanctioned?**
We cannot guarantee it won't. DiscordX is not a Discord product.

**Can I have the official Discord open at the same time?**
Yes. DiscordX opens its own instance with separate data; the official Discord uses its own and DXA does not touch it. You can have both open.

**Does it send data?**
No usage data. What it learns and its logs stay in `%APPDATA%\DiscordX`. If automatic updates are on, it contacts `api.github.com` once a day to check the latest version; you can turn that off in the tray.

**What language is it in?**
Spanish and English. It detects the Windows language; change it in the tray (**Idioma / Language**) or with `--lang=es` / `--lang=en`.

**How does it work?**
It compares how much it costs to free Discord's memory and how much it costs to leave it occupied, and frees it when it pays off. Windows keeps the part still needed compressed. The code is in [`discordx-native.cpp`](../src/launcher/discordx-native.cpp).

**How do I remove it?**
Use `DiscordX.exe --desinstalar` (uninstall) or Windows "Installed apps". That removes shortcuts and the registry entry. If you also want to delete data and logs, remove `%APPDATA%\DiscordX`.

## Build it

With [MinGW-w64](https://www.mingw-w64.org/) and Node.js:

```powershell
npm run build:native
```

The program is a single native C++ (Win32) executable. It does not use Electron, .NET or Node.
