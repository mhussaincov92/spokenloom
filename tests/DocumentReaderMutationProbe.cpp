#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include <miniz.h>

#include "documents/DocumentReader.h"
#include "TemporaryTestDirectory.h"

namespace {

using ZipEntry = std::pair<std::string, std::string>;
using spokenloom::tests::TemporaryTestDirectory;

std::vector<unsigned char> makeZip(const std::vector<ZipEntry>& entries) {
    mz_zip_archive archive{};
    if (!mz_zip_writer_init_heap(&archive, 0, 0)) {
        return {};
    }

    bool ok = true;
    for (const auto& [name, contents] : entries) {
        if (!mz_zip_writer_add_mem(
                &archive,
                name.c_str(),
                contents.data(),
                contents.size(),
                MZ_BEST_COMPRESSION)) {
            ok = false;
            break;
        }
    }

    void* archiveBytes = nullptr;
    std::size_t archiveSize = 0;
    if (ok) {
        ok = mz_zip_writer_finalize_heap_archive(
            &archive, &archiveBytes, &archiveSize) != 0;
    }
    const bool ended = mz_zip_writer_end(&archive) != 0;
    if (!ok || !ended || archiveBytes == nullptr || archiveSize == 0) {
        if (archiveBytes != nullptr) {
            mz_free(archiveBytes);
        }
        return {};
    }

    const auto* begin = static_cast<const unsigned char*>(archiveBytes);
    std::vector<unsigned char> result(begin, begin + archiveSize);
    mz_free(archiveBytes);
    return result;
}

bool writeBytes(
    const std::filesystem::path& path,
    const std::vector<unsigned char>& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return false;
    }
    if (!bytes.empty()) {
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(output);
}

bool patchCentralDirectoryUncompressedSize(
    std::vector<unsigned char>& archive,
    const std::string& entryName,
    std::uint32_t declaredSize) {
    constexpr std::uint32_t kCentralDirectorySignature = 0x02014B50U;
    constexpr std::size_t kCentralDirectoryHeaderBytes = 46U;

    for (std::size_t offset = 0;
         offset <= archive.size() &&
             archive.size() - offset >= kCentralDirectoryHeaderBytes;
         ++offset) {
        const std::uint32_t signature =
            static_cast<std::uint32_t>(archive[offset]) |
            (static_cast<std::uint32_t>(archive[offset + 1U]) << 8U) |
            (static_cast<std::uint32_t>(archive[offset + 2U]) << 16U) |
            (static_cast<std::uint32_t>(archive[offset + 3U]) << 24U);
        if (signature != kCentralDirectorySignature) {
            continue;
        }

        const std::size_t nameLength =
            static_cast<std::size_t>(archive[offset + 28U]) |
            (static_cast<std::size_t>(archive[offset + 29U]) << 8U);
        if (nameLength > archive.size() - offset - kCentralDirectoryHeaderBytes) {
            return false;
        }

        const auto nameBegin = archive.begin() +
            static_cast<std::ptrdiff_t>(offset + kCentralDirectoryHeaderBytes);
        const std::string foundName(
            nameBegin,
            nameBegin + static_cast<std::ptrdiff_t>(nameLength));
        if (foundName != entryName) {
            continue;
        }

        for (unsigned int byte = 0; byte < 4U; ++byte) {
            archive[offset + 24U + byte] =
                static_cast<unsigned char>((declaredSize >> (byte * 8U)) & 0xFFU);
        }
        return true;
    }

    return false;
}

bool importWithoutCrash(
    const std::filesystem::path& path,
    std::size_t& accepted,
    std::size_t& rejected) {
    std::wstring text;
    std::string error;

    try {
        const bool imported =
            spokenloom::documents::readDocumentText(path, text, error);
        if (imported) {
            if (!error.empty() || text.empty()) {
                std::cerr << "FAIL: importer returned success with inconsistent output.\n";
                return false;
            }
            ++accepted;
        } else {
            if (error.empty()) {
                std::cerr << "FAIL: importer rejected a file without an error message.\n";
                return false;
            }
            ++rejected;
        }
    } catch (const std::exception& exception) {
        std::cerr << "FAIL: importer threw an exception: "
                  << exception.what() << "\n";
        return false;
    } catch (...) {
        std::cerr << "FAIL: importer threw an unknown exception.\n";
        return false;
    }

    return true;
}

bool runValidSeedCase(
    const std::filesystem::path& path,
    const std::vector<unsigned char>& seed,
    const std::wstring& expectedText,
    std::size_t& accepted) {

    if (seed.empty() || !writeBytes(path, seed)) {
        std::cerr << "FAIL: could not write an unmodified document seed.\n";
        return false;
    }

    std::wstring text;
    std::string error;
    try {
        if (!spokenloom::documents::readDocumentText(path, text, error) ||
            text.empty() ||
            !error.empty() ||
            text.find(expectedText) == std::wstring::npos) {
            std::cerr << "FAIL: unmodified document seed was not imported as expected: "
                      << error << "\n";
            return false;
        }
    } catch (const std::exception& exception) {
        std::cerr << "FAIL: unmodified document seed threw an exception: "
                  << exception.what() << "\n";
        return false;
    } catch (...) {
        std::cerr << "FAIL: unmodified document seed threw an unknown exception.\n";
        return false;
    }

    ++accepted;
    return true;
}

std::uint32_t nextRandom(std::uint32_t& state) {
    state = state * 1'664'525U + 1'013'904'223U;
    return state;
}

std::string makeDocxXml(unsigned int nestingDepth) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/"
        "wordprocessingml/2006/main\"><w:body>";

