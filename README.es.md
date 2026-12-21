<p align="center"><sub><b>Español</b> · <a href="README.md">English</a></sub></p>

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

DiscordX comprueba si hay actualizaciones en GitHub una vez al día. Cuando hay una, la bandeja muestra **Instalar actualización** y también puedes ejecutar `DiscordX.exe --actualizar` (o `--comprobar-actualizacion` para solo comprobar). Las actualizaciones se descargan por HTTPS, se verifican con SHA-256 y la versión del ejecutable antes de instalarse, y DiscordX se reinicia. Puedes desactivar la comprobación automática en la bandeja; consulta [Actualizaciones](docs/GUIA.es.md#actualizaciones).

La primera vez tendrás que iniciar sesión en la instancia de Discord de DiscordX. Es independiente del Discord oficial: puedes tener las dos abiertas y DXA solo actúa sobre la de DiscordX.

## Requisitos

- Windows 10 u 11 de 64 bits.
- Unos 8 GB de RAM o más.
- La primera vez, Windows puede mostrar SmartScreen porque el ejecutable no está firmado.
- No necesita Electron, .NET ni Node.

## Qué esperar

| En reposo | Sin DiscordX | Con DiscordX |
| --- | ---: | ---: |
| RAM real | 833 MB | **371 MB** |
| PageFile que se libera al cerrar | 4 MB | 16 MB |
| Memoria comprimida por Windows (de Discord) | 239 MB | 336 MB |
| CPU | **0.4%** | 2.6% |
| Energía del procesador | **4.4 W** | 5.1 W |
| GPU | casi 0% | casi 0% |
| VRAM | 262 MB | 261 MB |
| Primera respuesta tras 40 s quieto | **24 ms** | 44 ms |

- **Gana RAM a cambio de CPU.** No es gratis: en un portátil puede gastar algo más de batería.
- **No cambia la fluidez** al hacer scroll: 54 FPS y un 3% de GPU, con y sin DiscordX.
- **No mejora** el ping, la conexión ni la calidad de las llamadas.

Compensa si tienes unos 8 GB o más y quieres dejar RAM libre para otras cosas. Si te importa más la batería, seguramente no lo necesitas.

<sub>Medido en un solo PC con 16 hilos, una vez por prueba: en el tuyo será distinto. PageFile es lo que se libera al cerrar Discord. La memoria comprimida es la que Windows guarda de Discord: RAM real menos RAM del Administrador de tareas. No es la del proceso Memory Compression de todo el PC. El Administrador de tareas mostrará en reposo una cifra mucho más baja, de 20 a 50 MB, porque no cuenta la memoria que Windows guarda comprimida. <a href="docs/MEDICIONES.es.md">Cómo se midió</a>.</sub>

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
- **Sin telemetría:** no envía datos de uso; los registros se quedan en `%APPDATA%\DiscordX`. La única petición automática a la red es la comprobación de actualizaciones en `api.github.com`, que puedes desactivar en la bandeja.
- **Verificable:** cada release publica el SHA-256; compruébalo con `Get-FileHash`.

El código está en [`src/launcher/discordx-native.cpp`](src/launcher/discordx-native.cpp). La arquitectura completa está en [`docs/ARQUITECTURA.es.md`](docs/ARQUITECTURA.es.md).

## Seguridad

Si encuentras una vulnerabilidad, no publiques los detalles: sigue [`SECURITY.es.md`](SECURITY.es.md). Para comprobar la descarga, compara su SHA-256 con el que aparece en el release.

---

[Guía](docs/GUIA.es.md) · [Mediciones](docs/MEDICIONES.es.md) · [Benchmarks](BENCHMARK_COMPARATIVO.es.md) · [Arquitectura](docs/ARQUITECTURA.es.md) · [Discusiones](https://github.com/jx-0-rx/DiscordX/discussions) · [Participar](CONTRIBUTING.es.md) · [Código de conducta](CODE_OF_CONDUCT.es.md) · [Seguridad](SECURITY.es.md) · [Licencia MIT](LICENSE)

<sub>Proyecto independiente, sin relación con Discord Inc.</sub>
