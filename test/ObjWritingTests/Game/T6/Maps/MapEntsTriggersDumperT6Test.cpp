#include "Game/T6/Maps/MapEntsTriggersDumperT6.h"

#include "Game/T6/GameT6.h"
#include "SearchPath/MockOutputPath.h"
#include "SearchPath/MockSearchPath.h"
#include "Utils/MemoryManager.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <string>

using namespace T6;
using namespace std::literals;

namespace
{
    TEST_CASE("MapEntsTriggersDumperT6: Dumps trigger shapes exactly", "[t6][mapents][assetdumper]")
    {
        Zone zone("MockZone", 0, GameId::T6, GamePlatform::PC);
        MemoryManager memory;
        MockSearchPath mockObjPath;
        MockOutputPath mockOutput;
        AssetDumpingContext context(zone, "", mockOutput, mockObjPath, std::nullopt);

        auto* mapEnts = memory.Alloc<MapEnts>();
        mapEnts->name = memory.Dup("maps/mp/test.d3dbsp");
        auto& trigger = mapEnts->trigger;
        trigger.count = 1;
        trigger.models = memory.Alloc<TriggerModel>();
        trigger.models[0] = {static_cast<int>(0x80000001u), 1, 0};
        trigger.hullCount = 1;
        trigger.hulls = memory.Alloc<TriggerHull>();
        trigger.hulls[0].bounds.midPoint = {1.5f, -2.f, 3.f};
        trigger.hulls[0].bounds.halfSize = {4.f, 5.f, 6.f};
        trigger.hulls[0].slabCount = 1;
        trigger.slabCount = 1;
        trigger.slabs = memory.Alloc<TriggerSlab>();
        trigger.slabs[0].dir = {0.f, 1.f, 0.f};
        trigger.slabs[0].midPoint = 0.1f;
        trigger.slabs[0].halfSize = 1.f / 3.f;
        zone.m_pools.AddAsset(std::make_unique<XAssetInfo<MapEnts>>(ASSET_TYPE_MAP_ENTS, mapEnts->name, mapEnts));

        map_ents::TriggersDumperT6 dumper;
        dumper.Dump(context);

        const auto* file = mockOutput.GetMockedFile("maps/mp/test.d3dbsp.ents.triggers.json");
        REQUIRE(file);
        const auto json = nlohmann::json::parse(file->AsString());
        REQUIRE(json["models"][0]["contents"] == "0x80000001");
        REQUIRE(json["models"][0]["hullCount"] == 1);
        REQUIRE(json["hulls"][0]["midPoint"][1].get<float>() == -2.f);
        REQUIRE(json["slabs"][0]["dir"][1].get<float>() == 1.f);
        // Must read back bit-exact as float
        REQUIRE(json["slabs"][0]["midPoint"].get<float>() == 0.1f);
        REQUIRE(json["slabs"][0]["halfSize"].get<float>() == 1.f / 3.f);
    }
} // namespace
