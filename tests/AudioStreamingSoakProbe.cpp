#include <windows.h>
#include <objbase.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "audio/IAudioEncoder.h"
#include "audio/Mp3Encoder.h"
#include "audio/OggOpusEncoder.h"

namespace {

constexpr std::uint64_t kSoakMinutes = 15U;
constexpr std::uint64_t kMaximumPrivateGrowthBytes = 128ULL * 1024ULL * 1024ULL;
constexpr std::array<std::size_t, 5> kBlockPattern{
    257U, 4093U, 733U, 8191U, 1021U
};

class ComApartment final {
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() {
        if (SUCCEEDED(result_)) {
            CoUninitialize();
        }
    }

    [[nodiscard]] bool ready() const noexcept {
        return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
    }

private:
    HRESULT result_;
};

class TemporaryTestDirectory final {
public:
    explicit TemporaryTestDirectory(const std::filesystem::path& path)
        : path_(path) {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
        if (error) {
            error_ = error.message();
            return;
        }
        std::filesystem::create_directories(path_, error);
        ready_ = !error && std::filesystem::is_directory(path_);
        if (error) {
            error_ = error.message();
        }
    }

    ~TemporaryTestDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    TemporaryTestDirectory(const TemporaryTestDirectory&) = delete;
    TemporaryTestDirectory& operator=(const TemporaryTestDirectory&) = delete;

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
    std::string error_;
    bool ready_{false};
};

bool readPrivateBytes(std::uint64_t& value) {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!GetProcessMemoryInfo(
            GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
            sizeof(counters))) {
        return false;
    }

    value = static_cast<std::uint64_t>(counters.PrivateUsage);
    return true;
}

bool containsOnlyExpectedOutput(
    const std::filesystem::path& directory,
    const std::filesystem::path& expectedFile) {
    std::error_code error;
    std::size_t fileCount = 0;
    for (std::filesystem::directory_iterator item(directory, error), end;
         !error && item != end;
         item.increment(error)) {
        if (!item->is_regular_file(error) || error ||
            item->path() != expectedFile) {
            return false;
        }
        ++fileCount;
    }
    return !error && fileCount == 1U;
}

