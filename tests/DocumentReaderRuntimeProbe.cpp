#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <sstream>

#include "app/resource.h"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <miniz.h>

#include "documents/DocumentReader.h"

namespace {

using Microsoft::WRL::ComPtr;

void putLittleEndian16(
    std::vector<unsigned char>& bytes,
    std::size_t offset,
    std::uint16_t value) {
    bytes[offset] = static_cast<unsigned char>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<unsigned char>((value >> 8U) & 0xFFU);
}

void putLittleEndian32(
    std::vector<unsigned char>& bytes,
    std::size_t offset,
    std::uint32_t value) {
    bytes[offset] = static_cast<unsigned char>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<unsigned char>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<unsigned char>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<unsigned char>((value >> 24U) & 0xFFU);
}

bool writeCompoundStream(
    IStorage* storage,
    const wchar_t* name,
    const std::vector<unsigned char>& bytes) {

    ComPtr<IStream> stream;
    const HRESULT createResult = storage->CreateStream(
        name,
        STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE,
        0,
        0,
        stream.GetAddressOf());
    if (FAILED(createResult) || stream == nullptr) {
        return false;
    }

    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const ULONG count = static_cast<ULONG>((std::min)(
            bytes.size() - offset,
            static_cast<std::size_t>(64U * 1024U)));
        ULONG written = 0;
        const HRESULT writeResult = stream->Write(
            bytes.data() + offset,
            count,
            &written);
        if (FAILED(writeResult) || written == 0 || written > count) {
            return false;
        }
        offset += written;
    }
    return SUCCEEDED(stream->Commit(STGC_DEFAULT));
}

