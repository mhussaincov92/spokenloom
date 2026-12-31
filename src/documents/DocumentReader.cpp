#include "DocumentReader.h"

#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#ifdef SPOKENLOOM_ENABLE_PDFIUM
#include "../app/resource.h"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <fstream>
#include <limits>
#include <mutex>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include <miniz.h>
#include <pugixml.hpp>

namespace spokenloom::documents {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint64_t kMaximumPlainTextBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaximumArchiveBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaximumXmlEntryBytes = 128ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaximumTotalUncompressedBytes = 512ULL * 1024ULL * 1024ULL;
constexpr mz_uint kMaximumArchiveEntries = 50'000;

class ComApartment final {
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {
        shouldUninitialize_ = SUCCEEDED(result_);
    }

    ~ComApartment() {
        if (shouldUninitialize_) {
            CoUninitialize();
        }
    }

    [[nodiscard]] HRESULT result() const noexcept {
        return result_;
    }

private:
    HRESULT result_{E_FAIL};
    bool shouldUninitialize_{false};
};

bool readFileBytes(
    const std::filesystem::path& path,
    std::uint64_t maximumBytes,
    std::vector<unsigned char>& bytes,
    std::string& error) {

    bytes.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "Could not open the source document.";
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length < 0) {
        error = "Could not determine the source document size.";
        return false;
    }
    if (static_cast<std::uint64_t>(length) > maximumBytes) {
        error = "The source document is larger than Spokenloom's safe import limit.";
        return false;
    }

    file.seekg(0, std::ios::beg);
    bytes.resize(static_cast<std::size_t>(length));
    if (!bytes.empty() &&
        !file.read(
            reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()))) {
        error = "Could not read the complete source document.";
        bytes.clear();
        return false;
    }

    return true;
}

bool decodeTextBytes(
    const unsigned char* data,
    std::size_t size,
    std::wstring& text,
    std::string& error) {

    text.clear();
    error.clear();

    if (data == nullptr || size == 0) {
        return true;
    }

    if (size >= 2 && data[0] == 0xff && data[1] == 0xfe) {
        if (((size - 2U) % sizeof(wchar_t)) != 0U) {
            error = "The UTF-16 little-endian text has an incomplete code unit.";
            return false;
        }
        const auto* wideData = reinterpret_cast<const wchar_t*>(data + 2U);
        text.assign(wideData, wideData + (size - 2U) / sizeof(wchar_t));
        return true;
    }

    if (size >= 2 && data[0] == 0xfe && data[1] == 0xff) {
        error = "UTF-16 big-endian text is not supported yet. Save it as UTF-8 or UTF-16 little-endian.";
        return false;
    }

    std::size_t offset = 0;
    if (size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) {
        offset = 3;
    }

    if (size - offset > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        error = "The text document is too large to decode.";
        return false;
    }

    const int inputLength = static_cast<int>(size - offset);
    if (inputLength == 0) {
        return true;
    }

    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int required = MultiByteToWideChar(
        codePage,
        flags,
        reinterpret_cast<const char*>(data + offset),
        inputLength,
        nullptr,
        0);

    if (required == 0) {
        codePage = CP_ACP;
        flags = 0;
        required = MultiByteToWideChar(
            codePage,
            flags,
            reinterpret_cast<const char*>(data + offset),
            inputLength,
            nullptr,
            0);
    }

    if (required <= 0) {
        error = "Spokenloom could not decode this text. Use UTF-8 or UTF-16 little-endian.";
        return false;
    }

    text.resize(static_cast<std::size_t>(required));
    if (MultiByteToWideChar(
            codePage,
            flags,
            reinterpret_cast<const char*>(data + offset),
            inputLength,
            text.data(),
            required) != required) {
        text.clear();
        error = "Spokenloom could not decode the complete text document.";
        return false;
    }

    return true;
}

bool utf8ToWide(std::string_view source, std::wstring& destination) {
    destination.clear();
    if (source.empty()) {
        return true;
    }
    if (source.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }

    const int sourceLength = static_cast<int>(source.size());
    const int required = MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        source.data(),
        sourceLength,
        nullptr,
        0);
    if (required <= 0) {
        return false;
    }

    destination.resize(static_cast<std::size_t>(required));
    return MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        source.data(),
        sourceLength,
        destination.data(),
        required) == required;
}

std::string localName(const char* qualifiedName) {
    if (qualifiedName == nullptr) {
        return {};
    }
    const std::string name(qualifiedName);
    const std::size_t separator = name.find_last_of(':');
    return separator == std::string::npos
        ? name
        : name.substr(separator + 1U);
}

pugi::xml_node findDescendant(
    const pugi::xml_node& parent,
    std::string_view wantedName) {

    for (pugi::xml_node child = parent.first_child();
         child;
         child = child.next_sibling()) {
        if (child.type() == pugi::node_element &&
            localName(child.name()) == wantedName) {
            return child;
        }
        const pugi::xml_node nested = findDescendant(child, wantedName);
        if (nested) {
            return nested;
        }
    }
    return {};
}

bool isBlockElement(std::string_view name, bool wordDocument) {
    if (wordDocument) {
        return name == "p" || name == "tr" || name == "tbl";
    }

    return name == "p" || name == "div" || name == "li" ||
        name == "h1" || name == "h2" || name == "h3" ||
        name == "h4" || name == "h5" || name == "h6" ||
        name == "section" || name == "article" ||
        name == "blockquote" || name == "pre" ||
        name == "tr" || name == "table";
}

void appendNewline(std::wstring& output) {
    while (!output.empty() &&
           (output.back() == L' ' || output.back() == L'\t')) {
        output.pop_back();
    }
    if (!output.empty() && output.back() != L'\n') {
        output.push_back(L'\n');
    }
}

