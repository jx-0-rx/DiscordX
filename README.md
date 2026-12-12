<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/portada-oscuro.svg">
  <img src="assets/portada-claro.svg" alt="DiscordX: el mismo Discord, con menos RAM. 833 MB sin DiscordX, 371 MB con DiscordX.">
</picture>

<p align="center">
  <a href="https://github.com/jx-0-rx/DiscordX/releases/latest"><img alt="Última versión" src="https://img.shields.io/github/v/release/jx-0-rx/DiscordX?label=versi%C3%B3n&color=5865F2"></a>
  <a href="https://github.com/jx-0-rx/DiscordX/actions/workflows/comprobar.yml"><img alt="Comprobaciones" src="https://github.com/jx-0-rx/DiscordX/actions/workflows/comprobar.yml/badge.svg"></a>
  <a href="LICENSE"><img alt="Licencia MIT" src="https://img.shields.io/github/license/jx-0-rx/DiscordX?color=5865F2"></a>
  <img alt="Windows 10/11" src="https://img.shields.io/badge/Windows-10%2F11-0078D6?logo=windows&logoColor=white">
  <a href="https://github.com/jx-0-rx/DiscordX/releases"><img alt="Descargas" src="https://img.shields.io/github/downloads/jx-0-rx/DiscordX/total?color=5865F2"></a>
</p>

Un programa pequeño para Windows que abre tu Discord de siempre y libera la memoria que no está usando.

### [Descargar](https://github.com/jx-0-rx/DiscordX/releases/latest)

Abre `DiscordX.exe`. La primera vez te ofrece instalarlo: copia DiscordX a tu usuario, crea los accesos directos e instala Discord si falta. También puedes ejecutar `DiscordX.exe --instalar`.

DiscordX abre su propia instancia de Discord, con datos separados. Puedes abrir el Discord oficial aparte y tener las dos abiertas: DXA solo actúa sobre la de DiscordX. La primera vez tendrás que iniciar sesión en la instancia de DiscordX.

Si prefieres no instalar nada, ejecuta `DiscordX.exe --portable`. Para quitarlo: `DiscordX.exe --desinstalar`.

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

## Cómo está hecho

`DiscordX.exe` es un lanzador nativo en C++ (Win32). No usa Electron, .NET ni Node. Abre una instancia del Discord oficial con datos propios, mide cuánto cuesta vaciar su memoria y la gobierna. El Discord que abres por su propio acceso directo sigue aparte y no se toca. El código está en [`src/launcher/discordx-native.cpp`](src/launcher/discordx-native.cpp).

No incluye un cliente propio: usa el Discord que ya tienes instalado.

---

[Guía](docs/GUIA.md) · [Mediciones](docs/MEDICIONES.md) · [Discusiones](https://github.com/jx-0-rx/DiscordX/discussions) · [Participar](CONTRIBUTING.md) · [Licencia MIT](LICENSE)

<sub>Proyecto independiente, sin relación con Discord Inc.</sub>