    for (unsigned int depth = 0; depth < nestingDepth; ++depth) {
        xml += "<w:custom>";
    }
    xml += "<w:t>Spokenloom document mutation seed.</w:t>";
    for (unsigned int depth = 0; depth < nestingDepth; ++depth) {
        xml += "</w:custom>";
    }
    xml += "</w:body></w:document>";
    return xml;
}

std::vector<unsigned char> makeDocx(unsigned int nestingDepth = 0) {
    return makeZip({
        {"word/document.xml", makeDocxXml(nestingDepth)}
    });
}

std::vector<unsigned char> makeEpub(
    const std::string& chapterHref = "chapter.xhtml") {
    const std::string container =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
        "media-type=\"application/oebps-package+xml\"/></rootfiles></container>";

    const std::string package =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\">"
        "<manifest><item id=\"chapter\" href=\"" + chapterHref +
        "\" media-type=\"application/xhtml+xml\"/></manifest>"
        "<spine><itemref idref=\"chapter\"/></spine></package>";

    const std::string chapter =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body>"
        "<p>Spokenloom EPUB mutation seed.</p>"
        "</body></html>";

    return makeZip({
        {"META-INF/container.xml", container},
        {"OEBPS/content.opf", package},
        {"OEBPS/chapter.xhtml", chapter},
        {"escape.xhtml", chapter}
    });
}

bool runMutationSweep(
    const std::vector<unsigned char>& seed,
    const std::filesystem::path& path,
    std::uint32_t& randomState,
    std::size_t& accepted,
    std::size_t& rejected) {
    if (seed.empty()) {
        std::cerr << "FAIL: could not create a valid archive seed.\n";
        return false;
    }

    for (unsigned int iteration = 0; iteration < 250U; ++iteration) {
        std::vector<unsigned char> candidate = seed;
        const unsigned int mutations = 1U + nextRandom(randomState) % 10U;

        for (unsigned int mutation = 0; mutation < mutations; ++mutation) {
            const std::size_t offset =
                nextRandom(randomState) % candidate.size();
            const unsigned int bit = nextRandom(randomState) % 8U;
            candidate[offset] ^= static_cast<unsigned char>(1U << bit);
        }

        switch (iteration % 4U) {
        case 1U:
            if (candidate.size() > 1U) {
                candidate.resize(
                    1U + nextRandom(randomState) % candidate.size());
            }
            break;
        case 2U: {
            const std::size_t extra = 1U + nextRandom(randomState) % 16U;
            for (std::size_t index = 0; index < extra; ++index) {
                candidate.push_back(
                    static_cast<unsigned char>(nextRandom(randomState) & 0xFFU));
            }
            break;
        }
        default:
            break;
        }

        if (!writeBytes(path, candidate) ||
            !importWithoutCrash(path, accepted, rejected)) {
            std::cerr << "FAIL: archive mutation case " << iteration
                      << " failed.\n";
            return false;
        }
    }
    return true;
}

