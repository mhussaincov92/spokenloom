#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <miniz.h>

#include "documents/DocumentReader.h"

namespace {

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
    const auto epub = directory / "Spokenloom-DocumentReader-Probe.epub";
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

    if (!docxCreated || !epubCreated) {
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

    std::error_code ignored;
    std::filesystem::remove(docx, ignored);
    std::filesystem::remove(epub, ignored);
    std::filesystem::remove(txt, ignored);
    std::filesystem::remove(broken, ignored);

    if (!ok) {
        return 1;
    }

    std::cout << "PASS: document reader runtime tests succeeded.\n";
    return 0;
}
