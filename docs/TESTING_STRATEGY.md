# Spokenloom testing and stress strategy

Testing is a product feature of the development process. A successful compile is not evidence that a long audiobook, a malformed document, a failed network request, or a screen-reader workflow is safe.

## CI and storage policy

- Ordinary commits pushed to a branch do not start a build.
- The Windows workflow runs when a pull request is opened, reopened, or marked ready for review. It does not run again for every commit pushed to that pull request.
- Once this workflow version is available on the repository's default branch, a maintainer can start a fresh run with **Actions → Windows tests → Run workflow** when a completed batch needs verification.
- The manual workflow offers **Run long stress tests**. Leave it off for the quicker functional suite; turn it on to include document mutation and the 15-minute-per-encoder audio soak.
- Until then, this feature branch has no manually dispatched validation run; opening/reopening a PR is the available automatic validation trigger.
- The workflow builds and tests on temporary GitHub-hosted Windows runners. It does not upload the Spokenloom executable or generated audio files.
- Tests create unique temporary directories, never reuse or delete a pre-existing path, and remove their own files when finished. They must never overwrite user documents or save test outputs in the repository.

The manual workflow is deliberate: verify a meaningful batch, not every intermediate edit. Fast PR checks exclude tests labelled `stress` or `soak`; those run only when explicitly requested.

## Current automated test inventory

CTest is the common entry point for local and CI runs.

The independent Opus file-reader dependency (`libogg` plus `libopusfile`) is pinned to upstream commits and built only for the `SpokenloomOpusRuntimeProbe`. HTTP support, examples and documentation are disabled. Neither library is linked into the Spokenloom application executable.

| Test | What it checks |
|---|---|
| `Mp3Runtime` | The installed Windows Media Foundation MP3 encoder accepts audio and writes a usable output stream. |
| `OpusRuntime` | Ogg page structure and checksums, Opus headers, packet decoding and final granule position, plus complete-file opening and decoding through test-only `libopusfile`. Checks input-rate metadata, mono/stereo layout, 48 kHz decoded duration, non-silent audio, and output cleanup. |
| `DocumentReaderRuntime` | TXT, DOC, DOCX, EPUB and (when PDFium is enabled) PDF import fixtures, ordering, and corrupt-file handling. |
| `DocumentReaderMutation` | Verifies each unmodified DOCX/EPUB seed first, then runs reproducible byte mutations, random malformed inputs, deep XML nesting, and encoded EPUB path-traversal rejection. |
| `PreferencesRuntime` | Persistent settings survive a registry round-trip. |
| `SapiRateRuntime` | Supported SAPI rate values are applied, read back, and used to generate in-memory audio where a voice is installed. |
| `OneCoreRuntime` | Keeps the discovery WinRT apartment alive while the probe copies and releases the cached agile `VoiceInformation` object, then uses it on a worker thread to synthesize a short sample without re-enumerating `AllVoices`; converts the bounded in-memory stream to 24 kHz mono PCM and verifies non-silent audio. Also checks that missing native voice metadata fails clearly. Skips only when no OneCore voice is installed on that runner. |
| `AccessibilityRuntime` | UI Automation exposes the polite live region and progress/status properties; if live-region registration is unavailable, the MSAA name-change fallback still raises a status event. |
| `CredentialRuntime` | Endpoint credentials are stored and retrieved using Windows Credential Manager. |
| `OpenAiCompatibleRuntime` | Request validation and real HTTP calls against local fake servers; OpenAI-compatible model-list parsing; Ollama `/api/tags` and `/api/show` metadata; llama.cpp `/props?model=...` named-voice discovery and selected-model `/v1/models` audio output modalities, including fallback when `/props` returns 404; optional default-voice request construction; loopback/private/public/unclassified endpoint policy; API-key enforcement for speech generation and all remote discovery requests; normal and unknown-length streamed RIFF/WAVE fixtures; malformed-header and empty-decoded-audio rejection; redirect rejection; direct-versus-proxy route selection. It does not scan a real LAN or contact live Ollama/llama.cpp servers. |
| `AudioStreamingSoak` (opt-in) | Streams 15 minutes through each production encoder using changing PCM block sizes; requires private-memory samples before startup, during streaming, and around finalisation, with a 64 MiB ceiling below either complete PCM input stream; fails rather than skipping the memory check if sampling is unavailable; checks incomplete stereo-frame rejection, final output creation, and abort cleanup. Uses temporary MP3/Ogg files and does not stage WAV. |

Run the normal suite after configuring and building:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release -LE "stress|soak" --output-on-failure
```

Opt in to the long-running mutation and audio soak tests:

```powershell
cmake -S . -B build -A x64 -DSPOKENLOOM_ENABLE_LONG_STRESS_TESTS=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Run only the document-reader quick tests:

```powershell
ctest --test-dir build -C Release -R DocumentReader --output-on-failure
```

## Manual Ollama, llama.cpp and private-network acceptance

The deterministic runtime probe does not perform a live subnet sweep. Before accepting the discovery workflow, test it on a Windows machine with a real Ollama installation and, separately, a second device on a private network.

1. Start Ollama on the same PC and confirm the dialog detects `127.0.0.1:11434` without a manual URL entry. Confirm the request goes directly to loopback.
2. Leave Model blank. Confirm the app lists installed models, inspects Ollama `/api/show` metadata, and selects a model only when the `speech` capability is explicitly reported. Confirm a non-speech model is not silently enabled.
3. Configure a llama.cpp server with a supported TTS model. Confirm `GET /props?model=...` returns its voice list, Spokenloom loads those exact names, and a model with no explicit voice metadata remains capability-unknown. Confirm llama.cpp's ignored instructions control is disabled and model-specific speed is explained.
4. Select a discovered voice and generate a short MP3, then an Ogg Opus file, against both Ollama and llama.cpp. Play both outputs and check duration, speech content, sample-rate conversion, and finalisation.
5. Configure Ollama on a second private-network device to listen on its LAN interface. Use **Scan local network**. Confirm the other device appears as a private-network server and is not labelled as this PC.
5. Confirm selecting that server explains that book text will be sent to another device and that Save requires explicit confirmation. Check that a refused confirmation leaves the provider disabled.
6. Confirm the scan checks only the current private Wi-Fi/Ethernet IPv4 segment, is cancellable, and does not probe a public address range. Test the maximum candidate cap on a wider subnet.
7. Confirm local/private endpoints bypass the Windows web proxy. Confirm public IPs and unclassified hostnames reject plain HTTP, require HTTPS and an API key for model-list discovery, capability metadata and speech generation, and use the normal Windows proxy route for external HTTPS.
8. Test unavailable servers, empty model lists, missing `/api/show` metadata, malformed responses, wrong API keys, server shutdown during synthesis, cancellation, and long multi-chunk text. Confirm errors are understandable and no partial output is presented as complete.

Record the Windows build, server binding, host scope, selected model/voice, output format, playback result and NVDA observations. A fake-server runtime test is useful but does not replace this real integration pass.

## Next layers to add

### 1. Document importer hardening

