#include "Game/T6/Maps/ClipMapDumperT6.h"

#include "Game/T6/GameT6.h"
#include "SearchPath/MockOutputPath.h"
#include "SearchPath/MockSearchPath.h"
#include "Utils/MemoryManager.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <nlohmann/json.hpp>
#include <string>

using namespace T6;
using namespace Catch;
using namespace std::literals;

namespace
{
    constexpr auto MAP_NAME = "maps/mp/test.d3dbsp";

    // A 64 unit cube with the (+x, +y) vertical edge cut off by the plane x + y = 96,
    // plus one collision triangle using clip material "test_mtl".
    void GivenClipMap(Zone& zone, MemoryManager& memory)
    {
        auto* clipMap = memory.Alloc<clipMap_t>();
        clipMap->name = memory.Dup(MAP_NAME);
        clipMap->pInfo = &clipMap->info;
        auto& info = clipMap->info;

        info.planeCount = 1;
        info.planes = memory.Alloc<cplane_s>();
        const auto invSqrt2 = 1.f / std::sqrt(2.f);
        info.planes[0].normal = {invSqrt2, invSqrt2, 0.f};
        info.planes[0].dist = 96.f * invSqrt2;

        info.numBrushSides = 1;
        info.brushsides = memory.Alloc<cbrushside_t>();
        info.brushsides[0].plane = &info.planes[0];

        info.numBrushes = 1;
        info.brushes = memory.Alloc<cbrush_array_t>();
        auto& brush = info.brushes[0];
        brush.mins = {0.f, 0.f, 0.f};
        brush.maxs = {64.f, 64.f, 64.f};
        brush.contents = 1;
        brush.numsides = 1;
        brush.sides = info.brushsides;

        info.numMaterials = 1;
        info.materials = memory.Alloc<ClipMaterial>();
        info.materials[0].name = memory.Dup("test_mtl");

        clipMap->vertCount = 3;
        clipMap->verts = memory.Alloc<vec3_t>(3);
        clipMap->verts[0] = {0.f, 0.f, 0.f};
        clipMap->verts[1] = {10.f, 0.f, 0.f};
        clipMap->verts[2] = {0.f, 10.f, 0.f};
        clipMap->triCount = 1;
        clipMap->triIndices = memory.Alloc<uint16_t[3]>();
        clipMap->triIndices[0][0] = 0;
        clipMap->triIndices[0][1] = 1;
        clipMap->triIndices[0][2] = 2;
        clipMap->triEdgeIsWalkable = memory.Alloc<char>(4);
        clipMap->triEdgeIsWalkable[0] = 0b101;

        clipMap->partitionCount = 1;
        clipMap->partitions = memory.Alloc<CollisionPartition>();
        clipMap->partitions[0].triCount = 1;
        clipMap->aabbTreeCount = 1;
        clipMap->aabbTrees = memory.Alloc<CollisionAabbTree>();
        clipMap->aabbTrees[0].childCount = 0;
        clipMap->aabbTrees[0].materialIndex = 0;
        clipMap->aabbTrees[0].u.partitionIndex = 0;

        zone.m_pools.AddAsset(std::make_unique<XAssetInfo<clipMap_t>>(ASSET_TYPE_CLIPMAP_PVS, MAP_NAME, clipMap));
    }

    struct Glb
    {
        nlohmann::json json;
        std::vector<uint8_t> bin;
    };

    Glb ParseGlb(const std::vector<uint8_t>& data)
    {
        const auto read32 = [&data](const size_t offset)
        {
            uint32_t value;
            std::memcpy(&value, &data[offset], sizeof(value));
            return value;
        };

        REQUIRE(data.size() >= 20);
        REQUIRE(read32(0) == 0x46546C67);
        REQUIRE(read32(8) == data.size());

        const auto jsonLength = read32(12);
        Glb glb;
        glb.json = nlohmann::json::parse(data.begin() + 20, data.begin() + 20 + jsonLength);
        const auto binStart = 20 + jsonLength + 8;
        glb.bin.assign(data.begin() + binStart, data.end());
        return glb;
    }

