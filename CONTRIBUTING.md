**Español** · [English](CONTRIBUTING.en.md)

# Participar

**Lo que más ayuda es probarlo en otro PC** y [contar qué tal](https://github.com/jx-0-rx/DiscordX/issues/new/choose), también si va peor. Hasta ahora todo se ha medido en uno solo.

Al participar, aceptas el [Código de conducta](CODE_OF_CONDUCT.md). Para dudas de uso, consulta [Soporte](SUPPORT.md) o abre una discusión.

Si cambias código, antes de abrir la *pull request*:

```powershell
npm run build:native
```

No incluyas `DiscordX.exe`: se compila al publicar cada versión.

La arquitectura está en [docs/ARQUITECTURA.md](docs/ARQUITECTURA.md). El C++ sigue `.clang-format` y `.editorconfig`.

Las cifras de rendimiento necesitan sus datos, la misma prueba sin DiscordX y también lo que empeora.
