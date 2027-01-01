# Spokenloom Roadmap

Spokenloom is a native Windows audiobook creator designed around accessibility, local speech generation, and direct audio streaming.

This roadmap records the intended direction. It is not a promise that every planned format, provider, or feature will ship. Priorities may change as implementation and testing reveal what is reliable.

## Project principles

1. **NVDA accessibility comes first.** Every user-facing feature must be usable with a screen reader and keyboard before it is considered complete.
2. **Stream audio directly to the chosen output.** Speech audio should flow through bounded in-memory buffers into the selected encoder. Do not create an intermediate WAV file on disk.
3. **Keep the core lean.** Prefer native Windows APIs and efficient native code. Avoid unnecessary runtimes, services, installers, and dependencies.
4. **Local-first.** The initial product should work offline with speech engines already available on Windows. Network or AI providers are optional future integrations.
5. **Portable GUI application.** The target is a standalone `.exe`, with no separate configuration file. User options are exposed through the GUI, including **File > Options / Settings**.
6. **Separate speech engines from encoders.** Speech providers supply audio; encoder backends turn that audio into output files. Adding a new provider must not require rewriting the output pipeline, and adding a codec must not require rewriting the speech providers.
7. **Be honest about compatibility and licensing.** Each bundled library, codec, speech model, and service must be checked for its redistribution terms and actual platform support.

## Audio output controls: channels and sample rate

Channel layout and sample rate are first-class output settings, independent of which speech provider is selected.

- Allow the user to choose **Mono** or **Stereo** output.
- Explain the trade-off: mono is usually suitable for narration and can reduce data/bitrate needs; stereo is useful for preserving stereo sources, spatial/panned content, or deliberate two-channel output.
- When a mono source is exported as stereo, document that the default conversion duplicates the mono signal to left and right (dual mono); it does not invent spatial audio. Do not silently discard stereo channels when the user requests stereo.
- Allow a user-entered custom sample rate in Hz, in addition to useful presets.
- Explain that higher rates can preserve more high-frequency bandwidth when it exists in the source, while lower rates can reduce bandwidth/size; upsampling cannot recreate detail that was not present in the source.
- Keep the user-selected channel count and sample rate visible. Validate them against the selected encoder's real capabilities, never silently clamp or substitute values.
- If a source provider supplies a different sample rate or channel count, use an explicit, documented resampling/channel-conversion stage before encoding. Report the actual output format.
- Expose codec-specific supported rates and channel counts in the UI. Do not imply every codec supports every custom value.

### Opus-specific behaviour

- Default Opus encoder input rate: **48,000 Hz**.
- libopus encoder input rates: **8,000, 12,000, 16,000, 24,000, and 48,000 Hz** only.
- libopus accepts **one or two channels** (mono or stereo).
- Ogg Opus granule positions use a 48 kHz timebase. The OpusHead input sample-rate field is informational; it is not a promise that the compressed stream plays back at that exact rate.
- If the user enters an unsupported Opus rate (for example 32,000 Hz), Spokenloom must explain the valid values and ask for a supported choice; do not silently replace it. (A future explicit resampler option may be offered, but it must show the effective encoder input rate.)

## Accessibility remediation (2026-12-31)

The main screen has been moved into a native Win32 dialog template, rather than relying on unrelated child controls hosted directly by a normal window. The modeless dialog is processed by the Windows dialog manager so standard Tab, Shift+Tab, and mnemonic handling are available. Its speech-voice and text-editor controls have explicit dialog labels. Options now includes a setting to show or hide the main text editor; when hidden, users load source text through File > Open text....

**Validation status:** the Windows build is the automated gate. Full acceptance remains pending hands-on NVDA testing of control names, roles, values, focus order, both editor modes, menu access, and status announcements. See [docs/ACCESSIBILITY.md](docs/ACCESSIBILITY.md). Do not treat the feature as accessibility-complete until that manual check passes.

## Default output folder and batch queue (implementation tranche)

