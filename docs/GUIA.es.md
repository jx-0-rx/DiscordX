**Español** · [English](GUIA.md)

# Guía

## Usarlo

Abre `DiscordX.exe`. La primera vez te ofrece instalarlo: copia DiscordX a `%LOCALAPPDATA%\Programs\DiscordX`, crea los accesos directos e instala Discord si falta. También puedes ejecutar `DiscordX.exe --instalar`.

DiscordX abre su propia instancia de Discord con datos separados en `%APPDATA%\DiscordX\DiscordData`. Puedes abrir el Discord oficial por su acceso directo a la vez: son dos apps distintas y DXA solo actúa sobre la de DiscordX. La primera vez tendrás que iniciar sesión en la instancia de DiscordX.

Si no quieres instalar nada, usa `DiscordX.exe --portable`.

El icono rojo junto al reloj tiene el resto: ver cuánta memoria usa, pausar DXA, iniciar con Windows o instalar los accesos directos.

**Windows puede mostrar un aviso** la primera vez, porque el programa no está firmado. Puedes [comprobar la descarga](../SECURITY.es.md#comprobar-la-descarga) o [compilarlo tú](#compilarlo).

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
No. Lo que aprende y sus registros se quedan en `%APPDATA%\DiscordX`.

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
