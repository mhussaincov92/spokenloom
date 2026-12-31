# Spokenloom

**A native, NVDA-first audiobook creator for Windows.**

Spokenloom is designed to turn text into audiobooks using local speech engines and direct audio streaming. Speech audio should flow through bounded in-memory buffers into the selected encoder. Compressed-output workflows must not create an intermediate WAV file.

## Project priorities

1. NVDA and keyboard accessibility come first.
2. MP3 is the first output encoder so it can be tested easily.
3. Opus is the next planned encoder.
4. Mono/stereo, sample rate, and encoder bitrate are explicit user-controlled output settings.
5. SAPI 5 and other local speech engines are the initial providers.
6. Ollama and other compatible speech services are future optional providers.
7. The target is a lean standalone Windows executable, without a separate configuration file.

See [ROADMAP.md](ROADMAP.md) for the development plan and [docs/AUDIO_PIPELINE.md](docs/AUDIO_PIPELINE.md) for the streaming design.

## Current state

The repository currently contains the native Windows application shell, a File > Options dialog, and the first provider/encoder interface definitions.

**Audio conversion is not implemented yet.** MP3 is the first encoder milestone. The current Options dialog retains its values for the running session; conversion and persistent preferences will be connected in later work.

## Build

Requirements:

- Windows 10 or Windows 11.
- Visual Studio 2022 or Build Tools with the **Desktop development with C++** workload.
- A Windows SDK.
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
