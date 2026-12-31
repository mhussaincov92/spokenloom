# Spokenloom

**A native, NVDA-first audiobook creator for Windows.**

Spokenloom is designed to turn text into audiobooks using local speech engines and direct audio streaming. Speech audio should flow through bounded in-memory buffers into the selected encoder. Compressed-output workflows must not create an intermediate WAV file on disk.

## Project priorities

1. NVDA and keyboard accessibility come first.
2. MP3 is the first output encoder so it can be tested easily.
3. Opus is the next planned encoder.
4. Mono/stereo, sample rate, and encoder bitrate are explicit user-controlled output settings.
5. SAPI 5 and Windows OneCore voices are supported speech-engine families.
6. Narrator Natural voices may be available through an optional third-party SAPI adapter, if that adapter is installed and working.
7. Ollama and other compatible speech services are future optional providers.
8. The target is a lean standalone Windows executable, without a separate configuration file.

## Microsoft voice families

Spokenloom discovers two native Windows voice catalogues:

- **SAPI 5:** classic desktop speech voices, plus any additional voices registered by compatible SAPI providers.
- **Windows OneCore:** Microsoft-signed Windows voices discovered with the documented Windows.Media.SpeechSynthesis.SpeechSynthesizer.AllVoices API.

These are separate Windows speech systems, so a voice may appear in one catalogue and not the other.

### Narrator Natural voices

Windows 11 Narrator Natural voices are not exposed by Microsoft's documented OneCore SpeechSynthesizer API for ordinary third-party applications. Spokenloom does not extract Windows voice decryption keys or use undocumented Narrator internals.

An optional third-party project, [NaturalVoiceSAPIAdapter](https://github.com/gexgd0419/NaturalVoiceSAPIAdapter), can register Narrator Natural voices as SAPI 5 voices. If it is installed and working, Spokenloom's SAPI 5 voice discovery should list those voices like other SAPI providers. The adapter describes its local Narrator voice access as an unsupported workaround that may stop working after Windows updates. It is not bundled or required by Spokenloom.

## Current state

The repository contains the native Windows application shell, a File > Options dialog, and initial voice discovery for SAPI 5 and Windows OneCore. The main window lists voices by their provider.

**Audio conversion is not implemented yet.** MP3 is the first encoder milestone. Voice discovery does not yet mean every listed voice can be selected for audiobook generation.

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

The application uses standard Win32 menus, dialog controls, edit fields, and buttons rather than custom-drawn widgets. This is the starting point for NVDA support, not a substitute for testing with NVDA.

Every completed feature must be checked for:

- Keyboard-only operation.
- Correct control names, roles, values, and states in NVDA.
- Predictable Tab and Shift+Tab order.
- Announcements for progress, completion, cancellation, and errors.
- No mouse-only actions.

## Licensing

Third-party encoder libraries will be selected and reviewed before they are bundled. Their licences, notices, and any source/relinking obligations must be respected. The application will not bundle a codec merely to increase the format count.
