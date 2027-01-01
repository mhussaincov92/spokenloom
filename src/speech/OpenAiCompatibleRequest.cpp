#include "OpenAiCompatibleRequest.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <system_error>

namespace spokenloom::speech {
namespace {

std::wstring trim(std::wstring value) {
    const auto notSpace = [](wchar_t character) {
        return character != L' ' && character != L'\t' &&
            character != L'\r' && character != L'\n';
    };
    const auto first = std::find_if(value.begin(), value.end(), notSpace);
    const auto last = std::find_if(value.rbegin(), value.rend(), notSpace).base();
    if (first >= last) {
        return {};
    }
    return std::wstring(first, last);
}

std::wstring lowercase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t character) {
            return static_cast<wchar_t>(towlower(character));
        });
    return value;
}

bool ensureWinsockForAddressParsing() noexcept {
    static const bool ready = []() noexcept {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ready;
}

bool toUtf8(std::wstring_view value, std::string& output) {
    output.clear();
    if (value.empty()) {
        return true;
    }
    if (value.size() >
        static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }

    const int inputLength = static_cast<int>(value.size());
    const int required = WideCharToMultiByte(
        CP_UTF8,
        WC_ERR_INVALID_CHARS,
        value.data(),
        inputLength,
        nullptr,
        0,
        nullptr,
        nullptr);
    if (required <= 0) {
        return false;
    }

    output.resize(static_cast<std::size_t>(required));
    return WideCharToMultiByte(
        CP_UTF8,
        WC_ERR_INVALID_CHARS,
        value.data(),
        inputLength,
        output.data(),
        required,
        nullptr,
        nullptr) == required;
}

bool appendJsonString(
    std::string_view value,
    std::string& output) {

    static constexpr char hex[] = "0123456789abcdef";
    output.push_back('"');
    for (const unsigned char character : value) {
        switch (character) {
        case '"': output += "\\\""; break;
        case '\\': output += "\\\\"; break;
        case '\b': output += "\\b"; break;
        case '\f': output += "\\f"; break;
        case '\n': output += "\\n"; break;
        case '\r': output += "\\r"; break;
        case '\t': output += "\\t"; break;
        default:
            if (character < 0x20U) {
                output += "\\u00";
                output.push_back(hex[(character >> 4U) & 0x0FU]);
                output.push_back(hex[character & 0x0FU]);
            } else {
                output.push_back(static_cast<char>(character));
            }
            break;
        }
    }
    output.push_back('"');
    return true;
}

bool appendWideJsonString(
    std::wstring_view value,
    std::string& output) {
    std::string utf8;
    if (!toUtf8(value, utf8)) {
        return false;
    }
    return appendJsonString(utf8, output);
}

bool formatSpeed(double speed, std::string& output) {
    if (!std::isfinite(speed) || speed < 0.25 || speed > 4.0) {
        return false;
    }

    char buffer[64]{};
    const auto result = std::to_chars(
        buffer,
        buffer + sizeof(buffer),
        speed,
        std::chars_format::general,
        8);
    if (result.ec != std::errc{}) {
        return false;
    }
    output.assign(buffer, result.ptr);
    return true;
}

} // namespace

