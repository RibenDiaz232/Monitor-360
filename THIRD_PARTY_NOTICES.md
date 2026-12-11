# Third-Party Notices & Attributions

Monitor 360 is an independent, non-certified acoustic monitoring and spatial
visualization workstation created by **RibénDíaz232**
([https://github.com/RibenDiaz232](https://github.com/RibenDiaz232)).

Monitor 360 **does not redistribute third-party binaries** inside its source
repository or release packages. External codecs, decoders, and runtimes listed
below must be obtained directly from their respective official upstream sources
and remain subject to their own licenses.

---

## 1. External Runtime Components & Decoders

### OpenJOC
- **Role in Monitor 360:** Optional clean-room E-AC-3 JOC decoder loaded
  dynamically at runtime via `LoadLibraryW` (`openjoc_capi.dll`, compiled against
  OpenJOC's C ABI v1.7 header `openjoc.h`) for 7.1.4 spatial audio decoding and
  high-fidelity binaural / 5.1 export. Neither `openjoc_capi.dll` nor `openjoc.h`
  is redistributed in this repository; both remain under Apache-2.0 upstream.
- **Repository:** https://github.com/chyinan/OpenJOC/
- **License:** **Apache License 2.0**

### SADIE II HRTF Database (University of York)
- **Role in Monitor 360:** High-resolution spherical binaural HRTF impulse
  datasets utilized inside OpenJOC's binaural rendering profiles when OpenJOC
  is enabled by the user.
- **Project & Attribution:** Audio Lab, Department of Electronic Engineering,
  **University of York** — *SADIE II Database*
  ([https://www.york.ac.uk/sadie-project/](https://www.york.ac.uk/sadie-project/))
- **Note:** Retains University of York / SADIE II attribution terms as integrated
  upstream in OpenJOC.

### Cavern / Cavernize (VoidX)
- **Role in Monitor 360:** Optional external `.NET` spatial decoder invoked as
  an isolated child process via `CavernCli.exe` (`CavernCli/Program.cs`), which
  links against `Cavern.dll` and `Cavern.Format.dll` to extract 3D object audio
  and trajectories (`--pipe-objects`) or 7.1.4 bed+object renders (`--pipe`).
- **Author & Repository:** Bence Sgánetz (**VoidXH**) —
  https://github.com/VoidXH/Cavern
- **License:** **Cavern Custom Source-Available Non-Commercial License**
  (see `CavernCli/LICENSE.md`). Commercial use and advertising are prohibited.
  Never bundle `Cavern.dll` inside a GPL binary or alongside GPL FFmpeg builds.

### FFmpeg
- **Role in Monitor 360:** Demuxing, container probing, standard PCM/lossless/IAMF
  decoding (`libavformat`, `libavcodec`, `libswresample`, `libavutil`), and
  hardware-accelerated MP4 video muxing/encoding (`ffmpeg.exe`).
- **Website:** https://ffmpeg.org/
- **License:** **LGPL v2.1+** (recommended) or GPL v2+, depending on build flags.
- **Distribution Guidance:** If you ever assemble a self-contained binary build
  or release archive, compile/link FFmpeg strictly in its **LGPL variant
  (without `--enable-gpl`)**, matching the strategy of `openjoc-mpv`, so that
  no GPL viral conflict exists with Cavern or MIT components.

### yt-dlp
- **Role in Monitor 360:** Optional external command-line utility invoked asynchronously
  to inspect and fetch YouTube multichannel audio streams (e.g., IAMF `773`,
  E-AC-3 `328`, Opus `251`).
- **Repository:** https://github.com/yt-dlp/yt-dlp
- **License:** **The Unlicense** (public domain)

### Microsoft Windows Platform APIs
- **Role in Monitor 360:** Native audio output (`WASAPI`, `MMCSS`,
  `ISpatialAudioClient` / Dolby Access / Windows Sonic), GPU-accelerated 2D/3D
  projection UI (`Direct2D`, `DirectWrite`, `Direct3D 11`), Common Controls v6,
  and Windows Media Foundation (`WMF`) MP4 export.
- **Provider:** Microsoft Corporation — Windows SDK system DLLs already present
  on Windows 10 / Windows 11.

---

## 2. Public Technical Specifications Implemented / Referenced

Monitor 360's internal ADM BWF parser, Ambisonics renderer, ITU BS.2051 downmix
matrices, and E-AC-3 OAMD bitstream reader implement publicly available
international broadcast and spatial audio standards:

1. **ITU-R BS.2076** — *Audio Definition Model (ADM)*: XML schema (`axml`) and
   channel assignment (`chna`) parsing for RIFF / RF64 ADM BWF masters.
2. **ITU-R BS.2051** — *Advanced sound system for programme production*: Loudspeakers
   layouts (`5.1`, `5.1.2`, `5.1.4`, `7.1`, `7.1.2`, `7.1.4`) and constant-power
   spatial downmix matrices.
3. **EBU Tech 3364** — *Audio Definition Model (ADM) / BW64 specification*: RF64
   64-bit wave chunk structures (`ds64`, `axml`, `chna`) used in zero-cache
   streaming.
4. **ETSI TS 103 420** — *Backwards-compatible object audio carriage using Enhanced
   AC-3 (E-AC-3 JOC)*: EMDF (`0x5838`) & OAMD (`payloadId == 11`) bitstream
   object metadata telemetry (`joc_oamd_reader.h`).
5. **AOMedia IAMF** — *Immersive Audio Model and Formats (Eclipsa Audio)*:
   `AVStreamGroup` separation (`IAMF_AUDIO_ELEMENT` vs `IAMF_MIX_PRESENTATION`),
   binary box inspection (`iamf`, `iacb`), and 1OA/2OA/3OA ACN Ambisonics to
   7.1.4 projection (`iamf_ambisonics_714.h`).

---

## 3. Trademark Disclaimer

*Dolby*, *Dolby Atmos*, *Dolby Digital Plus*, *Eclipsa Audio*, *Windows*,
*Windows Sonic*, and *Cubase* are trademarks or registered trademarks of their
respective owners. Monitor 360 is an independent acoustic inspection and
monitoring utility with no affiliation, endorsement, or certification from
Dolby Laboratories, Google LLC, the Alliance for Open Media, Microsoft
Corporation, or Steinberg Media Technologies GmbH.
