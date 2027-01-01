#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mfreadwrite.h>

#include <wrl/client.h>

#include <cstdint>
#include <cmath>
#include <system_error>
#include <cwchar>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "../src/audio/Mp3Encoder.h"

namespace {

using Microsoft::WRL::ComPtr;

std::wstring hresultString(HRESULT value) {
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"0x%08lX", static_cast<unsigned long>(value));
    return buffer;
}

void printResult(const wchar_t* operation, HRESULT value) {
    std::wcout << operation << L": " << hresultString(value)
               << (SUCCEEDED(value) ? L" (success)" : L" (failure)") << L"\n";
}

bool getU32(IMFMediaType* type, REFGUID key, UINT32& value) {
    value = 0;
    return type != nullptr && SUCCEEDED(type->GetUINT32(key, &value));
}

void describeMediaType(const wchar_t* prefix, IMFMediaType* type) {
    if (type == nullptr) {
        std::wcout << prefix << L": <null>\n";
        return;
    }

    GUID subtype{};
    const HRESULT subtypeResult = type->GetGUID(MF_MT_SUBTYPE, &subtype);
    UINT32 rate = 0;
    UINT32 channels = 0;
    UINT32 bits = 0;
    UINT32 averageBytes = 0;
    UINT32 blockAlign = 0;
    UINT32 userDataSize = 0;

    getU32(type, MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
    getU32(type, MF_MT_AUDIO_NUM_CHANNELS, channels);
    getU32(type, MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
    getU32(type, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, averageBytes);
    getU32(type, MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlign);
    type->GetBlobSize(MF_MT_USER_DATA, &userDataSize);

    std::wcout << prefix
               << L": subtype=" << (SUCCEEDED(subtypeResult) ? L"present" : L"missing")
               << L", rate=" << rate
               << L", channels=" << channels
               << L", bits=" << bits
               << L", average-bytes/sec=" << averageBytes
               << L", block-align=" << blockAlign
               << L", codec-user-data-bytes=" << userDataSize
               << L"\n";
}

HRESULT makeProductPcmType(IMFMediaType** result) {
    if (result == nullptr) {
        return E_POINTER;
    }
    *result = nullptr;

    HRESULT hr = MFCreateMediaType(result);
    if (FAILED(hr)) {
        return hr;
    }

    WAVEFORMATEX waveFormat{};
    waveFormat.wFormatTag = WAVE_FORMAT_PCM;
    waveFormat.nChannels = 1;
    waveFormat.nSamplesPerSec = 48'000;
    waveFormat.wBitsPerSample = 16;
    waveFormat.nBlockAlign = 2;
    waveFormat.nAvgBytesPerSec = 96'000;
    waveFormat.cbSize = 0;

    hr = MFInitMediaTypeFromWaveFormatEx(
        *result,
        &waveFormat,
        static_cast<UINT32>(sizeof(waveFormat)));

    if (FAILED(hr)) {
        (*result)->Release();
        *result = nullptr;
    }
    return hr;
}

HRESULT makeProductMp3OutputType(IMFMediaType** result) {
    if (result == nullptr) {
        return E_POINTER;
    }
    *result = nullptr;

    const DWORD enumFlags =
        (MFT_ENUM_FLAG_ALL & ~MFT_ENUM_FLAG_FIELDOFUSE) |
        MFT_ENUM_FLAG_SORTANDFILTER;

    ComPtr<IMFCollection> availableTypes;
    HRESULT hr = MFTranscodeGetAudioOutputAvailableTypes(
        MFAudioFormat_MP3,
        enumFlags,
        nullptr,
        availableTypes.GetAddressOf());
    if (FAILED(hr)) {
        return hr;
    }

    DWORD count = 0;
    hr = availableTypes->GetElementCount(&count);
    if (FAILED(hr)) {
        return hr;
    }

    for (DWORD index = 0; index < count; ++index) {
        ComPtr<IUnknown> element;
        hr = availableTypes->GetElement(index, element.GetAddressOf());
        if (FAILED(hr)) {
            continue;
        }

        ComPtr<IMFMediaType> candidate;
        hr = element.As(&candidate);
        if (FAILED(hr)) {
            continue;
        }

        UINT32 rate = 0;
        UINT32 channels = 0;
        UINT32 averageBytes = 0;
        if (FAILED(candidate->GetUINT32(
                MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
            FAILED(candidate->GetUINT32(
                MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
            FAILED(candidate->GetUINT32(
                MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &averageBytes))) {
            continue;
        }

        if (rate == 48'000 && channels == 1 && averageBytes == 16'000) {
            return candidate.CopyTo(result);
        }
    }

    return MF_E_INVALIDMEDIATYPE;
}

HRESULT makeDocumentedPcmType(IMFMediaType** result, bool includeOptionalAttributes) {
    if (result == nullptr) {
        return E_POINTER;
    }
    *result = nullptr;

    HRESULT hr = MFCreateMediaType(result);
    if (FAILED(hr)) {
        return hr;
    }

    hr = (*result)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) {
        hr = (*result)->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    }
    if (SUCCEEDED(hr)) {
        hr = (*result)->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    }
    if (SUCCEEDED(hr)) {
        hr = (*result)->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48'000);
    }
    if (SUCCEEDED(hr)) {
        hr = (*result)->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    }
    if (includeOptionalAttributes && SUCCEEDED(hr)) {
        hr = (*result)->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 2);
    }
    if (includeOptionalAttributes && SUCCEEDED(hr)) {
        hr = (*result)->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 96'000);
    }

    if (FAILED(hr)) {
        (*result)->Release();
        *result = nullptr;
    }
    return hr;
}

bool tryInputType(
    IMFTransform* transform,
    const wchar_t* label,
    IMFMediaType* inputType) {

    describeMediaType(label, inputType);
    HRESULT hr = transform->SetInputType(0, inputType, MFT_SET_TYPE_TEST_ONLY);
    printResult(L"  SetInputType(TEST_ONLY)", hr);
    if (FAILED(hr)) {
        return false;
    }

    hr = transform->SetInputType(0, inputType, 0);
    printResult(L"  SetInputType", hr);
    const bool accepted = SUCCEEDED(hr);
    const HRESULT clearResult = transform->SetInputType(0, nullptr, 0);
    printResult(L"  ClearInputType", clearResult);
    return accepted && SUCCEEDED(clearResult);
}

void inspectInstalledMp3Transform() {
    std::wcout << L"\n=== Direct Media Foundation MP3 transform inspection ===\n";

    const HRESULT startupResult = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    printResult(L"MFStartup for transform inspection", startupResult);
    if (FAILED(startupResult)) {
        return;
    }

    MFT_REGISTER_TYPE_INFO outputInfo{};
    outputInfo.guidMajorType = MFMediaType_Audio;
    outputInfo.guidSubtype = MFAudioFormat_MP3;

    IMFActivate** activations = nullptr;
    UINT32 activationCount = 0;
    const HRESULT enumResult = MFTEnumEx(
        MFT_CATEGORY_AUDIO_ENCODER,
        MFT_ENUM_FLAG_ALL,
        nullptr,
        &outputInfo,
        &activations,
        &activationCount);

    printResult(L"MFTEnumEx(audio encoder -> MP3)", enumResult);
    if (FAILED(enumResult) || activationCount == 0) {
        std::wcout << L"No MP3 encoder transform was enumerated.\n";
        if (activations != nullptr) {
            CoTaskMemFree(activations);
        }
        return;
    }

    for (UINT32 activationIndex = 0;
         activationIndex < activationCount;
         ++activationIndex) {

        ComPtr<IMFActivate> activation;
        activation.Attach(activations[activationIndex]);

        LPWSTR friendlyName = nullptr;
        UINT32 friendlyNameLength = 0;
        if (SUCCEEDED(activation->GetAllocatedString(
                MFT_FRIENDLY_NAME_Attribute,
                &friendlyName,
                &friendlyNameLength))) {
            std::wcout << L"\nTransform: " << friendlyName << L"\n";
            CoTaskMemFree(friendlyName);
        }

        ComPtr<IMFTransform> transform;
        HRESULT hr = activation->ActivateObject(
            IID_PPV_ARGS(transform.GetAddressOf()));
        printResult(L"ActivateObject", hr);
        if (FAILED(hr)) {
            continue;
        }

        bool configured = false;
        for (DWORD outputIndex = 0; outputIndex < 128; ++outputIndex) {
            ComPtr<IMFMediaType> outputType;
            hr = transform->GetOutputAvailableType(
                0, outputIndex, outputType.GetAddressOf());

            if (hr == MF_E_NO_MORE_TYPES) {
                break;
            }
            if (FAILED(hr)) {
                printResult(L"GetOutputAvailableType", hr);
                break;
            }

            UINT32 rate = 0;
            UINT32 channels = 0;
            UINT32 averageBytes = 0;
            getU32(outputType.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
            getU32(outputType.Get(), MF_MT_AUDIO_NUM_CHANNELS, channels);
            getU32(outputType.Get(), MF_MT_AUDIO_AVG_BYTES_PER_SECOND, averageBytes);

            if (rate != 48'000 || channels != 1 || averageBytes != 16'000) {
                continue;
            }

            std::wcout << L"Found exact 48 kHz mono 128 kbps output type at index "
                       << outputIndex << L".\n";
            describeMediaType(L"  Enumerated output", outputType.Get());

            ComPtr<IMFMediaType> productOutput;
            hr = makeProductMp3OutputType(productOutput.GetAddressOf());
            printResult(L"Build product MP3 output type", hr);
            if (SUCCEEDED(hr)) {
                describeMediaType(L"  Product MP3 output", productOutput.Get());
                hr = transform->SetOutputType(
                    0, productOutput.Get(), MFT_SET_TYPE_TEST_ONLY);
                printResult(L"SetOutputType(product, TEST_ONLY)", hr);
                if (SUCCEEDED(hr)) {
                    hr = transform->SetOutputType(0, productOutput.Get(), 0);
                    printResult(L"SetOutputType(product)", hr);
                }
            }

            if (FAILED(hr)) {
                hr = transform->SetOutputType(0, outputType.Get(), 0);
                printResult(L"SetOutputType(enumerated, unchanged)", hr);
            }
            if (FAILED(hr)) {
                continue;
            }

            bool foundInput = false;
            for (DWORD inputIndex = 0; inputIndex < 128; ++inputIndex) {
                ComPtr<IMFMediaType> inputType;
                hr = transform->GetInputAvailableType(
                    0, inputIndex, inputType.GetAddressOf());

                if (hr == MF_E_NO_MORE_TYPES) {
                    break;
                }
                if (FAILED(hr)) {
                    printResult(L"GetInputAvailableType", hr);
                    break;
                }

                UINT32 inputRate = 0;
                UINT32 inputChannels = 0;
                UINT32 inputBits = 0;
                GUID inputSubtype{};
                getU32(inputType.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, inputRate);
                getU32(inputType.Get(), MF_MT_AUDIO_NUM_CHANNELS, inputChannels);
                getU32(inputType.Get(), MF_MT_AUDIO_BITS_PER_SAMPLE, inputBits);
                const HRESULT subtypeHr = inputType->GetGUID(
                    MF_MT_SUBTYPE, &inputSubtype);

                std::wcout << L"  Available input[" << inputIndex << L"]"
                           << L": rate=" << inputRate
                           << L", channels=" << inputChannels
                           << L", bits=" << inputBits
                           << L", PCM=" << (SUCCEEDED(subtypeHr) &&
                               IsEqualGUID(inputSubtype, MFAudioFormat_PCM) ? L"yes" : L"no")
                           << L"\n";

                if (inputRate == 48'000 && inputChannels == 1 &&
                    inputBits == 16 && SUCCEEDED(subtypeHr) &&
                    IsEqualGUID(inputSubtype, MFAudioFormat_PCM)) {
                    foundInput = tryInputType(
                        transform.Get(),
                        L"  Encoder-enumerated PCM input",
                        inputType.Get());
                }
            }

            ComPtr<IMFMediaType> productPcm;
            hr = makeProductPcmType(productPcm.GetAddressOf());
            printResult(L"Build product PCM type with MFInitMediaTypeFromWaveFormatEx", hr);
            if (SUCCEEDED(hr)) {
                tryInputType(transform.Get(), L"  Product PCM input", productPcm.Get());
            }

            ComPtr<IMFMediaType> documentedPcm;
            hr = makeDocumentedPcmType(
                documentedPcm.GetAddressOf(), false);
            printResult(L"Build minimal documented PCM type", hr);
            if (SUCCEEDED(hr)) {
                tryInputType(
                    transform.Get(), L"  Minimal documented PCM input",
                    documentedPcm.Get());
            }

            ComPtr<IMFMediaType> documentedPcmWithExtras;
            hr = makeDocumentedPcmType(
                documentedPcmWithExtras.GetAddressOf(), true);
            printResult(L"Build documented PCM type with optional attributes", hr);
            if (SUCCEEDED(hr)) {
                tryInputType(
                    transform.Get(), L"  Extended documented PCM input",
                    documentedPcmWithExtras.Get());
            }

            configured = foundInput;
            break;
        }

        if (!configured) {
            std::wcout << L"The transform did not confirm the expected enumerated "
                          L"48 kHz mono 16-bit input type.\n";
        }
    }

    CoTaskMemFree(activations);
    MFShutdown();
}

bool inspectDecodedMp3(
    const std::filesystem::path& source,
    std::uint32_t expectedSampleRate,
    std::uint32_t expectedChannels,
    std::uint64_t inputFrames) {

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr)) {
        printResult(L"MFStartup for independent MP3 decode", hr);
        return false;
    }

    bool succeeded = false;
    std::uint64_t decodedFrames = 0;
    std::uint64_t nonSilentSamples = 0;
    {
        ComPtr<IMFSourceReader> reader;
        hr = MFCreateSourceReaderFromURL(
            source.c_str(), nullptr, reader.GetAddressOf());
        if (FAILED(hr)) {
            printResult(L"Open generated MP3 with Media Foundation Source Reader", hr);
        } else {
            ComPtr<IMFMediaType> requestedPcm;
            hr = MFCreateMediaType(requestedPcm.GetAddressOf());
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            }
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            }
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16U);
            }
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetUINT32(
                    MF_MT_AUDIO_SAMPLES_PER_SECOND, expectedSampleRate);
            }
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetUINT32(
                    MF_MT_AUDIO_NUM_CHANNELS, expectedChannels);
            }

            const UINT32 blockAlignment =
                expectedChannels * static_cast<UINT32>(sizeof(std::int16_t));
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetUINT32(
                    MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlignment);
            }
            if (SUCCEEDED(hr)) {
                hr = requestedPcm->SetUINT32(
                    MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                    expectedSampleRate * blockAlignment);
            }
            if (SUCCEEDED(hr)) {
                hr = reader->SetCurrentMediaType(
                    MF_SOURCE_READER_FIRST_AUDIO_STREAM,
                    nullptr,
                    requestedPcm.Get());
            }

            if (FAILED(hr)) {
                printResult(L"Configure independent MP3 PCM decode", hr);
            } else {
                ComPtr<IMFMediaType> actualPcm;
                hr = reader->GetCurrentMediaType(
                    MF_SOURCE_READER_FIRST_AUDIO_STREAM,
                    actualPcm.GetAddressOf());
                UINT32 actualRate = 0;
                UINT32 actualChannels = 0;
                UINT32 actualBits = 0;
                GUID actualSubtype{};
                const bool actualTypeValid = SUCCEEDED(hr) &&
                    getU32(actualPcm.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, actualRate) &&
                    getU32(actualPcm.Get(), MF_MT_AUDIO_NUM_CHANNELS, actualChannels) &&
                    getU32(actualPcm.Get(), MF_MT_AUDIO_BITS_PER_SAMPLE, actualBits) &&
                    SUCCEEDED(actualPcm->GetGUID(MF_MT_SUBTYPE, &actualSubtype)) &&
                    IsEqualGUID(actualSubtype, MFAudioFormat_PCM) &&
                    actualRate == expectedSampleRate &&
                    actualChannels == expectedChannels &&
                    actualBits == 16U;

                if (!actualTypeValid) {
                    printResult(L"Read back independent MP3 decoder PCM type", hr);
                    std::wcerr << L"Source Reader did not provide the requested "
                                  L"16-bit PCM sample rate/channel layout.\n";
                } else {
                    bool reachedEnd = false;
                    bool decodeSucceeded = true;
                    while (!reachedEnd) {
                        DWORD streamIndex = 0;
                        DWORD flags = 0;
                        LONGLONG timestamp = 0;
                        ComPtr<IMFSample> sample;
                        hr = reader->ReadSample(
                            MF_SOURCE_READER_FIRST_AUDIO_STREAM,
                            0,
                            &streamIndex,
                            &flags,
                            &timestamp,
                            sample.GetAddressOf());
                        (void)streamIndex;
                        (void)timestamp;

                        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR) != 0) {
                            printResult(L"Decode generated MP3 sample", hr);
                            decodeSucceeded = false;
                            break;
                        }
                        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                            reachedEnd = true;
                            break;
                        }
                        if (sample == nullptr) {
                            continue;
                        }

                        ComPtr<IMFMediaBuffer> buffer;
                        hr = sample->ConvertToContiguousBuffer(buffer.GetAddressOf());
                        if (FAILED(hr)) {
                            printResult(L"Collect decoded MP3 PCM sample", hr);
                            decodeSucceeded = false;
                            break;
                        }

                        BYTE* bytes = nullptr;
                        DWORD maximumLength = 0;
                        DWORD currentLength = 0;
                        hr = buffer->Lock(&bytes, &maximumLength, &currentLength);
                        (void)maximumLength;
                        if (FAILED(hr)) {
                            printResult(L"Lock decoded MP3 PCM buffer", hr);
                            decodeSucceeded = false;
                            break;
                        }

                        if (currentLength % blockAlignment != 0U) {
                            std::wcerr << L"Decoded MP3 PCM ended with an incomplete frame.\n";
                            decodeSucceeded = false;
                        } else {
                            const std::size_t sampleCount =
                                currentLength / sizeof(std::int16_t);
                            for (std::size_t index = 0; index < sampleCount; ++index) {
                                std::int16_t value = 0;
                                std::memcpy(
                                    &value,
                                    bytes + index * sizeof(std::int16_t),
                                    sizeof(value));
                                if (value > 256 || value < -256) {
                                    ++nonSilentSamples;
                                }
                            }
                            decodedFrames += sampleCount / expectedChannels;
                        }

                        const HRESULT unlockResult = buffer->Unlock();
                        if (FAILED(unlockResult)) {
                            printResult(L"Unlock decoded MP3 PCM buffer", unlockResult);
                            decodeSucceeded = false;
                        }
                        if (!decodeSucceeded) {
                            break;
                        }
                    }

                    const std::uint64_t minimumFrames =
                        inputFrames > 8'192U ? inputFrames - 8'192U : inputFrames / 2U;
                    const std::uint64_t maximumFrames = inputFrames + 8'192U;
                    const std::uint64_t decodedSampleCount =
                        decodedFrames * expectedChannels;
                    const bool durationValid =
                        decodedFrames >= minimumFrames &&
                        decodedFrames <= maximumFrames;
                    const bool audioIsNotSilent =
                        decodedSampleCount > 0U &&
                        nonSilentSamples >= decodedSampleCount / 20U;

                    succeeded = decodeSucceeded && reachedEnd &&
                        durationValid && audioIsNotSilent;
                    if (succeeded) {
                        std::wcout << L"PASS: independent Media Foundation MP3 decode; "
                                   << decodedFrames << L" PCM frames at "
                                   << expectedSampleRate << L" Hz, "
                                   << expectedChannels << L" channel(s), "
                                   << nonSilentSamples << L" non-silent samples.\n";
                    } else {
                        std::wcerr << L"FAIL: MP3 decode validation; frames="
                                   << decodedFrames << L", expected input frames="
                                   << inputFrames << L", non-silent samples="
                                   << nonSilentSamples << L", reached EOF="
                                   << (reachedEnd ? L"yes" : L"no") << L".\n";
                    }
                }
            }
        }
    }

    const HRESULT shutdownResult = MFShutdown();
    if (FAILED(shutdownResult)) {
        printResult(L"MFShutdown after independent MP3 decode", shutdownResult);
        succeeded = false;
    }
    return succeeded;
}

