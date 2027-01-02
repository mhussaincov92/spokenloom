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


## Ollama and OpenAI-compatible speech services

Spokenloom has a model-neutral speech provider for servers that implement the OpenAI-compatible `/v1/audio/speech` API. It uses the same bounded in-memory audio path as the built-in Windows speech providers and can feed the selected MP3 or Ogg Opus encoder. The response is decoded in memory; compressed-output workflows must not create an intermediate WAV file on disk.

### Ollama on this PC

The default local Ollama base URL is:

```text
http://127.0.0.1:11434/v1
```

When **File > Configure speech service...** opens, Spokenloom checks the Ollama listener on this PC at `127.0.0.1:11434`. If it responds, Spokenloom reads its installed model list and offers **Check service / load models**. Leave Model blank to let Spokenloom inspect up to 16 listed models and select the first model whose Ollama `/api/show` metadata explicitly advertises the `speech` capability. Voices are loaded from the same metadata; a reported `default` voice is used when appropriate. A model name by itself is never treated as proof of speech support.

Ollama's native `/api/tags` route is used to find installed models, its OpenAI-compatible `/v1/models` route supplies the provider-neutral list, and `/api/show` is used only for Ollama-specific speech capability and voice details. Spokenloom does not send Ollama-only requests to arbitrary servers.

### llama.cpp and other OpenAI-compatible TTS servers

For a llama.cpp server, Spokenloom first queries the model-aware `GET /props?model=...` endpoint. If it returns a named `voices` array, Spokenloom loads those exact names. If `/props` is unavailable (HTTP 404, 405 or 501) or returns no named voices, Spokenloom checks the selected model's `architecture.output_modalities` in `GET /v1/models`; an explicit `audio` output confirms TTS even for models that rely on their own default voice. A text-only modality list explicitly rules speech out. Missing or inconclusive metadata remains **unknown** rather than being guessed. Other HTTP/authentication and connection failures are not silently treated as missing metadata.

The provider requests WAV from the common `/v1/audio/speech` route and passes decoded audio into the same MP3/Ogg Opus pipeline. llama.cpp may produce model-specific sample rates and voice names; Spokenloom uses the WAV's audio format rather than assuming every server emits 24 kHz audio. When the model has no named voices, Spokenloom omits the `voice` property so llama.cpp can choose the model's default voice. llama.cpp ignores the OpenAI `instructions` field, so Spokenloom disables custom instructions when its TTS metadata is confirmed. Adjustable speed is model-dependent and may be rejected by models that do not support it. Model-specific llama.cpp options such as language, raw phoneme prompts, speaker-reference audio, and extra sampling controls are not exposed in this first compatible-provider layer.

Other compatible servers can be used through the common speech route even when they do not expose optional capability metadata. Their speech support stays **unknown** until the user tests the selected model and voice; Spokenloom does not infer TTS capability from `GET /v1/models` alone.

### Finding Ollama on another private-network device

The **Scan local network** button is an explicit action. It checks the active Wi-Fi/Ethernet IPv4 segment for Ollama on port 11434. On a network wider than /24, it checks only the /24 slice containing this PC. The scan is capped at 512 candidate addresses and never scans public internet addresses. Ollama must be configured to listen on the network interface for another device to find it; the default Ollama listener is usually loopback-only.

Discovered entries distinguish **Ollama on this PC** from **Ollama on private network**. A private-LAN/VPN endpoint is not automatically an internet service. Before enabling a private-network endpoint, Spokenloom explains that the book text will be sent to another device and asks for confirmation. Other devices that can reach the Ollama listener may also be able to use it, so configure the server's network binding and firewall deliberately.

### Endpoint location, HTTPS and proxy handling

Spokenloom distinguishes four endpoint scopes:

- **Loopback:** the service runs on this PC.
- **Private network:** a private IPv4 address (RFC1918), private/link-local IPv6 address, or `.local` hostname. This is a LAN/VPN endpoint, not automatically a public internet service.
- **Public IP:** an internet-routable address.
- **Unclassified hostname:** a name that Spokenloom cannot positively identify as local. It is treated as remote rather than guessed to be local.

Plain HTTP is allowed only for loopback and recognised private-network endpoints. Public IPs and unclassified hostnames require HTTPS and an API key. API keys are stored in Windows Credential Manager, not in the preferences registry. Loopback and private-network requests connect directly and bypass the system web proxy; genuinely external HTTPS requests retain normal Windows proxy routing. The endpoint-location text is shown in the dialog, and changing the URL refreshes that explanation.

The speech request sends the text being converted to the selected endpoint. With local Ollama, the speech model runs on this PC. With a private-LAN/VPN endpoint, the text goes to that other device. With a public or unclassified HTTPS endpoint, the text goes to the selected external service. Spokenloom does not contact an endpoint until the user configures and checks/enables it.

The provider requests WAV audio and decodes it in memory into the common audio pipeline. Ollama's speech API currently accepts speed=1 only and does not support custom instruction text, so those controls are disabled for a confirmed Ollama speech model. llama.cpp ignores custom instructions; its speed parameter is model-dependent, so the speed control remains available with an explicit warning. The common output settings still choose MP3 or Ogg Opus, channels, sample rate and bitrate where supported by the selected encoder.

### Generation speed measurements

Conversion completion reports elapsed time, speech/provider and PCM preparation time, encoder time, the duration of playable audio produced, and a generation-speed factor. For example, 2.0 times real time means two seconds of playable speech were generated per second of elapsed time. For remote or local out-of-process engines, the local CPU-core estimate does not include the server process.


### Speech-model capability metadata

The discovery layer keeps generic model listing separate from provider-specific speech metadata. A generic model ID alone never proves TTS support. Ollama's `/api/show` speech capability and voice fields are parsed separately. For llama.cpp, `/props?model=...` supplies predefined voices where available, while the selected model's `architecture.output_modalities` in `/v1/models` can explicitly report audio output even when there are no named voices. Missing or inconclusive metadata remains unknown. Fake-server runtime tests cover these metadata paths; live server querying and accessible configuration-dialog acceptance remain separate follow-up work.


### Discovering speech models

Open **File > Configure speech service...** and use **Check service / load models**. Spokenloom queries the configured endpoint's `/v1/models` route and presents the returned identifiers in an editable, keyboard-operable Model selector. On the Ollama default port it then queries Ollama's native `/api/show` route. On other compatible endpoints it checks llama.cpp-style `/props?model=...` metadata and, when that has no named voice list, the selected model's `/v1/models` audio output modalities. A model is labelled speech-capable only when Ollama explicitly reports the `speech` capability or llama.cpp explicitly reports named TTS voices or `audio` output. If the service provides neither, support remains unknown and manual model/voice entry stays available.

For a confirmed Ollama speech model, Spokenloom loads the reported voices and disables custom instructions and variable-speed controls because the current Ollama speech endpoint does not support those fields. For a confirmed llama.cpp model, it loads the server-reported voices when present; when no named voices are published, the Voice field can stay blank and the request omits `voice` so the model's default is used. Custom instructions are disabled because llama.cpp ignores that field; speed remains model-dependent. The discovery HTTP client has short timeouts, a 2 MiB response cap, HTTPS for remote services, loopback/private-LAN plain HTTP only, disables redirects, and uses the configured endpoint's saved or currently typed credential.