bool runRandomInputSweep(
    const std::filesystem::path& docxPath,
    const std::filesystem::path& epubPath,
    std::uint32_t& randomState,
    std::size_t& accepted,
    std::size_t& rejected) {
    for (unsigned int iteration = 0; iteration < 250U; ++iteration) {
        const std::size_t size = nextRandom(randomState) % 4097U;
        std::vector<unsigned char> bytes(size);
        for (auto& value : bytes) {
            value = static_cast<unsigned char>(nextRandom(randomState) & 0xFFU);
        }

        const std::filesystem::path& path =
            (iteration % 2U == 0U) ? docxPath : epubPath;
        if (!writeBytes(path, bytes) ||
            !importWithoutCrash(path, accepted, rejected)) {
            std::cerr << "FAIL: random input case " << iteration << " failed.\n";
            return false;
        }
    }
    return true;
}

bool runDeepXmlCase(
    const std::filesystem::path& path,
    std::size_t& accepted) {
    constexpr unsigned int kNestingDepth = 768U;
    const auto archive = makeDocx(kNestingDepth);
    if (archive.empty() || !writeBytes(path, archive)) {
        std::cerr << "FAIL: could not create the deep XML fixture.\n";
        return false;
    }

    std::wstring text;
    std::string error;
    if (!spokenloom::documents::readDocumentText(path, text, error) ||
        text.find(L"Spokenloom document mutation seed.") == std::wstring::npos) {
        std::cerr << "FAIL: deeply nested document XML was not read safely: "
                  << error << "\n";
        return false;
    }
    ++accepted;
    return true;
}

bool runPathTraversalCase(
    const std::filesystem::path& path,
    std::size_t& rejected) {
    const auto archive = makeEpub("%2e%2e/%2e%2e/escape.xhtml");
    if (archive.empty() || !writeBytes(path, archive)) {
        std::cerr << "FAIL: could not create the EPUB path traversal fixture.\n";
        return false;
    }

    std::wstring text;
    std::string error;
    if (spokenloom::documents::readDocumentText(path, text, error) ||
        error.find("escapes its package") == std::string::npos) {
        std::cerr << "FAIL: EPUB path traversal was not rejected: "
                  << error << "\n";
        return false;
    }
    ++rejected;
    return true;
}

bool runArchiveEntryLimitCase(
    const std::filesystem::path& path,
    std::size_t& accepted,
    std::size_t& rejected) {
    constexpr unsigned int kMaximumEntryCount = 50'000U;
    constexpr unsigned int kExcessEntryCount = kMaximumEntryCount + 1U;

    std::vector<ZipEntry> entries;
    entries.reserve(kExcessEntryCount);
    entries.emplace_back("word/document.xml", makeDocxXml(0U));

    for (unsigned int index = 1U; index < kMaximumEntryCount; ++index) {
        entries.emplace_back(
            "payload/entry-" + std::to_string(index) + ".bin",
            "x");
    }

    const auto acceptedArchive = makeZip(entries);
    if (acceptedArchive.empty() || !writeBytes(path, acceptedArchive)) {
        std::cerr << "FAIL: could not create the 50,000-entry ZIP fixture.\n";
        return false;
    }

    std::wstring text;
    std::string error;
    if (!spokenloom::documents::readDocumentText(path, text, error) ||
        text.find(L"Spokenloom document mutation seed.") == std::wstring::npos) {
        std::cerr << "FAIL: the importer rejected a DOCX package at its "
                     "50,000-entry limit: "
                  << error << "\n";
        return false;
    }
    ++accepted;
    std::cout << "PASS: a ZIP package with exactly 50,000 entries was accepted.\n";

    entries.emplace_back(
        "payload/entry-" + std::to_string(kMaximumEntryCount) + ".bin",
        "x");
    const auto rejectedArchive = makeZip(entries);
    if (entries.size() != kExcessEntryCount ||
        rejectedArchive.empty() || !writeBytes(path, rejectedArchive)) {
        std::cerr << "FAIL: could not create the 50,001-entry ZIP fixture.\n";
        return false;
    }

    text.clear();
    error.clear();
    if (spokenloom::documents::readDocumentText(path, text, error) ||
        error.find("excessive number of entries") == std::string::npos) {
        std::cerr << "FAIL: the importer did not reject a ZIP package above "
                     "its 50,000-entry limit: "
                  << error << "\n";
        return false;
    }

    ++rejected;
    std::cout << "PASS: a ZIP package with 50,001 entries was rejected at the "
                 "archive-entry limit.\n";
    return true;
}

