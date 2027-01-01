# Spokenloom

**A native, NVDA-first audiobook creator for Windows.**

Spokenloom turns text into audiobooks using local speech engines and direct audio streaming. Speech audio is passed through bounded in-memory buffers into the selected encoder. Compressed-output workflows must not create an intermediate WAV file on disk.

## Testing

The Windows runtime probes are registered with CTest. The test strategy, current coverage, local commands, and planned stress/failure testing are documented in [docs/TESTING_STRATEGY.md](docs/TESTING_STRATEGY.md). Routine CI runs do not upload a copy of the executable.

## Current features

- Native Win32 application shell.
- SAPI 5 and Windows OneCore voice discovery and local synthesis.
- Provider names are shown next to discovered voices. Missing SAPI voice names fall back to the SAPI token description and then a clearly identified registration name rather than an “Unnamed SAPI voice” placeholder.
- The editable text area can be shown on the main screen or hidden; books can be loaded through File > Open book... in either mode.
- Local document import: TXT, legacy DOC, DOCX and EPUB use local readers; selectable-text PDF uses bundled PDFium. Scanned/image-only PDFs still need OCR, which is not included yet.
- PDF scans that contain images rather than selectable text are reported clearly; OCR is not yet included.
- A persistent default output folder in Options. When set, single conversions save automatically under the source document name; existing filenames receive a numbered suffix rather than being overwritten.
- Multi-select batch conversion for TXT, DOC, DOCX, PDF and EPUB. Files are processed one at a time, with per-file failures recorded and the remaining queue continuing.
- SAPI 5 and Windows OneCore speech to MP3 through Windows Media Foundation.
- SAPI 5 and Windows OneCore speech to Ogg Opus through statically linked libopus.
- Main-window progress bar with throttled screen-reader status announcements and a format-aware “Conversion complete” notification when the selected output is finalised.
- Direct writing to the final MP3 destination; no intermediate WAV file.
- Output format selection (MP3 or Ogg Opus), mono/stereo, supported sample rates, and editable bitrate in bits per second.
- SAPI 5 vendor/provider information where the voice registration exposes a Vendor attribute.

**Windows OneCore synthesis is now implemented but awaits fresh Windows CI and hands-on NVDA/playback acceptance.** OneCore voices are synthesized locally with Windows SpeechSynthesizer, then converted from a bounded in-memory speech stream into the same MP3 or Ogg Opus pipeline used by SAPI 5. No intermediate WAV is written to disk. The SAPI speaking-rate slider does not control OneCore voices; they use the selected Windows voice's default rate in this first integration. The optional NaturalVoiceSAPIAdapter path can expose Narrator Natural voices as SAPI voices if the adapter is separately installed and functioning.

## Microsoft voice families

Spokenloom discovers two native Windows voice catalogues:

- **SAPI 5:** classic desktop speech voices, plus additional voices registered by compatible SAPI providers.
- **Windows OneCore:** Microsoft-signed Windows voices discovered with the documented Windows.Media.SpeechSynthesis.SpeechSynthesizer.AllVoices API and synthesized locally through the same `SpeechSynthesizer` API.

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


## Book import and batch conversion

Spokenloom can import UTF-8 or UTF-16 little-endian TXT, Word 97–2003 DOC, DOCX, PDF, and EPUB locally. DOC uses Windows Structured Storage to read the Word binary streams and a bounded parser for the main text story. DOCX and EPUB use bundled local libraries, and EPUB chapters are read in the order defined by the book's spine. PDF text is extracted with a pinned PDFium engine; its DLL and upstream third-party notices are embedded in the executable and unpacked to a private temporary folder only when a PDF is opened. The importer does not send document text to a cloud service. Scanned/image-only PDFs need OCR, which is not included yet.

The PDF importer extracts selectable text. It does not yet perform OCR on scanned/image-only PDF pages. Tables, complex page layouts, footnotes, and some embedded content may not be reconstructed exactly; check the extracted text before producing an audiobook.

Set **File > Options > Default output folder** to save every conversion automatically. This path is stored in the current user's Windows registry, not in a separate configuration file. With the field blank, a single conversion uses Save As; a batch saves each result beside its source document.

Use **File > Convert multiple books...** to select several supported books. Spokenloom converts them sequentially, one at a time, using the selected installed speech voice and current output settings. A failed import or conversion is reported for that item and does not prevent later items from being attempted. Cancel stops the current item and leaves already completed output files intact.


