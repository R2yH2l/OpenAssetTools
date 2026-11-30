#include "GfxWorldDumperT6.h"

#include "Maps/WorldGlb.h"
#include "Utils/Logging/Log.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <unordered_map>

using namespace T6;
using ordered_json = nlohmann::ordered_json;

// World vertex layout in vd0, worked out from zm_transit (see bo2zm docs/gfxworld.md):
//   0  float[3]  position
//  12  float     binormal sign
//  16  u8[4]     color
//  20  half[2]   texture coordinate
//  24  u32       normal, signed 10:10:10:2 (x in the low bits)
//  28  u32       tangent, same packing
//  32  u16[2]    probably lightmap coordinate
// Each block of vertices starts at a surface's vertexDataOffset0, aligned to 16 bytes.
// Indices are 16 bit and relative to that block.

namespace
{
    constexpr size_t VERTEX_STRIDE = 36;
    constexpr size_t OFFSET_TEXCOORD = 20;
    constexpr size_t OFFSET_NORMAL = 24;
    constexpr float TILE_SIZE = 2048.f;

    float HalfToFloat(const uint16_t half)
    {
        const auto sign = (half >> 15) & 1u;
        const auto exponent = (half >> 10) & 0x1Fu;
        const auto mantissa = half & 0x3FFu;

        float value;
        if (exponent == 0)
            value = std::ldexp(static_cast<float>(mantissa), -24);
        else if (exponent == 31)
            value = mantissa ? NAN : INFINITY;
        else
            value = std::ldexp(static_cast<float>(mantissa | 0x400u), static_cast<int>(exponent) - 25);

        return sign ? -value : value;
    }

    float Snorm10(const uint32_t bits)
    {
        auto value = static_cast<int>(bits & 0x3FFu);
        if (value & 0x200)
            value -= 0x400;
        return std::max(static_cast<float>(value) / 511.f, -1.f);
    }

    struct Vertex
    {
        float position[3];
        float normal[3];
        float uv[2];
    };

    Vertex ReadVertex(const uint8_t* data)
    {
        Vertex vertex{};
        std::memcpy(vertex.position, data, sizeof(vertex.position));

        uint16_t uv[2];
        std::memcpy(uv, data + OFFSET_TEXCOORD, sizeof(uv));
        vertex.uv[0] = HalfToFloat(uv[0]);
        vertex.uv[1] = HalfToFloat(uv[1]);

        uint32_t normal;
        std::memcpy(&normal, data + OFFSET_NORMAL, sizeof(normal));
        vertex.normal[0] = Snorm10(normal);
        vertex.normal[1] = Snorm10(normal >> 10);
        vertex.normal[2] = Snorm10(normal >> 20);

        return vertex;
    }

    // Number of vertices in each vertex block, keyed by the block's byte offset in vd0.
    std::map<uint32_t, uint32_t> GetVertexBlocks(const GfxWorld& world)
    {
        std::map<uint32_t, uint32_t> blocks;
        for (auto s = 0; s < world.surfaceCount; s++)
            blocks.emplace(static_cast<uint32_t>(world.dpvs.surfaces[s].tris.vertexDataOffset0), 0u);

        for (auto it = blocks.begin(); it != blocks.end(); ++it)
        {
            const auto next = std::next(it);
            const auto end = next == blocks.end() ? world.draw.vertexDataSize0 : next->first;
            it->second = end > it->first ? static_cast<uint32_t>((end - it->first) / VERTEX_STRIDE) : 0u;
        }
        return blocks;
    }

    const char* MaterialName(const Material* material)
    {
        return material && material->info.name ? material->info.name : "<none>";
    }

    struct Stats
    {
        size_t triangles = 0;
        size_t badIndices = 0;
        size_t facingNormal = 0;
        size_t degenerate = 0;
    };

