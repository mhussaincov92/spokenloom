#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <span>
#include <system_error>
#include <vector>

#include "audio/OggOpusEncoder.h"
#include <opusfile.h>

namespace {

std::uint32_t readLe32(const std::vector<unsigned char>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
        (static_cast<std::uint32_t>(bytes[offset + 1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[offset + 2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[offset + 3]) << 24U);
}

std::uint64_t readLe64(const std::vector<unsigned char>& bytes, std::size_t offset) {
    std::uint64_t value = 0;
    for (unsigned int index = 0; index < 8; ++index) {
        value |= static_cast<std::uint64_t>(bytes[offset + index]) << (index * 8U);
    }
    return value;
}

std::uint32_t oggCrc(const std::vector<unsigned char>& page) {
    std::uint32_t crc = 0;
    for (const unsigned char value : page) {
        crc ^= static_cast<std::uint32_t>(value) << 24U;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80000000U) != 0
                ? (crc << 1U) ^ 0x04c11db7U
                : crc << 1U;
        }
    }
    return crc;
}

struct OggInspection {
    bool valid{false};
    bool hasOpusHead{false};
    bool hasOpusTags{false};
    bool hasAudioPacket{false};
    bool firstPageHasBos{false};
    bool lastPageHasEos{false};
    std::uint64_t firstAudioGranulePosition{0};
    std::uint64_t finalGranulePosition{0};
    std::uint16_t preSkip{0};
    std::uint32_t inputRate{0};
    std::uint8_t channels{0};
    std::uint64_t decodedFrames{0};
    bool decoderAcceptedAllPackets{false};
    bool decodedNonSilentAudio{false};
    std::size_t pageCount{0};
    std::string error;
};

OggInspection inspectOggOpus(const std::filesystem::path& path) {
    OggInspection result;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        result.error = "Could not open generated Ogg file.";
        return result;
    }

    input.seekg(0, std::ios::end);
    const std::streamoff fileLength = input.tellg();
    if (fileLength < 0) {
        result.error = "Could not determine the Ogg output file length.";
        return result;
    }
    input.seekg(0, std::ios::beg);

