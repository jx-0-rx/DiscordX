**Español** · [English](SECURITY.md)

# Seguridad

## Informar de un fallo

No publiques los detalles. Usa *Report a vulnerability* en la [pestaña Security](https://github.com/jx-0-rx/DiscordX/security). Si no aparece, abre un aviso que diga solo que necesitas un contacto privado.

Solo se corrige la [última versión](https://github.com/jx-0-rx/DiscordX/releases/latest).

## Comprobar la descarga

Compara el resultado con el SHA-256 que aparece en la versión:

```powershell
Get-FileHash .\DiscordX.exe -Algorithm SHA256
```

## Actualizaciones

El actualizador integrado descarga las releases solo de las releases de GitHub de este repositorio por HTTPS. Antes de reemplazar nada comprueba el SHA-256 del archivo con el `SHA256SUMS.txt` de la release (y con el digest del asset de GitHub si está presente) y verifica `ProductName` y `ProductVersion` del ejecutable. Si alguna comprobación falla, la actualización se descarta y se conserva la versión actual. Como el ejecutable no está firmado, la confianza en una actualización automática depende de la conexión TLS con GitHub y de la integridad del repositorio de GitHub y sus releases.
