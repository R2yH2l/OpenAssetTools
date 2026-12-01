#include "Asset/AssetCreatorCollection.h"
#include "Game/T6/GameT6.h"
#include "Game/T6/Maps/ClipMapDumperT6.h"
#include "Game/T6/Maps/ClipMapLoaderT6.h"
#include "SearchPath/MockOutputPath.h"
#include "SearchPath/MockSearchPath.h"
#include "Utils/MemoryManager.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

using namespace T6;
using namespace std::literals;

namespace
{
    constexpr auto MAP_NAME = "maps/mp/rt.d3dbsp";

    struct Dependencies
    {
        XModel* model;
        Material* wire;
        MapEnts* ents;
    };

    // The assets the clipMap refers to by name, so the loader can resolve them from the zone.
    Dependencies AddDependencies(Zone& zone, MemoryManager& memory)
    {
        Dependencies d{};
        d.model = memory.Alloc<XModel>();
        d.model->name = memory.Dup("prop");
        zone.m_pools.AddAsset(std::make_unique<XAssetInfo<XModel>>(ASSET_TYPE_XMODEL, "prop", d.model));
        d.wire = memory.Alloc<Material>();
        d.wire->info.name = memory.Dup("wire");
        zone.m_pools.AddAsset(std::make_unique<XAssetInfo<Material>>(ASSET_TYPE_MATERIAL, "wire", d.wire));
        d.ents = memory.Alloc<MapEnts>();
        d.ents->name = memory.Dup(MAP_NAME);
        zone.m_pools.AddAsset(std::make_unique<XAssetInfo<MapEnts>>(ASSET_TYPE_MAP_ENTS, MAP_NAME, d.ents));
        return d;
    }