    std::vector<unsigned char> bytes(static_cast<std::size_t>(fileLength));
    if (!bytes.empty() &&
        !input.read(
            reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()))) {
        result.error = "Could not read the complete Ogg output file.";
        return result;
    }

    std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder(
        nullptr, &opus_decoder_destroy);
    result.decoderAcceptedAllPackets = true;

    std::size_t offset = 0;
    while (offset < bytes.size()) {
        if (bytes.size() - offset < 27U ||
            std::memcmp(bytes.data() + offset, "OggS", 4) != 0) {
            result.error = "Ogg capture pattern or fixed page header is invalid.";
            return result;
        }

        if (bytes[offset + 4] != 0) {
            result.error = "Unsupported Ogg page version.";
            return result;
        }

        const std::size_t segmentCount = bytes[offset + 26];
        if (bytes.size() - offset < 27U + segmentCount) {
            result.error = "Ogg segment table is truncated.";
            return result;
        }

        std::size_t bodySize = 0;
        for (std::size_t index = 0; index < segmentCount; ++index) {
            bodySize += bytes[offset + 27U + index];
        }

        const std::size_t pageSize = 27U + segmentCount + bodySize;
        if (bytes.size() - offset < pageSize) {
            result.error = "Ogg page body is truncated.";
            return result;
        }

        std::vector<unsigned char> page(
            bytes.begin() + static_cast<std::ptrdiff_t>(offset),
            bytes.begin() + static_cast<std::ptrdiff_t>(offset + pageSize));
        const std::uint32_t storedCrc = readLe32(page, 22);
        std::fill(page.begin() + 22, page.begin() + 26, static_cast<unsigned char>(0));
        if (oggCrc(page) != storedCrc) {
            result.error = "Ogg page checksum does not match.";
            return result;
        }

        const unsigned char flags = bytes[offset + 5];
        const std::uint64_t granule = readLe64(bytes, offset + 6);
        const std::size_t bodyOffset = offset + 27U + segmentCount;

        if (result.pageCount == 0) {
            result.firstPageHasBos = (flags & 0x02U) != 0;
            if (bodySize >= 19U &&
                std::memcmp(bytes.data() + bodyOffset, "OpusHead", 8) == 0) {
                result.hasOpusHead = true;
                result.channels = bytes[bodyOffset + 9];
                result.preSkip = static_cast<std::uint16_t>(
                    bytes[bodyOffset + 10] |
                    (static_cast<std::uint16_t>(bytes[bodyOffset + 11]) << 8U));
                result.inputRate = readLe32(bytes, bodyOffset + 12);
            }
        } else if (result.pageCount == 1) {
            result.hasOpusTags = bodySize >= 8U &&
                std::memcmp(bytes.data() + bodyOffset, "OpusTags", 8) == 0;
        } else {
            if (bodySize > 0 && !result.hasAudioPacket) {
                result.firstAudioGranulePosition = granule;
            }
            result.hasAudioPacket = result.hasAudioPacket || bodySize > 0;
            if (bodySize > 0 && result.hasOpusHead) {
                if (decoder == nullptr) {
                    int decoderError = OPUS_OK;
                    decoder.reset(opus_decoder_create(
                        static_cast<opus_int32>(result.inputRate),
                        static_cast<int>(result.channels),
                        &decoderError));
                    if (decoder == nullptr || decoderError != OPUS_OK) {
                        result.error = "libopus could not create a decoder for its test output.";
                        return result;
                    }
                }

                const auto* packet = bytes.data() + bodyOffset;
                std::vector<opus_int16> decoded(
                    static_cast<std::size_t>(result.inputRate) * 120U / 1000U *
                    result.channels);
                const int decodedSamples = opus_decode(
                    decoder.get(),
                    packet,
                    static_cast<opus_int32>(bodySize),
                    decoded.data(),
                    static_cast<int>(result.inputRate * 120U / 1000U),
                    0);
                if (decodedSamples < 0) {
                    result.decoderAcceptedAllPackets = false;
                    result.error = "libopus rejected an encoded audio packet.";
                    return result;
                }
                result.decodedFrames += static_cast<std::uint64_t>(decodedSamples);
                result.decodedNonSilentAudio =
                    result.decodedNonSilentAudio ||
                    std::any_of(
                        decoded.begin(),
                        decoded.begin() + static_cast<std::ptrdiff_t>(
                            static_cast<std::size_t>(decodedSamples) *
                            result.channels),
                        [](opus_int16 sample) { return sample != 0; });
            }
        }

        result.lastPageHasEos = (flags & 0x04U) != 0;
        result.finalGranulePosition = granule;
        ++result.pageCount;
        offset += pageSize;
    }

    result.valid = offset == bytes.size() &&
        result.pageCount >= 4U &&
        result.firstPageHasBos &&
        result.hasOpusHead &&
        result.hasOpusTags &&
        result.hasAudioPacket &&
        result.lastPageHasEos &&
        decoder != nullptr &&
        result.decoderAcceptedAllPackets;
    if (!result.valid && result.error.empty()) {
        result.error = "Ogg Opus headers, audio packets, or EOS page are missing.";
    }
    return result;
}

struct IndependentOggOpusInspection {
    bool valid{false};
    std::uint32_t inputRate{0};
    int channels{0};
    std::uint64_t declaredFrames48k{0};
    std::uint64_t decodedFrames48k{0};
    bool decodedNonSilentAudio{false};
    std::string error;
};

