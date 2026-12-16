#pragma once

#include "internal.hpp"

namespace kinetik::distribution {

// A public HTTPS origin or a local publisher mirror. No credentials, redirects
// or content encodings. The caller verifies every complete object by digest.
class Source {
public:
    explicit Source(std::wstring_view source);
    [[nodiscard]] std::string manifest(std::string_view channel) const;
    // True only when the source actually preserved the existing prefix.
    bool download(const File& file, const fs::path& destination, std::uint64_t offset) const;

private:
    std::wstring origin_;
    fs::path directory_;
};

} // namespace kinetik::distribution
