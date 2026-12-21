**Español** · [English](ARQUITECTURA.md)

# Arquitectura

DiscordX es un único ejecutable nativo en C++17/Win32. No usa Electron, .NET ni Node. Este documento resume las piezas principales y dónde vive cada cosa.

## Vista general

```text
DiscordX.exe
├── Instalador (autocopia, accesos directos, desinstalación)
├── Lanzador de Discord (instancia propia + Job Object)
├── Gobernador DXA (memoria, CPU, páginas)
├── Actualizador (comprobación en GitHub, SHA-256, autorreemplazo)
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
- El proceso de Discord y sus hijos se asignan a un Job Object. DXA solo ve los procesos de ese Job.
- El Discord oficial se abre por su propio acceso directo y no entra en el Job: DXA no lo toca.
- Desde la bandeja, **Abrir Discord oficial (sin DiscordX)** lanza el Discord de siempre con sus datos.

## DXA

- Mide el coste de dejar memoria ocupada y el coste de vaciarla y volver a leerla.
- Vacía páginas de Discord cuando compensa; no usa umbrales fijos de MB ni temporizadores de barrido.
- Mantiene la selección por regiones y el aprendizaje por proceso.
- El objetivo es liberar RAM, no mejorar ping, fluidez ni calidad de llamada.

## Bandeja y monitor

- La bandeja muestra el estado, la RAM estimada, el monitor, los atajos y las opciones de instalación.
- El monitor enseña RAM privada, commit, RAM propia de DiscordX y el total del compresor.
- **Cerrar el Discord de DiscordX** solo cierra la instancia gobernada.

## Actualizaciones

- La comprobación en segundo plano consulta `https://api.github.com/repos/jx-0-rx/DiscordX/releases/latest` (a los 15 s de arrancar y después cada 24 h). La preferencia, la última comprobación y la última versión avisada se guardan en `%APPDATA%\DiscordX\update.txt`; la comprobación automática se puede desactivar desde la bandeja. También se puede lanzar a mano desde la bandeja o con `--actualizar` / `--comprobar-actualizacion`.
- Una release disponible se compara por versión numérica (`vMAYOR.MENOR.PARCHE`); solo se ofrece si es más nueva.
- Al instalar se descargan `DiscordX.exe` y `SHA256SUMS.txt` de la release por HTTPS (WinHTTP, validación TLS del sistema, redirecciones HTTPS a HTTP deshabilitadas). Se comprueba el SHA-256 de `SHA256SUMS.txt`, se contrasta con el `digest` del asset de GitHub si está presente y se verifica que el archivo descargado tenga `ProductName` `DiscordX` y `ProductVersion` igual al tag de la release. No se ejecuta ni reemplaza nada hasta pasar todas las comprobaciones.
- El archivo verificado se copia como `DiscordX.exe.new` junto al ejecutable en uso. Una copia ayudante temporal (`%TEMP%\DiscordX-updater-*.exe`) espera a que DiscordX salga, reemplaza el ejecutable de forma atómica, actualiza `DisplayVersion` en el registro de desinstalación si está instalado, reinicia DiscordX con los flags conservados y se borra (los ayudantes viejos se limpian en arranques posteriores). Si el reemplazo falla, se vuelve a abrir el ejecutable anterior y se muestra el error.
- La descarga y la verificación se ejecutan en un hilo de trabajo tras una ventana de progreso cancelable; los registros van al evento `actualizacion` de `dxa-log.csv`.

## Idioma

La interfaz está en español e inglés. Al arrancar detecta el idioma de Windows; la elección se guarda en `%APPDATA%\DiscordX\lang.txt`. `--lang=es|en` fuerza el idioma en esa ejecución y la bandeja tiene **Idioma / Language** para cambiarlo.

## Datos y privacidad

- Registros, aprendizaje y preferencias de actualización: `%APPDATA%\DiscordX`.
- Datos de la instancia gobernada de Discord: `%APPDATA%\DiscordX\DiscordData`.
- No se envía telemetría ni se suben datos. Si la actualización automática está activada, la única petición automática a la red es la comprobación de versión en `api.github.com`; se puede desactivar en la bandeja.

## Versión

- `package.json` y `src/launcher/discordx.rc` llevan la misma versión.
- El ejecutable incluye `VERSIONINFO`; la bandeja, el monitor y `--version` leen esa versión.
- El CI falla si el `ProductVersion` del exe no coincide con `package.json`.

## Compilar y publicar

```powershell
npm run build:native
```

- `.github/workflows/comprobar.yml` compila, comprueba la versión y que no haya DLL externas.
- `.github/workflows/publicar.yml` se dispara con un tag `v*`: compila, verifica y adjunta `DiscordX.exe` y `SHA256SUMS.txt` al release. `SHA256SUMS.txt` es también lo que comprueba el actualizador integrado antes de instalar una release.
- El release publica el SHA-256 del ejecutable.

## Seguridad

- El ejecutable no está firmado; Windows puede mostrar SmartScreen.
- Cada release incluye el SHA-256. Compruébalo con `Get-FileHash`.
- Para vulnerabilidades, sigue [`SECURITY.es.md`](../SECURITY.es.md).
