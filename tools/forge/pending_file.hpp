#pragma once

#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace kinetik::forge {

// Keep staging on the destination volume and publish only after closing all outputs.
class PendingFile final {
public:
    explicit PendingFile(const std::filesystem::path& path) : destination_{path}
    {
        std::random_device random;
        for (unsigned attempt = 0; attempt < 8; ++attempt) {
            directory_ = path.parent_path() / (".forge-" + std::to_string(random()) + "-" + std::to_string(random()));
            staging_ = directory_ / "output";
            if (std::filesystem::create_directory(directory_)) {
                return;
            }
        }
        throw std::runtime_error{"Cannot allocate a temporary output directory"};
    }

    ~PendingFile()
    {
        std::error_code error;
        std::filesystem::remove_all(staging_, error);
        std::filesystem::remove(directory_, error);
    }
    PendingFile(const PendingFile&) = delete;
    PendingFile& operator=(const PendingFile&) = delete;

    [[nodiscard]] const std::filesystem::path& file() const { return staging_; }

    void write(std::string_view bytes) const
    {
        std::ofstream output{file(), std::ios::binary | std::ios::trunc};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output) {
            throw std::runtime_error{"Cannot write complete Forge output"};
        }
    }

    void publish() const { std::filesystem::rename(file(), destination_); }

private:
    std::filesystem::path destination_;
    std::filesystem::path directory_;
    std::filesystem::path staging_;
};

} // namespace kinetik::forge
