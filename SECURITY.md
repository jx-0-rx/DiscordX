[Español](SECURITY.es.md) · **English**

# Security

## Reporting a bug

Do not publish details. Use *Report a vulnerability* in the [Security tab](https://github.com/jx-0-rx/DiscordX/security). If it does not appear, open a notice saying only that you need a private contact.

Only the [latest version](https://github.com/jx-0-rx/DiscordX/releases/latest) is fixed.

## Verify the download

Compare the result with the SHA-256 shown in the release:

```powershell
Get-FileHash .\DiscordX.exe -Algorithm SHA256
```

## Updates

The built-in updater downloads releases only from this repository's GitHub releases over HTTPS. Before replacing anything it verifies the file's SHA-256 against the release's `SHA256SUMS.txt` (and GitHub's asset digest when present) and checks the executable's `ProductName` and `ProductVersion`. If any check fails, the update is discarded and the current version is kept. Since the executable is not code-signed, trust in an automatic update relies on GitHub's TLS connection and the integrity of the GitHub repository and its releases.
