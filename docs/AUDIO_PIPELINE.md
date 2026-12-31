# Spokenloom audio pipeline

## Purpose

Speech providers and output encoders are independent parts of Spokenloom. Every provider supplies PCM audio to a common pipeline; the pipeline converts that audio to the user's requested output format and sends it to an encoder.

```text
Text/document
    |
    v
Speech provider (SAPI 5, future Ollama, ...)
    |
    v
Provider-native PCM stream
    |
    v
Format normalisation
  - sample-rate conversion when required
  - mono/stereo channel mapping when required
  - bounded in-memory buffers
    |
    v
Selected streaming encoder
    |
    v
Final destination file
```

No compressed-output workflow should create an intermediate WAV file. Temporary audio buffers exist only in memory and remain bounded.

## Provider contract

A speech provider reports the PCM format it actually supplies, including sample rate and channel count. It must not pretend its source already matches the requested output format.

The Ollama speech API currently documents raw PCM output as signed 16-bit little-endian, mono, 24 kHz. That is a provider input format, not a restriction on Spokenloom's output settings. Spokenloom can resample and map channels before encoding.

## Output settings

The user's requested output format is represented separately from the provider's native input format:

- Channel layout: Mono or Stereo.
- Sample rate: user-entered value in Hz, with useful presets.
- Bitrate: user-selected preset or custom value, where supported by the selected encoder.

The application must inspect the selected encoder's capabilities before starting. It must not silently clamp a bitrate, replace a sample rate, or discard a channel.

When an encoder cannot support a requested value, Spokenloom should explain the actual limitation and let the user choose a supported value. A future explicit conversion option may offer a different effective encoder input rate, but it must tell the user what conversion will happen.

## Why choose mono or stereo?

Mono is usually appropriate for spoken narration. It is often more storage-efficient and concentrates the available bitrate on one channel.

Stereo is useful for preserving a stereo input, deliberate left/right positioning, spatial effects, or other two-channel material. If a mono source is exported as stereo, the default mapping duplicates the mono signal into left and right (dual mono). This does not create genuine spatial separation.

The user chooses. Spokenloom explains the trade-off but does not impose a preferred layout.

## Why choose a sample rate?

The sample rate determines how many samples per second represent the audio. A higher rate can preserve more high-frequency bandwidth if that information exists in the source. A lower rate may reduce data requirements but can also reduce available bandwidth. Upsampling does not recreate information absent from the original signal.

The source and output rates can differ. Any required conversion must be explicit in the audio pipeline and the final output format must be reported accurately.

## Opus details

The initial Opus default is 48,000 Hz. The libopus encoder accepts input rates of:

- 8,000 Hz
- 12,000 Hz
- 16,000 Hz
- 24,000 Hz
- 48,000 Hz

It accepts one or two input channels. Ogg Opus granule positions use a 48 kHz timebase; the sample-rate value in the OpusHead header records the original input rate and is not the playback clock.

An unsupported custom Opus input rate must be reported. Spokenloom must not silently replace it with 48,000 Hz.

References:

- [Opus encoder API](https://opus-codec.org/docs/opus_api-1.6/group__opus__encoder.html)
- [RFC 7845 — Ogg Opus](https://www.rfc-editor.org/rfc/rfc7845)

### Current encoder implementation

The current feature branch implements the two streaming output paths as follows:

- **MP3:** Windows Media Foundation Sink Writer. Spokenloom asks the installed Windows MP3 encoder for its available output media types and accepts only an exact sample-rate, channel-count, and bitrate match. The bitrate field is editable, but MP3 values remain constrained by the Windows encoder's advertised MPEG Layer III combinations.
- **Ogg Opus:** statically linked libopus plus Spokenloom's Ogg page writer. PCM is encoded in 20 ms frames and written directly to the final `.opus` file. The encoder retains only the incomplete frame needed between input blocks, writes OpusHead/OpusTags, computes Ogg page checksums, and writes the final end-of-stream page with a granule position that trims final-frame padding.
- **Opus bitrate:** users may enter a value from 500 to 512000 bits per second. Spokenloom passes that exact value to libopus and rejects values outside its range; it does not clamp them.
- **Opus channels and rates:** one or two channels; input rates are 8000, 12000, 16000, 24000, or 48000 Hz. The 48 kHz Ogg granule timebase is independent of the input rate.

The Opus dependency is pinned to upstream libopus v1.6 and is statically linked so the packaged application does not need a separate Opus DLL. The upstream licence and notices must accompany redistributed builds.

## Large output files

The streaming pipeline writes directly to the final encoder/container. It does not first build a large RIFF/WAV file. File-size counters and offsets must be 64-bit, and long-file tests must cover outputs beyond 4 GiB where the selected format, filesystem, and test environment support them.

This avoids the classic RIFF/WAV 32-bit size-field ceiling in the intermediate-file path. Each final format still has its own container limits and finalisation requirements, which must be checked independently.