- Provide a labelled folder field and Browse control in File > Options.
- Persist all output preferences (format, channels, sample rate and bitrate), the editor-visibility toggle, default output folder, and selected voice ID in the current user's Windows registry; do not create a sidecar configuration file.
- Restore the selected voice by its registered engine and stable voice ID; if that voice is unavailable, use a safe installed-voice fallback without deleting the saved choice.
- The registry is machine/user-profile state: the current single-EXE package runs without installation, but these preferences do not travel with the EXE to another Windows profile or PC. Keep that distinction explicit while the portable-settings strategy is evaluated.
- When configured, single conversions save automatically using the source book name and avoid overwriting an existing file.
- When not configured, a single conversion uses Save As, while a batch writes beside each selected source file to avoid repeated prompts.
- Batch conversion selects multiple supported books and processes exactly one at a time through the same selected SAPI voice and encoder settings.
- A failed item is logged in the completion summary and does not block later items. Cancellation stops the active item, keeps completed files, and skips the remaining queue.
- Batch progress and per-file announcements must remain NVDA-friendly and keyboard operable.

## Conversion performance and CPU use

- Measure speech synthesis time separately from encoder time; do not assume the MP3/Opus encoder is the bottleneck.
- Keep one SAPI voice stream sequential by default. A single narration cannot safely be divided across every CPU core without changing voice-engine state, ordering, memory use, and sometimes pronunciation. Some individual engines may use multiple cores internally.
- Profile installed SAPI engines on representative short, medium, and book-length text before changing chunk sizes or adding concurrency.
- Reduce avoidable per-chunk setup and PCM copies, while keeping bounded memory, cancellation responsiveness, and accurate progress.
- Consider a bounded producer/consumer pipeline only if measurements show encoding or I/O is stalling synthesis. Preserve output ordering and never buffer an entire audiobook in memory.
- Report measured throughput (audio duration versus elapsed conversion time), speech/PCM preparation time, encoder-write/finalisation time, and process CPU use; do not promise all-core utilisation as a goal.

## Milestone 0 — Foundation and architecture

- Establish the native Windows application structure and build system.
- Choose a lean native implementation, initially targeting C++ and the Windows API.
- Define a speech-provider interface that can deliver audio incrementally.
- Define one common audio-stream contract (PCM sample format, sample rate, channel count, and bounded buffers) shared by every speech provider.
- Define a streaming encoder interface that accepts audio incrementally and writes the final container.
- Keep provider discovery separate from provider capability detection: list discovered models, but clearly identify which ones actually support speech generation.
- Use bounded buffers and 64-bit counters/file offsets throughout the pipeline.
- Represent output channel layout and sample rate as explicit settings in the common audio format contract.
- Add reusable, tested sample-rate conversion and channel-mapping stages; keep the requested output format separate from each provider's native PCM format.
- Define cancellation, error propagation, finalisation, and partial-file cleanup behaviour.
- Establish an NVDA-first accessibility checklist and automated/manual test approach (see docs/ACCESSIBILITY.md).
- Host the main controls in a native dialog template and use Windows dialog-manager navigation so screen readers receive standard labelled controls.
- Keep settings in the application GUI; do not introduce a separate configuration file.

**Acceptance criteria**
- The application can be operated using the keyboard alone.
- NVDA can identify controls, their labels, roles, values, and states in both text-editor display modes.
- The user can choose in Options whether the editor is shown; when hidden, File > Open text remains the source-loading route.
- Progress, completion, cancellation, and errors are announced accessibly.
- The architecture can connect a speech source to an encoder without writing intermediate audio to disk.

## Milestone 1 — First usable release: MP3

**Implementation status (2027-01-01):** The SAPI 5 → Windows Media Foundation MP3 path, native GUI workflow, and Windows OneCore synthesis provider are implemented. OneCore generates audio locally in bounded in-memory segments and feeds the same MP3/Opus PCM pipeline; the SAPI speaking-rate slider remains SAPI-only. The OneCore runtime probe and recent Opus granule-timing correction await a fresh Windows validation run. Actual output playback, long-book behaviour, and complete keyboard/NVDA operation still require hands-on acceptance on Windows. Narrator Natural voices may be exposed through SAPI when the relevant adapter is installed.

MP3 is the first encoder because it is widely supported and easy for users to test.