- Grow a permanent regression corpus from malformed ZIP, XML, DOC, EPUB and PDF cases.
- [x] Validate document-importer boundaries on both Windows runners: exactly 50,000 ZIP entries accepted; 50,001 rejected; XML entry declared as 128 MiB + 1 rejected before extraction (run #154, including all three mutation repeats).
- [ ] Follow with compressed archive and total-expanded-size boundary tests plus malformed central-directory field mutations.
- Mutate archive headers, central-directory records, compressed payloads, XML attributes, namespace declarations, EPUB spine references, and encoded paths.
- Preserve every reproducible failure as a small named fixture and test it on every later run.
- Keep the mutation probe's unmodified DOCX and EPUB seed imports as explicit baseline regression checks.
- Add a coverage-guided fuzz target once the Windows toolchain and crash-corpus workflow are stable. A fuzz failure must print its seed and preserve the minimal reproducer; routine CI must not upload arbitrary executables or user data.

### 2. Audio and streaming soak tests

- [x] Feed 15 minutes of generated stereo PCM through each production encoder using irregular block sizes and only one reusable in-memory input buffer. The CTest timeout is 45 minutes because the MP3 and Opus phases run sequentially. Run #149 confirms the console reports 15 minutes for each encoder.
- [x] Measure process private-memory growth from before encoder startup and enforce a 64 MiB ceiling, below the full 15-minute PCM input size for both test formats.
- [x] Reject an incomplete stereo frame, then continue streaming through the same encoder successfully.
- [x] Abort each encoder after writing data and confirm its incomplete file is removed.
- [x] Create unique test directories without removing or reusing a pre-existing path, and verify cleanup on normal completion.
- Exercise multi-hour-equivalent streams and 64-bit byte accounting beyond 4 GiB using sparse or simulated sinks where possible, not large files that consume a developer's disk.
- Inject write failures, disk-full conditions, access-denied paths, cancellation during each pipeline stage, and finalisation errors.
- [x] Independently decode the three generated MP3 variants (48 kHz mono, 44.1 kHz stereo, 32 kHz mono) through the Windows Media Foundation Source Reader. Validate 16-bit PCM subtype/bit depth, sample rate, channel count, plausible duration, end-of-stream and non-silent content (run #155 on both Windows runners).
- [ ] Validate the complete-file `libopusfile` reader path on both Windows runners, including mono/stereo formats, input-rate metadata, exact 48 kHz decoded duration, EOF and non-silent content. This dependency is test-only and is not linked into Spokenloom.exe.
- [ ] Confirm the first Ogg Opus audio page starts at the decoded packet duration, while the EOS granule alone includes the pre-skip offset and trims the padded final packet.
- [ ] Confirm generated files in common Windows players and confirm failed or cancelled outputs are removed or clearly marked incomplete.
- [x] Validate the real-main-dialog accessibility probe on both Windows runners: UIA names/roles/focusability, visible Tab order, hidden-editor Tab skipping, and progress-bar name stability when percentage changes (run #161). The test instantiates the production dialog resource without launching the full app.
- [x] Validate the production Options and Speech Service dialog UIA names/roles and Tab sequences on both Windows runners. The API-key editor is identified as a password by both UIA `IsPassword` and native `ES_PASSWORD` style (run #163).
- [ ] Perform the manual NVDA review in `docs/ACCESSIBILITY.md`; automated UIA checks do not validate speech output or the screen-reader user's experience.

### 3. Speech-provider failure tests

- Extend the local fake HTTP server with delayed headers, slow body delivery, disconnects, invalid JSON, truncated PCM, oversized responses, and representative HTTP error statuses.
- [x] Validate normal WAV decoding, reject non-RIFF/WAVE HTTP responses, and reject WAV containers that decode to no PCM samples (run #185).
- [x] Validate unknown-length streamed WAV headers (`0xFFFFFFFF` RIFF/data sizes) through the Windows Media Foundation decoder (run #187).
- [x] Verify llama.cpp `/props` HTTP 404 falls back to `/v1/models` output modalities for the selected model; connection/authentication failures are not treated as a missing route (run #189).
- Test cancellation before connection, while waiting for headers, during body streaming, and during encoder writes.
- Verify API keys never appear in status text, console output, error messages, or ordinary preferences.
- Keep all provider tests deterministic and offline; live Ollama or cloud credentials must never be required by CI.

### 4. Windows UI and accessibility tests

- Add UI Automation checks for control names, roles, values, enabled state, tab order, focus restoration, and progress/status updates.
- Keep the manual NVDA checklist as a separate release gate. Automated UI Automation cannot prove that NVDA speaks the right words at the right time.
- Repeat manual checks after dialog, menu, focus, progress, or voice-selection changes. Test keyboard-only operation and both editor visibility modes.
- [ ] With a llama.cpp TTS model that has audio output but no named voices, use NVDA to verify the discovery announcement explains that Voice may stay blank for the model default; generate a short sample and verify the default speaker is used. Also confirm that models publishing named voices still expose the complete keyboard-operable Voice list.

### 5. Platform and endurance coverage

- Keep the fast deterministic suite on Windows x64.
- Add native Windows ARM64 execution when a suitable runner is available; do not treat x64 emulation as proof of native ARM64 behaviour.
- Run longer stress/soak cases only when manually requested or on an agreed low-frequency schedule. Keep their outputs temporary and their logs small.
- Record OS version, architecture, test seed, elapsed time, and failure stage so a bug can be reproduced without retaining generated audiobooks.

## Current validation status

**Latest Windows validation — passed (2027-01-02, run [53221809825](https://github.com/mhussaincov92/spokenloom/actions/runs/53221809825), commit `a7c64660c13ad9495b4f52b15b25f9e8416624e1`):**

- Windows x64 application and runtime-probe build passed.
- Full non-stress CTest suite: **14/14 passed**, including `OneCoreRuntime`, `AccessibilityRuntime`, `CredentialRuntime`, and `OpenAiCompatibleRuntime`.
- The llama.cpp discovery fallback passed when the fake server returned HTTP 404 for `/props?model=...`; Spokenloom then queried `/v1/models` and correctly identified audio output for the selected model.
- The fallback only treats HTTP 404, 405 and 501 as an unavailable `/props` route. Connection failures and other HTTP statuses, including authentication failures, are not silently treated as missing metadata.
- The OpenAI-compatible runtime suite also retained passing coverage for remote-discovery API-key enforcement; explicit text-only versus audio-capable model metadata; named voices and model-default voice omission; and normal, malformed, empty and unknown-length streamed WAV responses.
- `OneCoreRuntime` passed and generated/validated non-silent speech audio.
- Standalone Windows Server 2022 MP3, Ogg Opus and document-reader jobs all passed.
- The optional full runtime/stress step was skipped by the workflow. CI used local fake HTTP servers; it did not contact live Ollama/llama.cpp services. Manual NVDA acceptance remains outstanding.

**Previous Windows validation — passed (2027-01-02, run [53220860147](https://github.com/mhussaincov92/spokenloom/actions/runs/53220860147), commit `fa3abd0035ca923234a98ef2ed08102515917546`):** 14/14 CTest tests passed, including the streamed-WAV and llama.cpp output-modality/default-voice tests, before the additional `/props` HTTP 404 fallback.

**Earlier OneCore failure — run [53219165034](https://github.com/mhussaincov92/spokenloom/actions/runs/53219165034), 2027-01-01:** The first cached-voice attempt still crashed because the probe had already uninitialised its discovery WinRT apartment before copying the `VoiceInformation` object. The probe now keeps that apartment alive for the entire object lifetime; the correction passed in runs #185, #187 and #189.

**Opus validation:** The Opus pre-skip correction that keeps pre-skip out of intermediate page granule positions and applies it only to the final EOS position passed in run #185; all Opus decode, padding, API, encode and extension tests passed.
The OneCore probe skips only when the runner exposes no installed OneCore voices. When a voice is present, synthesis failures or invalid/ silent PCM output fail the test.

**Latest previously validated Windows battery — passed (2027-01-01, run [53148643069](https://github.com/mhussaincov92/spokenloom/actions/runs/53148643069)):**

- Windows Server 2022 and `windows-latest`: configuration and full application/probe build passed.
- Full CTest inventory: **15/15 passed on each runner**, including the main, Options and Speech Service dialog UIA checks, MP3 Source Reader decode and deterministic live-region fallback.
- The Options and Speech Service dialog control names/roles and full Tab sequences passed; the API-key editor reported UIA `IsPassword = true` and used native `ES_PASSWORD` style on both runners.
- `DocumentReaderMutation` and `AudioStreamingSoak`: three additional consecutive passes each on both runners.
- The importer accepted exactly 50,000 ZIP entries, rejected 50,001, and rejected an XML entry declared as 128 MiB + 1 byte before extraction; all checks passed in the normal mutation run and all three repeats.
- The real `IDD_MAIN_CONTENT` dialog exposed the expected names and roles for the voice selector, editor, Create/Cancel buttons, progress label/bar, percentage and status text. The test confirmed the progress bar retained “Conversion progress:” when percentage text changed to 75%.
- The visible-editor Tab cycle and hidden-editor Tab skipping both passed.
- The MP3 runtime probe independently decoded 48 kHz mono, 44.1 kHz stereo and 32 kHz mono output to 16-bit PCM, checking format, plausible duration, EOF and non-silent samples.
- The soak reported 15 minutes per encoder, verified abort cleanup and stayed below the 64 MiB private-memory-growth ceiling.
- No artifacts were uploaded.

The deterministic live-region fallback injects `CO_E_NOTINITIALIZED` at property-service activation and verifies the real MSAA `EVENT_OBJECT_NAMECHANGE` event. It passed on both runners in runs #148, #154, #155 and #161.

Run #163 validated the production Options and Speech Service dialogs on both Windows runners. The API-key editor is marked as a password by UIA and the native window style. The tests only instantiate dialog templates; they do not save settings, enter real credentials or contact a service.

The validation used a temporary draft PR and disposable validation branches; it was not merged into `main`. The workflow uploads no artifacts. Results certify the tested Windows x64 runners only. They do not certify native ARM64 behaviour, playback in every common player, hands-on NVDA operation, or the user's actual local speech service.

## Test result rules

A test passes only when it checks the observable result, not merely that a function returned success. Encoders must produce independently inspectable audio; importers must preserve expected text and reading order; cancellation must not report success; and accessibility tests must examine actual Windows accessibility properties.

A clean test run is evidence for the scenarios it executed. It does not replace hands-on playback, NVDA testing, or testing against the user's actual local speech service.


### Main-dialog accessibility findings and follow-up

- First real-resource run [#157](https://github.com/mhussaincov92/spokenloom/actions/runs/53145161046) compiled and launched the production main-dialog template on both runners. It confirmed the visible Tab order and hidden-editor skipping, and confirmed button, label, status and percentage exposure. Its initial name assertions failed because the voice/editor labels include their visible colon characters and because the progress bar was incorrectly named “0% complete”.
- The main resource now places the descriptive “Conversion progress:” static label immediately before the progress bar and the percentage after it. Run #161 passed on both runners and confirmed that changing the percentage to 75% does not rename the bar.
- The Windows UIA probe reported the progress control's `IsKeyboardFocusable` property as true on both runners, although it is not in the dialog's Tab-stop sequence; the probe checks both properties separately.
- Manual NVDA testing remains necessary. UIA property assertions cannot confirm pronunciation, announcement timing, browse/focus mode experience, or actual speech output.
