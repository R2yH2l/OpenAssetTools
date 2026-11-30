#pragma once

#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

// Minimal binary glTF writer for world geometry (collision, map surfaces).
// Unlike the xmodel writer it uses 32 bit indices and gives every mesh its own
// vertices, so it works for whole maps.
namespace world_glb
{
    struct Mesh
    {
        std::string name;
        std::string material;

        // Game space (z up, inches): x,y,z triplets
        std::vector<float> positions;
        // Optional, same count as positions
        std::vector<float> normals;
        // Optional, u,v pairs per vertex
        std::vector<float> uvs;
        // Counter-clockwise when looking at the front face, in game space
        std::vector<uint32_t> indices;
    };

    void Write(std::ostream& stream, const std::vector<Mesh>& meshes, const std::string& generator);
} // namespace world_glb