bool appendXmlText(
    const pugi::xml_node& node,
    std::wstring& output,
    bool wordDocument) {

    if (node.type() == pugi::node_pcdata ||
        node.type() == pugi::node_cdata) {
        std::wstring decoded;
        if (!utf8ToWide(node.value(), decoded)) {
            return false;
        }
        output += decoded;
        return true;
    }

    if (node.type() != pugi::node_element &&
        node.type() != pugi::node_document) {
        return true;
    }

    const std::string name = node.type() == pugi::node_element
        ? localName(node.name())
        : std::string{};

    if (wordDocument) {
        if (name == "del" || name == "moveFrom" ||
            name == "instrText" || name == "delText") {
            return true;
        }
        if (name == "tab") {
            output.push_back(L'\t');
            return true;
        }
        if (name == "br" || name == "cr") {
            output.push_back(L'\n');
            return true;
        }
    } else {
        if (name == "script" || name == "style" ||
            name == "head" || name == "svg" ||
            name == "math") {
            return true;
        }
        if (name == "br" || name == "hr") {
            output.push_back(L'\n');
            return true;
        }
        if (name == "img") {
            const char* alt = node.attribute("alt").value();
            if (alt != nullptr && *alt != '\0') {
                std::wstring decoded;
                if (!utf8ToWide(alt, decoded)) {
                    return false;
                }
                output += decoded;
                output.push_back(L'\n');
            }
            return true;
        }
    }

    const bool block = isBlockElement(name, wordDocument);
    if (block) {
        appendNewline(output);
    }

    for (pugi::xml_node child = node.first_child();
         child;
         child = child.next_sibling()) {
        if (!appendXmlText(child, output, wordDocument)) {
            return false;
        }
    }

    if (block) {
        appendNewline(output);
    }
    return true;
}

void tidyDocumentText(std::wstring& text) {
    std::wstring normalised;
    normalised.reserve(text.size());

    bool previousWasCarriageReturn = false;
    for (wchar_t character : text) {
        if (character == L'\r') {
            normalised.push_back(L'\n');
            previousWasCarriageReturn = true;
        } else if (character == L'\n') {
            if (!previousWasCarriageReturn) {
                normalised.push_back(L'\n');
            }
            previousWasCarriageReturn = false;
        } else {
            previousWasCarriageReturn = false;
            normalised.push_back(character);
        }
    }

    std::wstring compact;
    compact.reserve(normalised.size());
    unsigned int consecutiveNewlines = 0;
    for (wchar_t character : normalised) {
        if (character == L'\n') {
            ++consecutiveNewlines;
            if (consecutiveNewlines <= 2U) {
                compact.push_back(character);
            }
        } else {
            consecutiveNewlines = 0;
            compact.push_back(character);
        }
    }

    while (!compact.empty() &&
           (compact.front() == L'\n' ||
            compact.front() == L' ' ||
            compact.front() == L'\t')) {
        compact.erase(compact.begin());
    }
    while (!compact.empty() &&
           (compact.back() == L'\n' ||
            compact.back() == L' ' ||
            compact.back() == L'\t')) {
        compact.pop_back();
    }

    text.swap(compact);
}

struct ZipArchive {
    mz_zip_archive handle{};
    std::vector<unsigned char> bytes;
    std::uint64_t totalUncompressedBytes{0};
    bool open{false};

    ~ZipArchive() {
        if (open) {
            mz_zip_reader_end(&handle);
        }
    }
};

bool openZipArchive(
    const std::filesystem::path& path,
    ZipArchive& archive,
    std::string& error) {

    if (!readFileBytes(path, kMaximumArchiveBytes, archive.bytes, error)) {
        return false;
    }
    if (archive.bytes.empty()) {
        error = "The ZIP-based document is empty.";
        return false;
    }

    if (!mz_zip_reader_init_mem(
            &archive.handle,
            archive.bytes.data(),
            archive.bytes.size(),
            0)) {
        error = "The document is not a valid, readable ZIP-based package.";
        return false;
    }

    archive.open = true;
    const mz_uint entries = mz_zip_reader_get_num_files(&archive.handle);
    if (entries == 0 || entries > kMaximumArchiveEntries) {
        error = "The document package has an invalid or excessive number of entries.";
        return false;
    }

    return true;
}