bool runProductMp3Case(
    std::uint32_t sampleRate,
    spokenloom::audio::ChannelLayout channels,
    std::uint32_t bitrate,
    const std::filesystem::path& destination) {

    using namespace spokenloom::audio;

    EncoderSettings settings;
    settings.outputSampleRateHz = sampleRate;
    settings.outputChannels = channels;
    settings.targetBitrateBps = bitrate;

    const std::size_t channelCount =
        channels == ChannelLayout::Stereo ? 2U : 1U;
    const std::size_t frames = static_cast<std::size_t>(sampleRate) / 4U;
    std::vector<std::int16_t> samples(frames * channelCount, 0);
    constexpr double kPi = 3.14159265358979323846;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const double time = static_cast<double>(frame) / sampleRate;
        const auto left = static_cast<std::int16_t>(
            14'000.0 * std::sin(2.0 * kPi * 440.0 * time));
        const auto right = static_cast<std::int16_t>(
            11'000.0 * std::sin(2.0 * kPi * 660.0 * time));
        samples[frame * channelCount] = left;
        if (channelCount == 2U) {
            samples[frame * channelCount + 1U] = right;
        }
    }

    Mp3Encoder encoder;
    std::string error;
    if (!encoder.begin(destination, settings, error)) {
        std::wcerr << L"MP3 " << sampleRate << L" Hz / "
                   << bitrate << L" bps begin failed: "
                   << std::wstring(error.begin(), error.end()) << L"\n";
        return false;
    }

    if (!encoder.writePcm16(samples, error) || !encoder.finish(error)) {
        std::wcerr << L"MP3 " << sampleRate << L" Hz / "
                   << bitrate << L" bps write/finalise failed: "
                   << std::wstring(error.begin(), error.end()) << L"\n";
        encoder.abort();
        return false;
    }

    std::error_code sizeError;
    const auto size = std::filesystem::file_size(destination, sizeError);
    const bool decoded = !sizeError && size > 0U &&
        inspectDecodedMp3(
            destination,
            sampleRate,
            static_cast<std::uint32_t>(channelCount),
            frames);
    std::error_code removeError;
    std::filesystem::remove(destination, removeError);
    if (sizeError || removeError || size == 0U || !decoded) {
        std::wcerr << L"MP3 test output was empty, undecodable, or could not be inspected.\n";
        return false;
    }

    std::wcout << L"PASS: product MP3 path " << sampleRate << L" Hz, "
               << (channelCount == 1 ? L"mono" : L"stereo")
               << L", " << bitrate << L" bps; " << size << L" bytes.\n";
    return true;
}

bool runRejectedMp3Bitrate(
    const std::filesystem::path& destination) {

    using namespace spokenloom::audio;

    EncoderSettings settings;
    settings.outputSampleRateHz = 48'000;
    settings.outputChannels = ChannelLayout::Mono;
    settings.targetBitrateBps = 137'000;

    Mp3Encoder encoder;
    std::string error;
    const bool accepted = encoder.begin(destination, settings, error);
    encoder.abort();

    std::error_code ignored;
    const bool fileExists = std::filesystem::exists(destination, ignored);
    if (accepted || fileExists || error.empty()) {
        std::wcerr << L"MP3 encoder accepted a non-standard bitrate or left a partial file.\n";
        std::filesystem::remove(destination, ignored);
        return false;
    }

    std::wcout << L"PASS: unsupported 137000 bps MP3 request rejected without a partial file.\n";
    return true;
}

} // namespace

