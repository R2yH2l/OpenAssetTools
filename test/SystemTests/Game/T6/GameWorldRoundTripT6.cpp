#include "Asset/AssetCreatorCollection.h"
#include "Game/T6/GameT6.h"
#include "Game/T6/Maps/GameWorldDumperT6.h"
#include "Game/T6/Maps/GameWorldLoaderT6.h"
#include "Game/T6/Maps/GameWorldSourceT6.h"
#include "Linker.h"
#include "OatTestPaths.h"
#include "SearchPath/MockOutputPath.h"
#include "SearchPath/MockSearchPath.h"
#include "SystemTestsPaths.h"
#include "Utils/MemoryManager.h"
#include "ZoneLoading.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

using namespace T6;
using namespace std::literals;

namespace
{
    constexpr auto MAP_NAME = "maps/mp/rt.d3dbsp";

    // Three nodes in a line, a two level tree, one link each way, and a non-empty spare slot.
    GameWorldMp* GivenGameWorld(MemoryManager& memory, Zone& zone)
    {
        auto* world = memory.Alloc<GameWorldMp>();
        world->name = memory.Dup(MAP_NAME);
        auto& path = world->path;
        path.nodeCount = 3;
        path.originalNodeCount = 3;
        path.nodes = memory.Alloc<pathnode_t>(path.nodeCount + game_world::GAMEWORLD_SPARE_NODES);
        for (auto i = 0u; i < 3; i++)
        {
            auto& c = path.nodes[i].constant;
            c.type = NODE_PATHNODE;
            c.vOrigin = {64.f * static_cast<float>(i), 0.1f, -0.f};
            c.fRadius = 16.f;
            c.wOverlapNode[0] = -1;
            c.wOverlapNode[1] = -1;
        }
        path.nodes[0].constant.targetname = static_cast<uint16_t>(zone.m_script_strings.AddOrGetScriptString("start"));
        path.nodes[0].constant.Links = memory.Alloc<pathlink_s>();
        path.nodes[0].constant.totalLinkCount = 1;
        path.nodes[0].constant.Links[0] = {
            64.f, 1, 0, 0, 2, {0, 1, 0, 0, 0}
        };
        path.nodes[1].constant.Links = memory.Alloc<pathlink_s>(2);
        path.nodes[1].constant.totalLinkCount = 2;
        path.nodes[1].constant.Links[0] = {64.f, 0, 0, 0, 0, {}};
        path.nodes[1].constant.Links[1] = {64.f, 2, 0, static_cast<char>(0xff), 0, {}};
        path.nodes[1].dynamic.wLinkCount = 2;
        path.nodes[2].constant.Links = memory.Alloc<pathlink_s>(1); // allocated but empty
        path.nodes[2].transient.iSearchFrame = 7;
        path.nodes[3].constant.spawnflags = 4; // a spare slot with data

        path.basenodes = memory.Alloc<pathbasenode_t>(path.nodeCount + game_world::GAMEWORLD_SPARE_NODES);
        path.visBytes = 2;
        path.pathVis = memory.Alloc<char>(2);
        path.pathVis[0] = static_cast<char>(0xa5);
        path.smoothBytes = 0;

        path.nodeTreeCount = 3;
        path.nodeTree = memory.Alloc<pathnode_tree_t>(3);
        path.nodeTree[0].axis = 0;
        path.nodeTree[0].dist = 32.f;
        path.nodeTree[0].u.child[0] = &path.nodeTree[1];
        path.nodeTree[0].u.child[1] = &path.nodeTree[2];
        for (auto i = 1; i < 3; i++)
            path.nodeTree[i].axis = -1;
        path.nodeTree[1].u.s.nodeCount = 2;
        path.nodeTree[1].u.s.nodes = memory.Alloc<uint16_t>(2);
        path.nodeTree[1].u.s.nodes[0] = 1;
        path.nodeTree[1].u.s.nodes[1] = 2;
        path.nodeTree[2].u.s.nodeCount = 1;
        path.nodeTree[2].u.s.nodes = memory.Alloc<uint16_t>(1);
        return world;
    }

    std::string DumpSource(const GameWorldMp& world, Zone& zone)
    {
        MockSearchPath objPath;
        MockOutputPath output;
        AssetDumpingContext context(zone, "", output, objPath, std::nullopt);
        game_world::DumpGameWorldT6(context, world.name, world.path, MAP_NAME);
        const auto* file = output.GetMockedFile(MAP_NAME + ".gameworld.json"s);
        REQUIRE(file);
        return file->AsString();
    }

    const GameWorldMp* Load(MemoryManager& memory, Zone& zone, const std::string& source)
    {
        AssetCreatorCollection creators(zone);
        IgnoredAssetLookup ignored;
        AssetCreationContext context(zone, &creators, &ignored);
        MockSearchPath searchPath;
        searchPath.AddFileData(MAP_NAME + ".gameworld.json"s, source);
        const auto loader = game_world::CreateMpLoaderT6(memory, searchPath, zone);
        const auto result = loader->CreateAsset(MAP_NAME, context);
        if (!result.HasBeenSuccessful())
            return nullptr;
        return reinterpret_cast<XAssetInfo<GameWorldMp>*>(result.GetAssetInfo())->Asset();
    }