bool readZipEntry(
    ZipArchive& archive,
    const std::string& name,
    std::string& content,
    std::string& error) {

    content.clear();

    const int index = mz_zip_reader_locate_file(
        &archive.handle,
        name.c_str(),
        nullptr,
        MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (index < 0) {
        error = "The document package is missing a required file: " + name;
        return false;
    }

    mz_zip_archive_file_stat information{};
    if (!mz_zip_reader_file_stat(
            &archive.handle,
            static_cast<mz_uint>(index),
            &information)) {
        error = "Could not inspect a file inside the document package.";
        return false;
    }

    if (information.m_uncomp_size > kMaximumXmlEntryBytes) {
        error = "A document XML section is larger than the safe import limit.";
        return false;
    }
    if (information.m_uncomp_size >
        kMaximumTotalUncompressedBytes - archive.totalUncompressedBytes) {
        error = "The document package expands beyond Spokenloom's total safe import limit.";
        return false;
    }

    std::size_t extractedSize = 0;
    void* extracted = mz_zip_reader_extract_to_heap(
        &archive.handle,
        static_cast<mz_uint>(index),
        &extractedSize,
        0);
    if (extracted == nullptr) {
        error = "Could not decompress a file inside the document package.";
        return false;
    }

    if (extractedSize != information.m_uncomp_size) {
        mz_free(extracted);
        error = "A document package entry did not decompress to its declared size.";
        return false;
    }

    content.assign(
        static_cast<const char*>(extracted),
        extractedSize);
    mz_free(extracted);
    archive.totalUncompressedBytes += extractedSize;
    return true;
}

bool parseXml(
    const std::string& bytes,
    pugi::xml_document& document,
    std::string& error) {

    const pugi::xml_parse_result parsed = document.load_buffer(
        bytes.data(),
        bytes.size(),
        pugi::parse_default | pugi::parse_ws_pcdata,
        pugi::encoding_utf8);
    if (!parsed) {
        error = std::string("The document contains invalid XML: ") +
            parsed.description();
        return false;
    }
    return true;
}

bool readDocx(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error) {

    ZipArchive archive;
    if (!openZipArchive(path, archive, error)) {
        return false;
    }

    std::string documentXml;
    if (!readZipEntry(
            archive,
            "word/document.xml",
            documentXml,
            error)) {
        return false;
    }

    pugi::xml_document document;
    if (!parseXml(documentXml, document, error)) {
        return false;
    }

    const pugi::xml_node body = findDescendant(document, "body");
    if (!body) {
        error = "The Word document has no main document body.";
        return false;
    }

    text.clear();
    if (!appendXmlText(body, text, true)) {
        error = "The Word document contains text that could not be decoded.";
        text.clear();
        return false;
    }
    tidyDocumentText(text);

    if (text.empty()) {
        error = "The Word document does not contain readable body text.";
        return false;
    }
    return true;
}

std::string decodeUriPath(std::string href) {
    const std::size_t fragment = href.find_first_of("?#");
    if (fragment != std::string::npos) {
        href.resize(fragment);
    }

    std::string decoded;
    decoded.reserve(href.size());
    for (std::size_t index = 0; index < href.size(); ++index) {
        if (href[index] == '%' && index + 2U < href.size()) {
            const auto hexValue = [](char character) -> int {
                if (character >= '0' && character <= '9') {
                    return character - '0';
                }
                if (character >= 'a' && character <= 'f') {
                    return character - 'a' + 10;
                }
                if (character >= 'A' && character <= 'F') {
                    return character - 'A' + 10;
                }
                return -1;
            };
            const int high = hexValue(href[index + 1U]);
            const int low = hexValue(href[index + 2U]);
            if (high >= 0 && low >= 0) {
                decoded.push_back(static_cast<char>((high << 4) | low));
                index += 2U;
                continue;
            }
        }
        decoded.push_back(href[index]);
    }
    return decoded;
}

bool resolveArchivePath(
    const std::string& baseFile,
    const std::string& href,
    std::string& resolved) {

    const std::string decodedHref = decodeUriPath(href);
    std::vector<std::string> components;

    const std::size_t baseSlash = baseFile.find_last_of('/');
    const std::string baseDirectory = baseSlash == std::string::npos
        ? std::string{}
        : baseFile.substr(0, baseSlash);

    auto consume = [&components](const std::string& value) -> bool {
        std::size_t offset = 0;
        while (offset <= value.size()) {
            const std::size_t slash = value.find('/', offset);
            const std::size_t end =
                slash == std::string::npos ? value.size() : slash;
            const std::string part = value.substr(offset, end - offset);
            if (part.empty() || part == ".") {
                // No path component.
            } else if (part == "..") {
                if (components.empty()) {
                    return false;
                }
                components.pop_back();
            } else {
                components.push_back(part);
            }
            if (slash == std::string::npos) {
                break;
            }
            offset = slash + 1U;
        }
        return true;
    };

    if (!consume(baseDirectory) || !consume(decodedHref)) {
        return false;
    }

    resolved.clear();
    for (const auto& component : components) {
        if (!resolved.empty()) {
            resolved.push_back('/');
        }
        resolved += component;
    }
    return !resolved.empty();
}

struct EpubManifestItem {
    std::string href;
    std::string mediaType;
    std::string properties;
};

bool readEpub(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error) {

    ZipArchive archive;
    if (!openZipArchive(path, archive, error)) {
        return false;
    }

    std::string containerXml;
    if (!readZipEntry(
            archive,
            "META-INF/container.xml",
            containerXml,
            error)) {
        return false;
    }

    pugi::xml_document container;
    if (!parseXml(containerXml, container, error)) {
        return false;
    }

    const pugi::xml_node rootfile = findDescendant(container, "rootfile");
    if (!rootfile) {
        error = "The EPUB package does not identify its book contents.";
        return false;
    }

    const std::string opfPath = rootfile.attribute("full-path").as_string();
    if (opfPath.empty()) {
        error = "The EPUB package has an empty content-package path.";
        return false;
    }

    std::string opfXml;
    if (!readZipEntry(archive, opfPath, opfXml, error)) {
        return false;
    }

    pugi::xml_document package;
    if (!parseXml(opfXml, package, error)) {
        return false;
    }

    const pugi::xml_node manifest = findDescendant(package, "manifest");
    const pugi::xml_node spine = findDescendant(package, "spine");
    if (!manifest || !spine) {
        error = "The EPUB package is missing its manifest or reading order.";
        return false;
    }

    std::map<std::string, EpubManifestItem> items;
    for (pugi::xml_node item = manifest.first_child();
         item;
         item = item.next_sibling()) {
        if (item.type() != pugi::node_element ||
            localName(item.name()) != "item") {
            continue;
        }

        const std::string id = item.attribute("id").as_string();
        if (id.empty()) {
            continue;
        }

        items[id] = EpubManifestItem{
            item.attribute("href").as_string(),
            item.attribute("media-type").as_string(),
            item.attribute("properties").as_string()
        };
    }

    text.clear();
    std::size_t chapterCount = 0;

    for (pugi::xml_node itemRef = spine.first_child();
         itemRef;
         itemRef = itemRef.next_sibling()) {
        if (itemRef.type() != pugi::node_element ||
            localName(itemRef.name()) != "itemref") {
            continue;
        }

        const std::string idRef = itemRef.attribute("idref").as_string();
        const auto found = items.find(idRef);
        if (found == items.end()) {
            error = "The EPUB reading order refers to a missing manifest item.";
            text.clear();
            return false;
        }

        const EpubManifestItem& manifestItem = found->second;
        if (manifestItem.mediaType != "application/xhtml+xml" &&
            manifestItem.mediaType != "text/html") {
            continue;
        }

        std::string chapterPath;
        if (!resolveArchivePath(opfPath, manifestItem.href, chapterPath)) {
            error = "The EPUB contains a chapter path that escapes its package.";
            text.clear();
            return false;
        }

        std::string chapterXml;
        if (!readZipEntry(archive, chapterPath, chapterXml, error)) {
            text.clear();
            return false;
        }

        pugi::xml_document chapter;
        if (!parseXml(chapterXml, chapter, error)) {
            text.clear();
            return false;
        }

        pugi::xml_node body = findDescendant(chapter, "body");
        if (!body) {
            body = chapter;
        }

        std::wstring chapterText;
        if (!appendXmlText(body, chapterText, false)) {
            error = "An EPUB chapter contains text that could not be decoded.";
            text.clear();
            return false;
        }
        tidyDocumentText(chapterText);

        if (!chapterText.empty()) {
            if (!text.empty()) {
                text += L"\n\n";
            }
            text += chapterText;
            ++chapterCount;
        }
    }

    if (text.empty() || chapterCount == 0) {
        error = "The EPUB book has no readable chapters in its spine reading order.";
        return false;
    }

    return true;
}

bool readStorageStream(
    IStorage* storage,
    const wchar_t* streamName,
    std::vector<unsigned char>& bytes,
    std::string& error) {

    bytes.clear();
    ComPtr<IStream> stream;
    const HRESULT openResult = storage->OpenStream(
        streamName,
        nullptr,
        STGM_READ | STGM_SHARE_EXCLUSIVE,
        0,
        stream.GetAddressOf());
    if (FAILED(openResult) || stream == nullptr) {
        error = "The legacy Word document is missing a required internal stream.";
        return false;
    }

    STATSTG information{};
    const HRESULT statResult = stream->Stat(&information, STATFLAG_NONAME);
    if (FAILED(statResult) ||
        information.cbSize.QuadPart > kMaximumArchiveBytes ||
        information.cbSize.QuadPart >
            static_cast<ULONGLONG>((std::numeric_limits<std::size_t>::max)())) {
        error = "A legacy Word document stream is invalid or larger than the safe import limit.";
        return false;
    }

    const std::size_t expectedSize =
        static_cast<std::size_t>(information.cbSize.QuadPart);
    bytes.resize(expectedSize);

    std::size_t offset = 0;
    while (offset < expectedSize) {
        const ULONG requested = static_cast<ULONG>((std::min)(
            expectedSize - offset,
            static_cast<std::size_t>(64U * 1024U)));
        ULONG received = 0;
        const HRESULT readResult = stream->Read(
            bytes.data() + offset,
            requested,
            &received);
        if (FAILED(readResult) || received == 0 || received > requested) {
            bytes.clear();
            error = "Windows could not read a complete legacy Word document stream.";
            return false;
        }
        offset += received;
    }

    return true;
}

bool readLittleEndian16(
    const std::vector<unsigned char>& bytes,
    std::size_t offset,
    std::uint16_t& value) {

    if (offset > bytes.size() || bytes.size() - offset < 2U) {
        return false;
    }
    value = static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
    return true;
}

bool readLittleEndian32(
    const std::vector<unsigned char>& bytes,
    std::size_t offset,
    std::uint32_t& value) {

    if (offset > bytes.size() || bytes.size() - offset < 4U) {
        return false;
    }
    value =
        static_cast<std::uint32_t>(bytes[offset]) |
        (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
        (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
        (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
    return true;
}

bool legacyFibPairCount(std::uint16_t nFib, std::uint16_t& pairCount) {
    switch (nFib) {
    case 0x00C1:
        pairCount = 0x005D;
        return true;
    case 0x00D9:
        pairCount = 0x006C;
        return true;
    case 0x0101:
        pairCount = 0x0088;
        return true;
    case 0x010C:
        pairCount = 0x00A4;
        return true;
    case 0x0112:
        pairCount = 0x00B7;
        return true;
    default:
        return false;
    }
}

UINT legacyAnsiCodePage(std::uint16_t languageId) {
    wchar_t codePageText[16]{};
    const LCID locale = MAKELCID(languageId, SORT_DEFAULT);
    const int length = GetLocaleInfoW(
        locale,
        LOCALE_IDEFAULTANSICODEPAGE,
        codePageText,
        static_cast<int>(std::size(codePageText)));
    if (length > 1) {
        wchar_t* end = nullptr;
        const unsigned long parsed = std::wcstoul(codePageText, &end, 10);
        if (end != codePageText && parsed > 0 &&
            parsed <= static_cast<unsigned long>((std::numeric_limits<UINT>::max)())) {
            return static_cast<UINT>(parsed);
        }
    }
    return GetACP();
}

wchar_t legacySpecialAnsiCharacter(unsigned char value) {
    switch (value) {
    case 0x82: return L'\u201A';
    case 0x83: return L'\u0192';
    case 0x84: return L'\u201E';
    case 0x85: return L'\u2026';
    case 0x86: return L'\u2020';
    case 0x87: return L'\u2021';
    case 0x88: return L'\u02C6';
    case 0x89: return L'\u2030';
    case 0x8A: return L'\u0160';
    case 0x8B: return L'\u2039';
    case 0x8C: return L'\u0152';
    case 0x91: return L'\u2018';
    case 0x92: return L'\u2019';
    case 0x93: return L'\u201C';
    case 0x94: return L'\u201D';
    case 0x95: return L'\u2022';
    case 0x96: return L'\u2013';
    case 0x97: return L'\u2014';
    case 0x98: return L'\u02DC';
    case 0x99: return L'\u2122';
    case 0x9A: return L'\u0161';
    case 0x9B: return L'\u203A';
    case 0x9C: return L'\u0153';
    case 0x9F: return L'\u0178';
    default: return L'\0';
    }
}

void appendLegacyWordCharacter(wchar_t character, std::wstring& output) {
    if (character == L'\r' || character == L'\n' ||
        character == L'\v' || character == L'\f') {
        output.push_back(L'\n');
    } else if (character == L'\t' || character == L'\a') {
        // Word uses 0x0007 for an end-of-cell marker in table text.
        output.push_back(L'\t');
    } else if (character >= 0x20) {
        output.push_back(character);
    }
    // Other low control characters are Word layout/field markers, not prose.
}

bool appendLegacyCompressedText(
    const unsigned char* source,
    std::size_t characterCount,
    UINT codePage,
    std::wstring& output) {

    if (source == nullptr && characterCount != 0) {
        return false;
    }

    for (std::size_t index = 0; index < characterCount; ++index) {
        const unsigned char value = source[index];
        const wchar_t special = legacySpecialAnsiCharacter(value);
        if (special != L'\0') {
            appendLegacyWordCharacter(special, output);
            continue;
        }

        wchar_t converted[2]{};
        const char byte = static_cast<char>(value);
        const int convertedCount = MultiByteToWideChar(
            codePage,
            0,
            &byte,
            1,
            converted,
            static_cast<int>(std::size(converted)));
        if (convertedCount <= 0) {
            appendLegacyWordCharacter(L'\uFFFD', output);
            continue;
        }
        for (int item = 0; item < convertedCount; ++item) {
            appendLegacyWordCharacter(converted[item], output);
        }
    }
    return true;
}

bool readLegacyDoc(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error) {

    ComApartment apartment;
    if (FAILED(apartment.result()) &&
        apartment.result() != RPC_E_CHANGED_MODE) {
        error = "Windows COM could not be initialised for legacy Word document import.";
        return false;
    }

    ComPtr<IStorage> storage;
    const HRESULT storageResult = StgOpenStorage(
        path.c_str(),
        nullptr,
        STGM_READ | STGM_SHARE_DENY_WRITE,
        nullptr,
        0,
        storage.GetAddressOf());
    if (FAILED(storageResult) || storage == nullptr) {
        error =
            "This DOC file is not a readable Word OLE compound document. "
            "No Windows Search IFilter or cloud service is used for DOC import.";
        return false;
    }

    std::vector<unsigned char> wordDocument;
    if (!readStorageStream(
            storage.Get(),
            L"WordDocument",
            wordDocument,
            error)) {
        return false;
    }

    std::uint16_t signature = 0;
    std::uint16_t nFib = 0;
    std::uint16_t languageId = 0;
    std::uint16_t flags = 0;
    if (!readLittleEndian16(wordDocument, 0, signature) ||
        !readLittleEndian16(wordDocument, 2, nFib) ||
        !readLittleEndian16(wordDocument, 6, languageId) ||
        !readLittleEndian16(wordDocument, 10, flags) ||
        signature != 0xA5EC) {
        error = "The DOC file does not contain a valid Word File Information Block.";
        return false;
    }

    if ((flags & 0x0100U) != 0U) {
        error = "This DOC document is password-protected or encrypted. Password-based decryption is not supported.";
        return false;
    }

    std::uint16_t expectedPairCount = 0;
    if (!legacyFibPairCount(nFib, expectedPairCount)) {
        error = "This DOC file uses an unsupported Word binary format version.";
        return false;
    }

    std::size_t cursor = 32U;
    std::uint16_t wordCount = 0;
    if (!readLittleEndian16(wordDocument, cursor, wordCount) ||
        wordCount != 14U) {
        error = "The DOC File Information Block has an invalid FibRgW section.";
        return false;
    }
    cursor += 2U;
    if (cursor > wordDocument.size() ||
        wordCount > (wordDocument.size() - cursor) / 2U) {
        error = "The DOC File Information Block is truncated.";
        return false;
    }
    cursor += static_cast<std::size_t>(wordCount) * 2U;

    std::uint16_t longCount = 0;
    if (!readLittleEndian16(wordDocument, cursor, longCount) ||
        longCount != 22U) {
        error = "The DOC File Information Block has an invalid FibRgLw section.";
        return false;
    }
    cursor += 2U;
    const std::size_t fibRgLwOffset = cursor;
    if (cursor > wordDocument.size() ||
        longCount > (wordDocument.size() - cursor) / 4U) {
        error = "The DOC File Information Block is truncated.";
        return false;
    }

    std::uint32_t cbMac = 0;
    std::uint32_t ccpText = 0;
    if (!readLittleEndian32(wordDocument, fibRgLwOffset, cbMac) ||
        !readLittleEndian32(wordDocument, fibRgLwOffset + 12U, ccpText) ||
        cbMac < 32U ||
        cbMac > wordDocument.size() ||
        ccpText == 0U ||
        ccpText > 128U * 1024U * 1024U) {
        error = "The DOC File Information Block contains invalid main-document size values.";
        return false;
    }
    cursor += static_cast<std::size_t>(longCount) * 4U;

    std::uint16_t pairCount = 0;
    if (!readLittleEndian16(wordDocument, cursor, pairCount) ||
        pairCount != expectedPairCount) {
        error = "The DOC File Information Block has an unsupported fc/lcb layout.";
        return false;
    }
    cursor += 2U;
    constexpr std::size_t kFcClxPairIndex = 33U;
    if (cursor > wordDocument.size() ||
        static_cast<std::size_t>(pairCount) >
            (wordDocument.size() - cursor) / 8U ||
        pairCount <= kFcClxPairIndex ||
        static_cast<std::uint64_t>(cursor) +
            static_cast<std::uint64_t>(pairCount) * 8U > cbMac) {
        error = "The DOC File Information Block is truncated before its text index.";
        return false;
    }

    std::uint32_t fcClx = 0;
    std::uint32_t lcbClx = 0;
    const std::size_t fcClxPairOffset =
        cursor + kFcClxPairIndex * 8U;
    if (!readLittleEndian32(wordDocument, fcClxPairOffset, fcClx) ||
        !readLittleEndian32(wordDocument, fcClxPairOffset + 4U, lcbClx) ||
        lcbClx == 0U ||
        lcbClx > 16U * 1024U * 1024U) {
        error = "The DOC File Information Block contains an invalid text index.";
        return false;
    }

    const wchar_t* tableStreamName =
        (flags & 0x0200U) != 0U ? L"1Table" : L"0Table";
    std::vector<unsigned char> tableStream;
    if (!readStorageStream(
            storage.Get(),
            tableStreamName,
            tableStream,
            error)) {
        return false;
    }

    const std::uint64_t clxEnd =
        static_cast<std::uint64_t>(fcClx) + lcbClx;
    if (clxEnd > tableStream.size()) {
        error = "The DOC text index points outside its table stream.";
        return false;
    }

    std::size_t clxCursor = fcClx;
    const std::size_t clxLimit = static_cast<std::size_t>(clxEnd);
    std::size_t pieceTableOffset = 0;
    std::size_t pieceTableSize = 0;
    bool foundPieceTable = false;

    while (clxCursor < clxLimit) {
        const unsigned char recordType = tableStream[clxCursor++];
        if (recordType == 0x01U) {
            if (clxCursor > clxLimit || clxLimit - clxCursor < 2U) {
                error = "The DOC text index contains a truncated formatting record.";
                return false;
            }
            std::uint16_t grpprlSize = 0;
            if (!readLittleEndian16(tableStream, clxCursor, grpprlSize)) {
                error = "The DOC text index contains a truncated formatting record.";
                return false;
            }
            clxCursor += 2U;
            if (grpprlSize > clxLimit - clxCursor) {
                error = "The DOC text index contains an oversized formatting record.";
                return false;
            }
            clxCursor += grpprlSize;
            continue;
        }

        if (recordType != 0x02U) {
            error = "The DOC text index contains an unknown record type.";
            return false;
        }
        if (clxCursor > clxLimit || clxLimit - clxCursor < 4U) {
            error = "The DOC text index contains a truncated piece-table header.";
            return false;
        }

        std::uint32_t declaredPieceTableSize = 0;
        if (!readLittleEndian32(tableStream, clxCursor, declaredPieceTableSize)) {
            error = "The DOC text index contains a truncated piece-table header.";
            return false;
        }
        clxCursor += 4U;
        if (declaredPieceTableSize == 0U ||
            declaredPieceTableSize > clxLimit - clxCursor ||
            clxCursor + declaredPieceTableSize != clxLimit) {
            error = "The DOC piece table has an invalid size or trailing data.";
            return false;
        }

        pieceTableOffset = clxCursor;
        pieceTableSize = declaredPieceTableSize;
        foundPieceTable = true;
        break;
    }

    if (!foundPieceTable ||
        pieceTableSize < 16U ||
        (pieceTableSize - 4U) % 12U != 0U) {
        error = "The DOC document has no valid Word text piece table.";
        return false;
    }

    const std::size_t pieceCount = (pieceTableSize - 4U) / 12U;
    if (pieceCount == 0U || pieceCount > 1'000'000U) {
        error = "The DOC document has an invalid or excessive number of text pieces.";
        return false;
    }

    const std::size_t cpArrayOffset = pieceTableOffset;
    const std::size_t pcdArrayOffset =
        pieceTableOffset + (pieceCount + 1U) * 4U;

    std::uint32_t firstCp = 0;
    if (!readLittleEndian32(tableStream, cpArrayOffset, firstCp) ||
        firstCp != 0U) {
        error = "The DOC text piece table does not begin at the start of the main document.";
        return false;
    }

    std::uint32_t previousCp = 0;
    for (std::size_t cpIndex = 1U; cpIndex <= pieceCount; ++cpIndex) {
        std::uint32_t currentCp = 0;
        if (!readLittleEndian32(
                tableStream,
                cpArrayOffset + cpIndex * 4U,
                currentCp) ||
            currentCp <= previousCp) {
            error = "The DOC text piece table contains duplicate or out-of-order positions.";
            return false;
        }
        previousCp = currentCp;
    }

    if (previousCp < ccpText) {
        error = "The DOC text piece table does not cover the complete main document.";
        return false;
    }

    const UINT codePage = legacyAnsiCodePage(languageId);
    text.clear();
    text.reserve(static_cast<std::size_t>(ccpText));

    for (std::size_t pieceIndex = 0;
         pieceIndex < pieceCount;
         ++pieceIndex) {

        std::uint32_t pieceStartCp = 0;
        std::uint32_t pieceEndCp = 0;
        if (!readLittleEndian32(
                tableStream,
                cpArrayOffset + pieceIndex * 4U,
                pieceStartCp) ||
            !readLittleEndian32(
                tableStream,
                cpArrayOffset + (pieceIndex + 1U) * 4U,
                pieceEndCp)) {
            error = "The DOC text piece table is truncated.";
            text.clear();
            return false;
        }

        if (pieceStartCp >= ccpText) {
            break;
        }

        const std::uint32_t effectiveEndCp =
            (std::min)(pieceEndCp, ccpText);
        if (effectiveEndCp <= pieceStartCp) {
            error = "The DOC text piece table contains an empty main-document range.";
            text.clear();
            return false;
        }

        const std::size_t characterCount =
            static_cast<std::size_t>(effectiveEndCp - pieceStartCp);
        const std::size_t pcdOffset = pcdArrayOffset + pieceIndex * 8U;
        std::uint32_t packedFc = 0;
        if (!readLittleEndian32(tableStream, pcdOffset + 2U, packedFc)) {
            error = "The DOC text piece table contains a truncated piece descriptor.";
            text.clear();
            return false;
        }

        const bool compressed = (packedFc & 0x40000000U) != 0U;
        const std::uint32_t fileCharacterOffset =
            packedFc & 0x3FFFFFFFU;
        const std::uint64_t streamOffset = compressed
            ? static_cast<std::uint64_t>(fileCharacterOffset) / 2U
            : static_cast<std::uint64_t>(fileCharacterOffset);
        const std::uint64_t byteCount = compressed
            ? static_cast<std::uint64_t>(characterCount)
            : static_cast<std::uint64_t>(characterCount) * 2U;

        if (streamOffset > cbMac ||
            byteCount > static_cast<std::uint64_t>(cbMac) - streamOffset) {
            error = "A DOC text piece points outside the meaningful WordDocument data.";
            text.clear();
            return false;
        }

        const auto* pieceBytes =
            wordDocument.data() + static_cast<std::size_t>(streamOffset);
        if (compressed) {
            if (!appendLegacyCompressedText(
                    pieceBytes,
                    characterCount,
                    codePage,
                    text)) {
                error = "A compressed DOC text piece could not be decoded.";
                text.clear();
                return false;
            }
        } else {
            for (std::size_t characterIndex = 0;
                 characterIndex < characterCount;
                 ++characterIndex) {
                const std::size_t byteOffset = characterIndex * 2U;
                const wchar_t character = static_cast<wchar_t>(
                    static_cast<std::uint16_t>(pieceBytes[byteOffset]) |
                    static_cast<std::uint16_t>(
                        static_cast<std::uint16_t>(pieceBytes[byteOffset + 1U]) << 8U));
                appendLegacyWordCharacter(character, text);
            }
        }
    }

    tidyDocumentText(text);
    if (text.empty()) {
        error = "The DOC document's main text area contains no readable prose.";
        return false;
    }
    return true;
}

#ifdef SPOKENLOOM_ENABLE_PDFIUM

// PDFium is stored in the executable as RCDATA. It is extracted only when a
// PDF is imported, loaded from a unique temporary folder, and removed at exit.
class PdfiumRuntime final {
public:
    using Init = void (WINAPI*)();
    using Destroy = void (WINAPI*)();
    using LoadMemory = void* (WINAPI*)(const void*, int, const char*);
    using GetError = unsigned long (WINAPI*)();
    using PageCount = int (WINAPI*)(void*);
    using LoadPage = void* (WINAPI*)(void*, int);
    using ClosePage = void (WINAPI*)(void*);
    using CloseDocument = void (WINAPI*)(void*);
    using LoadTextPage = void* (WINAPI*)(void*);
    using CountText = int (WINAPI*)(void*);
    using GetText = int (WINAPI*)(void*, int, int, unsigned short*);
    using CloseTextPage = void (WINAPI*)(void*);

    PdfiumRuntime() = default;
    PdfiumRuntime(const PdfiumRuntime&) = delete;
    PdfiumRuntime& operator=(const PdfiumRuntime&) = delete;

    ~PdfiumRuntime() {
        if (initialised_ && destroy_ != nullptr) {
            destroy_();
        }
        if (module_ != nullptr) {
            FreeLibrary(module_);
        }
        cleanupFiles();
    }

    bool initialise(std::string& error) {
        std::lock_guard<std::mutex> lock(initialiseMutex_);
        if (initialised_) return true;
        if (!extractAndLoad(error)) return false;

        if (!resolve("FPDF_InitLibrary", init_) ||
            !resolve("FPDF_DestroyLibrary", destroy_) ||
            !resolve("FPDF_LoadMemDocument", loadMemory_) ||
            !resolve("FPDF_GetLastError", getError_) ||
            !resolve("FPDF_GetPageCount", pageCount_) ||
            !resolve("FPDF_LoadPage", loadPage_) ||
            !resolve("FPDF_ClosePage", closePage_) ||
            !resolve("FPDF_CloseDocument", closeDocument_) ||
            !resolve("FPDFText_LoadPage", loadTextPage_) ||
            !resolve("FPDFText_CountChars", countText_) ||
            !resolve("FPDFText_GetText", getText_) ||
            !resolve("FPDFText_ClosePage", closeTextPage_)) {
            error = "The embedded PDFium engine is missing a required text-reading function.";
            FreeLibrary(module_);
            module_ = nullptr;
            cleanupFiles();
            return false;
        }

        init_();
        initialised_ = true;
        return true;
    }

    [[nodiscard]] LoadMemory loadMemory() const noexcept { return loadMemory_; }
    [[nodiscard]] GetError getError() const noexcept { return getError_; }
    [[nodiscard]] PageCount pageCount() const noexcept { return pageCount_; }
    [[nodiscard]] LoadPage loadPage() const noexcept { return loadPage_; }
    [[nodiscard]] ClosePage closePage() const noexcept { return closePage_; }
    [[nodiscard]] CloseDocument closeDocument() const noexcept { return closeDocument_; }
    [[nodiscard]] LoadTextPage loadTextPage() const noexcept { return loadTextPage_; }
    [[nodiscard]] CountText countText() const noexcept { return countText_; }
    [[nodiscard]] GetText getText() const noexcept { return getText_; }
    [[nodiscard]] CloseTextPage closeTextPage() const noexcept { return closeTextPage_; }

private:
    template <typename Function>
    bool resolve(const char* name, Function& function) {
        function = reinterpret_cast<Function>(GetProcAddress(module_, name));
        return function != nullptr;
    }

    bool extractAndLoad(std::string& error) {
        HMODULE application = GetModuleHandleW(nullptr);
        HRSRC resource = application == nullptr ? nullptr :
            FindResourceW(
                application,
                MAKEINTRESOURCEW(IDR_SPOKENLOOM_PDFIUM),
                RT_RCDATA);
        if (resource == nullptr) {
            error = "The PDF reading engine is missing from this Spokenloom executable.";
            return false;
        }

        const DWORD resourceSize = SizeofResource(application, resource);
        HGLOBAL loaded = LoadResource(application, resource);
        const auto* source = loaded == nullptr ? nullptr :
            static_cast<const unsigned char*>(LockResource(loaded));
        if (resourceSize == 0U || source == nullptr) {
            error = "The embedded PDF reading engine is empty or unreadable.";
            return false;
        }

        std::vector<wchar_t> tempPath(32'768U, L'\0');
        const DWORD tempLength = GetTempPathW(
            static_cast<DWORD>(tempPath.size()), tempPath.data());
        if (tempLength == 0U || tempLength >= tempPath.size()) {
            error = "Windows could not locate a suitable temporary folder for PDF reading.";
            return false;
        }

        GUID id{};
        wchar_t idText[40]{};
        if (FAILED(CoCreateGuid(&id)) || StringFromGUID2(id, idText, 40) == 0) {
            error = "Windows could not create a private temporary name for the PDF reading engine.";
            return false;
        }

        std::filesystem::path directory(std::wstring(tempPath.data(), tempLength));
        directory /= L"Spokenloom-PDFium-" + std::wstring(idText);
        if (!CreateDirectoryW(directory.c_str(), nullptr)) {
            error = "Windows could not create a private temporary folder for PDF reading.";
            return false;
        }

        directoryPath_ = directory.wstring();
        dllPath_ = (directory / L"pdfium.dll").wstring();
        HANDLE output = CreateFileW(
            dllPath_.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_NEW,
            FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED,
            nullptr);
        if (output == INVALID_HANDLE_VALUE) {
            error = "Windows could not write the embedded PDF reading engine to its temporary folder.";
            cleanupFiles();
            return false;
        }

        bool succeeded = true;
        DWORD offset = 0;
        while (offset < resourceSize) {
            const DWORD request = (std::min)(
                resourceSize - offset, static_cast<DWORD>(1024U * 1024U));
            DWORD written = 0;
            if (!WriteFile(output, source + offset, request, &written, nullptr) ||
                written == 0U || written > request) {
                succeeded = false;
                break;
            }
            offset += written;
        }
        const BOOL closed = CloseHandle(output);
        if (!succeeded || !closed || offset != resourceSize) {
            error = "Windows could not write a complete copy of the embedded PDF reading engine.";
            cleanupFiles();
            return false;
        }

        module_ = LoadLibraryExW(
            dllPath_.c_str(),
            nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module_ == nullptr) {
            error =
                "Windows could not load the embedded PDF reading engine. "
                "A required Windows runtime may be unavailable or the temporary copy may be blocked.";
            cleanupFiles();
            return false;
        }
        return true;
    }

    void cleanupFiles() noexcept {
        if (!dllPath_.empty()) {
            DeleteFileW(dllPath_.c_str());
            dllPath_.clear();
        }
        if (!directoryPath_.empty()) {
            RemoveDirectoryW(directoryPath_.c_str());
            directoryPath_.clear();
        }
    }

    std::mutex initialiseMutex_;
    HMODULE module_{nullptr};
    bool initialised_{false};
    std::wstring directoryPath_;
    std::wstring dllPath_;
    Init init_{nullptr};
    Destroy destroy_{nullptr};
    LoadMemory loadMemory_{nullptr};
    GetError getError_{nullptr};
    PageCount pageCount_{nullptr};
    LoadPage loadPage_{nullptr};
    ClosePage closePage_{nullptr};
    CloseDocument closeDocument_{nullptr};
    LoadTextPage loadTextPage_{nullptr};
    CountText countText_{nullptr};
    GetText getText_{nullptr};
    CloseTextPage closeTextPage_{nullptr};
};

PdfiumRuntime& pdfiumRuntime() {
    static PdfiumRuntime instance;
    return instance;
}

class PdfiumDocumentGuard final {
public:
    PdfiumDocumentGuard(PdfiumRuntime& api, void* value) : api_(api), value_(value) {}
    ~PdfiumDocumentGuard() {
        if (value_ != nullptr) api_.closeDocument()(value_);
    }
    PdfiumDocumentGuard(const PdfiumDocumentGuard&) = delete;
    PdfiumDocumentGuard& operator=(const PdfiumDocumentGuard&) = delete;
private:
    PdfiumRuntime& api_;
    void* value_;
};

class PdfiumPageGuard final {
public:
    PdfiumPageGuard(PdfiumRuntime& api, void* value) : api_(api), value_(value) {}
    ~PdfiumPageGuard() {
        if (value_ != nullptr) api_.closePage()(value_);
    }
    PdfiumPageGuard(const PdfiumPageGuard&) = delete;
    PdfiumPageGuard& operator=(const PdfiumPageGuard&) = delete;
private:
    PdfiumRuntime& api_;
    void* value_;
};

class PdfiumTextGuard final {
public:
    PdfiumTextGuard(PdfiumRuntime& api, void* value) : api_(api), value_(value) {}
    ~PdfiumTextGuard() {
        if (value_ != nullptr) api_.closeTextPage()(value_);
    }
    PdfiumTextGuard(const PdfiumTextGuard&) = delete;
    PdfiumTextGuard& operator=(const PdfiumTextGuard&) = delete;
private:
    PdfiumRuntime& api_;
    void* value_;
};

bool readPdfWithPdfium(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error) {

    static std::mutex pdfiumUseMutex;
    const std::lock_guard<std::mutex> pdfiumLock(pdfiumUseMutex);

    std::vector<unsigned char> bytes;
    if (!readFileBytes(path, kMaximumPlainTextBytes, bytes, error)) return false;
    if (bytes.empty()) {
        error = "The PDF file is empty.";
        return false;
    }
    if (bytes.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        error = "The PDF is too large for the bundled reader's memory import limit.";
        return false;
    }

    PdfiumRuntime& api = pdfiumRuntime();
    if (!api.initialise(error)) return false;
    void* document = api.loadMemory()(bytes.data(), static_cast<int>(bytes.size()), nullptr);
    if (document == nullptr) {
        const unsigned long code = api.getError()();
        if (code == 4UL) {
            error = "This PDF is password-protected. Password entry is not supported yet.";
        } else if (code == 5UL) {
            error = "This PDF's security settings prevent Spokenloom from reading its text.";
        } else {
            error = "The bundled PDF reader could not open this file. It may be damaged or unsupported.";
        }
        return false;
    }
    PdfiumDocumentGuard documentGuard(api, document);

    constexpr int maximumPages = 100'000;
    constexpr int maximumPageCharacters = 16 * 1024 * 1024;
    constexpr std::size_t maximumTextCharacters = 128U * 1024U * 1024U;
    const int pages = api.pageCount()(document);
    if (pages <= 0 || pages > maximumPages) {
        error = "The PDF has no readable pages or exceeds Spokenloom's safe page-count limit.";
        return false;
    }

    text.clear();
    for (int pageIndex = 0; pageIndex < pages; ++pageIndex) {
        void* page = api.loadPage()(document, pageIndex);
        if (page == nullptr) {
            error = "The PDF reader could not open page " + std::to_string(pageIndex + 1) + ".";
            text.clear();
            return false;
        }
        PdfiumPageGuard pageGuard(api, page);

        void* textPage = api.loadTextPage()(page);
        if (textPage == nullptr) {
            error = "The PDF reader could not read text from page " + std::to_string(pageIndex + 1) + ".";
            text.clear();
            return false;
        }
        PdfiumTextGuard textGuard(api, textPage);

        const int characters = api.countText()(textPage);
        if (characters < 0 || characters > maximumPageCharacters ||
            static_cast<std::size_t>(characters) > maximumTextCharacters - text.size()) {
            error = "The PDF contains too much text for Spokenloom's safe import limit.";
            text.clear();
            return false;
        }
        if (characters == 0) continue;

        std::vector<unsigned short> pageText(
            static_cast<std::size_t>(characters) + 1U, 0U);
        const int written = api.getText()(
            textPage, 0, characters, pageText.data());
        if (written <= 0 ||
            static_cast<std::size_t>(written) > pageText.size()) {
            error = "The PDF reader stopped while extracting page " + std::to_string(pageIndex + 1) + ".";
            text.clear();
            return false;
        }

        std::size_t count = static_cast<std::size_t>(written);
        if (count > 0U && pageText[count - 1U] == 0U) --count;
        if (count > maximumTextCharacters - text.size()) {
            error = "The PDF text exceeded Spokenloom's safe import limit.";
            text.clear();
            return false;
        }
        if (count != 0U) {
            if (!text.empty()) text += L"\n\n";
            text.append(
                pageText.begin(),
                pageText.begin() + static_cast<std::ptrdiff_t>(count));
        }
    }

    tidyDocumentText(text);
    if (text.empty()) {
        error =
            "This PDF contains no selectable text. It may be scanned; "
            "scanned-page OCR is not included yet.";
        return false;
    }
    return true;
}

#else

bool readPdfWithPdfium(
    const std::filesystem::path&,
    std::wstring&,
    std::string& error) {
    error = "PDF reading is disabled in this build. Enable SPOKENLOOM_ENABLE_PDFIUM.";
    return false;
}

#endif


} // namespace

bool isSupportedDocument(const std::filesystem::path& path) noexcept {
    std::wstring extension = path.extension().wstring();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](wchar_t character) {
            return static_cast<wchar_t>(std::towlower(character));
        });

    return extension == L".txt" ||
        extension == L".doc" ||
        extension == L".docx" ||
        extension == L".pdf" ||
        extension == L".epub";
}

bool readDocumentText(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error) {

    text.clear();
    error.clear();

    if (!isSupportedDocument(path)) {
        error = "Unsupported document format. Choose TXT, DOC, DOCX, PDF, or EPUB.";
        return false;
    }

    std::wstring extension = path.extension().wstring();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](wchar_t character) {
            return static_cast<wchar_t>(std::towlower(character));
        });

    if (extension == L".txt") {
        std::vector<unsigned char> bytes;
        if (!readFileBytes(path, kMaximumPlainTextBytes, bytes, error)) {
            return false;
        }
        return decodeTextBytes(bytes.data(), bytes.size(), text, error);
    }

    if (extension == L".docx") {
        return readDocx(path, text, error);
    }

    if (extension == L".epub") {
        return readEpub(path, text, error);
    }

    if (extension == L".doc") {
        return readLegacyDoc(path, text, error);
    }

    if (extension == L".pdf") {
        return readPdfWithPdfium(path, text, error);
    }

    return false;
}

} // namespace spokenloom::documents
