<p align="center"><sub><a href="README.md">Español</a> · <b>English</b></sub></p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/portada-oscuro-en.svg">
  <img src="assets/portada-claro-en.svg" alt="DiscordX: the same Discord, with less RAM. 833 MB without DiscordX, 371 MB with DiscordX.">
</picture>

<p align="center">
  <a href="https://github.com/jx-0-rx/DiscordX/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/jx-0-rx/DiscordX?label=version&color=5865F2"></a>
  <a href="https://github.com/jx-0-rx/DiscordX/actions/workflows/comprobar.yml"><img alt="Checks" src="https://github.com/jx-0-rx/DiscordX/actions/workflows/comprobar.yml/badge.svg"></a>
  <a href="LICENSE"><img alt="MIT license" src="https://img.shields.io/github/license/jx-0-rx/DiscordX?label=license&color=5865F2"></a>
  <img alt="Windows 10/11 x64" src="https://img.shields.io/badge/Windows-10%2F11%20x64-0078D6?logo=windows&logoColor=white">
  <a href="https://github.com/jx-0-rx/DiscordX/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/jx-0-rx/DiscordX/total?label=downloads&color=5865F2"></a>
</p>

<p align="center">
  <a href="https://github.com/jx-0-rx/DiscordX/releases/latest"><img alt="Download for Windows" src="https://img.shields.io/badge/Download-Windows%2010%2F11-5865F2?style=for-the-badge&logo=windows&logoColor=white"></a>
</p>

A small Windows app that opens your usual Discord and frees the memory it is not using.

## Installation

1. Download `DiscordX.exe` from [Releases](https://github.com/jx-0-rx/DiscordX/releases/latest).
2. Run it and accept installing DiscordX. It is copied to `%LOCALAPPDATA%\Programs\DiscordX` and creates shortcuts.
3. If you do not have Discord, it downloads it from `discord.com` and installs it.

You can also use `DiscordX.exe --instalar`, `--portable` or `--desinstalar`. The language is detected from Windows; change it in the tray (**Idioma / Language**) or with `--lang=es` / `--lang=en`.

The first time you will need to sign in to DiscordX's Discord instance. It is independent from the official Discord: you can have both open and DXA only acts on DiscordX's instance.

## Requirements

- Windows 10 or 11, 64-bit.
- About 12 GB of RAM or more for it to pay off. With 8 GB and full memory, it did not help.
- Windows may show SmartScreen the first time because the executable is not signed.
- It does not need Electron, .NET or Node.

## What to expect

| At rest | Without DiscordX | With DiscordX |
| --- | ---: | ---: |
| Real RAM | 833 MB | **371 MB** |
| PageFile | 4 MB | 16 MB |
| Windows-compressed memory (Discord) | 239 MB | 336 MB |
| CPU | **0.4%** | 2.6% |
| Processor energy | **4.4 W** | 5.1 W |
| GPU | almost 0% | almost 0% |
| VRAM | 262 MB | 261 MB |

- **It trades RAM for CPU.** It is not free: on a laptop it may use a little more battery.
- **It does not change smoothness** while scrolling: 54 FPS and 3% GPU, with and without DiscordX.
- **It does not improve** ping, connection or call quality.
- **With 8 GB and full memory, it did not help.** We simulated it: Windows already trims Discord on its own, and with DiscordX more disk was read and it took longer to respond. 21.0.2 tries to fix it; it still needs measuring.

It pays off if you have about 12 GB or more and want to leave RAM free for other things. If battery life matters more to you, you probably do not need it.

<sub>Measured on a single PC with 12 GB of RAM and 16 threads, one run per test: yours will be different. PageFile is what is freed when Discord closes. Compressed memory is what Windows keeps for Discord: real RAM minus Task Manager RAM. It is not the whole-PC Memory Compression process. Task Manager will show a much lower idle figure, 20 to 50 MB, because it does not count the memory Windows keeps compressed. <a href="docs/MEDICIONES.en.md">How it was measured</a>.</sub>

<p align="center">
  <img src="assets/captura-administrador-tareas-en.png" alt="Task Manager: Discord 594 MB; with DiscordX 35 MB." width="720">
</p>

<sub>Task Manager: 594 MB without DiscordX / 35 MB with DiscordX. Real RAM, including compressed memory, is 833 / 371 MB.</sub>

## How it works

<p align="center">
  <img src="assets/como-funciona-dxa-en.png" alt="DXA compares the cost of leaving memory occupied and the cost of freeing it; it only frees it when it pays off." width="720">
</p>

`DiscordX.exe` is a native C++ (Win32) launcher. It does not use Electron, .NET or Node. It opens an instance of the official Discord with its own data, measures how much it costs to free its memory, and governs it. The Discord you open from its own shortcut stays separate and is not touched.

- **No custom client:** it uses the Discord you already have installed.
- **Isolated:** DiscordX's instance lives in a Job Object; the official Discord is not part of it.
- **No telemetry:** it does not send data; logs stay in `%APPDATA%\DiscordX`.
- **Verifiable:** each release publishes the SHA-256; check it with `Get-FileHash`.

The code is in [`src/launcher/discordx-native.cpp`](src/launcher/discordx-native.cpp). The full architecture is in [`docs/ARQUITECTURA.en.md`](docs/ARQUITECTURA.en.md).

## Security

If you find a vulnerability, do not publish the details: follow [`SECURITY.en.md`](SECURITY.en.md). To verify the download, compare its SHA-256 with the one in the release.

---

[Guide](docs/GUIA.en.md) · [Measurements](docs/MEDICIONES.en.md) · [Benchmarks](BENCHMARK_COMPARATIVO.en.md) · [Architecture](docs/ARQUITECTURA.en.md) · [Discussions](https://github.com/jx-0-rx/DiscordX/discussions) · [Contributing](CONTRIBUTING.en.md) · [Code of Conduct](CODE_OF_CONDUCT.en.md) · [Security](SECURITY.en.md) · [MIT License](LICENSE)

<sub>Independent project, not affiliated with Discord Inc.</sub>
