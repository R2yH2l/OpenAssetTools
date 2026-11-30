#include "Game/T6/Maps/GfxWorldDumperT6.h"

#include "Game/T6/GameT6.h"
#include "SearchPath/MockOutputPath.h"
#include "SearchPath/MockSearchPath.h"
#include "Utils/MemoryManager.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <nlohmann/json.hpp>
#include <string>

using namespace T6;
using namespace Catch;
using namespace std::literals;

namespace
{
    constexpr auto MAP_NAME = "maps/mp/test.d3dbsp";

    void WriteVertex(uint8_t* out, const float x, const float y, const float z, const uint16_t u, const uint16_t v)
    {
        const float position[3]{x, y, z};
        std::memcpy(out, position, sizeof(position));
        const uint16_t uv[2]{u, v};
        std::memcpy(out + 20, uv, sizeof(uv));
        const uint32_t normalUp = 0x1FF00000; // (0, 0, 1) as signed 10:10:10:2
        std::memcpy(out + 24, &normalUp, sizeof(normalUp));
    }

    // One clockwise (game order) triangle on the floor, facing up, plus one static model.
    void GivenGfxWorld(Zone& zone, MemoryManager& memory)
    {
        auto* world = memory.Alloc<GfxWorld>();
        world->name = memory.Dup(MAP_NAME);

        auto* vertices = memory.Alloc<uint8_t>(3 * 36);
        WriteVertex(vertices, 0, 0, 0, 0x3800, 0x3400); // uv (0.5, 0.25)
        WriteVertex(vertices + 36, 0, 10, 0, 0, 0);
        WriteVertex(vertices + 72, 10, 0, 0, 0, 0);
        world->draw.vertexCount = 3;
        world->draw.vertexDataSize0 = 3 * 36;
        world->draw.vd0.data = reinterpret_cast<byte128*>(vertices);

        world->draw.indexCount = 3;
        world->draw.indices = memory.Alloc<uint16_t>(3);
        world->draw.indices[0] = 0;
        world->draw.indices[1] = 1;
        world->draw.indices[2] = 2;

        auto* material = memory.Alloc<Material>();
        material->info.name = memory.Dup("test_mat");

        world->surfaceCount = 1;
        world->dpvs.surfaces = memory.Alloc<GfxSurface>();
        world->dpvs.surfaces[0].material = material;
        world->dpvs.surfaces[0].tris.triCount = 1;
        world->dpvs.surfaces[0].tris.vertexCount = 3;

        auto* model = memory.Alloc<XModel>();
        model->name = memory.Dup("prop");
        world->dpvs.smodelCount = 1;
        world->dpvs.smodelDrawInsts = memory.Alloc<GfxStaticModelDrawInst>();
        world->dpvs.smodelDrawInsts[0].model = model;
        world->dpvs.smodelDrawInsts[0].placement.origin = {1.f, 2.f, 3.f};
        world->dpvs.smodelDrawInsts[0].placement.scale = 1.f;

        zone.m_pools.AddAsset(std::make_unique<XAssetInfo<GfxWorld>>(ASSET_TYPE_GFXWORLD, MAP_NAME, world));
    }

    template<typename T>
    std::vector<T> ReadAccessor(const nlohmann::json& gltf, const std::vector<uint8_t>& bin, const size_t accessor, const size_t components)
    {
        const auto& acc = gltf["accessors"][accessor];
        const auto& view = gltf["bufferViews"][acc["bufferView"].get<size_t>()];
        std::vector<T> values(acc["count"].get<size_t>() * components);
        std::memcpy(values.data(), &bin[view["byteOffset"].get<size_t>()], values.size() * sizeof(T));
        return values;
    }

    TEST_CASE("GfxWorldDumperT6: Decodes world vertices and static models", "[t6][gfxworld][assetdumper]")
    {
        Zone zone("MockZone", 0, GameId::T6, GamePlatform::PC);
        MemoryManager memory;
        MockSearchPath mockObjPath;
        MockOutputPath mockOutput;
        AssetDumpingContext context(zone, "", mockOutput, mockObjPath, std::nullopt);

        GivenGfxWorld(zone, memory);

        gfx_world::DumperT6 dumper;
        dumper.Dump(context);

        const auto* jsonFile = mockOutput.GetMockedFile(MAP_NAME + ".world.json"s);
        REQUIRE(jsonFile);
        const auto json = nlohmann::json::parse(jsonFile->AsString());
        REQUIRE(json["check"]["triangles"] == 1);
        REQUIRE(json["check"]["facingStoredNormal"] == 1);
        REQUIRE(json["check"]["badIndices"] == 0);
        REQUIRE(json["staticModels"][0]["model"] == "prop");
        REQUIRE(json["staticModels"][0]["origin"][2] == Approx(3.f));

        const auto* glbFile = mockOutput.GetMockedFile(MAP_NAME + ".world.glb"s);
        REQUIRE(glbFile);
        const auto& data = glbFile->m_data;
        uint32_t jsonLength;
        std::memcpy(&jsonLength, &data[12], sizeof(jsonLength));
        const auto gltf = nlohmann::json::parse(data.begin() + 20, data.begin() + 20 + jsonLength);
        const std::vector<uint8_t> bin(data.begin() + 20 + jsonLength + 8, data.end());

        REQUIRE(gltf["meshes"].size() == 1);
        REQUIRE(gltf["meshes"][0]["name"] == "test_mat@0_0");
        const auto& primitive = gltf["meshes"][0]["primitives"][0];

        const auto indices = ReadAccessor<uint32_t>(gltf, bin, primitive["indices"], 1);
        REQUIRE(indices == std::vector<uint32_t>{2, 1, 0});

        const auto uvs = ReadAccessor<float>(gltf, bin, primitive["attributes"]["TEXCOORD_0"], 2);
        REQUIRE(uvs[0] == Approx(0.5f));
        REQUIRE(uvs[1] == Approx(0.25f));

        // Normal (0, 0, 1) in game space is (0, 1, 0) in glTF space.
        const auto normals = ReadAccessor<float>(gltf, bin, primitive["attributes"]["NORMAL"], 3);
        REQUIRE(normals[0] == Approx(0.f));
        REQUIRE(normals[1] == Approx(1.f));
        REQUIRE(normals[2] == Approx(0.f));
    }
} // namespace