    clipMap_t* GivenClipMap(MemoryManager& memory, const Dependencies& deps, const scr_string_t doorName)
    {
        auto* cm = memory.Alloc<clipMap_t>();
        cm->name = memory.Dup(MAP_NAME);
        cm->isInUse = 1;
        cm->pInfo = &cm->info;
        auto& info = cm->info;

        info.planeCount = 2;
        info.planes = memory.Alloc<cplane_s>(2);
        info.planes[0] = {
            {1.f, 0.f, 0.f},
            64.f, 0, 0, {}
        };
        info.planes[1] = {
            {0.f, 0.70710677f, 0.70710677f},
            12.5f, 3, 2, {}
        };

        info.numMaterials = 1;
        info.materials = memory.Alloc<ClipMaterial>();
        info.materials[0] = {memory.Dup("clip_player"), 0x10, 0x10000};

        info.numBrushSides = 2;
        info.brushsides = memory.Alloc<cbrushside_t>(2);
        info.brushsides[0] = {&info.planes[0], 1, 2};
        info.brushsides[1] = {&info.planes[1], 3, 4};

        info.numBrushVerts = 3;
        info.brushVerts = memory.Alloc<vec3_t>(3);
        info.brushVerts[0] = {0.f, 0.f, 0.f};
        info.brushVerts[1] = {64.f, 0.f, 0.f};
        info.brushVerts[2] = {0.f, 64.f, 0.1f};

        info.numBrushes = 1;
        info.brushes = memory.Alloc<cbrush_array_t>();
        auto& brush = info.brushes[0];
        brush.mins = {0.f, 0.f, 0.f};
        brush.maxs = {64.f, 64.f, 64.f};
        brush.contents = 0x10001;
        brush.numsides = 2;
        brush.sides = &info.brushsides[0];
        brush.axial_cflags[1][2] = 7;
        brush.axial_sflags[0][1] = 9;
        brush.numverts = 3;
        brush.verts = &info.brushVerts[0];
        info.brushBounds = memory.Alloc<BoundsArray>();
        info.brushBounds[0] = {
            {32.f, 32.f, 32.f},
            {32.f, 32.f, 32.f}
        };
        info.brushContents = memory.Alloc<int>();
        info.brushContents[0] = 0x10001;

        info.numLeafBrushes = 1;
        info.leafbrushes = memory.Alloc<LeafBrush>();
        info.leafbrushNodesCount = 3;
        info.leafbrushNodes = memory.Alloc<cLeafBrushNode_s>(3);
        info.leafbrushNodes[0].axis = 1;
        info.leafbrushNodes[0].leafBrushCount = 0;
        info.leafbrushNodes[0].data.children = {
            16.f, 4.f, {1, 1}
        };
        info.leafbrushNodes[1].leafBrushCount = 1;
        info.leafbrushNodes[1].contents = 0x10001;
        info.leafbrushNodes[1].data.leaf.brushes = &info.leafbrushes[0];
        // A list stored on its own instead of as a range of info.leafbrushes, as some of zm_transit's are.
        auto* ownList = memory.Alloc<LeafBrush>(2);
        info.leafbrushNodes[2].leafBrushCount = 2;
        info.leafbrushNodes[2].data.leaf.brushes = ownList;

        info.nuinds = 3;
        info.uinds = memory.Alloc<uint16_t>(3);
        info.uinds[1] = 1;
        info.uinds[2] = 2;

        cm->numNodes = 1;
        cm->nodes = memory.Alloc<cNode_t>();
        cm->nodes[0] = {
            &info.planes[1], {-1, -2}
        };
        cm->numLeafs = 1;
        cm->leafs = memory.Alloc<cLeaf_s>();
        cm->leafs[0] = {
            0, 1, 0x10001, 0, {0.f,  0.f,  0.f },
                {64.f, 64.f, 64.f},
                0, 0
        };

        cm->vertCount = 3;
        cm->verts = memory.Alloc<vec3_t>(3);
        cm->verts[1] = {10.f, 0.f, 0.f};
        cm->verts[2] = {0.f, 10.f, 0.f};
        cm->triCount = 1;
        cm->triIndices = memory.Alloc<uint16_t[3]>();
        cm->triIndices[0][1] = 1;
        cm->triIndices[0][2] = 2;
        cm->triEdgeIsWalkable = memory.Alloc<char>(4);
        cm->triEdgeIsWalkable[0] = 5;

        cm->partitionCount = 1;
        cm->partitions = memory.Alloc<CollisionPartition>();
        cm->partitions[0] = {1, 0, 3, 0};
        cm->aabbTreeCount = 1;
        cm->aabbTrees = memory.Alloc<CollisionAabbTree>();
        cm->aabbTrees[0].origin = {5.f, 5.f, 0.f};
        cm->aabbTrees[0].halfSize = {5.f, 5.f, 0.5f};
        cm->aabbTrees[0].u.partitionIndex = 0;

        cm->numSubModels = 1;
        cm->cmodels = memory.Alloc<cmodel_t>();
        cm->cmodels[0].mins = {-1.f, -1.f, -1.f};
        cm->cmodels[0].maxs = {1.f, 1.f, 1.f};
        cm->cmodels[0].radius = 1.7320508f;
        cm->cmodels[0].info = &info;

        cm->numClusters = 1;
        cm->clusterBytes = 1;
        cm->visibility = memory.Alloc<char>();
        cm->visibility[0] = 1;
        cm->mapEnts = deps.ents;
        cm->box_brush = &info.brushes[0];
        cm->box_model.radius = 2.f;

        cm->numStaticModels = 1;
        cm->staticModelList = memory.Alloc<cStaticModel_s>();
        cm->staticModelList[0].xmodel = deps.model;
        cm->staticModelList[0].origin = {100.f, 200.f, 300.f};
        cm->staticModelList[0].invScaledAxis[0] = {1.f, 0.f, 0.f};

        cm->num_constraints = 1;
        cm->constraints = memory.Alloc<PhysConstraint>();
        cm->constraints[0].type = CONSTRAINT_ROPE;
        cm->constraints[0].target_bone1 = memory.Dup("tag_origin");
        cm->constraints[0].material = deps.wire;
        cm->constraints[0].distance = 0.1f;
        cm->constraints[0].rope_index = 3;
        cm->max_ropes = 2;
        cm->dynEntCount[2] = 3; // runtime-only lists, like zm_transit's
        cm->dynEntCount[3] = 1;
        // Two dynamic entity definitions: an empty pool slot and a clutter prop, sharing a destroy piece list.
        cm->dynEntCount[0] = 2;
        cm->dynEntDefList[0] = memory.Alloc<DynEntityDef>(2);
        auto* pieces = memory.Alloc<XModelPieces>();
        pieces->name = memory.Dup("prop_pieces");
        pieces->numpieces = 1;
        pieces->pieces = memory.Alloc<XModelPiece>();
        pieces->pieces[0].model = deps.model;
        pieces->pieces[0].offset = {0.f, 0.f, 4.f};
        cm->dynEntDefList[0][0].destroyPieces = pieces;
        auto& def = cm->dynEntDefList[0][1];
        def.type = DYNENT_TYPE_CLUTTER;
        def.pose.quat.v[3] = 1.f;
        def.pose.origin = {1.f, 2.f, 3.f};
        def.xModel = deps.model;
        def.destroyPieces = pieces;
        def.physConstraints[0] = -1;
        def.health = 50;
        def.targetname = static_cast<uint16_t>(doorName);
        cm->dynEntPoseList[0] = memory.Alloc<DynEntityPose>(2);
        cm->dynEntClientList[0] = memory.Alloc<DynEntityClient>(2);
        cm->dynEntCollList[0] = memory.Alloc<DynEntityColl>(2);
        cm->dynEntServerList[0] = memory.Alloc<DynEntityServer>(3);
        cm->dynEntServerList[1] = memory.Alloc<DynEntityServer>(1);
        cm->dynEntCollList[2] = memory.Alloc<DynEntityColl>(3);
        cm->dynEntCollList[3] = memory.Alloc<DynEntityColl>(1);
        cm->checksum = 0x12345678;
        return cm;
    }

