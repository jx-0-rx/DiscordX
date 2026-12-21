**Español** · [English](GUIA.md)

# Guía

## Usarlo

Abre `DiscordX.exe`. La primera vez te ofrece instalarlo: copia DiscordX a `%LOCALAPPDATA%\Programs\DiscordX`, crea los accesos directos e instala Discord si falta. También puedes ejecutar `DiscordX.exe --instalar`.

DiscordX abre su propia instancia de Discord con datos separados en `%APPDATA%\DiscordX\DiscordData`. Puedes abrir el Discord oficial por su acceso directo a la vez: son dos apps distintas y DXA solo actúa sobre la de DiscordX. La primera vez tendrás que iniciar sesión en la instancia de DiscordX.

Si no quieres instalar nada, usa `DiscordX.exe --portable`.

El icono rojo junto al reloj tiene el resto: ver cuánta memoria usa, pausar DXA, iniciar con Windows o instalar los accesos directos.

**Windows puede mostrar un aviso** la primera vez, porque el programa no está firmado. Puedes [comprobar la descarga](../SECURITY.es.md#comprobar-la-descarga) o [compilarlo tú](#compilarlo).

## Actualizaciones

DiscordX busca en GitHub una versión más nueva aproximadamente una vez al día (los primeros 15 segundos tras arrancar y después cada 24 horas). Si la hay, aparece un aviso y la bandeja muestra **Instalar actualización vX.Y.Z** y **Ver novedades de la actualización**. También puedes usar **Buscar actualizaciones** cuando quieras, o **Buscar actualizaciones automáticamente** para activar o desactivar la comprobación automática.

Desde una terminal puedes usar:

- `DiscordX.exe --actualizar` (o `--update`): comprueba y, si hay una versión más nueva, ofrece instalarla y reiniciar DiscordX. Si DiscordX ya está abierto, se le pide a la instancia abierta que lo haga.
- `DiscordX.exe --comprobar-actualizacion` (o `--check-update`): solo comprueba y muestra el resultado.
- Añade `--silent` a cualquiera de las dos para no mostrar mensajes.

Al instalar una actualización, DiscordX descarga `DiscordX.exe` y `SHA256SUMS.txt` de la última release de GitHub por HTTPS. Comprueba el SHA-256 con `SHA256SUMS.txt` (y con el digest del asset de GitHub si está presente) y verifica que el ejecutable descargado sea `DiscordX` con la versión esperada. Solo entonces copia el archivo junto al ejecutable actual, inicia un pequeño ayudante en `%TEMP%`, se cierra, reemplaza `DiscordX.exe` y vuelve a abrir DiscordX. Si algo falla, se conserva la versión actual.

- La comprobación automática solo contacta con `api.github.com`; no envía datos de uso. La elección y la última comprobación se guardan en `%APPDATA%\DiscordX\update.txt`.
- Las actualizaciones funcionan tanto en la versión instalada como en la portable, siempre que la carpeta de DiscordX permita escribir. En la versión instalada también se actualiza la versión que muestra la lista de aplicaciones instaladas de Windows.
- Al reiniciar tras una actualización se conservan `--hidden`, `--portable`, `--no-wincomp` y el idioma.

## Preguntas

**¿Por qué no instala Discord?**
Algunas redes de trabajo o escuela bloquean o interceptan la conexión con Discord. Prueba con otra red.

**¿Modifica Discord?**
No cambia sus programas. Ajusta el `settings.json` de su propia instancia (`%APPDATA%\DiscordX\DiscordData\discord\settings.json`) para que no se quede atascado buscando actualizaciones. El Discord oficial no se toca.

**¿Pueden sancionar mi cuenta?**
No podemos garantizar que no. DiscordX no es un producto de Discord.

**¿Puedo tener el Discord oficial abierto a la vez?**
Sí. DiscordX abre su propia instancia con datos separados; el Discord oficial usa los suyos y DXA no lo toca. Puedes tener las dos abiertas.

**¿Envía datos?**
No envía datos de uso. Lo que aprende y sus registros se quedan en `%APPDATA%\DiscordX`. Si la actualización automática está activada, contacta con `api.github.com` una vez al día para comprobar la última versión; puedes desactivarlo en la bandeja.

**¿En qué idioma está?**
En español e inglés. Detecta el idioma de Windows; cámbialo en la bandeja (**Idioma / Language**) o con `--lang=es` / `--lang=en`.

**¿Cómo funciona?**
Compara cuánto cuesta vaciar la memoria de Discord y cuánto cuesta dejarla ocupada, y la vacía cuando compensa. Windows guarda comprimida la parte que aún hace falta. El código está en [`discordx-native.cpp`](../src/launcher/discordx-native.cpp).

**¿Cómo lo quito?**
Usa `DiscordX.exe --desinstalar` o "Aplicaciones instaladas" de Windows. Eso quita los accesos directos y el registro. Si quieres borrar también los datos y registros, elimina `%APPDATA%\DiscordX`.

## Compilarlo

Con [MinGW-w64](https://www.mingw-w64.org/) y Node.js:

```powershell
npm run build:native
```

El programa es un único ejecutable nativo en C++ (Win32). No usa Electron, .NET ni Node.