bool createLegacyDoc(
    const std::filesystem::path& path,
    const std::string& ansiText,
    const std::wstring& unicodeText,
    bool useOneTable = false) {

    constexpr std::size_t kCompressedTextOffset = 1024U;
    constexpr std::size_t kUnicodeTextOffset = 1536U;
    constexpr std::size_t kWordStreamSize = 2048U;

    const std::size_t firstPieceCharacters = ansiText.size();
    const std::size_t secondPieceCharacters = unicodeText.size();
    const std::size_t totalCharacters =
        firstPieceCharacters + secondPieceCharacters;

    if (totalCharacters == 0U ||
        kCompressedTextOffset + firstPieceCharacters > kWordStreamSize ||
        kUnicodeTextOffset + secondPieceCharacters * 2U > kWordStreamSize) {
        return false;
    }

    std::vector<unsigned char> wordDocument(kWordStreamSize, 0U);
    putLittleEndian16(wordDocument, 0U, 0xA5ECU);
    putLittleEndian16(wordDocument, 2U, 0x00C1U);
    putLittleEndian16(wordDocument, 6U, 0x0409U);
    putLittleEndian16(
        wordDocument,
        10U,
        static_cast<std::uint16_t>(0x1000U | (useOneTable ? 0x0200U : 0U)));
    putLittleEndian16(wordDocument, 12U, 0x00BFU);

    putLittleEndian16(wordDocument, 32U, 14U);
    putLittleEndian16(wordDocument, 62U, 22U);
    putLittleEndian32(
        wordDocument, 64U,
        static_cast<std::uint32_t>(kWordStreamSize));
    putLittleEndian32(
        wordDocument, 76U,
        static_cast<std::uint32_t>(totalCharacters));

    putLittleEndian16(wordDocument, 152U, 0x005DU);
    constexpr std::size_t kFcClxPairOffset = 154U + 33U * 8U;

    const std::size_t pieceTableSize = 3U * 4U + 2U * 8U;
    const std::size_t clxSize = 1U + 4U + pieceTableSize;
    putLittleEndian32(wordDocument, kFcClxPairOffset, 0U);
    putLittleEndian32(
        wordDocument,
        kFcClxPairOffset + 4U,
        static_cast<std::uint32_t>(clxSize));

    std::copy(
        ansiText.begin(),
        ansiText.end(),
        wordDocument.begin() + kCompressedTextOffset);

    for (std::size_t index = 0; index < unicodeText.size(); ++index) {
        putLittleEndian16(
            wordDocument,
            kUnicodeTextOffset + index * 2U,
            static_cast<std::uint16_t>(unicodeText[index]));
    }

    std::vector<unsigned char> tableStream(clxSize, 0U);
    tableStream[0] = 0x02U;
    putLittleEndian32(
        tableStream,
        1U,
        static_cast<std::uint32_t>(pieceTableSize));

    const std::size_t cpOffset = 5U;
    putLittleEndian32(tableStream, cpOffset, 0U);
    putLittleEndian32(
        tableStream,
        cpOffset + 4U,
        static_cast<std::uint32_t>(firstPieceCharacters));
    putLittleEndian32(
        tableStream,
        cpOffset + 8U,
        static_cast<std::uint32_t>(totalCharacters));

    const std::size_t pcdOffset = cpOffset + 3U * 4U;
    putLittleEndian16(tableStream, pcdOffset, 0U);
    putLittleEndian32(
        tableStream,
        pcdOffset + 2U,
        0x40000000U |
            static_cast<std::uint32_t>(kCompressedTextOffset * 2U));
    putLittleEndian16(tableStream, pcdOffset + 6U, 0U);

    const std::size_t secondPcdOffset = pcdOffset + 8U;
    putLittleEndian16(tableStream, secondPcdOffset, 0U);
    putLittleEndian32(
        tableStream,
        secondPcdOffset + 2U,
        static_cast<std::uint32_t>(kUnicodeTextOffset));
    putLittleEndian16(tableStream, secondPcdOffset + 6U, 0U);

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool ownsComApartment = SUCCEEDED(comResult);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        return false;
    }

    ComPtr<IStorage> storage;
    const HRESULT storageResult = StgCreateDocfile(
        path.c_str(),
        STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE,
        0,
        storage.GetAddressOf());
    bool created = SUCCEEDED(storageResult) && storage != nullptr;

    if (created) {
        created = writeCompoundStream(
                      storage.Get(), L"WordDocument", wordDocument) &&
            writeCompoundStream(
                storage.Get(),
                useOneTable ? L"1Table" : L"0Table",
                tableStream) &&
            SUCCEEDED(storage->Commit(STGC_DEFAULT));
    }

    storage.Reset();
    if (ownsComApartment) {
        CoUninitialize();
    }
    return created;
}


bool createZip(
    const std::filesystem::path& path,
    const std::vector<std::pair<std::string, std::string>>& entries) {

    mz_zip_archive archive{};
    const std::string filename = path.string();
    if (!mz_zip_writer_init_file(&archive, filename.c_str(), 0)) {
        std::cerr << "Could not create test ZIP archive.\n";
        return false;
    }

    bool ok = true;
    for (const auto& [name, content] : entries) {
        if (!mz_zip_writer_add_mem(
                &archive,
                name.c_str(),
                content.data(),
                content.size(),
                MZ_BEST_COMPRESSION)) {
            ok = false;
            break;
        }
    }

    if (ok) {
        ok = mz_zip_writer_finalize_archive(&archive) != 0;
    }
    const bool ended = mz_zip_writer_end(&archive) != 0;
    return ok && ended;
}


