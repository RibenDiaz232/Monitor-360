# Monitor 360 (Spatial Audio Monitoring Workstation)

<p align="center">
  <img src="assets/logo.jpg" alt="Monitor 360 Logo" width="140"/>
</p>

<p align="center">
  <strong>Native Windows C++17 / Direct2D Spatial &amp; Multichannel Audio Monitoring Workstation</strong><br/>
  Created by <a href="https://github.com/RibenDiaz232">RibénDíaz232</a> · Version <code>1.0.0</code>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Version-1.0.0-00c896" alt="Version 1.0.0"/>
  <img src="https://img.shields.io/badge/Core_License-MIT-blue" alt="Core MIT License"/>
  <img src="https://img.shields.io/badge/CavernCli-Non--Commercial-orange" alt="CavernCli Non-Commercial"/>
  <img src="https://img.shields.io/badge/Platform-Windows_10%2F11_x64-informational" alt="Windows 10/11"/>
</p>

> **Zero Third-Party Binaries & Headers Policy:** This repository contains **only Monitor 360's original source code and documentation**. No third-party binaries or headers (`FFmpeg`, `Cavern.dll`, `Cavern.Format.dll`, `openjoc_capi.dll`, `openjoc.h`, `yt-dlp.exe`) are hosted or redistributed here. See [External Dependencies Setup](#external-dependencies-setup-user-installed) below.

---

## Overview

**Monitor 360** is a native Windows desktop application developed under a VibeCode-driven architecture built in **C++17** and hardware-accelerated **Direct2D / DirectWrite** (with an isolated `.NET 8` companion bridge, `CavernCli`, for Cavern integration). It is designed for critical headphone inspection, multichannel verification, real-time object visualization, and high-resolution video export without requiring a physical home theater speaker rig.

<p align="center">
  <img src="assets/1.png" alt="Monitor 360 Interface"/>
</p>

### Key Capabilities
- **Hot-Switchable Output Paths:**
  - Windows native spatial engine via `ISpatialAudioClient` (Dolby Access / Windows Sonic: 11 dynamic objects + static LFE in 7.1.4 bus mode, or **15+ simultaneous native 3D dynamic objects + LFE** in ADM BWF and Cavern 3D object modes up to the active device limit, with automatic static 7.1.4 bed fallback).
  - Direct **WASAPI 7.1** multichannel output (8 discrete channels).
  - Internal **360° Binaural** engine (Woodworth fractional cubic-delay ITD, head shadow, Blauert front/back/height biquad filters, Schroeder early reflections/reverb, smoothed `-180°` to `+180°` head yaw, Trapezoid ITU vs. Square room geometry).
  - **Raw Pass-Through** mode for direct channel verification.
- **Supported Spatial & Multichannel Sources:**
  - Standard PCM & lossless files up to **7.1.4 (12 discrete channels)** (`WAV`, `FLAC`, etc.).
  - **Dolby Atmos ADM BWF** masters (`RIFF` / `RF64` zero-cache disk streaming supporting Cubase timecodes & OpenJOC ISO-8601 durations, mid-ceiling `Ltm`/`Rtm`, per-track activity meters).
  - **Dolby Digital Plus E-AC-3 JOC** (`.m4a` / `.eac3` via process-isolated **Cavern 2.1** or dynamically loaded **OpenJOC**).
  - **Eclipsa Audio (IAMF)** channel-based beds & **1OA / 2OA / 3OA Ambisonics**.
  - **YouTube Multichannel Streams** (format querying & adaptive disk cache via `yt-dlp`, including `773` IAMF, `328` E-AC-3, `251` Opus).
- **Interactive 3D Visualizer & Studio Telemetry:**
  - Mouse-interactive 3D perspective Room (drag to orbit, scroll to zoom), rectangular listening-room proportions, 18-point motion trails, height color coding, and Cubase-style loudness-reactive aura.
  - Real-time rotating **360° Top Radar** and adaptive vertical/horizontal **dB Peak-Hold Meters** with independent per-bus **Mute / Solo** (`L, R, C, LFE, Ls, Rs, Lrs, Rrs, Ltf, Rtf, Ltr, Rtr`).
  - Integrated album art viewer and synchronized `.lrc` / embedded lyrics display.
