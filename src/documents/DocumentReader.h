#pragma once

#include <filesystem>
#include <string>

namespace spokenloom::documents {

// Supported source formats: TXT, native legacy Word DOC, DOCX, PDF
// (through the embedded local PDFium text reader), and EPUB.
[[nodiscard]] bool isSupportedDocument(const std::filesystem::path& path) noexcept;

[[nodiscard]] bool readDocumentText(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error);

} // namespace spokenloom::documents