- Discover and select installed SAPI 5 and Windows OneCore voices; both native providers feed the common MP3/Opus output pipeline.
- Accept pasted text and import TXT, DOCX, and EPUB using bundled local parsers.
- Import Word 97–2003 DOC using Windows Structured Storage and a bounded local reader for the main text story; no registered Windows Search IFilter is required.
- PDF selectable-text extraction uses a pinned PDFium Windows x64 package. Embed its DLL and complete third-party notices in the single executable; extract the engine into a private temporary folder only while PDF import is active. Scanned/image-only PDF OCR remains future work.
- For PDF, extract selectable text in page order. Scanned/image-only PDFs require a future optional local OCR stage.
- Select an output path and create an MP3 file, or use the configured default output folder to save automatically with a safe, non-overwriting filename.
- Stream speech audio through bounded memory buffers directly into the MP3 encoder.
- Offer convenient MP3 bitrate/quality presets plus custom encoder values wherever the MP3 encoder supports them.
- Expose mono/stereo output and a user-entered sample rate in Hz, subject to the actual MP3 encoder's supported combinations.
- Do not silently raise, lower, or otherwise change a user's selected bitrate. Reject only values the selected encoder cannot represent, and explain the actual technical limit.
- Report progress, allow cancellation, and handle disk-full or encoder failures safely.
- Preserve useful metadata where practical.

**Important:** No temporary WAV file is to be created as a conversion stage. The MP3 file is the output written during synthesis.

**Acceptance tests**
- Generate and play a short MP3 using common Windows players.
- Generate longer books without accumulating the entire audio stream in RAM.
- Confirm that no intermediate WAV is written.
- Test cancellation, encoder errors, disk-full conditions, and recovery from failed output.
- Test large-file accounting and file offsets beyond 4 GiB. Do not use 32-bit byte counters.
- Verify the complete workflow with NVDA.

## Milestone 2 — Opus