- **480p – 2160p (UHD 4K) Video Exporter:**
  - Supports **16:9** and **9:16** aspect ratios (`480p`, `720p`, `1080p`, `1440p`, `2160p 4K` at `30/60 FPS`) via hardware/CPU **FFmpeg** or native **Windows Media Foundation (WMF)**.
    <p align="center">
      <img src="assets/2.png" alt="Monitor 360 Screenshot 1" height="300">
      &nbsp;&nbsp;&nbsp;
      <img src="assets/3.png" alt="Monitor 360 Screenshot 2" height="300">
    </p>
  - Direct **OpenJOC 7.1.4 → Binaural / 5.1 / Original** clean audio pipeline, with hybrid mode combining **Cavern 3D object telemetry** and **OpenJOC audio output**.
- **Bilingual Live UI (ES / EN)** with Windows Common Controls v6, full DPI/font support (Latin, Korean, Japanese), portable `Monitor360.ini` settings, and `.m360c`/`.m360o` cache manager.

---

## Split Licensing & Legal Architecture

Monitor 360 enforces strict licensing separation across directories and process boundaries:

| Component / Path | License | Notes |
|---|---|---|
| C++17 core (`main.cpp`, original `*.h` headers excluding `openjoc.h`, `Monitor360.rc`, `Monitor360.ico`, `docs/`) | **MIT License** ([`LICENSE`](LICENSE)) | Original Monitor 360 source code by RibénDíaz232. |
| Companion CLI (`CavernCli/Program.cs`, `CavernCli.csproj`) | **Cavern Non-Commercial** ([`CavernCli/LICENSE.md`](CavernCli/LICENSE.md)) | Process-isolated stdout bridge (`--pipe`, `--pipe-objects`) to Bence Sgánetz's VoidXH/Cavern. **Strictly non-commercial, no ads.** |
| OpenJOC C ABI header (`openjoc.h`, required only when compiling from source) | **Apache License 2.0** | **NOT included in this repo.** Obtain directly from [chyinan/OpenJOC](https://github.com/chyinan/OpenJOC/) under Apache-2.0. |
| Third-party binaries (`av*.dll`, `openjoc_capi.dll`, `Cavern*.dll`, `yt-dlp.exe`, `ffmpeg.exe`) | Upstream Licenses | **NOT included.** See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). |

---

## External Dependencies Setup (User-Installed)

Monitor 360 splits external dependencies into two clear groups: **system tools/runtimes that work directly from Windows `PATH`** (no need to duplicate them if you already have them configured) and **two optional GitHub spatial decoders** placed inside the application folder.

### A. Tools Resolved via Windows `PATH` (or Placed Beside `Monitor360.exe`)

If you already have **FFmpeg**, **MSYS2 UCRT64**, **yt-dlp**, and **.NET 8** added to your Windows System `PATH` environment variables—for example:

```text
C:\ffmpeg\bin
C:\ytdlp\
C:\msys64\ucrt64\bin
C:\Program Files\dotnet\
```

**you do NOT need to copy those files into the Monitor 360 folder**; Windows resolves them automatically. Otherwise, install/place them manually:

1. **FFmpeg Shared Libraries (`LGPL` build recommended — Required to run `Monitor360.exe`):**
   - Download Windows x64 **shared LGPL** builds (no `--enable-gpl`) from [ffmpeg.org](https://ffmpeg.org/download.html) (or compatible LGPL-only UCRT64/BtbN shared LGPL packages).
   - Either add their `bin\` folder (e.g. `C:\ffmpeg\bin` / `C:\msys64\ucrt64\bin`) to Windows `PATH`, or place `avcodec-*.dll`, `avformat-*.dll`, `avutil-*.dll`, `swresample-*.dll` (and optionally `ffmpeg.exe` for FFmpeg MP4 video export) in the same folder as `Monitor360.exe`.
   - *Why LGPL?* Avoiding `--enable-gpl` keeps Monitor 360 compatible with every component in the ecosystem (following the approach of `openjoc-mpv`).

2. **yt-dlp (`yt-dlp.exe` — Optional, YouTube multichannel import):**
   - Download `yt-dlp.exe` from [yt-dlp/yt-dlp releases](https://github.com/yt-dlp/yt-dlp/releases) (Unlicense).
   - Either keep its folder in Windows `PATH` (e.g. `C:\ytdlp\`) or place `yt-dlp.exe` next to `Monitor360.exe`.

3. **.NET 8 Desktop Runtime (`x64` — Optional, required only for `CavernCli`):**
   - Install from [.NET 8 Download](https://dotnet.microsoft.com/en-us/download/dotnet/8.0); typically registered automatically in `C:\Program Files\dotnet\`.

### B. Spatial Decoders Downloaded from GitHub (Placed Locally)

Unlike CLI/system runtimes, these two optional E-AC-3 JOC decoders are downloaded directly from GitHub and placed in Monitor 360's folders:

4. **OpenJOC (`openjoc_capi.dll` — Optional, recommended for lossless/binaural JOC & 5.1 export):**
   - Download or build `openjoc_capi.dll` from [chyinan/OpenJOC](https://github.com/chyinan/OpenJOC/) (Apache-2.0, uses University of York **SADIE II HRTF** presets).
   - Place `openjoc_capi.dll` next to `Monitor360.exe`. If omitted, Monitor 360 disables the OpenJOC selector automatically.

5. **Cavern 2.1 (`Cavern.dll` & `Cavern.Format.dll` — Optional, non-commercial 3D objects & 7.1.4 JOC):**
   - Obtain `Cavern.dll` and `Cavern.Format.dll` from [VoidXH/Cavern](https://github.com/VoidXH/Cavern) (Bence Sgánetz — Custom Non-Commercial License).
   - Place `Cavern.dll` and `Cavern.Format.dll` inside the `CavernCli\` subfolder alongside `CavernCli.exe`.

---

## Building from Source (MSYS2 UCRT64 / GCC)

Make sure MSYS2 `UCRT64` is installed with `mingw-w64-ucrt-x86_64-gcc` and `mingw-w64-ucrt-x86_64-ffmpeg` (and `.NET 8 SDK` if building `CavernCli`).

> **Note for compiling from source:** Download the upstream C ABI header `openjoc.h` (Apache-2.0) from [chyinan/OpenJOC](https://github.com/chyinan/OpenJOC/) and place it in the repository root before invoking `g++`.

```bash
# Inside MSYS2 UCRT64 terminal:
windres --use-temp-file Monitor360.rc -O coff -o Monitor360_res.o
g++ -std=c++17 -O2 -Wall -Wextra -mwindows main.cpp Monitor360_res.o -o Monitor360.exe \
  -lavformat -lavcodec -lswresample -lavutil -lole32 -lcomctl32 -lcomdlg32 \
  -lgdi32 -luser32 -lshell32 -ld2d1 -ldwrite

# Build C# companion CLI (optional, produces CavernCli/bin/Release/net8.0/...):
dotnet build CavernCli/CavernCli.csproj -c Release
```

Or run `build.bat` from Windows CMD (adjust `MSYS2_BIN` if needed).

---

## Credits, Standards & Disclaimer

Full license texts, upstream links, **University of York SADIE II HRTF** attribution, and implemented public standards (**ITU-R BS.2076**, **ITU-R BS.2051**, **EBU Tech 3364**, **ETSI TS 103 420**, **AOMedia IAMF**) are documented in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

**Disclaimer:** Monitor 360 is an independent monitoring and acoustic inspection tool. It is **not** affiliated with, endorsed by, or certified by Dolby Laboratories, Google LLC, the Alliance for Open Media, Microsoft Corporation, or Steinberg Media Technologies GmbH.