    TEST_CASE("GameWorld(T6): Lossless source survives dump -> load -> dump", "[t6][gameworld][system]")
    {
        MemoryManager memory;
        Zone sourceZone("source", 0, GameId::T6, GamePlatform::PC);
        sourceZone.m_script_strings.AddOrGetScriptString("");
        const auto* original = GivenGameWorld(memory, sourceZone);
        const auto firstDump = DumpSource(*original, sourceZone);
        REQUIRE(firstDump.find("\"start\"") != std::string::npos);

        Zone loadZone("load", 0, GameId::T6, GamePlatform::PC);
        loadZone.m_script_strings.AddOrGetScriptString("");
        const auto* loaded = Load(memory, loadZone, firstDump);
        REQUIRE(loaded);

        const auto& path = loaded->path;
        REQUIRE(path.nodeCount == 3);
        REQUIRE(path.nodes[1].constant.totalLinkCount == 2);
        REQUIRE(path.nodes[1].constant.Links[1].nodeNum == 2);
        REQUIRE(path.nodes[1].constant.Links[1].negotiationLink == static_cast<char>(0xff));
        REQUIRE(path.nodes[2].constant.Links != nullptr);
        REQUIRE(path.nodes[2].transient.iSearchFrame == 7);
        REQUIRE(path.nodes[3].constant.spawnflags == 4);
        REQUIRE(loadZone.m_script_strings[path.nodes[0].constant.targetname] == "start");
        REQUIRE(path.basenodes != nullptr);
        REQUIRE(path.nodeTree[0].u.child[0] == &path.nodeTree[1]);
        REQUIRE(path.nodeTree[0].u.child[1] == &path.nodeTree[2]);
        REQUIRE(path.nodeTree[1].u.s.nodes[1] == 2);

        const auto secondDump = DumpSource(*loaded, loadZone);
        REQUIRE(secondDump == firstDump);
    }

    TEST_CASE("GameWorld(T6): Loader rejects links to nodes that don't exist", "[t6][gameworld][system]")
    {
        MemoryManager memory;
        Zone sourceZone("source", 0, GameId::T6, GamePlatform::PC);
        sourceZone.m_script_strings.AddOrGetScriptString("");
        auto dump = DumpSource(*GivenGameWorld(memory, sourceZone), sourceZone);

        // 3 nodes + 128 spare slots: 131 is the first index past the end.
        // Node 1's second link goes to node 2: [64.0, 2, ...]
        const std::string link = "64.0,\n\t\t\t\t\t2,";
        const auto at = dump.find(link);
        REQUIRE(at != std::string::npos);
        dump.replace(at, link.size(), "64.0,\n\t\t\t\t\t131,");

        Zone loadZone("load", 0, GameId::T6, GamePlatform::PC);
        REQUIRE(Load(memory, loadZone, dump) == nullptr);
    }

    // A clipMap whose pInfo points at its own inline ClipInfo makes the zone writer put a second copy of the
    // ClipInfo in the temp block. Writing that copy must not shift the virtual block, or every offset pointer
    // in the assets after it (here the path tree's children) points at the wrong data.
    TEST_CASE("GameWorld(T6): Path tree pointers survive a zone after a clipMap", "[t6][gameworld][system]")
    {
        const auto searchPath = (oat::paths::GetSystemTestsDirectory() / "Game/T6/PathData").string();
        const auto outputPath = oat::paths::GetTempDirectory("PathDataT6").string();

        const char* argStrings[]{
            "SystemTests",
            "--asset-search-path",
            searchPath.c_str(),
            "--source-search-path",
            searchPath.c_str(),
            "--output-folder",
            outputPath.c_str(),
            "PathDataT6",
        };

        LinkerArgs args;
        bool shouldContinue = true;
        REQUIRE(args.ParseArgs(std::extent_v<decltype(argStrings)>, argStrings, shouldContinue));
        REQUIRE(shouldContinue);
        REQUIRE(Linker::Create(std::move(args))->Start());

        auto maybeZone = ZoneLoading::LoadZone((fs::path(outputPath) / "PathDataT6.ff").string(), std::nullopt);
        REQUIRE(maybeZone);
        const auto zone = std::move(*maybeZone);

        // The zone loader files the clipMap under the clipmap_pvs pool.
        const auto* clipMap = zone->m_pools.GetAsset<AssetClipMapPvs>("maps/mp/zm_pathdata.d3dbsp");
        REQUIRE(clipMap);
        REQUIRE(clipMap->Asset()->info.numBrushes == 2);
        REQUIRE(clipMap->Asset()->pInfo != nullptr);

        const auto* world = zone->m_pools.GetAsset<AssetGameWorldMp>("maps/mp/zm_pathdata.d3dbsp");
        REQUIRE(world);
        const auto& path = world->Asset()->path;
        REQUIRE(path.nodeCount == 4);
        REQUIRE(path.nodeTreeCount == 3);
        REQUIRE(path.nodeTree[0].u.child[0] == &path.nodeTree[1]);
        REQUIRE(path.nodeTree[0].u.child[1] == &path.nodeTree[2]);
        REQUIRE(path.nodeTree[1].axis == -1);
        REQUIRE(path.nodeTree[1].u.s.nodeCount == 2);
        REQUIRE(path.nodeTree[1].u.s.nodes[1] == 3);
        REQUIRE(path.nodes[1].constant.totalLinkCount == 2);
        REQUIRE(path.nodes[1].constant.Links[1].nodeNum == 2);
        REQUIRE(zone->m_script_strings[path.nodes[0].constant.targetname] == "window");
    }
} // namespace