bool createPdf(
    const std::filesystem::path& path,
    const std::vector<std::string>& pageTexts) {
    if (pageTexts.empty() || pageTexts.size() > 1000U) return false;

    const std::size_t fontObject = 3U + pageTexts.size() * 2U;
    std::vector<std::string> objects;
    objects.reserve(fontObject);
    objects.emplace_back("<< /Type /Catalog /Pages 2 0 R >>");

    std::ostringstream pages;
    pages << "<< /Type /Pages /Count " << pageTexts.size() << " /Kids [";
    for (std::size_t i = 0; i < pageTexts.size(); ++i) pages << (3U + i * 2U) << " 0 R ";
    pages << "] >>";
    objects.push_back(pages.str());

    for (std::size_t i = 0; i < pageTexts.size(); ++i) {
        std::ostringstream page;
        page << "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
             << "/Resources << /Font << /F1 " << fontObject
             << " 0 R >> >> /Contents " << (4U + i * 2U) << " 0 R >>";
        objects.push_back(page.str());

        const std::string stream =
            "BT /F1 18 Tf 72 720 Td (" + pageTexts[i] + ") Tj ET\n";
        std::ostringstream content;
        content << "<< /Length " << stream.size() << " >>\nstream\n"
                << stream << "endstream";
        objects.push_back(content.str());
    }
    objects.emplace_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");

    std::ostringstream pdf;
    pdf << "%PDF-1.7\n";
    std::vector<std::size_t> offsets(objects.size() + 1U, 0U);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        offsets[i + 1U] = static_cast<std::size_t>(pdf.tellp());
        pdf << i + 1U << " 0 obj\n" << objects[i] << "\nendobj\n";
    }
    const std::size_t xref = static_cast<std::size_t>(pdf.tellp());
    pdf << "xref\n0 " << objects.size() + 1U << "\n0000000000 65535 f \n";
    for (std::size_t i = 1; i < offsets.size(); ++i) {
        pdf << std::setw(10) << std::setfill('0') << offsets[i] << " 00000 n \n";
    }
    pdf << "trailer\n<< /Size " << offsets.size() << " /Root 1 0 R >>\n"
        << "startxref\n" << xref << "\n%%EOF\n";
    const std::string bytes = pdf.str();
    std::ofstream output(path, std::ios::binary);
    return output && static_cast<bool>(
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));
}

bool checkPdfiumResources() {
#ifdef SPOKENLOOM_ENABLE_PDFIUM
    const HMODULE module = GetModuleHandleW(nullptr);
    const HRSRC engine = FindResourceW(
        module, MAKEINTRESOURCEW(IDR_SPOKENLOOM_PDFIUM), RT_RCDATA);
    const HRSRC notices = FindResourceW(
        module, MAKEINTRESOURCEW(IDR_SPOKENLOOM_PDFIUM_LICENSES), RT_RCDATA);
    if (engine == nullptr || notices == nullptr ||
        SizeofResource(module, engine) == 0U ||
        SizeofResource(module, notices) == 0U) {
        std::cerr << "FAIL: PDFium or its licence notices are missing from the EXE.\n";
        return false;
    }
    std::cout << "PASS: PDFium and its licence notices are embedded in the EXE.\n";
#endif
    return true;
}


bool checkDocument(
    const std::filesystem::path& path,
    std::wstring_view requiredText,
    const char* description) {

    std::wstring text;
    std::string error;
    if (!spokenloom::documents::readDocumentText(path, text, error)) {
        std::cerr << "FAIL: " << description << ": " << error << "\n";
        return false;
    }

    if (text.find(requiredText) == std::wstring::npos) {
        std::cerr << "FAIL: " << description
                  << ": expected text was not extracted.\n";
        return false;
    }

    std::cout << "PASS: " << description << "\n";
    return true;
}

bool checkDocumentOrder(
    const std::filesystem::path& path,
    std::wstring_view firstRequiredText,
    std::wstring_view secondRequiredText,
    const char* description) {

    std::wstring text;
    std::string error;
    if (!spokenloom::documents::readDocumentText(path, text, error)) {
        std::cerr << "FAIL: " << description << ": " << error << "\n";
        return false;
    }

    const std::size_t first = text.find(firstRequiredText);
    const std::size_t second = text.find(secondRequiredText);
    if (first == std::wstring::npos ||
        second == std::wstring::npos ||
        first >= second) {
        std::cerr << "FAIL: " << description
                  << ": content was missing or in the wrong order.\n";
        return false;
    }

    std::cout << "PASS: " << description << "\n";
    return true;
}

} // namespace

