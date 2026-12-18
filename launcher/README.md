# CMPLX Launcher

Portable launcher for the CMPLX client (Minecraft Bedrock Edition, Windows x64).

This repository contains the **launcher source only**. The client (`client.dll`)
is proprietary and is not included in this source tree.

## Build

Requirements: CMake 3.20+, Visual Studio 2022 C++ workload, git.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output: `build\Release\CMPLX.exe`. The build statically links the CRT, so the
exe has no VC++ runtime dependency. CMake fetches Dear ImGui and nlohmann/json
via FetchContent on the first configure.

The launcher does **not** embed `client.dll`. On first launch it downloads:

```
https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/client.dll
```

and stages it into `LocalState\cmplx\cmplx.dll` before injection. If the network
is unavailable and no local `client.dll` exists, launch fails with an error.

## Behaviour

- Detects the installed Minecraft package (x64).
- Only supports Minecraft Bedrock 1.20.81 unless a newer client build is added.
- `Switch` installs supported game versions; `client.dll` is updated from the
  latest GitHub release before every launch (ETag check).
- On start the launcher also checks its own version against the latest release.
  If a newer one exists it downloads `CMPLX.exe`, replaces itself and restarts,
  showing a blurred backdrop with a spinner while it happens.
- VSync is the only user-facing setting; the UWP power-throttling fix is always
  applied.
- No installer, no WebView2, no .NET.

## Security / antivirus

The launcher injects a DLL into Minecraft, so generic antivirus heuristics and
SmartScreen may flag it. This source is published for transparency. The release
binary is not code-signed; SmartScreen warnings are expected until the publisher
is signed and has reputation. False-positive reports are welcome.

## License

Launcher source: MIT (see `LICENSE`).

`client.dll` and the CMPLX client are **not** covered by this license and are
not part of this source tree.

Third-party notices: `THIRD_PARTY.md`.

## Links

- Website: https://codecomplex.ru/
- Discord: https://discord.gg/hrVv4f6hjC

- Releases: https://github.com/Ne0n1xx/CMPLX-Client/releases
- Latest launcher: https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/CMPLX.exe
- Latest client: https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/client.dll
