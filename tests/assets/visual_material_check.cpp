#include <kinetik/rendering/visual_material.hpp>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

using namespace kinetik::rendering;

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

template <class Operation>
void expectRejection(Operation operation, std::string_view diagnosis)
{
    try {
        operation();
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(diagnosis), error.what());
        return;
    }
    throw std::runtime_error{"Accepted an invalid visual material"};
}

void store(const std::filesystem::path& path, std::string_view bytes)
{
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    require(static_cast<bool>(file), "Cannot write the visual material test file");
}

void checkCompiled(const std::filesystem::path& nearPath, const std::filesystem::path& farPath,
                   const std::filesystem::path& directory)
{
    const auto near = readVisualMaterial(nearPath);
    const auto far = readVisualMaterial(farPath);
    require(near.baseColorLinear == std::array{1.0f, 1.0f, 1.0f, 1.0f} &&
            far.baseColorLinear == std::array{0.35f, 0.35f, 0.35f, 1.0f}, "Forge changed the base color");
    require(near.albedoTexture == "triangle-albedo.ktx2" && near.albedoTexture == far.albedoTexture,
            "Forge changed the albedo reference");

    std::ostringstream output;
    writeVisualMaterial(output, near);
    const auto bytes = output.str();
    require(bytes.substr(8, 4) == "KMAT", "Wrong FlatBuffers file identifier");
    const auto path = directory / "material-invalid.kmat";
    const auto rejectFile = [&](std::string_view invalid, std::string_view diagnosis) {
        store(path, invalid);
        expectRejection([&] { static_cast<void>(readVisualMaterial(path)); }, diagnosis);
    };
    auto invalid = bytes;
    invalid[8] = 'X';
    rejectFile(invalid, "FlatBuffer");
    rejectFile(bytes + '\0', "FlatBuffer");
    rejectFile(std::string_view{bytes}.substr(0, bytes.size() - 1), "FlatBuffer");
    rejectFile(std::string(1025, '\0'), "size limit");

    const auto textureOffset = bytes.find(near.albedoTexture);
    require(textureOffset != std::string::npos, "No texture name in FlatBuffer");
    invalid = bytes;
    invalid[textureOffset] = static_cast<char>(0xff);
    rejectFile(invalid, "Invalid UTF-8");
    invalid[textureOffset] = '/';
    rejectFile(invalid, "portable .ktx2 filename");

    const auto rejectWrite = [](const VisualMaterial& invalid, std::string_view diagnosis) {
        std::ostringstream destination;
        expectRejection([&] { writeVisualMaterial(destination, invalid); }, diagnosis);
        require(destination.view().empty(), "Invalid material wrote partial bytes");
    };
    auto bad = near;
    bad.baseColorLinear[2] = std::numeric_limits<float>::infinity();
    rejectWrite(bad, "baseColorLinear");
    bad = near;
    bad.albedoTexture = "CoM¹.file.ktx2";
    rejectWrite(bad, "non-reserved filename stem");
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if (argc == 2) {
        const auto material = readVisualMaterial(std::filesystem::path{argv[1]});
        require(material.baseColorLinear == std::array{0.0f, 0.2f, 0.7f, 1.0f} &&
                material.albedoTexture == "Цвет карты 🛰.ktx2", "Unicode material did not round-trip");
    } else {
        require(argc == 4, "Expected compiled material input paths and a test directory");
        checkCompiled(argv[1], argv[2], argv[3]);
    }
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