    std::vector<world_glb::Mesh> BuildMeshes(const GfxWorld& world, Stats& stats)
    {
        const auto& draw = world.draw;
        const auto* vertexData = reinterpret_cast<const uint8_t*>(draw.vd0.data);
        const auto blocks = GetVertexBlocks(world);

        std::vector<world_glb::Mesh> meshes;
        std::map<std::pair<std::string, std::pair<int, int>>, size_t> meshIndices;
        std::vector<std::unordered_map<uint64_t, uint32_t>> vertexRemap;

        for (auto s = 0; s < world.surfaceCount; s++)
        {
            const auto& surface = world.dpvs.surfaces[s];
            const auto& tris = surface.tris;
            const auto blockOffset = static_cast<uint32_t>(tris.vertexDataOffset0);
            const auto blockSize = blocks.at(blockOffset);
            const auto firstIndex = static_cast<int64_t>(tris.baseIndex);
            const auto indexCount = static_cast<int64_t>(tris.triCount) * 3;
            if (!draw.indices || firstIndex < 0 || firstIndex + indexCount > draw.indexCount)
            {
                stats.badIndices += indexCount;
                continue;
            }

            // Tile by the surface's first vertex; close enough for grouping.
            const auto firstLocal = draw.indices[firstIndex];
            if (firstLocal >= blockSize)
            {
                stats.badIndices += indexCount;
                continue;
            }
            const auto anchor = ReadVertex(vertexData + blockOffset + firstLocal * VERTEX_STRIDE);
            const auto tile =
                std::make_pair(static_cast<int>(std::floor(anchor.position[0] / TILE_SIZE)), static_cast<int>(std::floor(anchor.position[1] / TILE_SIZE)));

            const std::string material = MaterialName(surface.material);
            const auto key = std::make_pair(material, tile);
            auto found = meshIndices.find(key);
            if (found == meshIndices.end())
            {
                world_glb::Mesh mesh;
                mesh.name = std::format("{}@{}_{}", material, tile.first, tile.second);
                mesh.material = material;
                meshes.emplace_back(std::move(mesh));
                vertexRemap.emplace_back();
                found = meshIndices.emplace(key, meshes.size() - 1).first;
            }

            auto& mesh = meshes[found->second];
            auto& remap = vertexRemap[found->second];

            for (auto i = firstIndex; i < firstIndex + indexCount; i += 3)
            {
                uint32_t corner[3];
                const Vertex* cornerVertex[3]{};
                Vertex decoded[3];
                auto valid = true;

                for (auto c = 0; c < 3; c++)
                {
                    const auto local = draw.indices[i + c];
                    if (local >= blockSize)
                    {
                        valid = false;
                        break;
                    }

                    const auto byteOffset = blockOffset + static_cast<size_t>(local) * VERTEX_STRIDE;
                    decoded[c] = ReadVertex(vertexData + byteOffset);
                    cornerVertex[c] = &decoded[c];

                    auto existing = remap.find(byteOffset);
                    if (existing == remap.end())
                    {
                        const auto& v = decoded[c];
                        mesh.positions.insert(mesh.positions.end(), v.position, v.position + 3);
                        mesh.normals.insert(mesh.normals.end(), v.normal, v.normal + 3);
                        mesh.uvs.insert(mesh.uvs.end(), v.uv, v.uv + 2);
                        existing = remap.emplace(byteOffset, static_cast<uint32_t>(mesh.positions.size() / 3 - 1)).first;
                    }
                    corner[c] = existing->second;
                }

                if (!valid)
                {
                    stats.badIndices += 3;
                    continue;
                }

                // Game triangles are clockwise; written counter-clockwise. Check the result against the stored normals.
                const auto* a = cornerVertex[2]->position;
                const auto* b = cornerVertex[1]->position;
                const auto* c = cornerVertex[0]->position;
                const float ab[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const float ac[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float cross[3]{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
                const auto* n = cornerVertex[0]->normal;
                const auto facing = cross[0] * n[0] + cross[1] * n[1] + cross[2] * n[2];
                if (cross[0] == 0.f && cross[1] == 0.f && cross[2] == 0.f)
                    stats.degenerate++;
                else if (facing > 0.f)
                    stats.facingNormal++;

                mesh.indices.insert(mesh.indices.end(), {corner[2], corner[1], corner[0]});
                stats.triangles++;
            }
        }

        return meshes;
    }

    ordered_json DumpStaticModels(const GfxWorld& world)
    {
        auto models = ordered_json::array();
        for (auto i = 0u; i < world.dpvs.smodelCount && world.dpvs.smodelDrawInsts; i++)
        {
            const auto& inst = world.dpvs.smodelDrawInsts[i];
            const auto& placement = inst.placement;
            models.push_back({
                {"model",  inst.model && inst.model->name ? inst.model->name : ""      },
                {"origin", {placement.origin.x, placement.origin.y, placement.origin.z}},
                {"axis",
                 {
                     {placement.axis[0].x, placement.axis[0].y, placement.axis[0].z},
                     {placement.axis[1].x, placement.axis[1].y, placement.axis[1].z},
                     {placement.axis[2].x, placement.axis[2].y, placement.axis[2].z},
                 }                                                                     },
                {"scale",  placement.scale                                             },
            });
        }
        return models;
    }
} // namespace

namespace gfx_world
{
    void DumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetGfxWorld::Type>& asset)
    {
        const auto& world = *asset.Asset();
        if (!world.draw.vd0.data || world.draw.vertexCount == 0)
            return;

        Stats stats;
        const auto meshes = BuildMeshes(world, stats);
        const auto checked = stats.triangles - stats.degenerate;
        con::info("gfxWorld {}: wrote {} triangles in {} meshes; {} of {} non-degenerate triangles face their stored normal, {} bad indices",
                  asset.m_name,
                  stats.triangles,
                  meshes.size(),
                  stats.facingNormal,
                  checked,
                  stats.badIndices);

        if (const auto file = context.OpenAssetFile(std::format("{}.world.glb", asset.m_name)))
            world_glb::Write(*file, meshes, "OpenAssetTools gfxWorld dumper");

        ordered_json root;
        root["_comment"] = "T6 gfxWorld dump. Units are inches, z up. axis rows are the model's forward, left, up vectors.";
        root["name"] = asset.m_name;
        root["counts"] = {
            {"surfaces",         world.surfaceCount             },
            {"vertices",         world.draw.vertexCount         },
            {"indices",          world.draw.indexCount          },
            {"cells",            world.dpvsPlanes.cellCount     },
            {"staticModels",     world.dpvs.smodelCount         },
            {"lightmaps",        world.draw.lightmapCount       },
            {"reflectionProbes", world.draw.reflectionProbeCount},
            {"primaryLights",    world.primaryLightCount        },
        };
        root["check"] = {
            {"triangles",          stats.triangles   },
            {"facingStoredNormal", stats.facingNormal},
            {"degenerate",         stats.degenerate  },
            {"badIndices",         stats.badIndices  },
        };
        root["skyBoxModel"] = world.skyBoxModel ? world.skyBoxModel : "";
        root["staticModels"] = DumpStaticModels(world);

        if (const auto file = context.OpenAssetFile(std::format("{}.world.json", asset.m_name)))
            *file << root.dump(1, '\t') << '\n';
    }
} // namespace gfx_world
