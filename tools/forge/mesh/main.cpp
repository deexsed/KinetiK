#include <kinetik/forge/gltf_mesh.hpp>

#include "../pending_file.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

int wmain(int argc, wchar_t** argv) try
{
    if (argc != 4) {
        throw std::runtime_error{"Usage: kinetik-forge-mesh <source-root> <relative.gltf|relative.glb> <output.kmesh>"};
    }
    const auto mesh = kinetik::forge::importGltfMesh(argv[1], argv[2]);
    const kinetik::forge::PendingFile pending{std::filesystem::path{argv[3]}};
    std::ofstream output{pending.file(), std::ios::binary | std::ios::trunc};
    kinetik::serialization::writeMesh(output, mesh);
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot close the compiled mesh"};
    }
    pending.publish();
    std::cout << "compiled_mesh vertices=" << mesh.vertices.size() << " indices=" << mesh.indices.size()
              << " primitives=" << mesh.primitives.size() << " lod_triangles=" << mesh.triangleCount()
              << ',' << mesh.triangleCount(1) << ',' << mesh.triangleCount(2) << '\n';
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