OpenAiCompatibleNetworkScope classifyOpenAiCompatibleHost(
    std::wstring_view rawHost) noexcept {

    try {
        std::wstring host(rawHost);
        host = lowercase(std::move(host));
        while (!host.empty() && host.back() == L'.') host.pop_back();

        if (host == L"localhost" ||
            (host.size() > 10U &&
             host.compare(host.size() - 10U, 10U, L".localhost") == 0)) {
            return OpenAiCompatibleNetworkScope::Loopback;
        }
        if (host.size() > 6U &&
            host.compare(host.size() - 6U, 6U, L".local") == 0) {
            return OpenAiCompatibleNetworkScope::PrivateNetwork;
        }

        if (!ensureWinsockForAddressParsing()) {
            return OpenAiCompatibleNetworkScope::UnclassifiedHost;
        }

        IN_ADDR ipv4{};
        if (InetPtonW(AF_INET, host.c_str(), &ipv4) == 1) {
            const auto address = ntohl(ipv4.S_un.S_addr);
            const unsigned int a = (address >> 24U) & 0xFFU;
            const unsigned int b = (address >> 16U) & 0xFFU;
            if (a == 127U) return OpenAiCompatibleNetworkScope::Loopback;
            if (a == 10U ||
                (a == 172U && b >= 16U && b <= 31U) ||
                (a == 192U && b == 168U) ||
                (a == 169U && b == 254U)) {
                return OpenAiCompatibleNetworkScope::PrivateNetwork;
            }
            return OpenAiCompatibleNetworkScope::PublicNetwork;
        }

        IN6_ADDR ipv6{};
        if (InetPtonW(AF_INET6, host.c_str(), &ipv6) == 1) {
            if (IN6_IS_ADDR_LOOPBACK(&ipv6)) {
                return OpenAiCompatibleNetworkScope::Loopback;
            }
            if (IN6_IS_ADDR_LINKLOCAL(&ipv6) ||
                (ipv6.u.Byte[0] & 0xFEU) == 0xFCU) {
                return OpenAiCompatibleNetworkScope::PrivateNetwork;
            }
            if (IN6_IS_ADDR_V4MAPPED(&ipv6)) {
                const unsigned int a = ipv6.u.Byte[12];
                const unsigned int b = ipv6.u.Byte[13];
                if (a == 127U) return OpenAiCompatibleNetworkScope::Loopback;
                if (a == 10U ||
                    (a == 172U && b >= 16U && b <= 31U) ||
                    (a == 192U && b == 168U) ||
                    (a == 169U && b == 254U)) {
                    return OpenAiCompatibleNetworkScope::PrivateNetwork;
                }
                return OpenAiCompatibleNetworkScope::PublicNetwork;
            }
            return OpenAiCompatibleNetworkScope::PublicNetwork;
        }

        return OpenAiCompatibleNetworkScope::UnclassifiedHost;
    } catch (...) {
        return OpenAiCompatibleNetworkScope::UnclassifiedHost;
    }
}

OpenAiCompatibleNetworkScope classifyOpenAiCompatibleBaseUrl(
    const std::wstring& baseUrl) noexcept {

    if (baseUrl.empty() ||
        baseUrl.size() > static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())) {
        return OpenAiCompatibleNetworkScope::UnclassifiedHost;
    }

    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(
            baseUrl.c_str(),
            static_cast<DWORD>(baseUrl.size()),
            0,
            &components) ||
        components.dwHostNameLength == 0U ||
        components.lpszHostName == nullptr) {
        return OpenAiCompatibleNetworkScope::UnclassifiedHost;
    }

    return classifyOpenAiCompatibleHost(std::wstring_view(
        components.lpszHostName, components.dwHostNameLength));
}

bool isLocalOpenAiCompatibleScope(
    OpenAiCompatibleNetworkScope scope) noexcept {
    return scope == OpenAiCompatibleNetworkScope::Loopback ||
        scope == OpenAiCompatibleNetworkScope::PrivateNetwork;
}

bool requiresOpenAiCompatibleApiKey(
    OpenAiCompatibleNetworkScope scope) noexcept {
    return !isLocalOpenAiCompatibleScope(scope);
}

