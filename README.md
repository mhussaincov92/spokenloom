# Spokenloom

**A native, NVDA-first audiobook creator for Windows.**

Spokenloom turns text into audiobooks using local speech engines and direct audio streaming. Speech audio is passed through bounded in-memory buffers into the selected encoder. Compressed-output workflows must not create an intermediate WAV file on disk.

## Current features

- Native Win32 application shell.
- SAPI 5 and Windows OneCore voice discovery.
- Provider names are shown next to discovered voices. Missing SAPI voice names fall back to the SAPI token description and then a clearly identified registration name rather than an “Unnamed SAPI voice” placeholder.
- Plain-text editor can be shown on the main screen or hidden so text is loaded through File > Open text... (user setting in Options).
- UTF-8 / UTF-16 little-endian TXT loading.
- SAPI 5 to MP3 conversion through Windows Media Foundation.
- SAPI 5 to Ogg Opus conversion through statically linked libopus.
- Main-window progress bar with throttled screen-reader status announcements and a format-aware “Conversion complete” notification when the selected output is finalised.
- Direct writing to the final MP3 destination; no intermediate WAV file.
- Output format selection (MP3 or Ogg Opus), mono/stereo, supported sample rates, and editable bitrate in bits per second.
- SAPI 5 vendor/provider information where the voice registration exposes a Vendor attribute.

**OneCore voices are currently discovered and displayed but are not yet connected to synthesis/export.** Both MP3 and Ogg Opus export currently use SAPI 5 voices. The optional NaturalVoiceSAPIAdapter path can expose Narrator Natural voices as SAPI voices if the adapter is separately installed and functioning.

## Microsoft voice families

Spokenloom discovers two native Windows voice catalogues:

- **SAPI 5:** classic desktop speech voices, plus additional voices registered by compatible SAPI providers.
- **Windows OneCore:** Microsoft-signed Windows voices discovered with the documented Windows.Media.SpeechSynthesis.SpeechSynthesizer.AllVoices API.

These are separate Windows speech systems, so a voice may appear in one catalogue and not the other.

### Narrator Natural voices

Windows 11 Narrator Natural voices are not exposed by Microsoft's documented OneCore SpeechSynthesizer API for ordinary third-party applications. Spokenloom does not extract Windows voice decryption keys or use undocumented Narrator internals.

An optional third-party project, [NaturalVoiceSAPIAdapter](https://github.com/gexgd0419/NaturalVoiceSAPIAdapter), can register Narrator Natural voices as SAPI 5 voices. If it is installed and working, Spokenloom's SAPI 5 voice discovery should list those voices like other SAPI providers. The adapter describes its local Narrator voice access as an unsupported workaround that may stop working after Windows updates. It is not bundled or required by Spokenloom.

## Build

Requirements:

- Windows 10 or Windows 11.
- Visual Studio 2022 or Build Tools with the **Desktop development with C++** workload.
- A Windows SDK with C++/WinRT headers.
- CMake 3.24 or newer.

Open a Developer PowerShell for Visual Studio and run:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

The executable is produced at:

```text
build\Release\Spokenloom.exe
```

The first CI build targets Windows x64. Native ARM64 packaging is planned separately.

## Accessibility

Spokenloom's main controls live in a native Windows dialog template inside the application window. This gives Windows and screen readers standard dialog navigation and label relationships. The Options window is also a native dialog. The app uses ordinary Win32 combo boxes, edit fields, buttons, menus, and static text rather than custom-drawn widgets. This is a starting point, not a substitute for testing with NVDA.

Every completed feature must be checked for:

- Keyboard-only operation.
- Correct control names, roles, values, and states in NVDA.
- Predictable Tab and Shift+Tab order from the speech-voice selector through the visible controls.
- Explicit labels for the speech voice selector and text editor.
- Both editor display modes are operable without relying on the mouse.
- Announcements for progress, completion, cancellation, and errors.
- No mouse-only actions.

## Windows runtime validation

The automatic Windows workflow runs the same MP3 and Ogg Opus encoder classes used by the application. The MP3 probe covers multiple sample rates, channel layouts, bitrate acceptance, and rejection of a non-standard bitrate. The Opus probe checks mono/stereo output, irregular PCM input blocks, Opus headers, Ogg checksums, final granule positions, invalid settings, and partial-file cleanup. These are runtime codec tests on Windows Server 2025 and Windows Server 2022 hosted virtual machines, not merely compiler checks. Manual testing with installed SAPI 5 engines and NVDA is still required.

## Audio output notes

MP3 accepts only combinations exposed by the installed Windows encoder; Opus supports editable bitrates from 500 to 512000 bps and its five valid encoder input rates. Unsupported settings are reported; Spokenloom never silently clamps or replaces them. Mono is normally suitable for narration; stereo is available for two-channel output.

## Licensing

libopus v1.6 is built statically into the application from its upstream source. Its BSD-3-Clause licence and notices must accompany redistributed builds. Other third-party encoder libraries will be selected and reviewed before they are bundled. Their licences, notices, and any source/relinking obligations must be respected.


See [the accessibility checklist](docs/ACCESSIBILITY.md) for the manual NVDA regression procedure and release gate.