int wmain() {
    std::wcout << L"Spokenloom Media Foundation MP3 runtime probe\n"
               << L"Target: 48000 Hz, mono, signed 16-bit PCM -> 128000 bps MP3\n";

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    printResult(L"CoInitializeEx", comResult);
    if (FAILED(comResult)) {
        return 2;
    }

    {
        const HRESULT mfResult = MFStartup(MF_VERSION, MFSTARTUP_FULL);
        printResult(L"MFStartup", mfResult);
        if (FAILED(mfResult)) {
            CoUninitialize();
            return 2;
        }
        MFShutdown();
    }

    const auto directory = std::filesystem::temp_directory_path();
    bool productPathSucceeded = runProductMp3Case(
        48'000,
        spokenloom::audio::ChannelLayout::Mono,
        128'000,
        directory / L"Spokenloom-Mp3-48k-Mono-128k-Probe.mp3");
    productPathSucceeded = runProductMp3Case(
        44'100,
        spokenloom::audio::ChannelLayout::Stereo,
        320'000,
        directory / L"Spokenloom-Mp3-44k-Stereo-320k-Probe.mp3") &&
        productPathSucceeded;
    productPathSucceeded = runProductMp3Case(
        32'000,
        spokenloom::audio::ChannelLayout::Mono,
        64'000,
        directory / L"Spokenloom-Mp3-32k-Mono-64k-Probe.mp3") &&
        productPathSucceeded;
    productPathSucceeded = runRejectedMp3Bitrate(
        directory / L"Spokenloom-Mp3-Invalid-Bitrate-Probe.mp3") &&
        productPathSucceeded;

    inspectInstalledMp3Transform();

    CoUninitialize();
    if (!productPathSucceeded) {
        std::wcerr << L"\nFAIL: the actual Spokenloom MP3 encoder path did not "
                      L"produce an MP3 file.\n";
        return 1;
    }

    std::wcout << L"\nPASS: the actual Spokenloom MP3 encoder path produced an MP3 file.\n";
    return 0;
}