**Implementation status (2027-01-01):** The Ogg Opus streaming encoder, custom bitrate path, mono/stereo handling, and runtime probe are implemented. Run [#148](https://github.com/mhussaincov92/spokenloom/actions/runs/53128467130) passed the existing Opus runtime test and bundled libopus tests on both Windows runners. A new test-only `libopusfile` path has been added to open and decode complete generated Ogg Opus files; it awaits fresh Windows CI validation. Common-player acceptance, longer-output and large-file checks, failure/cancellation injection, and hands-on NVDA acceptance remain open.

Ogg Opus is the second encoder, using an Ogg container (commonly with the `.opus` extension).

- Stream incoming audio into libopus and the Ogg muxing layer.
- Provide convenient presets and a custom Opus bitrate field, including unusually low or high values within the encoder's actual supported range.
- Provide an explicit mono/stereo selector; default to mono for speech-oriented output, while allowing stereo.
- Default to a 48,000 Hz Opus encoder input rate and allow custom entry, validating against libopus's supported input rates of 8,000, 12,000, 16,000, 24,000, or 48,000 Hz.
- Explain that Opus uses a 48 kHz Ogg granule-position timebase even when the encoder input rate is lower.
- Pass the requested bitrate through unchanged; do not silently substitute a preferred value. Explain likely quality consequences without blocking the user's choice.
- Finalise Ogg pages and stream metadata correctly on successful completion.
- Keep the same speech-provider interface and bounded-buffer design used by MP3.

**Acceptance tests**
- Validate generated files with independent Opus tools and common players.
- Test long-running output and files larger than 4 GiB where supported by the filesystem and test environment.
- Confirm cancellation and error handling do not leave a misleadingly valid-looking finished file.
- Complete NVDA and keyboard testing.

## Milestone 3 — More encoders and containers

Expand format support through independent encoder modules. Candidate formats, subject to feasibility and licensing review:

- **Lossy:** AAC, Vorbis, WMA.
- **Lossless:** FLAC, ALAC, WavPack.
- **Uncompressed:** WAV PCM (including common integer and floating-point sample formats).
- **Containers:** Ogg variants, M4A, M4B, and other practical audiobook containers.

Ogg is a container, not a codec: it may carry codecs such as Opus, Vorbis, or FLAC. M4B should be a properly muxed audiobook file with chapter metadata, not merely an M4A file renamed.

Provide codec-specific presets and custom bitrate/quality controls wherever the underlying encoder supports them. The user controls the quality/size trade-off, including deliberately extreme settings. Enforce only real codec/API constraints; never silently clamp or replace a requested value.

Prioritise formats that can be encoded incrementally and finalised without a temporary audio file. Do not bundle a format merely to increase a checklist count: reliability, accessibility, legal redistribution, and executable size matter more.

## Milestone 4 — Audiobook workflow

DSpeech-inspired ideas are product inspiration only; Spokenloom will keep its own NVDA-first layout and implementation.

- **Multi-voice narration and character dialogue:** let users assign installed voices to named speakers, insert speaker changes through accessible menu commands, and restore the previous voice/settings after a dialogue segment.
- **Chapter and section output:** split at headings, explicit chapter markers, or user-selected duration targets; name and number files consistently; preserve chapter titles and audiobook metadata; add M4B chapter packaging when a reliable muxer is available.
- **Expressive speech controls:** expose rate, pitch, and volume only where the selected engine supports them; allow pauses, emphasis, and spelling-out through accessible controls or a simple tag editor.
- **Pronunciation and text preparation:** add a user-editable pronunciation dictionary, abbreviations, find/replace, and optional cleanup for hard line breaks, page numbers, repeated blank lines, and headers/footers. Never silently rewrite the source.
- **Navigation and recovery:** clipboard capture, recent documents, bookmarks, last reading/conversion position, and safe resume/recovery for long books.
- **Batch and command-line conversion:** add later, with clear error reporting and documented non-interactive options.
- **SRT/subtitle-synchronised narration and video dubbing:** keep as a later specialist workflow after chapter timing and multi-voice support are reliable.
- Speech recognition, automatic translation, and AI-generated dialogue are optional experiments, not dependencies for the local audiobook workflow.

- Improve long-document handling and text navigation.
- Add chapter and section management.
- Support chapter titles and audiobook metadata.
- Add sensible silence/pause handling where supported.
- Allow users to resume or recover a project safely where practical.
- Keep progress meaningful for long books and make status announcements screen-reader friendly.
- Add broader document formats only when they can be handled reliably and accessibly. TXT/DOCX/EPUB use bundled local readers; legacy DOC uses a native Structured Storage reader; PDF uses the embedded PDFium text engine; scanned-PDF OCR remains future work.
- Add sequential batch conversion for multiple books, with accessible queue progress, per-file success/failure reporting, and cancellation that preserves completed files.
- Add a labelled default output folder in Options. When it is set, use source filenames and numbered suffixes instead of repeatedly prompting for Save As.

## Milestone 5 — Speech controls and additional local engines

- Improve SAPI 5 voice discovery and configuration.
- Investigate Windows' newer local speech APIs as an additional provider.
- Add other local/offline speech engines through separate adapters when they offer a stable, redistributable integration.
- Expose voice, rate, pitch, and volume controls only where the selected engine supports them.
- Make engine-specific capabilities clear rather than showing controls that do nothing.

## Milestone 6 — Future AI and model-based voices (not part of the initial release)

AI voices are a future extension, not a dependency for the first usable version. The core application and its MP3/Opus pipeline must work without Ollama, downloaded models, accounts, or internet access.

### Potential Ollama integration

Implement an optional Ollama/OpenAI-compatible speech provider. Ollama is the model host and speech service: it exposes installed models and generates speech audio. Spokenloom remains responsible for document handling, chunking, progress, cancellation, and encoding the returned audio into the user's chosen output format.

- Detect the configured Ollama server (default local endpoint `http://localhost:11434`) and test connectivity.
- Query `/v1/models` and display every model ID exposed by the server.
- For Ollama, enrich the model list using `/api/show` capability information. Label models that advertise `speech` as speech-capable and show their available voices. Keep non-speech or unverified models visible but clearly marked; do not imply that every installed model can generate speech.
- Use the OpenAI-compatible `/v1/audio/speech` endpoint for supported models.
- Request `response_format: pcm` and consume the streamed 16-bit little-endian, mono, 24 kHz PCM bytes directly into Spokenloom's common audio-stream interface and selected encoder. Do not request or stage a WAV file.
- Support model and voice selection. Detect unsupported request fields and report server/model errors clearly rather than silently ignoring settings.
- Treat generic OpenAI-compatible servers as capability-based integrations: `/v1/models` discovery alone does not prove that a server implements `/v1/audio/speech` or supports a particular model/voice. Probe and label capabilities before offering conversion.

Potential investigation areas:

- Discover the local Ollama service, enumerate every model exposed by `/v1/models`, and identify speech-capable models through model capability metadata where available.
- Explore Phonon and LFM3-Audio, along with future compatible speech models.
- Discover available voices and model capabilities where the server exposes them.
- Split long books into sensible text chunks while preserving paragraph and sentence boundaries.
- Request streamed raw PCM (`response_format: pcm`) and pass each returned PCM segment directly into the selected encoder.
- Handle model start-up delays, connection loss, server errors, cancellation, and incomplete streams.
- Clearly show whether audio is being generated locally or sent to a separately configured server.
- Keep any network connection optional and user-configured; never expose a local model server to the public internet by default.

The current Ollama speech API documents a 4,096-character input limit per request and `wav` or `pcm` response formats. PCM is documented as 16-bit little-endian, mono, 24 kHz. Use raw PCM for the direct-encoder path. Split longer books at sensible paragraph and sentence boundaries while preserving exact source text. Do not assume that every model, Ollama version, or OpenAI-compatible server exposes identical capabilities; detect and test them.

### Other compatible providers

Investigate an optional generic OpenAI-compatible speech-provider interface for local servers and, only with explicit user configuration, remote services. Compatibility must be verified endpoint by endpoint; an API being described as OpenAI-compatible does not guarantee that it implements audio speech generation or streaming.

### AI integration rules

- Do not make AI a requirement for ordinary audiobook creation.
- Do not silently rewrite, summarise, or omit source text. The default task is faithful narration.
- Make model downloads and their storage locations explicit; do not bundle multi-gigabyte models in the application executable.
- Explain privacy and network use before sending text to a remote server.
- Check each model's licence and usage restrictions independently.
- Keep provider code separate from the core application and encoder modules.

## Milestone 7 — Packaging, portability, and release quality

- Produce a portable standalone executable for each supported Windows architecture.
- Prioritise native ARM64 and x64 Windows builds.
- Bundle required codec components where licensing permits; avoid requiring users to install a separate FFmpeg executable or codec pack.
- Keep the application free of a separate configuration file.
- Review executable size, startup time, memory use, and CPU use.
- Include third-party notices and required licence/source or relinking materials for bundled components.
- Test clean-machine startup, upgrade behaviour, output compatibility, and NVDA accessibility before release.

## Testing infrastructure and reliability hardening

**Status (2027-01-01):** Run [#163](https://github.com/mhussaincov92/spokenloom/actions/runs/53148643069) passed the complete 15-test inventory and three-repeat document/audio stress stage on both Windows runners. The deterministic MSAA fallback, exact-50,000 ZIP acceptance, 50,001 rejection, 128 MiB + 1 XML early rejection, independent MP3 decoding, and main-dialog UIA checks passed. The Options and Speech Service dialogs also passed UIA name/role and Tab-order checks; the API-key field was identified as a password by both UIA and native `ES_PASSWORD` style. The audio soak reports 15 minutes per encoder, confirms abort cleanup, and remains well below the 64 MiB private-memory-growth ceiling. Manual NVDA and external Opus-player acceptance remain open.

- [x] Register the existing Windows runtime probes with CTest so local and CI runs use one test inventory.
- [x] Add a deterministic document-import mutation probe covering verified-valid DOCX/EPUB seeds, 500 byte-mutation cases, 250 random malformed inputs, 768-level XML nesting, encoded EPUB path traversal, exact-50,000/over-50,000 ZIP-entry boundaries, and 128 MiB + 1 XML-entry metadata rejection (all cases passed on both runners in run #154 and all three mutation repeats).
- [x] Add an opt-in 15-minute-per-encoder audio streaming soak for the production MP3 and Ogg Opus encoders, using bounded irregular PCM blocks, mandatory private-memory samples before startup/during streaming/around finalisation, a 64 MiB growth ceiling, invalid-frame rejection, and abort cleanup (all checks and corrected 15-minute reporting passed on both Windows runners and all three repeats in run #154).
- [x] Keep long mutation/soak tests out of quick PR checks; expose them through an explicit manual workflow input.
- [x] Stop automatic builds on ordinary branch pushes and on every commit pushed to a pull request.
- [x] Remove routine executable artifact uploads; CI test executables remain on temporary runners.
- [x] Compile and execute the full 15-test inventory on Windows Server 2022 and `windows-latest`; both runners passed all tests and each stress probe passed its normal run plus three repeat passes (run [53140988614](https://github.com/mhussaincov92/spokenloom/actions/runs/53140988614)).
- [x] Validate the deterministic MSAA fallback regression on both Windows runners; the test injects a property-service activation failure and verifies the MSAA name-change event (run [53140988614](https://github.com/mhussaincov92/spokenloom/actions/runs/53140988614)).
- [x] Validate acceptance of exactly 50,000 ZIP entries, rejection of 50,001 entries, and early rejection of a 128 MiB + 1 XML entry on both runners (run [53141861871](https://github.com/mhussaincov92/spokenloom/actions/runs/53141861871)).
- [x] Confirm the 15-minute-per-encoder soak, abort cleanup, 64 MiB memory ceiling, and deterministic MSAA fallback on both runners, including three stress repeats (run [53141861871](https://github.com/mhussaincov92/spokenloom/actions/runs/53141861871)).
- [x] Validate independent MP3 decoding on both Windows runners: all three generated MP3 variants (48 kHz mono, 44.1 kHz stereo, 32 kHz mono) decoded through the Windows Media Foundation Source Reader to 16-bit PCM with the expected format, plausible duration, end-of-stream and non-silent content (run [53143395859](https://github.com/mhussaincov92/spokenloom/actions/runs/53143395859)).
- [ ] Expand document-importer limits and malformed-format regression fixtures, including total expanded-size boundaries and malformed ZIP central-directory fields.
- [ ] Add longer synthetic MP3/Opus streaming tests, cancellation/failure injection, output validation, and bounded-memory checks.
- [ ] Extend fake speech-service tests for timeouts, slow/truncated responses, malformed audio, and cancellation.
- [ ] Add Windows UI Automation checks for the main window, dialogs, keyboard order, and progress controls; retain NVDA manual testing as a separate release gate.
- [ ] Add native Windows ARM64 test execution when a suitable runner is available.

## Cross-cutting quality gates

These apply to every milestone:

- NVDA-first operation and complete keyboard access.
- No unlabeled controls, inaccessible custom widgets, or mouse-only workflows.
- The main-window accessibility structure and both editor modes pass the manual NVDA regression checklist.
- Bounded-memory streaming; never buffer an entire audiobook in RAM.
- User-selected encoder bitrates and quality settings are honoured exactly when the selected codec permits them; genuine technical limits are explained, never silently hidden.
- User-selected mono/stereo layout and sample rate are honoured when supported; any required sample-rate/channel conversion is visible, and unsupported values are explained rather than silently changed.
- No intermediate WAV on disk in compressed-output workflows.
- 64-bit file-size accounting and large-output tests.
- Reliable cancellation, error reporting, and output finalisation.
- No silent data loss or falsely reported success.
- Offline operation remains available for the core features.
- Dependencies and model licences are reviewed before bundling or distribution.

## Reference projects and technical reading

- [Opus encoder API](https://opus-codec.org/docs/opus_api-1.6/group__opus__encoder.html) — supported encoder input rates and one/two-channel input.
- [Ogg Opus RFC 7845](https://www.rfc-editor.org/rfc/rfc7845) — Ogg Opus header sample-rate field and 48 kHz granule-position timebase.

These are references for investigation, not dependencies and not code to copy:

- [Ollama Speech for NVDA](https://github.com/OnjLouis/ollamaSpeech) — a useful reference for model/voice discovery, language filtering, streaming, speech controls, cancellation, recovery, and NVDA-aware interaction. Its add-on is GPL-2.0-or-later; do not copy or incorporate its code without a deliberate licence review.
- [Ollama speech generation documentation](https://docs.ollama.com/capabilities/speech) — local speech models and streamed audio generation.
- [Ollama OpenAI-compatible speech API](https://docs.ollama.com/api/audio-speech) — request/response behaviour, including raw PCM.
- [Ollama audio capabilities](https://docs.ollama.com/capabilities/audio) — audio input and transcription capabilities.

---

**Current implementation priority:** Complete hands-on Milestone 0/1 acceptance (especially keyboard-only operation, NVDA announcements, real SAPI playback, and long-book behaviour), then close Milestone 2 Opus acceptance with separate-tool/common-player checks and failure/large-output tests. The MP3 and Ogg Opus production paths are implemented; avoid adding more codecs until these existing paths are properly accepted. AI/model-based voices remain explicitly optional future work.


## Speaking-rate control

- Add a labelled SAPI speaking-rate slider to File > Options using the documented -10 to +10 SAPI rate scale, with 0 as the normal setting.
- Persist the selected rate with the rest of the Windows user preferences.
- Pass the value through both MP3 and Opus conversion pipelines and apply it with `ISpVoice::SetRate` before synthesis.
- The effective speech rate is voice/engine dependent; do not promise a particular words-per-minute multiplier.
- Keep the provider-neutral API speed control separate. OpenAI-compatible services use a speed multiplier only when their selected speech model declares support for it.


## OpenAI-compatible speech provider

- Add a configurable OpenAI-compatible `POST /audio/speech` provider with user-supplied base URL, model and voice; do not hard-code a model list.
- Use HTTPS for remote services and permit plain HTTP only for loopback local servers.
- Store API keys in Windows Credential Manager, scoped to the configured endpoint, never in the ordinary preferences registry.
- Request WAV output so Spokenloom can resample to the selected MP3/Opus PCM format with the Windows Media Foundation audio converter.
- Treat the speed field as optional and capability-dependent. Do not send it unless enabled for that service.
- Keep local servers such as Kokoro-compatible endpoints usable without cloud credentials.
- Test request encoding, URL security, chunk splitting, cancellation, HTTP failures, WAV decoding/resampling, and the complete MP3/Opus paths against a local fake server.


- Provide a native, keyboard-accessible File > Configure speech service... dialog with labelled endpoint, model, voice, instructions, optional speed and password-key fields; keep API keys in Windows Credential Manager rather than the ordinary registry.
- Show an enabled compatible endpoint as a selectable speech voice and use the same generic MP3/Opus encoder pipeline for both SAPI and compatible providers.
- Require replacement credentials before allowing an enabled remote provider to lose its saved API key; allow loopback local services to run without a key.


- Measure generated playable-audio duration at the PCM sink and report a generation-speed factor alongside elapsed, provider/PCM, encoder and CPU measurements. Keep external speech-server CPU time distinct from Spokenloom's process CPU.
- Benchmark local SAPI, compatible local Kokoro and remote compatible endpoints separately using the same text, voice and output settings before making generation-speed claims.


## Speech model discovery foundation

- [x] Add a separate parser for the OpenAI-compatible `/v1/models` list. Model IDs are discoverable without claiming that they support speech.
- [x] Add an Ollama-specific `/api/show` metadata parser for `capabilities` and `voices`; retain an explicit unknown state when capability metadata is missing.
- [x] Test speech-capable, non-speech and incomplete metadata fixtures on Windows.
- [x] Query model lists and selected-model metadata from the configured service with bounded response size, short timeouts, URL validation and endpoint-scoped credentials.
- [x] Add an accessible Check service action and editable model/voice selectors to the configuration dialog.
- [x] For confirmed Ollama speech models, show available voices and disable unsupported instructions and variable-speed controls; reject a model explicitly marked non-speech.
- [ ] Add additional provider-specific discovery adapters only when their metadata contracts are documented and testable.


**Main-dialog accessibility probe (2027-01-01):** Run [#161](https://github.com/mhussaincov92/spokenloom/actions/runs/53146610336) passed the real `IDD_MAIN_CONTENT` UIA test on both Windows runners. It checks names, roles, keyboard focus, visible-editor Tab order and hidden-editor skipping. It also caught and verified the fix for the progress bar inheriting the changing percentage as its accessible name. This is not a substitute for manual NVDA testing.

**Progress-bar accessibility correction (2027-01-01):** Initial UIA testing exposed that the main progress bar inherited the dynamic `0% complete` text as its accessible name. The resource now places “Conversion progress:” immediately before the bar and the percentage after it. Run #161 verified on both Windows runners that changing the percentage to 75% does not rename the progress bar. Manual NVDA acceptance remains open.


**Options and Speech Service dialog accessibility tests (2027-01-01):** Run #163 passed both production dialog templates on Windows Server 2022 and `windows-latest`. UIA names/roles and keyboard Tab sequences passed; the API-key edit was identified as a password by both UIA `IsPassword` and the native `ES_PASSWORD` style. The probe never saves settings, enters credentials or contacts a service.