// libopusfile parses and reads the complete Ogg Opus file itself. It does not
// consume packets extracted by the probe's separate Ogg page parser.
IndependentOggOpusInspection inspectWithLibOpusFile(
    const std::filesystem::path& path,
    std::uint32_t expectedInputRate,
    int expectedChannels,
    std::uint64_t expectedFrames48k,
    bool requireNonSilentAudio) {

    IndependentOggOpusInspection result;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        result.error = "libopusfile could not open the generated file.";
        return result;
    }

    input.seekg(0, std::ios::end);
    const std::streamoff fileLength = input.tellg();
    if (fileLength <= 0) {
        result.error = "The generated Ogg Opus file is empty or its size is unavailable.";
        return result;
    }
    input.seekg(0, std::ios::beg);

    std::vector<unsigned char> bytes(static_cast<std::size_t>(fileLength));
    if (!input.read(
            reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()))) {
        result.error = "Could not read the complete generated Ogg Opus file.";
        return result;
    }

    int openError = 0;
    std::unique_ptr<OggOpusFile, decltype(&op_free)> reader(
        op_open_memory(bytes.data(), bytes.size(), &openError),
        &op_free);
    if (reader == nullptr) {
        result.error = "libopusfile rejected the Ogg Opus file (error " +
            std::to_string(openError) + ").";
        return result;
    }

    if (op_link_count(reader.get()) != 1 || !op_seekable(reader.get())) {
        result.error = "libopusfile did not report one complete, seekable Opus stream.";
        return result;
    }

    const OpusHead* head = op_head(reader.get(), 0);
    if (head == nullptr) {
        result.error = "libopusfile did not expose a valid OpusHead.";
        return result;
    }

    result.inputRate = head->input_sample_rate;
    result.channels = op_channel_count(reader.get(), 0);
    if (result.inputRate != expectedInputRate ||
        head->channel_count != expectedChannels ||
        result.channels != expectedChannels) {
        result.error = "libopusfile reported an unexpected sample rate or channel layout.";
        return result;
    }

    const ogg_int64_t declaredFrames = op_pcm_total(reader.get(), 0);
    if (declaredFrames < 0) {
        result.error = "libopusfile could not determine the decoded stream duration.";
        return result;
    }
    result.declaredFrames48k = static_cast<std::uint64_t>(declaredFrames);
    if (result.declaredFrames48k != expectedFrames48k) {
        result.error = "libopusfile reported " +
            std::to_string(result.declaredFrames48k) +
            " decoded samples per channel at 48 kHz; expected " +
            std::to_string(expectedFrames48k) + ".";
        return result;
    }

    // Opus decodes at 48 kHz. This buffer holds a maximum 120 ms stereo frame.
    constexpr int maximumSamplesPerChannel = 5'760;
    std::vector<opus_int16> decoded(
        static_cast<std::size_t>(maximumSamplesPerChannel) * 2U);
    for (;;) {
        int linkIndex = -1;
        const int decodedSamples = op_read(
            reader.get(),
            decoded.data(),
            static_cast<int>(decoded.size()),
            &linkIndex);
        if (decodedSamples < 0) {
            result.error = "libopusfile failed while decoding (error " +
                std::to_string(decodedSamples) + ").";
            return result;
        }
        if (decodedSamples == 0) {
            break;
        }
        if (linkIndex != 0) {
            result.error = "libopusfile unexpectedly entered another chained stream.";
            return result;
        }

        const int channels = op_channel_count(reader.get(), linkIndex);
        if (channels != expectedChannels) {
            result.error = "The decoded channel count changed within the stream.";
            return result;
        }

        const std::size_t sampleValues =
            static_cast<std::size_t>(decodedSamples) *
            static_cast<std::size_t>(channels);
        if (sampleValues > decoded.size()) {
            result.error = "libopusfile returned more PCM than the supplied buffer can hold.";
            return result;
        }

        result.decodedFrames48k += static_cast<std::uint64_t>(decodedSamples);
        result.decodedNonSilentAudio = result.decodedNonSilentAudio ||
            std::any_of(
                decoded.begin(),
                decoded.begin() + static_cast<std::ptrdiff_t>(sampleValues),
                [](opus_int16 sample) { return sample != 0; });
    }

    const ogg_int64_t finalPosition = op_pcm_tell(reader.get());
    if (result.decodedFrames48k != expectedFrames48k ||
        finalPosition < 0 ||
        static_cast<std::uint64_t>(finalPosition) != expectedFrames48k) {
        result.error = "The decoded sample count or final reader position did not match the expected duration.";
        return result;
    }
    if (requireNonSilentAudio && !result.decodedNonSilentAudio) {
        result.error = "libopusfile decoded no non-silent audio.";
        return result;
    }

    result.valid = true;
    return result;
}

