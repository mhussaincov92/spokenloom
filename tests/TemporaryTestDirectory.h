#pragma once

#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace spokenloom::tests {

class TemporaryTestDirectory final {
public:
    // Create a new directory without deleting or reusing an existing path.
    // A numbered suffix handles leftovers from a previously interrupted test.
    explicit TemporaryTestDirectory(const std::filesystem::path& preferredPath) {
        for (unsigned int attempt = 0; attempt < 100U; ++attempt) {
            std::filesystem::path candidate = preferredPath;
            if (attempt != 0U) {
                candidate += L"-";
                candidate += std::to_wstring(attempt);
            }

            std::error_code filesystemError;
            if (std::filesystem::create_directory(candidate, filesystemError)) {
                path_ = std::move(candidate);
                ready_ = true;
                return;
            }

            if (filesystemError &&
                filesystemError != std::errc::file_exists) {
                error_ = filesystemError.message();
                return;
            }
        }

        error_ = "Could not create a unique temporary test directory.";
    }

    ~TemporaryTestDirectory() {
        std::error_code ignored;
        cleanup(ignored);
    }

    TemporaryTestDirectory(const TemporaryTestDirectory&) = delete;
    TemporaryTestDirectory& operator=(const TemporaryTestDirectory&) = delete;

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    bool cleanup(std::error_code& filesystemError) {
        filesystemError.clear();
        if (path_.empty()) {
            return true;
        }

        std::filesystem::remove_all(path_, filesystemError);
        if (filesystemError) {
            return false;
        }

        path_.clear();
        ready_ = false;
        return true;
    }

private:
    std::filesystem::path path_;
    std::string error_;
    bool ready_{false};
};

} // namespace spokenloom::tests