bool runXmlEntrySizeLimitCase(
    const std::filesystem::path& path,
    std::size_t& rejected) {
    constexpr std::uint32_t kMaximumXmlEntryBytes = 128U * 1024U * 1024U;
    constexpr std::uint32_t kExcessXmlEntryBytes = kMaximumXmlEntryBytes + 1U;

    auto archive = makeDocx();
    if (archive.empty() ||
        !patchCentralDirectoryUncompressedSize(
            archive, "word/document.xml", kExcessXmlEntryBytes) ||
        !writeBytes(path, archive)) {
        std::cerr << "FAIL: could not create the oversized XML metadata fixture.\n";
        return false;
    }

    std::wstring text;
    std::string error;
    if (spokenloom::documents::readDocumentText(path, text, error) ||
        error.find("XML section is larger than the safe import limit") ==
            std::string::npos) {
        std::cerr << "FAIL: the importer did not reject an XML entry declared "
                     "larger than 128 MiB before extraction: "
                  << error << "\n";
        return false;
    }

    ++rejected;
    std::cout << "PASS: an XML entry declared as 128 MiB + 1 byte was rejected "
                 "before extraction.\n";
    return true;
}
} // namespace

int main() {
    const auto temporaryRoot = std::filesystem::temp_directory_path();
    const auto preferredDirectory = temporaryRoot /
        ("Spokenloom-MutationProbe-" +
         std::to_string(GetCurrentProcessId()));
    TemporaryTestDirectory temporaryDirectory(preferredDirectory);
    if (!temporaryDirectory.ready()) {
        std::cerr << "FAIL: could not create the temporary test directory: "
                  << temporaryDirectory.error() << "\n";
        return 1;
    }
    const std::filesystem::path& testDirectory = temporaryDirectory.path();

    const auto docxPath = testDirectory / "mutation.docx";
    const auto epubPath = testDirectory / "mutation.epub";
    std::size_t accepted = 0;
    std::size_t rejected = 0;
    bool passed = true;

    const auto docxSeed = makeDocx();
    const auto epubSeed = makeEpub();
    if (docxSeed.empty() || epubSeed.empty()) {
        std::cerr << "FAIL: could not create the document mutation seeds.\n";
        passed = false;
    }

    std::uint32_t randomState = 0x51A7E123U;
    if (passed) {
        passed = runValidSeedCase(
            docxPath, docxSeed,
            L"Spokenloom document mutation seed.", accepted) && passed;
        passed = runValidSeedCase(
            epubPath, epubSeed,
            L"Spokenloom EPUB mutation seed.", accepted) && passed;
        passed = runDeepXmlCase(
            docxPath, accepted) && passed;
        passed = runPathTraversalCase(
            epubPath, rejected) && passed;
        passed = runArchiveEntryLimitCase(
            docxPath, accepted, rejected) && passed;
        passed = runXmlEntrySizeLimitCase(
            docxPath, rejected) && passed;
        passed = runMutationSweep(
            docxSeed, docxPath, randomState, accepted, rejected) && passed;
        passed = runMutationSweep(
            epubSeed, epubPath, randomState, accepted, rejected) && passed;
        passed = runRandomInputSweep(
            docxPath, epubPath, randomState, accepted, rejected) && passed;
    }

    std::error_code cleanupError;
    if (!temporaryDirectory.cleanup(cleanupError)) {
        std::cerr << "FAIL: could not remove temporary test files: "
                  << cleanupError.message() << "\n";
        passed = false;
    }

    if (!passed) {
        return 1;
    }

    std::cout << "PASS: document mutation stress tests completed; accepted "
              << accepted << " inputs and safely rejected " << rejected
              << " inputs.\n";
    return 0;
}