std::int16_t syntheticSample(
    std::uint64_t frame,
    std::uint32_t sampleRate,
    std::uint32_t channel) {
    const std::uint64_t frequency = channel == 0U ? 337U : 659U;
    const std::uint64_t phase = (frame * frequency) % sampleRate;
    const std::int64_t ramp =
        static_cast<std::int64_t>(phase * 48'000ULL / sampleRate) - 24'000LL;
    return static_cast<std::int16_t>(ramp);
}

bool runStreamingSoak(
    spokenloom::audio::IAudioEncoder& encoder,
    const spokenloom::audio::EncoderSettings& settings,
    const std::filesystem::path& directory,
    const std::filesystem::path& destination,
    const char* label) {
    using namespace spokenloom::audio;

    TemporaryTestDirectory outputDirectory(directory);
    if (!outputDirectory.ready()) {
        std::cerr << "FAIL: " << label << " could not create its temporary output directory: "
                  << outputDirectory.error() << "\n";
        return false;
    }

    std::string error;
    if (!encoder.begin(destination, settings, error)) {
        std::cerr << "FAIL: " << label << " could not start: " << error << "\n";
        return false;
    }

    // A partial stereo frame must be rejected without poisoning the active encoder.
    const std::array<std::int16_t, 1> incompleteStereoFrame{1234};
    if (encoder.writePcm16(incompleteStereoFrame, error) || error.empty()) {
        std::cerr << "FAIL: " << label
                  << " accepted an incomplete stereo PCM frame.\n";
        encoder.abort();
        return false;
    }

    std::uint64_t baselinePrivateBytes = 0;
    std::uint64_t peakPrivateBytes = 0;
    const bool memoryMetricsAvailable = readPrivateBytes(baselinePrivateBytes);
    peakPrivateBytes = baselinePrivateBytes;

    const std::uint32_t channels = settings.outputChannels == ChannelLayout::Stereo
        ? 2U : 1U;
    const std::uint32_t sampleRate = settings.outputSampleRateHz;
    const std::uint64_t totalFrames =
        static_cast<std::uint64_t>(sampleRate) * 60ULL * kSoakMinutes;

    std::vector<std::int16_t> block;
    std::uint64_t framesWritten = 0;
    std::size_t blockIndex = 0;
    while (framesWritten < totalFrames) {
        const std::uint64_t requestedFrames =
            kBlockPattern[blockIndex % kBlockPattern.size()];
        const std::uint64_t remainingFrames = totalFrames - framesWritten;
        const std::size_t framesThisBlock = static_cast<std::size_t>(
            (std::min)(requestedFrames, remainingFrames));
        block.resize(framesThisBlock * channels);

        for (std::size_t frame = 0; frame < framesThisBlock; ++frame) {
            for (std::uint32_t channel = 0; channel < channels; ++channel) {
                block[frame * channels + channel] = syntheticSample(
                    framesWritten + frame, sampleRate, channel);
            }
        }

        if (!encoder.writePcm16(block, error)) {
            std::cerr << "FAIL: " << label << " rejected block " << blockIndex
                      << " after " << framesWritten << " frames: " << error << "\n";
            encoder.abort();
            return false;
        }

        framesWritten += framesThisBlock;
        ++blockIndex;

        if (memoryMetricsAvailable && (blockIndex % 128U) == 0U) {
            std::uint64_t currentPrivateBytes = 0;
            if (readPrivateBytes(currentPrivateBytes)) {
                peakPrivateBytes = (std::max)(peakPrivateBytes, currentPrivateBytes);
            }
        }
    }

    if (!encoder.finish(error)) {
        std::cerr << "FAIL: " << label << " could not finalise: " << error << "\n";
        encoder.abort();
        return false;
    }

    if (memoryMetricsAvailable) {
        std::uint64_t finalPrivateBytes = 0;
        if (readPrivateBytes(finalPrivateBytes)) {
            peakPrivateBytes = (std::max)(peakPrivateBytes, finalPrivateBytes);
        }
    }

    std::error_code fileError;
    const std::uintmax_t outputBytes = std::filesystem::file_size(
        destination, fileError);
    if (fileError || outputBytes < 1024U || outputBytes > 80ULL * 1024ULL * 1024ULL) {
        std::cerr << "FAIL: " << label << " produced an implausible output size";
        if (fileError) {
            std::cerr << ": " << fileError.message();
        } else {
            std::cerr << ": " << outputBytes << " bytes";
        }
        std::cerr << "\n";
        return false;
    }

    if (!containsOnlyExpectedOutput(outputDirectory.path(), destination)) {
        std::cerr << "FAIL: " << label
                  << " wrote unexpected files (including possible intermediate audio).\n";
        return false;
    }

    if (memoryMetricsAvailable &&
        peakPrivateBytes > baselinePrivateBytes &&
        peakPrivateBytes - baselinePrivateBytes > kMaximumPrivateGrowthBytes) {
        std::cerr << "FAIL: " << label << " private memory grew by "
                  << (peakPrivateBytes - baselinePrivateBytes)
                  << " bytes during a bounded-buffer streaming test.\n";
        return false;
    }

    std::cout << "PASS: " << label << " streamed "
              << (kSoakMinutes * 60ULL) << " minutes of audio in "
              << blockIndex << " irregular PCM blocks; "
              << outputBytes << " output bytes";
    if (memoryMetricsAvailable) {
        std::cout << "; peak private-memory growth "
                  << (peakPrivateBytes >= baselinePrivateBytes
                      ? peakPrivateBytes - baselinePrivateBytes : 0ULL)
                  << " bytes";
    } else {
        std::cout << "; private-memory metrics unavailable";
    }
    std::cout << ".\n";
    return true;
}

bool runAbortCleanup(
    spokenloom::audio::IAudioEncoder& encoder,
    const spokenloom::audio::EncoderSettings& settings,
    const std::filesystem::path& directory,
    const std::filesystem::path& destination,
    const char* label) {
    using namespace spokenloom::audio;

    TemporaryTestDirectory outputDirectory(directory);
    if (!outputDirectory.ready()) {
        std::cerr << "FAIL: " << label << " abort test could not create a temporary directory.\n";
        return false;
    }

    std::string error;
    if (!encoder.begin(destination, settings, error)) {
        std::cerr << "FAIL: " << label << " abort test could not start: " << error << "\n";
        return false;
    }

    const std::uint32_t channels = settings.outputChannels == ChannelLayout::Stereo
        ? 2U : 1U;
    std::vector<std::int16_t> samples(4096U * channels, 4321);
    if (!encoder.writePcm16(samples, error)) {
        std::cerr << "FAIL: " << label << " abort test could not write its first block: "
                  << error << "\n";
        encoder.abort();
        return false;
    }

    encoder.abort();

    std::error_code existsError;
    const bool outputExists = std::filesystem::exists(destination, existsError);
    std::error_code directoryError;
    const bool directoryEmpty =
        std::filesystem::is_empty(outputDirectory.path(), directoryError);
    if (existsError || directoryError || outputExists || !directoryEmpty) {
        std::cerr << "FAIL: " << label
                  << " abort left an incomplete output file behind.\n";
        return false;
    }

    std::cout << "PASS: " << label << " abort removed the incomplete output.\n";
    return true;
}

} // namespace