    std::string DumpSource(const clipMap_t& clipMap, Zone& zone)
    {
        MockSearchPath objPath;
        MockOutputPath output;
        AssetDumpingContext context(zone, "", output, objPath, std::nullopt);
        clip_map::DumpClipMapT6(context, clipMap, MAP_NAME);
        const auto* file = output.GetMockedFile(MAP_NAME + ".clipmap.json"s);
        REQUIRE(file);
        return file->AsString();
    }

    TEST_CASE("ClipMap(T6): Lossless source survives dump -> load -> dump", "[t6][clipmap][system]")
    {
        MemoryManager memory;
        Zone sourceZone("source", 0, GameId::T6, GamePlatform::PC);
        const auto deps = AddDependencies(sourceZone, memory);
        // In the source zone the model is only referenced, which OAT names ",prop"; the dump must write "prop".
        deps.model->name = memory.Dup(",prop");
        const auto doorName = sourceZone.m_script_strings.AddOrGetScriptString("door1");
        const auto* original = GivenClipMap(memory, deps, doorName);
        const auto firstDump = DumpSource(*original, sourceZone);
        REQUIRE(firstDump.find("\"xmodel\":\"prop\"") != std::string::npos);
        REQUIRE(firstDump.find("\",prop\"") == std::string::npos);

        Zone loadZone("load", 0, GameId::T6, GamePlatform::PC);
        AddDependencies(loadZone, memory);
        AssetCreatorCollection creators(loadZone);
        IgnoredAssetLookup ignored;
        AssetCreationContext context(loadZone, &creators, &ignored);
        MockSearchPath searchPath;
        searchPath.AddFileData(MAP_NAME + ".clipmap.json"s, firstDump);

        const auto loader = clip_map::CreateLoaderT6(memory, searchPath, loadZone);
        const auto result = loader->CreateAsset(MAP_NAME, context);
        REQUIRE(result.HasBeenSuccessful());
        const auto* loaded = reinterpret_cast<XAssetInfo<clipMap_t>*>(result.GetAssetInfo())->Asset();

        // Internal pointers must point into the rebuilt arrays, not just hold equal values.
        const auto& info = loaded->info;
        REQUIRE(loaded->pInfo == &loaded->info);
        REQUIRE(info.brushes[0].sides == &info.brushsides[0]);
        REQUIRE(info.brushes[0].verts == &info.brushVerts[0]);
        REQUIRE(info.brushsides[1].plane == &info.planes[1]);
        REQUIRE(info.leafbrushNodes[1].data.leaf.brushes == &info.leafbrushes[0]);
        REQUIRE(info.leafbrushNodes[2].data.leaf.brushes != nullptr);
        REQUIRE((info.leafbrushNodes[2].data.leaf.brushes < info.leafbrushes
                 || info.leafbrushNodes[2].data.leaf.brushes >= info.leafbrushes + info.numLeafBrushes));
        REQUIRE(loaded->nodes[0].plane == &info.planes[1]);
        REQUIRE(loaded->box_brush == &info.brushes[0]);
        REQUIRE(loaded->cmodels[0].info == &loaded->info);
        REQUIRE(loaded->ropes != nullptr);
        REQUIRE(loaded->dynEntCount[2] == 3);
        REQUIRE(loaded->dynEntCount[3] == 1);
        REQUIRE(loaded->dynEntServerList[0] != nullptr); // runtime lists are allocated with the stored counts
        REQUIRE(loaded->dynEntPoseList[0] != nullptr);
        REQUIRE(loaded->dynEntDefList[0][1].xModel != nullptr);
        REQUIRE(loaded->dynEntDefList[0][0].destroyPieces == loaded->dynEntDefList[0][1].destroyPieces);
        REQUIRE(loadZone.m_script_strings[loaded->dynEntDefList[0][1].targetname] == "door1");
        REQUIRE(loaded->dynEntCollList[3] != nullptr);
        REQUIRE(loaded->dynEntCollList[0] != nullptr);
        REQUIRE(loaded->staticModelList[0].xmodel != nullptr);
        REQUIRE(loaded->constraints[0].target_bone1 == "tag_origin"s);

        const auto secondDump = DumpSource(*loaded, loadZone);
        REQUIRE(secondDump == firstDump);
    }

