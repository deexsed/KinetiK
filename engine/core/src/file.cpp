#include <kinetik/core/file.hpp>

#include <fstream>
#include <utility>

namespace kinetik::core {

std::expected<std::vector<std::byte>, FileReadError> readBoundedFile(
    const std::filesystem::path& path, std::size_t minimumBytes, std::size_t maximumBytes)
{
    std::ifstream input{path, std::ios::binary | std::ios::ate};
    if (!input) {
        return std::unexpected{FileReadError::openFailed};
    }

    const std::streamoff size = input.tellg();
    if (std::cmp_less(size, minimumBytes) || std::cmp_greater(size, maximumBytes) ||
        !std::in_range<std::streamsize>(size)) {
        return std::unexpected{FileReadError::sizeOutOfBounds};
    }

    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!input.seekg(0) ||
        (!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        return std::unexpected{FileReadError::incompleteRead};
    }
    return bytes;
}

} // namespace kinetik::core
