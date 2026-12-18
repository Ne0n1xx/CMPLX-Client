# Security / antivirus

CMPLX is a game client launcher. It injects `client.dll` into Minecraft, which
is behavior that generic antivirus heuristics (and SmartScreen) often classify
as suspicious. That does not mean the binary is malware, but unsigned injectors
are routinely flagged.

- The launcher source is public: [`launcher/`](launcher/), MIT.
- `client.dll` is proprietary and is not part of the source tree.
- The release binary is not code-signed. SmartScreen warnings are expected
  until the publisher is signed and has reputation.
- Do not disable antivirus globally. If you want to run an unsigned build,
  verify the SHA-256 against the release page and use "More info -> Run anyway".

False-positive reports are welcome. Include the file hash, the release tag and
a link to this repository.

## Latest files

```
https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/CMPLX-Setup.exe
https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/client.dll
```