## Conversion performance measurements

After a conversion, Spokenloom reports elapsed time, approximate SAPI generation/PCM preparation time, encoder-write time, and encoder finalisation time. It also estimates how many logical cores the Spokenloom process used on average. This is diagnostic information, not a speed promise: an external out-of-process speech engine is not included in the process CPU figure, and the SAPI/PCM category also includes stream-reading and memory-copy overhead.


## Preferences and portability

Spokenloom keeps its preferences in the current Windows user's registry rather than a separate configuration file. It remembers the output format, channel layout, sample rate, bitrate, editor-visibility choice, default output folder, and selected speech voice (when that voice remains installed). A missing or invalid stored value falls back to a safe default.

The application is distributed as a single executable, but registry preferences are tied to the Windows user profile and do not travel with the executable to another computer. This is a distinction between single-file deployment and fully portable settings; the latter remains an open packaging decision.


### PDF engine and licence notices

Spokenloom pins the PDFium Windows x64 package by release URL and SHA-256 digest during CMake configuration. Its DLL and supplied third-party licence notices are embedded as executable resources. The Help menu provides the bundled notices. PDFium is loaded only when importing a PDF; the temporary DLL copy is removed when Spokenloom exits.


## Speaking rate

The SAPI 5 speaking-rate slider is available in File > Options. Its documented range is -10 (slowest) through 0 (normal) to +10 (fastest). Speech engines vary in how much audible change each step produces. The value is remembered in the current Windows user profile and applies to SAPI 5 synthesis for both MP3 and Ogg Opus. Windows OneCore currently uses the selected Windows voice's default speaking rate.


## OpenAI-compatible speech integration (in development)

Spokenloom is adding a model-neutral speech endpoint contract. It accepts a configurable HTTPS base URL, model and voice rather than a built-in model catalogue. Plain HTTP is permitted only for a loopback local service. Requests use WAV output for local format conversion; optional speed is sent only when explicitly enabled because compatible servers do not all support it. API credentials will be stored in Windows Credential Manager, not in the preferences registry. No remote request is made unless the user explicitly enables and selects this provider.


### Configure a compatible speech service

Open **File > Configure speech service...** to enter the base URL, model, voice, optional instructions and optional speed. The current example for a local Kokoro-compatible service is:

- Base URL: `http://127.0.0.1:8880/v1`
- Model: `kokoro`
- Voice: `bf_george`

These are example values, not an embedded model or server. Start a compatible local service separately before selecting its voice in Spokenloom. For a remote endpoint, use its HTTPS URL and a provider-issued API key. The key is held in Windows Credential Manager and is not written to the ordinary preferences registry. Spokenloom sends the text being converted to whichever endpoint you select; do not use a remote service for private material unless you trust its data-handling terms.


### Generation speed measurements

Conversion completion reports elapsed time, speech/provider and PCM preparation time, encoder time, the duration of playable audio produced, and a generation-speed factor. For example, 2.0 times real time means two seconds of playable speech were generated per second of elapsed time. For remote or local out-of-process engines, the local CPU-core estimate does not include the server process.


### Speech-model capability metadata

The discovery layer keeps generic model listing separate from Ollama-specific speech metadata. A model returned by `GET /v1/models` is only a listed model; it is not automatically labelled speech-capable. Ollama's `/api/show` capability and voice fields are parsed independently. Unknown or missing capability metadata stays marked as unknown. The metadata parser has Windows runtime tests; live server querying and the accessible configuration-dialog workflow remain follow-up work.


### Discovering speech models

Open **File > Configure speech service...** and use **Check service / load models**. Spokenloom queries the configured endpoint's `/v1/models` route and presents the returned identifiers in an editable, keyboard-operable Model selector. It then attempts Ollama's native `/api/show` route for the selected model. A model is labelled speech-capable only when its metadata explicitly reports the `speech` capability. If the service does not expose Ollama metadata, support remains unknown and manual model/voice entry stays available.

For a confirmed Ollama speech model, Spokenloom loads the reported voices and disables custom instructions and variable-speed controls because the current Ollama speech endpoint does not support those fields. The default voice remains available. The discovery HTTP client has short timeouts, a 2 MiB response cap, HTTPS for remote services, loopback-only plain HTTP, and uses the configured endpoint's saved or currently typed credential.
