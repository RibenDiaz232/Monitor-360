# `CavernCli` Licensing & Redistribution Notice

## Scope

This `CavernCli/` directory contains the C# / .NET 8 companion command-line bridge
(`Program.cs` and `CavernCli.csproj`) built to interoperate with **Cavern 2.1**
(`Cavern.dll` and `Cavern.Format.dll`).

It is **NOT** covered by the root MIT License.

## Governing License: Cavern Source-Available Non-Commercial License

- **Upstream Author & Copyright Holder:** Bence Sgánetz (**VoidXH / VoidX**)
- **Official Repository:** https://github.com/VoidXH/Cavern
- **Condition:** Strictly **Non-Commercial Use Only** (no commercial distribution,
  no paid licensing, and no monetization or advertising).

The full terms of Cavern's custom non-commercial license are maintained upstream
in the official VoidXH/Cavern repository (`LICENSE.md`). Anyone building, running,
or distributing `CavernCli` or using it with `Cavern.dll` / `Cavern.Format.dll`
must comply with all terms of VoidXH's license.

## Architectural Process Boundary & Legal Safeguards

1. **No Redistribution of Cavern Binaries:** `Cavern.dll` and `Cavern.Format.dll`
   are **not** included in this repository or in Monitor 360 distribution bundles.
   Users obtain those assemblies directly from the official Cavern / Cavernize
   distribution and place them next to `CavernCli.exe` on their own machine.
2. **Process Isolation:** Monitor 360 executes `CavernCli.exe` strictly as a
   standalone external child process communicating via standard output binary
   pipes (`--pipe` C715 and `--pipe-objects` COBJ). `Monitor360.exe` never links
   against `Cavern.dll` directly.
3. **GPL Isolation Rule:** Never link or package `Cavern.dll` / `Cavern.Format.dll`
   together with GPL-licensed binaries (such as `--enable-gpl` FFmpeg builds) in
   a single distribution archive. Any precompiled release package that also uses
   FFmpeg must strictly use an **LGPL** build of FFmpeg (without `--enable-gpl`).
