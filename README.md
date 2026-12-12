<p align="center"><sub><b>Español</b> · <a href="README.en.md">English</a></sub></p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/portada-oscuro.svg">
  <img src="assets/portada-claro.svg" alt="DiscordX: el mismo Discord, con menos RAM. 833 MB sin DiscordX, 371 MB con DiscordX.">
</picture>

<p align="center">
  <a href="https://github.com/jx-0-rx/DiscordX/releases/latest"><img alt="Última versión" src="https://img.shields.io/github/v/release/jx-0-rx/DiscordX?label=versi%C3%B3n&color=5865F2"></a>
  <a href="https://github.com/jx-0-rx/DiscordX/actions/workflows/comprobar.yml"><img alt="Comprobaciones" src="https://github.com/jx-0-rx/DiscordX/actions/workflows/comprobar.yml/badge.svg"></a>
  <a href="LICENSE"><img alt="Licencia MIT" src="https://img.shields.io/github/license/jx-0-rx/DiscordX?label=licencia&color=5865F2"></a>
  <img alt="Windows 10/11" src="https://img.shields.io/badge/Windows-10%2F11%20x64-0078D6?logo=windows&logoColor=white">
  <a href="https://github.com/jx-0-rx/DiscordX/releases"><img alt="Descargas" src="https://img.shields.io/github/downloads/jx-0-rx/DiscordX/total?label=descargas&color=5865F2"></a>
</p>

<p align="center">
  <a href="https://github.com/jx-0-rx/DiscordX/releases/latest"><img alt="Descargar para Windows" src="https://img.shields.io/badge/Descargar-Windows%2010%2F11-5865F2?style=for-the-badge&logo=windows&logoColor=white"></a>
</p>

Un programa pequeño para Windows que abre tu Discord de siempre y libera la memoria que no está usando.

## Instalación

1. Descarga `DiscordX.exe` desde [Releases](https://github.com/jx-0-rx/DiscordX/releases/latest).
2. Ejecútalo y acepta instalar DiscordX. Se copia a `%LOCALAPPDATA%\Programs\DiscordX` y crea los accesos directos.
3. Si no tienes Discord, lo descarga de `discord.com` y lo instala.

También puedes usar `DiscordX.exe --instalar`, `--portable` o `--desinstalar`. El idioma se detecta de Windows; cámbialo en la bandeja (**Idioma / Language**) o con `--lang=es` / `--lang=en`.

La primera vez tendrás que iniciar sesión en la instancia de Discord de DiscordX. Es independiente del Discord oficial: puedes tener las dos abiertas y DXA solo actúa sobre la de DiscordX.

## Requisitos

- Windows 10 u 11 de 64 bits.
- Unos 12 GB de RAM o más para que compense. Con 8 GB y la memoria llena, no ayudó.
- La primera vez, Windows puede mostrar SmartScreen porque el ejecutable no está firmado.
- No necesita Electron, .NET ni Node.

## Qué esperar

| En reposo | Sin DiscordX | Con DiscordX |
| --- | ---: | ---: |
| RAM real | 833 MB | **371 MB** |
| PageFile | 4 MB | 16 MB |
| Memoria comprimida por Windows (de Discord) | 239 MB | 336 MB |
| CPU | **0.4%** | 2.6% |
| Energía del procesador | **4.4 W** | 5.1 W |
| GPU | casi 0% | casi 0% |
| VRAM | 262 MB | 261 MB |

- **Gana RAM a cambio de CPU.** No es gratis: en un portátil puede gastar algo más de batería.
- **No cambia la fluidez** al hacer scroll: 54 FPS y un 3% de GPU, con y sin DiscordX.
- **No mejora** el ping, la conexión ni la calidad de las llamadas.
- **Con 8 GB y la memoria llena, no ayudó.** Lo simulamos: Windows ya vacía Discord por su cuenta, y con DiscordX se leyó más disco y tardó más en responder. La 21.0.2 intenta corregirlo; falta medirlo.

Compensa si tienes unos 12 GB o más y quieres dejar RAM libre para otras cosas. Si te importa más la batería, seguramente no lo necesitas.

<sub>Medido en un solo PC con 12 GB de RAM y 16 hilos, una vez por prueba: en el tuyo será distinto. PageFile es lo que se libera al cerrar Discord. La memoria comprimida es la que Windows guarda de Discord: RAM real menos RAM del Administrador de tareas. No es la del proceso Memory Compression de todo el PC. El Administrador de tareas mostrará en reposo una cifra mucho más baja, de 20 a 50 MB, porque no cuenta la memoria que Windows guarda comprimida. <a href="docs/MEDICIONES.md">Cómo se midió</a>.</sub>

<p align="center">
  <img src="assets/captura-administrador-tareas.png" alt="Administrador de tareas: Discord 594 MB; con DiscordX 35 MB." width="720">
</p>

<sub>Administrador de tareas: 594 MB sin DiscordX / 35 MB con DiscordX. La RAM real, contando la comprimida, es 833 / 371 MB.</sub>

## Cómo funciona

<p align="center">
  <img src="assets/como-funciona-dxa.png" alt="DXA compara el coste de dejar la memoria ocupada y el de vaciarla; solo vacía si compensa." width="720">
</p>

`DiscordX.exe` es un lanzador nativo en C++ (Win32). No usa Electron, .NET ni Node. Abre una instancia del Discord oficial con datos propios, mide cuánto cuesta vaciar su memoria y la gobierna. El Discord que abres por su propio acceso directo sigue aparte y no se toca.

- **Sin cliente propio:** usa el Discord que ya tienes instalado.
- **Aislado:** la instancia de DiscordX vive en un Job Object; el Discord oficial no entra.
- **Sin telemetría:** no envía datos; los registros se quedan en `%APPDATA%\DiscordX`.
- **Verificable:** cada release publica el SHA-256; compruébalo con `Get-FileHash`.

El código está en [`src/launcher/discordx-native.cpp`](src/launcher/discordx-native.cpp). La arquitectura completa está en [`docs/ARQUITECTURA.md`](docs/ARQUITECTURA.md).

## Seguridad

Si encuentras una vulnerabilidad, no publiques los detalles: sigue [`SECURITY.md`](SECURITY.md). Para comprobar la descarga, compara su SHA-256 con el que aparece en el release.

---

[Guía](docs/GUIA.md) · [Mediciones](docs/MEDICIONES.md) · [Benchmarks](BENCHMARK_COMPARATIVO.md) · [Arquitectura](docs/ARQUITECTURA.md) · [Discusiones](https://github.com/jx-0-rx/DiscordX/discussions) · [Participar](CONTRIBUTING.md) · [Código de conducta](CODE_OF_CONDUCT.md) · [Seguridad](SECURITY.md) · [Licencia MIT](LICENSE)

<sub>Proyecto independiente, sin relación con Discord Inc.</sub>
