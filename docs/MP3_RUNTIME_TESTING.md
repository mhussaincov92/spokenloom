# Media Foundation MP3 runtime testing

A compiler pass is not proof that Windows will accept the selected codec media types. The Windows CI workflow therefore runs `SpokenloomMp3RuntimeProbe.exe` on a real hosted Windows virtual machine.

## What the probe tests

The probe uses the same `Mp3Encoder` class that the GUI application uses. It exercises this exact baseline configuration:

- MP3 output
- 48,000 samples per second
- Mono
- Signed 16-bit PCM input
- 128,000 bits per second

It supplies a short in-memory silence block, finalises the MP3, checks that the output file is non-empty, and removes the temporary test file. It does not create an intermediate WAV file.

The probe also enumerates the installed MP3 Media Foundation Transform (MFT), inspects its available output/input types, and checks the PCM media type variants. This makes a failure useful: it distinguishes an unavailable encoder, an unsupported output type, and an incompatible PCM input type.

## Why output types are enumerated

The Windows MP3 encoder can reject a hand-constructed `MPEGLAYER3WAVEFORMAT` even when the visible sample rate, channel count, bitrate and codec-data length appear correct. The probe reproduced this on Windows Server 2025:

- The hand-constructed output type was rejected with `MF_E_INVALIDMEDIATYPE`.
- The encoder's own enumerated 48 kHz mono 128 kbps output type was accepted.
- The PCM input type created from `WAVEFORMATEX` was accepted.

The production encoder therefore asks Media Foundation for its available MP3 output media types and passes the exact matching type to the sink writer unchanged. It does not rebuild the MP3 codec-specific data itself.

## Running locally on Windows

After building Spokenloom with CMake and Visual Studio, run:

```powershell
.\build\Release\SpokenloomMp3RuntimeProbe.exe
```

Exit code 0 means the actual Spokenloom MP3 encoder created a non-empty MP3 file. A non-zero exit code means the runtime test failed; preserve the complete console output because it includes HRESULTs and the installed transform's available media types.

## CI coverage

The workflow tests the MP3 runtime path on:

- `windows-latest` (the hosted Windows Server 2025 image at the time this test was added).
- `windows-2022`.

These are hosted Windows virtual machines running the real Windows Media Foundation stack, not emulated codec implementations. They provide repeatable API/codec regression coverage. They cannot replace a final test on the user's own Windows installation, which may have different optional components or system policy.
