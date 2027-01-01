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

| Test | What it checks |
|---|---|
| `Mp3Runtime` | The installed Windows Media Foundation MP3 encoder accepts audio and writes a usable output stream. |
| `OpusRuntime` | Ogg page structure and checksums, Opus headers, packet decoding, final granule position, channel layout, and output cleanup. |
| `DocumentReaderRuntime` | TXT, DOC, DOCX, EPUB and (when PDFium is enabled) PDF import fixtures, ordering, and corrupt-file handling. |
| `DocumentReaderMutation` | Verifies each unmodified DOCX/EPUB seed first, then runs reproducible byte mutations, random malformed inputs, deep XML nesting, and encoded EPUB path-traversal rejection. |
| `PreferencesRuntime` | Persistent settings survive a registry round-trip. |
| `SapiRateRuntime` | Supported SAPI rate values are applied, read back, and used to generate in-memory audio where a voice is installed. |
| `AccessibilityRuntime` | UI Automation exposes the polite live region and progress/status properties; if live-region registration is unavailable, the MSAA name-change fallback still raises a status event. |
| `CredentialRuntime` | Endpoint credentials are stored and retrieved using Windows Credential Manager. |
| `OpenAiCompatibleRuntime` | Request validation and real HTTP calls against a local fake server, without depending on a live speech service. |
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

## Next layers to add

### 1. Document importer hardening

- Grow a permanent regression corpus from malformed ZIP, XML, DOC, EPUB and PDF cases.
- Add explicit limits tests for archive entry counts, compressed size, expanded size, individual XML entries, and deeply nested markup.
- Mutate archive headers, central-directory records, compressed payloads, XML attributes, namespace declarations, EPUB spine references, and encoded paths.
- Preserve every reproducible failure as a small named fixture and test it on every later run.
- Keep the mutation probe's unmodified DOCX and EPUB seed imports as explicit baseline regression checks.
- Add a coverage-guided fuzz target once the Windows toolchain and crash-corpus workflow are stable. A fuzz failure must print its seed and preserve the minimal reproducer; routine CI must not upload arbitrary executables or user data.

### 2. Audio and streaming soak tests

- [x] Feed 15 minutes of generated stereo PCM through each production encoder using irregular block sizes and only one reusable in-memory input buffer. The CTest timeout is 45 minutes because the MP3 and Opus phases run sequentially.
- [x] Measure process private-memory growth from before encoder startup and enforce a 64 MiB ceiling, below the full 15-minute PCM input size for both test formats.
- [x] Reject an incomplete stereo frame, then continue streaming through the same encoder successfully.
- [x] Abort each encoder after writing data and confirm its incomplete file is removed.
- [x] Create unique test directories without removing or reusing a pre-existing path, and verify cleanup on normal completion.
- Exercise multi-hour-equivalent streams and 64-bit byte accounting beyond 4 GiB using sparse or simulated sinks where possible, not large files that consume a developer's disk.
- Inject write failures, disk-full conditions, access-denied paths, cancellation during each pipeline stage, and finalisation errors.
- Independently decode/inspect complete MP3/Ogg outputs and confirm failed or cancelled outputs are removed or clearly marked incomplete.

### 3. Speech-provider failure tests

- Extend the local fake HTTP server with delayed headers, slow body delivery, disconnects, invalid JSON, malformed WAV headers, truncated PCM, oversized responses, and representative HTTP error statuses.
- Test cancellation before connection, while waiting for headers, during body streaming, and during encoder writes.
- Verify API keys never appear in status text, console output, error messages, or ordinary preferences.
- Keep all provider tests deterministic and offline; live Ollama or cloud credentials must never be required by CI.

### 4. Windows UI and accessibility tests

- Add UI Automation checks for control names, roles, values, enabled state, tab order, focus restoration, and progress/status updates.
- Keep the manual NVDA checklist as a separate release gate. Automated UI Automation cannot prove that NVDA speaks the right words at the right time.
- Repeat manual checks after dialog, menu, focus, progress, or voice-selection changes. Test keyboard-only operation and both editor visibility modes.

### 5. Platform and endurance coverage

- Keep the fast deterministic suite on Windows x64.
- Add native Windows ARM64 execution when a suitable runner is available; do not treat x64 emulation as proof of native ARM64 behaviour.
- Run longer stress/soak cases only when manually requested or on an agreed low-frequency schedule. Keep their outputs temporary and their logs small.
- Record OS version, architecture, test seed, elapsed time, and failure stage so a bug can be reproduced without retaining generated audiobooks.

## Current validation status

**Initial full Windows stress battery — passed (2027-01-01, run [53071032286](https://github.com/mhussaincov92/spokenloom/actions/runs/53071032286)):**

- Windows Server 2022 and `windows-latest`: configuration and full application/probe build passed.
- Full CTest inventory: 15/15 passed on each runner.
- `DocumentReaderMutation` and `AudioStreamingSoak`: three additional consecutive passes each on both runners.
- No artifacts were uploaded.

That successful run tested feature commit `3b82e2746397c4808d9b5dc1436bc64602137f15`.

**Accessibility follow-up — failed on all three subsequent runs:** Runs [53073872639](https://github.com/mhussaincov92/spokenloom/actions/runs/53073872639), [53074030888](https://github.com/mhussaincov92/spokenloom/actions/runs/53074030888), and [53126978472](https://github.com/mhussaincov92/spokenloom/actions/runs/53126978472) all built successfully on Windows Server 2022 and `windows-latest`, but failed the `AccessibilityRuntime` regression test (14/15 passing). The original live-region, progress, percentage text, Cancel state, and `EVENT_OBJECT_LIVEREGIONCHANGED` checks passed. Document mutation and the 15-minute MP3/Opus soak also passed their initial CTest invocation. The repeat battery was skipped because the test suite stopped at the accessibility failure.

The first fallback test tried to remove COM from a thread that had already used UI Automation. The second used a fresh worker and `CoGetContextToken`, but both hosted Windows environments reported that COM was already initialised on that worker. Neither test proved the fallback path reliably.

**Deterministic correction prepared:** The latest source introduces an optional property-service activation callback in `LiveRegionAnnouncer`. The production default still calls `CoCreateInstance`; the regression test injects `CO_E_NOTINITIALIZED` and verifies that the existing MSAA `EVENT_OBJECT_NAMECHANGE` fallback is emitted. This removes dependence on the hosted runner's COM apartment startup state. Windows validation is still required before this correction is accepted.

The validation workflow uploads no artifacts. The initial green run remains valid for its earlier source snapshot; it does not certify the latest accessibility changes. These results do not replace hands-on playback, NVDA testing, or testing against the user's actual local speech service.

## Test result rules

A test passes only when it checks the observable result, not merely that a function returned success. Encoders must produce independently inspectable audio; importers must preserve expected text and reading order; cancellation must not report success; and accessibility tests must examine actual Windows accessibility properties.

A clean test run is evidence for the scenarios it executed. It does not replace hands-on playback, NVDA testing, or testing against the user's actual local speech service.