int main() {
    const auto directory = std::filesystem::temp_directory_path();
    const auto docx = directory / "Spokenloom-DocumentReader-Probe.docx";
    const auto legacyDoc = directory / "Spokenloom-DocumentReader-Probe.doc";
    const auto legacyOneTableDoc =
        directory / "Spokenloom-DocumentReader-1Table-Probe.doc";
    const auto brokenDoc = directory / "Spokenloom-DocumentReader-Broken.doc";
    const auto epub = directory / "Spokenloom-DocumentReader-Probe.epub";
    const auto pdf = directory / "Spokenloom-DocumentReader-Probe.pdf";
    const auto brokenPdf = directory / "Spokenloom-DocumentReader-Broken.pdf";
    const auto txt = directory / "Spokenloom-DocumentReader-Probe.txt";
    const auto broken = directory / "Spokenloom-DocumentReader-Broken.docx";

    const std::string documentXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:body>"
        "<w:p><w:r><w:t>Word paragraph one.</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>Word paragraph two.</w:t></w:r></w:p>"
        "</w:body></w:document>";

    const bool docxCreated = createZip(
        docx,
        {{"word/document.xml", documentXml}});

    std::string legacyAnsiText = "Legacy ANSI ";
    legacyAnsiText.push_back(static_cast<char>(0x97));
    legacyAnsiText += " Word.\r";
    const std::wstring legacyUnicodeText = L"Unicode \u03A9.\r";
    const bool legacyDocCreated = createLegacyDoc(
        legacyDoc,
        legacyAnsiText,
        legacyUnicodeText);

    const bool legacyOneTableDocCreated = createLegacyDoc(
        legacyOneTableDoc,
        legacyAnsiText,
        legacyUnicodeText,
        true);

    const std::string containerXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" version=\"1.0\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
        "media-type=\"application/oebps-package+xml\"/></rootfiles></container>";

    const std::string opfXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\">"
        "<metadata><dc:title xmlns:dc=\"http://purl.org/dc/elements/1.1/\">Probe book</dc:title></metadata>"
        "<manifest>"
        "<item id=\"chapter-two\" href=\"chapter2.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"chapter-one\" href=\"chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "</manifest><spine>"
        "<itemref idref=\"chapter-one\"/><itemref idref=\"chapter-two\"/>"
        "</spine></package>";

    const std::string chapterOne =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body>"
        "<h1>Chapter one</h1><p>First chapter comes first.</p>"
        "</body></html>";

    const std::string chapterTwo =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body>"
        "<h1>Chapter two</h1><p>Second chapter comes second.</p>"
        "</body></html>";

    const bool pdfCreated = createPdf(
        pdf, {"PDF first page text.", "PDF second page text."});

    const bool epubCreated = createZip(
        epub,
        {
            {"META-INF/container.xml", containerXml},
            {"OEBPS/content.opf", opfXml},
            {"OEBPS/chapter1.xhtml", chapterOne},
            {"OEBPS/chapter2.xhtml", chapterTwo}
        });

    {
        std::ofstream output(txt, std::ios::binary);
        output << "\xef\xbb\xbf" << "Plain text importer works.";
    }
    {
        std::ofstream output(broken, std::ios::binary);
        output << "This is not a ZIP archive.";
    }
    {
        std::ofstream output(brokenDoc, std::ios::binary);
        output << "This is not a Word compound document.";
    }
    {
        std::ofstream output(brokenPdf, std::ios::binary);
        output << "This is not a PDF file.";
    }

    if (!docxCreated || !epubCreated || !pdfCreated ||
        !legacyDocCreated || !legacyOneTableDocCreated) {
        std::cerr << "Could not create document importer test fixtures.\n";
        return 2;
    }

    bool ok = true;
    const bool legacyDocRecognised =
        spokenloom::documents::isSupportedDocument(
            std::filesystem::path("legacy.doc"));
    const bool pdfRecognised =
        spokenloom::documents::isSupportedDocument(
            std::filesystem::path("book.PDF"));
    const bool docxRecognised =
        spokenloom::documents::isSupportedDocument(
            std::filesystem::path("book.docx"));
    const bool epubRecognised =
        spokenloom::documents::isSupportedDocument(
            std::filesystem::path("book.epub"));
    if (!legacyDocRecognised || !pdfRecognised ||
        !docxRecognised || !epubRecognised) {
        std::cerr << "FAIL: one or more supported document extensions were not recognised.\n";
        ok = false;
    } else {
        std::cout << "PASS: DOC, PDF, DOCX, and EPUB extensions are recognised.\n";
    }

    ok = checkDocumentOrder(
        docx,
        L"Word paragraph one.",
        L"Word paragraph two.",
        "DOCX paragraph order") && ok;
    ok = checkDocumentOrder(
        epub,
        L"First chapter comes first.",
        L"Second chapter comes second.",
        "EPUB spine chapter order") && ok;

    ok = checkPdfiumResources() && ok;
#ifdef SPOKENLOOM_ENABLE_PDFIUM
    ok = checkDocumentOrder(
        pdf,
        L"PDF first page text.",
        L"PDF second page text.",
        "PDFium selectable-text extraction preserves page order") && ok;
#endif

    ok = checkDocumentOrder(
        legacyDoc,
        L"Legacy ANSI \u2014 Word.",
        L"Unicode \u03A9.",
        "DOC main-story extraction across compressed ANSI and UTF-16 pieces") && ok;

    ok = checkDocument(
        legacyOneTableDoc,
        L"Unicode \u03A9.",
        "DOC 1Table stream selection") && ok;
    ok = checkDocument(
        txt,
        L"Plain text importer works.",
        "TXT UTF-8 decoding") && ok;

    std::wstring invalidText;
    std::string invalidError;
    if (spokenloom::documents::readDocumentText(
            broken,
            invalidText,
            invalidError) ||
        invalidError.empty()) {
        std::cerr << "FAIL: corrupt DOCX package was not rejected cleanly.\n";
        ok = false;
    } else {
        std::cout << "PASS: corrupt DOCX package rejected cleanly.\n";
    }


    invalidText.clear();
    invalidError.clear();
    if (spokenloom::documents::readDocumentText(
            brokenDoc,
            invalidText,
            invalidError) ||
        invalidError.empty()) {
        std::cerr << "FAIL: corrupt DOC file was not rejected cleanly.\n";
        ok = false;
    } else {
        std::cout << "PASS: corrupt DOC file rejected cleanly.\n";
    }


#ifdef SPOKENLOOM_ENABLE_PDFIUM
    invalidText.clear();
    invalidError.clear();
    if (spokenloom::documents::readDocumentText(
            brokenPdf, invalidText, invalidError) || invalidError.empty()) {
        std::cerr << "FAIL: corrupt PDF file was not rejected cleanly.\n";
        ok = false;
    } else {
        std::cout << "PASS: corrupt PDF file rejected cleanly.\n";
    }
#endif

    std::error_code ignored;
    std::filesystem::remove(docx, ignored);
    std::filesystem::remove(legacyDoc, ignored);
    std::filesystem::remove(legacyOneTableDoc, ignored);
    std::filesystem::remove(brokenDoc, ignored);
    std::filesystem::remove(epub, ignored);
    std::filesystem::remove(pdf, ignored);
    std::filesystem::remove(brokenPdf, ignored);
    std::filesystem::remove(txt, ignored);
    std::filesystem::remove(broken, ignored);

    if (!ok) {
        return 1;
    }

    std::cout << "PASS: document reader runtime tests succeeded.\n";
    return 0;
}
