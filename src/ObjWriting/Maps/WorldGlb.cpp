#include "WorldGlb.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <nlohmann/json.hpp>
#include <unordered_map>

using namespace nlohmann;

namespace
{
    constexpr uint32_t GLB_MAGIC = 0x46546C67; // "glTF"
    constexpr uint32_t GLB_VERSION = 2;
    constexpr uint32_t CHUNK_JSON = 0x4E4F534A;
    constexpr uint32_t CHUNK_BIN = 0x004E4942;

    constexpr int TARGET_ARRAY_BUFFER = 34962;
    constexpr int TARGET_ELEMENT_ARRAY_BUFFER = 34963;
    constexpr int COMPONENT_FLOAT = 5126;
    constexpr int COMPONENT_UNSIGNED_INT = 5125;

    // Same conversion the xmodel glTF writer uses: z up -> y up, a pure rotation.
    void ToGltfSpace(const float* in, float* out)
    {
        out[0] = in[0];
        out[1] = in[2];
        out[2] = -in[1];
    }

    class BufferBuilder
    {
    public:
        size_t AppendVec3(const std::vector<float>& values, float (&min)[3], float (&max)[3])
        {
            const auto offset = m_data.size();
            const auto count = values.size() / 3;

            for (auto i = 0u; i < 3; i++)
            {
                min[i] = std::numeric_limits<float>::max();
                max[i] = std::numeric_limits<float>::lowest();
            }

            m_data.resize(offset + count * sizeof(float) * 3);
            auto* out = reinterpret_cast<float*>(&m_data[offset]);
            for (auto i = 0u; i < count; i++)
            {
                ToGltfSpace(&values[i * 3], &out[i * 3]);
                for (auto c = 0u; c < 3; c++)
                {
                    min[c] = std::min(min[c], out[i * 3 + c]);
                    max[c] = std::max(max[c], out[i * 3 + c]);
                }
            }

            return offset;
        }

        size_t AppendIndices(const std::vector<uint32_t>& indices)
        {
            return AppendRaw(indices.data(), indices.size() * sizeof(uint32_t));
        }

        // UVs need no conversion: D3D and glTF both put the texture origin at the top left.
        size_t AppendVec2(const std::vector<float>& values)
        {
            return AppendRaw(values.data(), values.size() * sizeof(float));
        }

        [[nodiscard]] const std::vector<uint8_t>& Data() const
        {
            return m_data;
        }

    private:
        size_t AppendRaw(const void* data, const size_t size)
        {
            const auto offset = m_data.size();
            m_data.resize(offset + size);
            if (size > 0)
                std::memcpy(&m_data[offset], data, size);
            return offset;
        }

        std::vector<uint8_t> m_data;
    };

    void WriteUint32(std::ostream& stream, const uint32_t value)
    {
        stream.write(reinterpret_cast<const char*>(&value), sizeof(value));
    }
} // namespace

