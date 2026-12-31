# Spokenloom

**A native, NVDA-first audiobook creator for Windows.**

Spokenloom turns text into audiobooks using local speech engines and direct audio streaming. Speech audio is passed through bounded in-memory buffers into the selected encoder. Compressed-output workflows must not create an intermediate WAV file on disk.

## Current features

- Native Win32 application shell.
- SAPI 5 and Windows OneCore voice discovery.
- Provider names are shown next to discovered voices. Missing SAPI voice names fall back to the SAPI token description and then a clearly identified registration name rather than an “Unnamed SAPI voice” placeholder.
- Plain-text editor can be shown on the main screen or hidden so text is loaded through File > Open text... (user setting in Options).
- UTF-8 / UTF-16 little-endian TXT loading.
- First SAPI 5 to MP3 conversion path using Windows Media Foundation.
- Main-window progress bar with throttled screen-reader status announcements and a “Conversion complete” notification when the MP3 is finalised.
- Direct writing to the final MP3 destination; no intermediate WAV file.
- Output options for mono/stereo, sample rate, and bitrate.

**OneCore voices are currently discovered and displayed but are not yet connected to synthesis/export.** MP3 export currently uses SAPI 5 voices. The optional NaturalVoiceSAPIAdapter path can expose Narrator Natural voices as SAPI voices if the adapter is separately installed and functioning.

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

The automatic Windows workflow runs a Media Foundation MP3 runtime probe using the same encoder class as the application. It creates a real temporary MP3 with 48 kHz mono 16-bit PCM input at 128 kbps and checks the output. The probe runs on Windows Server 2025 and Windows Server 2022 hosted virtual machines; it is a runtime codec test, not merely a compiler check. See [MP3 runtime testing](docs/MP3_RUNTIME_TESTING.md) for details and local instructions.

## Audio output notes

The MP3 encoder accepts only the sample rates and bitrates it actually supports. Unsupported settings are reported; the application must not silently clamp or replace them. Mono is normally suitable for narration; stereo is available for two-channel output.

## Licensing

Third-party encoder libraries will be selected and reviewed before they are bundled. Their licences, notices, and any source/relinking obligations must be respected.


See [the accessibility checklist](docs/ACCESSIBILITY.md) for the manual NVDA regression procedure and release gate.
