#pragma once

#include <filesystem>
#include <string>

namespace spokenloom::documents {

// Supported source formats: TXT, DOC (through a registered Windows IFilter),
// DOCX, PDF (through a registered Windows IFilter), and EPUB.
[[nodiscard]] bool isSupportedDocument(const std::filesystem::path& path) noexcept;

[[nodiscard]] bool readDocumentText(
    const std::filesystem::path& path,
    std::wstring& text,
    std::string& error);

} // namespace spokenloom::documents