namespace world_glb
{
    void Write(std::ostream& stream, const std::vector<Mesh>& meshes, const std::string& generator)
    {
        json gltf;
        gltf["asset"] = {
            {"version",   "2.0"    },
            {"generator", generator},
        };

        auto nodes = json::array();
        auto gltfMeshes = json::array();
        auto materials = json::array();
        auto accessors = json::array();
        auto bufferViews = json::array();
        std::unordered_map<std::string, size_t> materialIndices;
        BufferBuilder buffer;

        const auto addView = [&bufferViews](const size_t offset, const size_t length, const int target)
        {
            bufferViews.push_back({
                {"buffer",     0     },
                {"byteOffset", offset},
                {"byteLength", length},
                {"target",     target},
            });
            return bufferViews.size() - 1;
        };

        for (const auto& mesh : meshes)
        {
            if (mesh.indices.empty() || mesh.positions.empty())
                continue;

            const auto vertexCount = mesh.positions.size() / 3;
            json attributes;

            float min[3], max[3];
            const auto positionOffset = buffer.AppendVec3(mesh.positions, min, max);
            accessors.push_back({
                {"bufferView", addView(positionOffset, vertexCount * 12, TARGET_ARRAY_BUFFER)},
                {"componentType", COMPONENT_FLOAT},
                {"count", vertexCount},
                {"type", "VEC3"},
                {"min", {min[0], min[1], min[2]}},
                {"max", {max[0], max[1], max[2]}},
            });
            attributes["POSITION"] = accessors.size() - 1;

            if (mesh.normals.size() == mesh.positions.size())
            {
                const auto normalOffset = buffer.AppendVec3(mesh.normals, min, max);
                accessors.push_back({
                    {"bufferView", addView(normalOffset, vertexCount * 12, TARGET_ARRAY_BUFFER)},
                    {"componentType", COMPONENT_FLOAT},
                    {"count", vertexCount},
                    {"type", "VEC3"},
                });
                attributes["NORMAL"] = accessors.size() - 1;
            }

            if (mesh.uvs.size() == vertexCount * 2)
            {
                const auto uvOffset = buffer.AppendVec2(mesh.uvs);
                accessors.push_back({
                    {"bufferView", addView(uvOffset, vertexCount * 8, TARGET_ARRAY_BUFFER)},
                    {"componentType", COMPONENT_FLOAT},
                    {"count", vertexCount},
                    {"type", "VEC2"},
                });
                attributes["TEXCOORD_0"] = accessors.size() - 1;
            }

            const auto indexOffset = buffer.AppendIndices(mesh.indices);
            accessors.push_back({
                {"bufferView", addView(indexOffset, mesh.indices.size() * 4, TARGET_ELEMENT_ARRAY_BUFFER)},
                {"componentType", COMPONENT_UNSIGNED_INT},
                {"count", mesh.indices.size()},
                {"type", "SCALAR"},
            });

            json primitive = {
                {"attributes", attributes          },
                {"indices",    accessors.size() - 1},
            };

            if (!mesh.material.empty())
            {
                auto existing = materialIndices.find(mesh.material);
                if (existing == materialIndices.end())
                {
                    materials.push_back({
                        {"name", mesh.material},
                    });
                    existing = materialIndices.emplace(mesh.material, materials.size() - 1).first;
                }
                primitive["material"] = existing->second;
            }

            gltfMeshes.push_back({
                {"name",       mesh.name               },
                {"primitives", json::array({primitive})},
            });
            nodes.push_back({
                {"name", mesh.name            },
                {"mesh", gltfMeshes.size() - 1},
            });
        }

        auto sceneNodes = json::array();
        for (auto i = 0u; i < nodes.size(); i++)
            sceneNodes.push_back(i);

        gltf["scene"] = 0;
        gltf["scenes"] = json::array({{{"nodes", sceneNodes}}});
        gltf["nodes"] = nodes;
        gltf["meshes"] = gltfMeshes;
        if (!materials.empty())
            gltf["materials"] = materials;
        gltf["accessors"] = accessors;
        gltf["bufferViews"] = bufferViews;

        const auto& binData = buffer.Data();
        gltf["buffers"] = json::array({{{"byteLength", binData.size()}}});

        auto jsonText = gltf.dump();
        while (jsonText.size() % 4 != 0)
            jsonText.push_back(' ');

        const auto binPadding = (4 - binData.size() % 4) % 4;
        const auto binLength = binData.size() + binPadding;
        const auto totalLength = 12 + 8 + jsonText.size() + (binData.empty() ? 0 : 8 + binLength);

        WriteUint32(stream, GLB_MAGIC);
        WriteUint32(stream, GLB_VERSION);
        WriteUint32(stream, static_cast<uint32_t>(totalLength));

        WriteUint32(stream, static_cast<uint32_t>(jsonText.size()));
        WriteUint32(stream, CHUNK_JSON);
        stream.write(jsonText.data(), static_cast<std::streamsize>(jsonText.size()));

        if (!binData.empty())
        {
            WriteUint32(stream, static_cast<uint32_t>(binLength));
            WriteUint32(stream, CHUNK_BIN);
            stream.write(reinterpret_cast<const char*>(binData.data()), static_cast<std::streamsize>(binData.size()));
            for (auto i = 0u; i < binPadding; i++)
                stream.put('\0');
        }
    }
} // namespace world_glb