    TEST_CASE("ClipMap(T6): Loader rejects out of range indices", "[t6][clipmap][system]")
    {
        MemoryManager memory;
        Zone sourceZone("source", 0, GameId::T6, GamePlatform::PC);
        const auto deps = AddDependencies(sourceZone, memory);
        auto dump = DumpSource(*GivenClipMap(memory, deps, sourceZone.m_script_strings.AddOrGetScriptString("door1")), sourceZone);

        // Point the node at a plane that doesn't exist.
        const auto at = dump.find("\"nodes\": [\n\t\t[1,");
        REQUIRE(at != std::string::npos);
        dump.replace(dump.find("[1,", at), 3, "[9,");

        Zone loadZone("load", 0, GameId::T6, GamePlatform::PC);
        AddDependencies(loadZone, memory);
        AssetCreatorCollection creators(loadZone);
        IgnoredAssetLookup ignored;
        AssetCreationContext context(loadZone, &creators, &ignored);
        MockSearchPath searchPath;
        searchPath.AddFileData(MAP_NAME + ".clipmap.json"s, dump);

        const auto loader = clip_map::CreateLoaderT6(memory, searchPath, loadZone);
        REQUIRE(loader->CreateAsset(MAP_NAME, context).HasFailed());
    }
} // namespace
