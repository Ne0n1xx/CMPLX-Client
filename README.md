# CMPLX releases

Public release assets and launcher source for CMPLX.

## Downloads

Stable links (always the latest non-prerelease release):

```
https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/CMPLX-Setup.exe
https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/client.dll
```

`CMPLX-Setup.exe` is the portable launcher. It does not embed the client; it
downloads `client.dll` from the latest release on first launch.

## Source

The launcher source is in [`launcher/`](launcher/), licensed MIT. The CMPLX
client (`client.dll`) is proprietary and is not included in the source tree.

Build instructions: [`launcher/README.md`](launcher/README.md).

## Security

The launcher injects the client into Minecraft, so SmartScreen and generic
antivirus heuristics may flag the unsigned binary. See [SECURITY.md](SECURITY.md).
