**Español** · [English](ARQUITECTURA.md)

# Arquitectura

DiscordX es un único ejecutable nativo en C++17/Win32. No usa Electron, .NET ni Node. Este documento resume las piezas principales y dónde vive cada cosa.

## Vista general

```text
DiscordX.exe
├── Instalador (autocopia, accesos directos, desinstalación)
├── Lanzador de Discord (instancia propia + Job Object)
├── Gobernador DXA (memoria, CPU, páginas)
├── Bandeja y monitor
└── Registro local (%APPDATA%\DiscordX)
```

## Instalación

- La primera vez, `DiscordX.exe` ofrece instalarse; también se puede forzar con `--instalar`.
- Se copia a `%LOCALAPPDATA%\Programs\DiscordX\DiscordX.exe`.
- Crea accesos directos en Escritorio y Menú Inicio, y una entrada de desinstalación en `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\DiscordX`.
- Si falta Discord, descarga el instalador oficial de `discord.com`, comprueba su firma y lo ejecuta.
- `--desinstalar` quita accesos y registro. `--portable` evita la instalación. `--silent` evita los mensajes.

## Dos instancias

- La instancia de DiscordX se lanza con `--multi-instance` y `DISCORD_USER_DATA_DIR=%APPDATA%\DiscordX\DiscordData`.
- Discord crea ahí sus datos (`...\DiscordData\discord`), separados de `%APPDATA%\discord` del Discord oficial.
- El proceso de Discord y sus hijos se asignan a un Job Object. Si DiscordX se reinicia con su Discord aún abierto, se reengancha por su propio PID/perfil e ignora el Discord oficial.
- El Discord oficial se abre por su propio acceso directo y no entra en el Job: DXA no lo toca.
- Desde la bandeja, **Abrir Discord oficial (sin DiscordX)** lanza el Discord de siempre con sus datos.

## DXA

- Mide el coste de dejar memoria ocupada y el coste de vaciarla y volver a leerla.
- Vacía páginas de Discord cuando el coste medido de mantenerlas supera el coste medido de liberarlas y recargarlas; no tiene umbral fijo de MB ni cadencia fija de pasadas. El siguiente despertar es adaptativo.
- Sigue las páginas recortadas por región y mantiene el aprendizaje por proceso (UCB1) guardado en `dxa-aprendizaje.txt`.
- El objetivo es liberar RAM, no mejorar ping, fluidez ni calidad de llamada.

## Bandeja y monitor

- La bandeja muestra el estado, la RAM estimada, el monitor, los atajos y las opciones de instalación.
- El monitor enseña RAM privada, commit, RAM propia de DiscordX y el total del compresor.
- **Cerrar el Discord de DiscordX** solo cierra la instancia gobernada.

## Idioma

La interfaz está en español e inglés. Al arrancar detecta el idioma de Windows; la elección se guarda en `%APPDATA%\DiscordX\lang.txt`. `--lang=es|en` fuerza el idioma en esa ejecución y la bandeja tiene **Idioma / Language** para cambiarlo.

## Datos y privacidad

- Registros y aprendizaje: `%APPDATA%\DiscordX`.
- Datos de la instancia gobernada de Discord: `%APPDATA%\DiscordX\DiscordData`.
- No se envía telemetría ni se suben datos.

## Versión

- `package.json` y `src/launcher/discordx.rc` llevan la misma versión.
- El ejecutable incluye `VERSIONINFO`; la bandeja, el monitor y `--version` leen esa versión.
- El CI falla si el `ProductVersion` del exe no coincide con `package.json`.

## Compilar y publicar

```powershell
npm run build:native
```

- `.github/workflows/comprobar.yml` compila, comprueba la versión y que no haya DLL externas.
- `.github/workflows/publicar.yml` se dispara con un tag `v*`: compila, verifica y adjunta `DiscordX.exe` y `SHA256SUMS.txt` al release.
- El release publica el SHA-256 del ejecutable.

## Seguridad

- El ejecutable no está firmado; Windows puede mostrar SmartScreen.
- Cada release incluye el SHA-256. Compruébalo con `Get-FileHash`.
- Para vulnerabilidades, sigue [`SECURITY.es.md`](../SECURITY.es.md).