bool resolveOpenAiCompatibleEndpoint(
    const std::wstring& rawBaseUrl,
    OpenAiCompatibleEndpoint& endpoint,
    std::wstring& error) {

    error.clear();
    endpoint = {};

    const std::wstring baseUrl = trim(rawBaseUrl);
    if (baseUrl.empty() ||
        baseUrl.size() > static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())) {
        error = L"Enter a speech API base URL.";
        return false;
    }

    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUserNameLength = static_cast<DWORD>(-1);
    components.dwPasswordLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(
            baseUrl.c_str(),
            static_cast<DWORD>(baseUrl.size()),
            0,
            &components)) {
        error = L"The speech API base URL is not a valid HTTP or HTTPS URL.";
        return false;
    }

    if (components.dwHostNameLength == 0U ||
        components.lpszHostName == nullptr ||
        components.dwUserNameLength != 0U ||
        components.dwPasswordLength != 0U ||
        components.dwExtraInfoLength != 0U) {
        error =
            L"The speech API URL must contain a host and must not contain "
            L"embedded credentials, a query string, or a fragment.";
        return false;
    }

    const bool secure = components.nScheme == INTERNET_SCHEME_HTTPS;
    const bool plainHttp = components.nScheme == INTERNET_SCHEME_HTTP;
    const std::wstring host(
        components.lpszHostName,
        components.dwHostNameLength);

    const OpenAiCompatibleNetworkScope scope =
        classifyOpenAiCompatibleHost(host);
    if (!secure && (!plainHttp || !isLocalOpenAiCompatibleScope(scope))) {
        error =
            L"Plain HTTP is allowed only for this PC or a private local-network address "
            L"(RFC1918 IPv4, IPv6 private/link-local, or a .local hostname). "
            L"Public internet addresses and unclassified hostnames require HTTPS.";
        return false;
    }

    std::wstring path = L"/";
    if (components.dwUrlPathLength != 0U &&
        components.lpszUrlPath != nullptr) {
        path.assign(
            components.lpszUrlPath,
            components.dwUrlPathLength);
    }

    while (path.size() > 1U && path.back() == L'/') {
        path.pop_back();
    }

    constexpr std::wstring_view speechSuffix = L"/audio/speech";
    if (path.size() < speechSuffix.size() ||
        path.compare(
            path.size() - speechSuffix.size(),
            speechSuffix.size(),
            speechSuffix) != 0) {
        if (path == L"/") {
            path.clear();
        }
        path += speechSuffix;
    }

    endpoint.host = host;
    endpoint.path = std::move(path);
    endpoint.port = components.nPort;
    endpoint.requestFlags = secure ? WINHTTP_FLAG_SECURE : 0UL;
    endpoint.directConnection = isLocalOpenAiCompatibleScope(scope);
    return true;
}

bool buildOpenAiCompatibleSpeechRequest(
    const OpenAiCompatibleSpeechSettings& settings,
    std::wstring_view text,
    std::string& jsonBody,
    std::wstring& error) {

    error.clear();
    jsonBody.clear();

    if (settings.model.empty()) {
        error = L"Enter a model name for the speech service.";
        return false;
    }
    if (settings.voice.empty()) {
        error = L"Enter a voice name for the speech service.";
        return false;
    }
    if (text.empty()) {
        error = L"There is no text to send to the speech service.";
        return false;
    }
    if (text.size() > 4096U) {
        error = L"This speech request is longer than the 4096-character compatibility limit.";
        return false;
    }

    OpenAiCompatibleEndpoint endpoint;
    if (!resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error)) {
        return false;
    }

    if (settings.sendSpeed &&
        (!std::isfinite(settings.speed) ||
         settings.speed < 0.25 ||
         settings.speed > 4.0)) {
        error = L"Speech speed must be between 0.25 and 4.0.";
        return false;
    }

    jsonBody.reserve(text.size() * 4U + 256U);
    jsonBody += "{\"model\":";
    if (!appendWideJsonString(settings.model, jsonBody)) {
        error = L"The model name contains invalid Unicode.";
        jsonBody.clear();
        return false;
    }

    jsonBody += ",\"input\":";
    if (!appendWideJsonString(text, jsonBody)) {
        error = L"The input text contains invalid Unicode.";
        jsonBody.clear();
        return false;
    }

    jsonBody += ",\"voice\":";
    if (!appendWideJsonString(settings.voice, jsonBody)) {
        error = L"The voice name contains invalid Unicode.";
        jsonBody.clear();
        return false;
    }

    jsonBody += ",\"response_format\":\"wav\"";

    if (!settings.instructions.empty()) {
        jsonBody += ",\"instructions\":";
        if (!appendWideJsonString(settings.instructions, jsonBody)) {
            error = L"The speech instructions contain invalid Unicode.";
            jsonBody.clear();
            return false;
        }
    }

    if (settings.sendSpeed) {
        std::string speed;
        if (!formatSpeed(settings.speed, speed)) {
            error = L"Speech speed could not be formatted.";
            jsonBody.clear();
            return false;
        }
        jsonBody += ",\"speed\":";
        jsonBody += speed;
    }

    jsonBody.push_back('}');
    return true;
}

} // namespace spokenloom::speech
