#include "DocumentReader.h"

#include <windows.h>
#include <filter.h>
#include <filterr.h>
#include <ntquery.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <limits>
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

bool readWithWindowsIFilter(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error) {

    ComApartment apartment;
    if (FAILED(apartment.result()) &&
        apartment.result() != RPC_E_CHANGED_MODE) {
        error = "Windows COM could not be initialised for document text extraction.";
        return false;
    }

    ComPtr<IFilter> filter;
    HRESULT result = LoadIFilter(
        path.c_str(),
        nullptr,
        reinterpret_cast<void**>(filter.GetAddressOf()));
    if (FAILED(result) || filter == nullptr) {
        error =
            "Windows has no registered text-extraction filter for this file type. "
            "A compatible local Windows Search IFilter is required for legacy DOC or PDF. "
            "No document is uploaded or sent to a cloud service.";
        return false;
    }

    ULONG filterFlags = 0;
    result = filter->Init(
        IFILTER_INIT_APPLY_INDEX_ATTRIBUTES |
            IFILTER_INIT_HARD_LINE_BREAKS |
            IFILTER_INIT_CANON_HYPHENS |
            IFILTER_INIT_CANON_PARAGRAPHS,
        0,
        nullptr,
        &filterFlags);
    if (FAILED(result)) {
        error = result == FILTER_E_PASSWORD
            ? "The document is password-protected and its filter could not open it."
            : "The registered Windows text filter could not initialise this document.";
        return false;
    }

    text.clear();
    std::array<wchar_t, 8192> buffer{};

    for (;;) {
        STAT_CHUNK chunk{};
        result = filter->GetChunk(&chunk);
        if (result == FILTER_E_END_OF_CHUNKS) {
            break;
        }
        if (FAILED(result)) {
            error = result == FILTER_E_PASSWORD
                ? "The document is password-protected."
                : "The Windows text filter could not read a document section.";
            text.clear();
            return false;
        }

        if ((chunk.flags & CHUNK_TEXT) == 0) {
            continue;
        }

        for (;;) {
            ULONG characterCount = static_cast<ULONG>(buffer.size());
            result = filter->GetText(&characterCount, buffer.data());

            if (characterCount > 0) {
                text.append(buffer.data(), characterCount);
            }

            if (result == FILTER_E_NO_MORE_TEXT ||
                result == FILTER_E_NO_TEXT) {
                break;
            }
            if (FAILED(result)) {
                error = "The Windows text filter stopped while extracting document text.";
                text.clear();
                return false;
            }
            if (characterCount == 0) {
                break;
            }
        }

        switch (chunk.breakType) {
        case CHUNK_EOW:
            text.push_back(L' ');
            break;
        case CHUNK_EOS:
            text.push_back(L'\n');
            break;
        case CHUNK_EOP:
            text += L"\n\n";
            break;
        case CHUNK_EOC:
            text += L"\n\n\n";
            break;
        case CHUNK_NO_BREAK:
        default:
            break;
        }
    }

    tidyDocumentText(text);
    if (text.empty()) {
        error =
            "The document filter found no selectable text. Scanned PDFs need OCR; "
            "OCR is not performed by this importer.";
        return false;
    }

    return true;
}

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

    if (extension == L".doc" || extension == L".pdf") {
        return readWithWindowsIFilter(path, text, error);
    }

    return false;
}

} // namespace spokenloom::documents