bool runEncodingCase(
    std::uint32_t sampleRate,
    spokenloom::audio::ChannelLayout channels,
    std::uint32_t bitrate,
    const std::filesystem::path& destination,
    bool requireNonSilentAudio = true) {

    using namespace spokenloom::audio;

    EncoderSettings settings;
    settings.outputContainer = OutputContainer::OggOpus;
    settings.outputSampleRateHz = sampleRate;
    settings.outputChannels = channels;
    settings.targetBitrateBps = bitrate;

    const std::size_t channelCount =
        channels == ChannelLayout::Stereo ? 2U : 1U;
    const std::size_t frameCount = static_cast<std::size_t>(sampleRate) * 3U / 4U;
    std::vector<std::int16_t> samples(frameCount * channelCount);

    for (std::size_t frame = 0; frame < frameCount; ++frame) {
        const double time = static_cast<double>(frame) / sampleRate;
        for (std::size_t channel = 0; channel < channelCount; ++channel) {
            const double frequency = channel == 0 ? 440.0 : 660.0;
            const double wave = std::sin(time * frequency * 6.283185307179586);
            samples[frame * channelCount + channel] =
                static_cast<std::int16_t>(wave * 6000.0);
        }
    }

    OggOpusEncoder encoder;
    std::string error;
    if (!encoder.begin(destination, settings, error)) {
        std::cerr << "Opus begin failed: " << error << "\n";
        return false;
    }

    // Feed irregular block sizes so the encoder must retain incomplete
    // 20 ms frames between calls.
    std::size_t frameOffset = 0;
    constexpr std::size_t blockFrames = 733;
    while (frameOffset < frameCount) {
        const std::size_t framesThisBlock =
            (std::min)(blockFrames, frameCount - frameOffset);
        const auto block = std::span<const std::int16_t>(
            samples.data() + frameOffset * channelCount,
            framesThisBlock * channelCount);
        if (!encoder.writePcm16(block, error)) {
            std::cerr << "Opus write failed: " << error << "\n";
            encoder.abort();
            return false;
        }
        frameOffset += framesThisBlock;
    }

    if (!encoder.finish(error)) {
        std::cerr << "Opus finish failed: " << error << "\n";
        encoder.abort();
        return false;
    }

    const OggInspection inspection = inspectOggOpus(destination);
    const std::uint64_t expectedDecodedFrames48k =
        static_cast<std::uint64_t>(frameCount) * 48'000ULL / sampleRate;
    const IndependentOggOpusInspection independentReader =
        inspectWithLibOpusFile(
            destination,
            sampleRate,
            static_cast<int>(channelCount),
            expectedDecodedFrames48k,
            requireNonSilentAudio);
    const std::uint64_t expectedGranule =
        inspection.preSkip + expectedDecodedFrames48k;
    const bool correct = inspection.valid &&
        inspection.inputRate == sampleRate &&
        inspection.channels == channelCount &&
        inspection.firstAudioGranulePosition == 960ULL &&
        inspection.finalGranulePosition == expectedGranule &&
        inspection.finalGranulePosition >= inspection.preSkip &&
        inspection.decodedFrames * 48'000ULL / sampleRate >=
            inspection.finalGranulePosition &&
        (inspection.decodedFrames * 48'000ULL / sampleRate) -
            inspection.finalGranulePosition <= 960ULL &&
        (!requireNonSilentAudio || inspection.decodedNonSilentAudio) &&
        independentReader.valid &&
        independentReader.inputRate == sampleRate &&
        independentReader.channels == static_cast<int>(channelCount) &&
        independentReader.declaredFrames48k == expectedDecodedFrames48k &&
        independentReader.decodedFrames48k == expectedDecodedFrames48k;

    if (!correct) {
        const std::string detail = !inspection.error.empty()
            ? inspection.error
            : (!independentReader.error.empty()
                ? independentReader.error
                : "Ogg granule position or independently decoded audio did not match");
        std::cerr << "Generated Ogg Opus validation failed: "
                  << detail
                  << "; valid=" << inspection.valid
                  << ", packet-decoded=" << inspection.decoderAcceptedAllPackets
                  << ", independent-reader=" << independentReader.valid
                  << ", independent-reader-error=" << independentReader.error
                  << ", non-silent=" << inspection.decodedNonSilentAudio
                  << ", channels=" << static_cast<unsigned int>(inspection.channels)
                  << ", expected channels=" << channelCount
                  << ", first audio granule=" << inspection.firstAudioGranulePosition
                  << ", final granule=" << inspection.finalGranulePosition
                  << ", packet-decoded frames=" << inspection.decodedFrames
                  << ", file-reader frames at 48 kHz=" << independentReader.decodedFrames48k
                  << "\n";
    } else {
        std::cout << "PASS: " << sampleRate << " Hz, "
                  << (channelCount == 1 ? "mono" : "stereo")
                  << ", " << bitrate << " bps; "
                  << inspection.pageCount << " Ogg pages; "
                  << inspection.decodedFrames << " packet-decoded samples/channel; "
                  << "libopusfile decoded " << independentReader.decodedFrames48k
                  << " samples/channel at 48 kHz; "
                  << "first audio granule " << inspection.firstAudioGranulePosition
                  << "; final granule position " << inspection.finalGranulePosition
                  << "\n";
    }

    std::error_code removeError;
    std::filesystem::remove(destination, removeError);
    if (removeError) {
        std::cerr << "Could not remove Opus probe output: "
                  << removeError.message() << "\n";
        return false;
    }
    return correct;
}

bool runRejectedConfiguration(
    std::uint32_t sampleRate,
    std::uint32_t bitrate,
    const std::filesystem::path& destination) {

    using namespace spokenloom::audio;

    EncoderSettings settings;
    settings.outputContainer = OutputContainer::OggOpus;
    settings.outputSampleRateHz = sampleRate;
    settings.targetBitrateBps = bitrate;

    OggOpusEncoder encoder;
    std::string error;
    const bool accepted = encoder.begin(destination, settings, error);
    encoder.abort();

    std::error_code ignored;
    const bool fileExists = std::filesystem::exists(destination, ignored);
    if (accepted || fileExists || error.empty()) {
        std::cerr << "Invalid Opus settings were accepted or left a partial file.\n";
        std::filesystem::remove(destination, ignored);
        return false;
    }

    std::cout << "PASS: rejected unsupported Opus settings without leaving an output file.\n";
    return true;
}

bool runAbortCleanup(const std::filesystem::path& destination) {
    using namespace spokenloom::audio;

    EncoderSettings settings;
    settings.outputContainer = OutputContainer::OggOpus;
    settings.outputSampleRateHz = 48'000;
    settings.outputChannels = ChannelLayout::Mono;
    settings.targetBitrateBps = 64'000;

    OggOpusEncoder encoder;
    std::string error;
    if (!encoder.begin(destination, settings, error)) {
        std::cerr << "Opus abort cleanup setup failed: " << error << "\n";
        return false;
    }

    const std::vector<std::int16_t> samples(960, 1234);
    if (!encoder.writePcm16(samples, error)) {
        std::cerr << "Opus abort cleanup write failed: " << error << "\n";
        encoder.abort();
        return false;
    }

    encoder.abort();

    std::error_code existsError;
    const bool fileExists = std::filesystem::exists(destination, existsError);
    if (existsError || fileExists) {
        std::cerr << "Opus abort left an incomplete output file behind.\n";
        std::error_code removeError;
        std::filesystem::remove(destination, removeError);
        return false;
    }

    std::cout << "PASS: cancellation/abort removes the incomplete Opus file.\n";
    return true;
}

} // namespace