int main() {
    ComApartment apartment;
    if (!apartment.ready()) {
        std::cerr << "FAIL: could not initialise COM for the MP3 soak test.\n";
        return 1;
    }

    const auto root = std::filesystem::temp_directory_path() /
        ("Spokenloom-AudioSoak-" + std::to_string(GetCurrentProcessId()));
    TemporaryTestDirectory rootDirectory(root);
    if (!rootDirectory.ready()) {
        std::cerr << "FAIL: could not create the audio soak root directory: "
                  << rootDirectory.error() << "\n";
        return 1;
    }

    using namespace spokenloom::audio;
    bool passed = true;

    EncoderSettings mp3Settings;
    mp3Settings.outputContainer = OutputContainer::Mp3;
    mp3Settings.outputSampleRateHz = 48'000;
    mp3Settings.outputChannels = ChannelLayout::Stereo;
    mp3Settings.targetBitrateBps = 320'000;

    Mp3Encoder mp3SoakEncoder;
    passed = runStreamingSoak(
        mp3SoakEncoder,
        mp3Settings,
        root / "mp3-soak",
        root / "mp3-soak" / "long-stream.mp3",
        "MP3") && passed;

    Mp3Encoder mp3AbortEncoder;
    passed = runAbortCleanup(
        mp3AbortEncoder,
        mp3Settings,
        root / "mp3-abort",
        root / "mp3-abort" / "cancelled.mp3",
        "MP3") && passed;

    EncoderSettings opusSettings;
    opusSettings.outputContainer = OutputContainer::OggOpus;
    opusSettings.outputSampleRateHz = 24'000;
    opusSettings.outputChannels = ChannelLayout::Stereo;
    opusSettings.targetBitrateBps = 128'000;

    OggOpusEncoder opusSoakEncoder;
    passed = runStreamingSoak(
        opusSoakEncoder,
        opusSettings,
        root / "opus-soak",
        root / "opus-soak" / "long-stream.opus",
        "Ogg Opus") && passed;

    OggOpusEncoder opusAbortEncoder;
    passed = runAbortCleanup(
        opusAbortEncoder,
        opusSettings,
        root / "opus-abort",
        root / "opus-abort" / "cancelled.opus",
        "Ogg Opus") && passed;

    if (!passed) {
        return 1;
    }

    std::cout << "PASS: all opt-in audio streaming soak and cleanup tests succeeded.\n";
    return 0;
}
