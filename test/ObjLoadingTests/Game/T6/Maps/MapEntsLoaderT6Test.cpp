#include "Game/T6/Maps/MapEntsLoaderT6.h"

#include "Game/T6/GameT6.h"
#include "SearchPath/MockSearchPath.h"
#include "Utils/MemoryManager.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

using namespace T6;
using namespace std::literals;

namespace
{
    constexpr auto ENTS = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"trigger_multiple\"\n\"model\" \"*1\"\n}\n";

    // 0.10000000149011612 is the exact double value of 0.1f, as the dumper writes it.
    constexpr auto TRIGGERS = R"({
        "models": [
            {"contents": "0x00000000", "hullCount": 0, "firstHull": 0},
            {"contents": "0x40000000", "hullCount": 1, "firstHull": 0}
        ],
        "hulls": [
            {"midPoint": [10, 20, 30], "halfSize": [1, 2, 3], "contents": "0x40000000", "slabCount": 1, "firstSlab": 0}
        ],
        "slabs": [
            {"dir": [0, 0, 1], "midPoint": 0.10000000149011612, "halfSize": 5.5}
        ]
    })";

    struct Fixture
    {
        Zone zone{"MockZone", 0, GameId::T6, GamePlatform::PC};
        MemoryManager memory;
        AssetCreatorCollection creators{zone};
        IgnoredAssetLookup ignored;
        AssetCreationContext context{zone, &creators, &ignored};
        MockSearchPath searchPath;
    };

    TEST_CASE("MapEntsLoaderT6: Loads entity string and trigger shapes", "[t6][mapents][assetloader]")
    {
        Fixture f;
        f.searchPath.AddFileData("maps/mp/test.d3dbsp.ents", ENTS);
        f.searchPath.AddFileData("maps/mp/test.d3dbsp.ents.triggers.json", TRIGGERS);

        const auto loader = map_ents::CreateLoaderT6(f.memory, f.searchPath);
        const auto result = loader->CreateAsset("maps/mp/test.d3dbsp", f.context);
        REQUIRE(result.HasBeenSuccessful());

        const auto* mapEnts = reinterpret_cast<XAssetInfo<MapEnts>*>(result.GetAssetInfo())->Asset();
        REQUIRE(mapEnts->name == "maps/mp/test.d3dbsp"s);
        REQUIRE(mapEnts->entityString == std::string(ENTS));
        REQUIRE(mapEnts->numEntityChars == static_cast<int>(std::string(ENTS).size() + 1));

        const auto& trigger = mapEnts->trigger;
        REQUIRE(trigger.count == 2);
        REQUIRE(trigger.models[1].contents == 0x40000000);
        REQUIRE(trigger.models[1].hullCount == 1);
        REQUIRE(trigger.hullCount == 1);
        REQUIRE(trigger.hulls[0].bounds.midPoint.y == 20.f);
        REQUIRE(trigger.hulls[0].bounds.halfSize.z == 3.f);
        REQUIRE(trigger.hulls[0].slabCount == 1);
        REQUIRE(trigger.slabCount == 1);
        REQUIRE(trigger.slabs[0].dir.z == 1.f);
        REQUIRE(trigger.slabs[0].midPoint == 0.1f);
        REQUIRE(trigger.slabs[0].halfSize == 5.5f);
    }

    TEST_CASE("MapEntsLoaderT6: Refuses to build without trigger file", "[t6][mapents][assetloader]")
    {
        Fixture f;
        f.searchPath.AddFileData("maps/mp/test.d3dbsp.ents", ENTS);

        const auto loader = map_ents::CreateLoaderT6(f.memory, f.searchPath);
        const auto result = loader->CreateAsset("maps/mp/test.d3dbsp", f.context);
        REQUIRE(result.HasFailed());
    }

    TEST_CASE("MapEntsLoaderT6: Rejects hull ranges past the end", "[t6][mapents][assetloader]")
    {
        Fixture f;
        f.searchPath.AddFileData("maps/mp/test.d3dbsp.ents", ENTS);
        f.searchPath.AddFileData("maps/mp/test.d3dbsp.ents.triggers.json",
                                 R"({"models": [{"contents": 0, "hullCount": 2, "firstHull": 0}], "hulls": [], "slabs": []})");

        const auto loader = map_ents::CreateLoaderT6(f.memory, f.searchPath);
        REQUIRE(loader->CreateAsset("maps/mp/test.d3dbsp", f.context).HasFailed());
    }
} // namespace