int main() {
    const auto directory = std::filesystem::temp_directory_path();
    const bool mono = runEncodingCase(
        48'000,
        spokenloom::audio::ChannelLayout::Mono,
        64'000,
        directory / "Spokenloom-Opus-Mono-Probe.opus");
    const bool stereo = runEncodingCase(
        24'000,
        spokenloom::audio::ChannelLayout::Stereo,
        96'000,
        directory / "Spokenloom-Opus-Stereo-Probe.opus");
    const bool lowestRateAndBitrate = runEncodingCase(
        8'000,
        spokenloom::audio::ChannelLayout::Mono,
        500,
        directory / "Spokenloom-Opus-Lowest-Rate-Probe.opus",
        false);
    const bool highestBitrate = runEncodingCase(
        48'000,
        spokenloom::audio::ChannelLayout::Stereo,
        512'000,
        directory / "Spokenloom-Opus-Highest-Bitrate-Probe.opus");
    const bool unsupportedRate = runRejectedConfiguration(
        32'000,
        64'000,
        directory / "Spokenloom-Opus-Invalid-Rate.opus");
    const bool unsupportedBitrate = runRejectedConfiguration(
        48'000,
        100,
        directory / "Spokenloom-Opus-Invalid-Bitrate.opus");
    const bool aboveMaximumBitrate = runRejectedConfiguration(
        48'000,
        512'001,
        directory / "Spokenloom-Opus-Above-Maximum-Bitrate.opus");
    const bool abortCleanup = runAbortCleanup(
        directory / "Spokenloom-Opus-Abort-Cleanup.opus");

    if (!mono || !stereo || !lowestRateAndBitrate || !highestBitrate ||
        !unsupportedRate || !unsupportedBitrate || !aboveMaximumBitrate ||
        !abortCleanup) {
        return 1;
    }

    std::cout << "PASS: all Ogg Opus runtime checks succeeded.\n";
    return 0;
}
