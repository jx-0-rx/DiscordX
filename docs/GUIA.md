[Español](GUIA.es.md) · **English**

# Guide

## Using it

Open `DiscordX.exe`. The first time it offers to install itself: it copies DiscordX to `%LOCALAPPDATA%\Programs\DiscordX`, creates shortcuts and installs Discord if missing. You can also run `DiscordX.exe --instalar` (install).

DiscordX opens its own Discord instance with separate data in `%APPDATA%\DiscordX\DiscordData`. You can open the official Discord from its own shortcut at the same time: they are two different apps and DXA only acts on DiscordX's. The first time you will need to sign in to DiscordX's instance.

If you do not want to install anything, use `DiscordX.exe --portable`.

The red tray icon has the rest: see how much memory it uses, pause DXA, start with Windows or install the shortcuts.

**Windows may show a warning** the first time because the program is not signed. You can [verify the download](../SECURITY.md#verify-the-download) or [build it yourself](#build-it).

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
No. What it learns and its logs stay in `%APPDATA%\DiscordX`.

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