    template<typename T> std::vector<T> ReadAccessor(const Glb& glb, const size_t accessorIndex, const size_t componentsPerElement)
    {
        const auto& accessor = glb.json["accessors"][accessorIndex];
        const auto& view = glb.json["bufferViews"][accessor["bufferView"].get<size_t>()];
        std::vector<T> values(accessor["count"].get<size_t>() * componentsPerElement);
        std::memcpy(values.data(), &glb.bin[view["byteOffset"].get<size_t>()], values.size() * sizeof(T));
        return values;
    }

    TEST_CASE("ClipMapDumperT6: Dumps brushes and collision triangles", "[t6][clipmap][assetdumper]")
    {
        Zone zone("MockZone", 0, GameId::T6, GamePlatform::PC);
        MemoryManager memory;
        MockSearchPath mockObjPath;
        MockOutputPath mockOutput;
        AssetDumpingContext context(zone, "", mockOutput, mockObjPath, std::nullopt);

        GivenClipMap(zone, memory);

        clip_map::PvsDumperT6 dumper;
        dumper.Dump(context);

        const auto* jsonFile = mockOutput.GetMockedFile(MAP_NAME + ".collision.json"s);
        REQUIRE(jsonFile);
        const auto json = nlohmann::json::parse(jsonFile->AsString());
        REQUIRE(json["counts"]["brushes"] == 1);
        REQUIRE(json["brushes"][0]["contents"] == "0x00000001");
        REQUIRE(json["brushes"][0]["sides"][0]["plane"] == 0);
        REQUIRE(json["materials"][0]["name"] == "test_mtl");
        REQUIRE(json["triangleMaterials"][0] == 0);
        REQUIRE(json["walkableEdges"] == "5");

        const auto* glbFile = mockOutput.GetMockedFile(MAP_NAME + ".collision.glb"s);
        REQUIRE(glbFile);
        const auto glb = ParseGlb(glbFile->m_data);
        REQUIRE(glb.json["meshes"].size() == 2);
        REQUIRE(glb.json["meshes"][0]["name"] == "brush_0");
        REQUIRE(glb.json["meshes"][1]["name"] == "tris_test_mtl");

        // Brush: 6 axial faces + the slanted one. Top and bottom are pentagons, the rest quads.
        const auto& brushPrimitive = glb.json["meshes"][0]["primitives"][0];
        const auto positions = ReadAccessor<float>(glb, brushPrimitive["attributes"]["POSITION"], 3);
        const auto normals = ReadAccessor<float>(glb, brushPrimitive["attributes"]["NORMAL"], 3);
        const auto indices = ReadAccessor<uint32_t>(glb, brushPrimitive["indices"], 1);
        REQUIRE(positions.size() / 3 == 5 + 5 + 4 * 5);
        REQUIRE(indices.size() == 3 * (3 + 3 + 2 * 5));

        // Every triangle must face outwards: its winding normal agrees with the stored face normal.
        for (auto t = 0u; t < indices.size(); t += 3)
        {
            const auto* a = &positions[indices[t] * 3];
            const auto* b = &positions[indices[t + 1] * 3];
            const auto* c = &positions[indices[t + 2] * 3];
            const float ab[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float ac[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float cross[3]{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
            const auto* n = &normals[indices[t] * 3];
            REQUIRE(cross[0] * n[0] + cross[1] * n[1] + cross[2] * n[2] > 0.f);
        }

        // The slanted face cuts the cube at x + y = 96, so no vertex goes past it. glTF space is (x, z, -y).
        for (auto v = 0u; v < positions.size(); v += 3)
            REQUIRE(positions[v] - positions[v + 2] <= Approx(96.f).margin(0.01));

        // Collision triangle: game order (0, 1, 2) is clockwise and gets flipped.
        const auto& triPrimitive = glb.json["meshes"][1]["primitives"][0];
        const auto triIndices = ReadAccessor<uint32_t>(glb, triPrimitive["indices"], 1);
        REQUIRE(triIndices == std::vector<uint32_t>{2, 1, 0});
        REQUIRE(glb.json["materials"][1]["name"] == "test_mtl");
    }
} // namespace
