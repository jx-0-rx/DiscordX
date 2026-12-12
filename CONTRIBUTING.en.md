[Español](CONTRIBUTING.md) · **English**

# Contributing

**The most helpful thing is to test it on another PC** and [tell us how it went](https://github.com/jx-0-rx/DiscordX/issues/new/choose), including if it is worse. So far everything has been measured on one.

By participating, you agree to the [Code of Conduct](CODE_OF_CONDUCT.en.md). For usage questions, see [Support](SUPPORT.en.md) or open a discussion.

If you change code, before opening the *pull request*:

```powershell
npm run build:native
```

Do not include `DiscordX.exe`: it is built when each version is published.

The architecture is in [docs/ARQUITECTURA.en.md](docs/ARQUITECTURA.en.md). C++ follows `.clang-format` and `.editorconfig`.

Performance numbers need their data, the same test without DiscordX and also what got worse.
