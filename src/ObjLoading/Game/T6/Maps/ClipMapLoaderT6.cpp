#include "ClipMapLoaderT6.h"

#include "Asset/AssetRegistration.h"
#include "Game/T6/Maps/ClipMapSourceT6.h"
#include "Utils/Logging/Log.h"

#include <algorithm>
#include <format>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace T6;
using json = nlohmann::json;

namespace
{
    // Reads one asset; throws std::runtime_error with a readable message on bad input.
    template<typename AssetType> class ClipMapReader
    {
    public:
        ClipMapReader(MemoryManager& memory, Zone& zone, AssetCreationContext& context, AssetRegistration<AssetType>& registration)
            : m_memory(memory),
              m_zone(zone),
              m_context(context),
              m_registration(registration)
        {
        }

        clipMap_t* Read(const json& root)
        {
            if (root.at("_version").get<int>() != clip_map::CLIPMAP_SOURCE_VERSION)
                throw std::runtime_error("unsupported clipmap source version");

            m_clipMap = m_memory.Alloc<clipMap_t>();
            auto& cm = *m_clipMap;
            cm.name = m_memory.Dup(root.at("name").get<std::string>().c_str());
            cm.isInUse = root.at("isInUse").get<int>();

            ReadInfo(root.at("info"), cm.info);
            cm.pInfo = InfoRef(root.at("pInfo"));

            ReadStaticModels(root.at("staticModels"));
            ReadNodes(root.at("nodes"));

            const auto& leafs = root.at("leafs");
            cm.numLeafs = static_cast<unsigned>(leafs.size());
            cm.leafs = Alloc<cLeaf_s>(cm.numLeafs);
            for (auto i = 0u; i < cm.numLeafs; i++)
                ReadLeaf(leafs[i], cm.leafs[i]);

            const auto& verts = root.at("verts");
            cm.vertCount = static_cast<unsigned>(verts.size());
            cm.verts = Alloc<vec3_t>(cm.vertCount);
            for (auto i = 0u; i < cm.vertCount; i++)
                ReadVec3(verts[i], cm.verts[i]);

            const auto& tris = root.at("triIndices");
            cm.triCount = static_cast<int>(tris.size());
            cm.triIndices = cm.triCount ? m_memory.Alloc<uint16_t[3]>(cm.triCount) : nullptr;
            for (auto i = 0; i < cm.triCount; i++)
            {
                for (auto c = 0; c < 3; c++)
                {
                    cm.triIndices[i][c] = tris[i].at(c).get<uint16_t>();
                    if (cm.triIndices[i][c] >= cm.vertCount)
                        throw std::runtime_error(std::format("triangle {} uses vertex {} past the end", i, cm.triIndices[i][c]));
                }
            }
            cm.triEdgeIsWalkable = ReadHex(root.at("triEdgeIsWalkable"), static_cast<size_t>(((3 * cm.triCount + 31) / 32) * 4));

            const auto& partitions = root.at("partitions");
            cm.partitionCount = static_cast<int>(partitions.size());
            cm.partitions = Alloc<CollisionPartition>(cm.partitionCount);
            for (auto i = 0; i < cm.partitionCount; i++)
            {
                const auto& p = partitions[i];
                cm.partitions[i].triCount = static_cast<char>(p.at(0).get<int>());
                cm.partitions[i].firstTri = p.at(1).get<int>();
                cm.partitions[i].nuinds = p.at(2).get<int>();
                cm.partitions[i].fuind = p.at(3).get<int>();
            }

            const auto& trees = root.at("aabbTrees");
            cm.aabbTreeCount = static_cast<int>(trees.size());
            cm.aabbTrees = Alloc<CollisionAabbTree>(cm.aabbTreeCount);
            for (auto i = 0; i < cm.aabbTreeCount; i++)
            {
                const auto& t = trees[i];
                auto& tree = cm.aabbTrees[i];
                tree.origin = {t.at(0).get<float>(), t.at(1).get<float>(), t.at(2).get<float>()};
                tree.materialIndex = t.at(3).get<uint16_t>();
                tree.childCount = t.at(4).get<uint16_t>();
                tree.halfSize = {t.at(5).get<float>(), t.at(6).get<float>(), t.at(7).get<float>()};
                tree.u.firstChildIndex = t.at(8).get<int>();
            }

            const auto& cmodels = root.at("cmodels");
            cm.numSubModels = static_cast<unsigned>(cmodels.size());
            cm.cmodels = Alloc<cmodel_t>(cm.numSubModels);
            for (auto i = 0u; i < cm.numSubModels; i++)
                ReadCModel(cmodels[i], cm.cmodels[i]);

            cm.numClusters = root.at("numClusters").get<int>();
            cm.clusterBytes = root.at("clusterBytes").get<int>();
            cm.visibility = ReadHex(root.at("visibility"), static_cast<size_t>(std::max(cm.numClusters * cm.clusterBytes, 0)));
            cm.vised = root.at("vised").get<int>();

            if (const auto& mapEnts = root.at("mapEnts"); !mapEnts.is_null())
                cm.mapEnts = Dependency<AssetMapEnts>(mapEnts.get<std::string>());

            if (const auto& box = root.at("box_brush"); box.is_null())
                cm.box_brush = nullptr;
            else if (box.contains("index"))
                cm.box_brush = &cm.info.brushes[CheckedIndex(box.at("index"), cm.info.numBrushes, "box brush")];
            else
            {
                cm.box_brush = m_memory.Alloc<cbrush_array_t>();
                ReadBrush(box.at("brush"), *cm.box_brush, cm.info);
            }
            ReadCModel(root.at("box_model"), cm.box_model);

            const auto& constraints = root.at("constraints");
            cm.num_constraints = static_cast<int>(constraints.size());
            cm.constraints = Alloc<PhysConstraint>(cm.num_constraints);
            for (auto i = 0; i < cm.num_constraints; i++)
                ReadConstraint(constraints[i], cm.constraints[i]);

            // Dynamic entities. Definitions (lists 0 and 1) are rebuilt in full; the pose/client/server/coll lists are
            // runtime memory and are allocated empty wherever the source zone had them.
            cm.originalDynEntCount = root.at("originalDynEntCount").get<uint16_t>();
            const auto& dynEntCount = root.at("dynEntCount");
            for (auto i = 0; i < 4; i++)
                cm.dynEntCount[i] = dynEntCount.at(i).get<uint16_t>();

            std::vector<XModelPieces*> pieces;
            if (root.contains("dynEntPieces"))
            {
                for (const auto& p : root.at("dynEntPieces"))
                    pieces.push_back(ReadPieces(p));
            }

            if (root.contains("dynEntDefs"))
            {
                const auto& lists = root.at("dynEntDefs");
                for (auto list = 0; list < 2; list++)
                {
                    const auto& defs = lists.at(list);
                    if (defs.is_null())
                        continue;
                    if (defs.size() != cm.dynEntCount[list])
                        throw std::runtime_error(
                            std::format("dynamic entity list {} has {} definitions but a count of {}", list, defs.size(), cm.dynEntCount[list]));
                    cm.dynEntDefList[list] = m_memory.Alloc<DynEntityDef>(std::max<size_t>(cm.dynEntCount[list], 1));
                    for (auto i = 0u; i < cm.dynEntCount[list]; i++)
                        ReadDynEntDef(defs[i], cm.dynEntDefList[list][i], pieces);
                }
            }
            else if (cm.dynEntCount[0] || cm.dynEntCount[1])
                throw std::runtime_error("dynamic entity definitions are missing");

            const auto runtimeAllocated = [&root](const char* list, const int index, const uint16_t count)
            {
                if (root.contains("dynEntRuntimeLists"))
                    return root.at("dynEntRuntimeLists").at(list).at(index).get<bool>();
                return count > 0;
            };
            for (auto i = 0; i < 2; i++)
            {
                if (runtimeAllocated("pose", i, cm.dynEntCount[i]))
                    cm.dynEntPoseList[i] = m_memory.Alloc<DynEntityPose>(std::max<size_t>(cm.dynEntCount[i], 1));
                if (runtimeAllocated("client", i, cm.dynEntCount[i]))
                    cm.dynEntClientList[i] = m_memory.Alloc<DynEntityClient>(std::max<size_t>(cm.dynEntCount[i], 1));
                if (runtimeAllocated("server", i, cm.dynEntCount[2 + i]))
                    cm.dynEntServerList[i] = m_memory.Alloc<DynEntityServer>(std::max<size_t>(cm.dynEntCount[2 + i], 1));
            }
            for (auto i = 0; i < 4; i++)
            {
                if (runtimeAllocated("coll", i, cm.dynEntCount[i]))
                    cm.dynEntCollList[i] = m_memory.Alloc<DynEntityColl>(std::max<size_t>(cm.dynEntCount[i], 1));
            }

            // Ropes live in runtime memory; only their number is stored.
            cm.max_ropes = root.at("max_ropes").get<int>();
            cm.ropes = Alloc<rope_t>(cm.max_ropes);
            cm.checksum = root.at("checksum").get<unsigned>();

            return m_clipMap;
        }

    private:
        // One helper for every count type: size_t and unsigned are the same type on 32 bit builds.
        template<typename T, typename Count> T* Alloc(const Count count)
        {
            if constexpr (std::is_signed_v<Count>)
            {
                if (count <= 0)
                    return nullptr;
            }
            else if (count == 0)
                return nullptr;

            return m_memory.Alloc<T>(static_cast<size_t>(count));
        }

        static size_t CheckedIndex(const json& value, const size_t count, const char* what)
        {
            const auto index = value.get<int64_t>();
            if (index < 0 || static_cast<size_t>(index) >= count)
                throw std::runtime_error(std::format("{} index {} is out of range (count {})", what, index, count));
            return static_cast<size_t>(index);
        }

        template<typename T> T* PointerInto(const json& value, T* array, const size_t count, const size_t elementsUsed, const char* what)
        {
            const auto index = value.get<int64_t>();
            if (index < 0)
                return nullptr;
            if (static_cast<size_t>(index) + elementsUsed > count)
                throw std::runtime_error(std::format("{} range starting at {} is out of range (count {})", what, index, count));
            return &array[index];
        }

        template<typename AssetDef> typename AssetDef::Type* Dependency(const std::string& rawName)
        {
            // Tolerate OAT's ",name" reference marker from older dumps.
            const auto name = !rawName.empty() && rawName[0] == ',' ? rawName.substr(1) : rawName;
            auto* info = m_context.template LoadDependency<AssetDef>(name);
            if (!info)
                throw std::runtime_error(std::format("could not load dependency \"{}\"", name));
            m_registration.AddDependency(info);
            return info->Asset();
        }

        static void ReadVec3(const json& value, vec3_t& out)
        {
            out.x = value.at(0).get<float>();
            out.y = value.at(1).get<float>();
            out.z = value.at(2).get<float>();
        }

        char* ReadHex(const json& value, const size_t expectedSize)
        {
            const auto text = value.get<std::string>();
            if (text.size() != expectedSize * 2)
                throw std::runtime_error(std::format("hex data has {} bytes, expected {}", text.size() / 2, expectedSize));
            if (expectedSize == 0)
                return nullptr;
            auto* data = m_memory.Alloc<char>(expectedSize);
            for (auto i = 0u; i < expectedSize; i++)
                data[i] = static_cast<char>(std::stoi(text.substr(i * 2, 2), nullptr, 16));
            return data;
        }

        ClipInfo* InfoRef(const json& value)
        {
            if (value.is_null())
                return nullptr;
            if (value.get<std::string>() != "info")
                throw std::runtime_error("unsupported ClipInfo reference");
            return &m_clipMap->info;
        }

        static void ReadLeaf(const json& l, cLeaf_s& leaf)
        {
            leaf.firstCollAabbIndex = l.at(0).get<uint16_t>();
            leaf.collAabbCount = l.at(1).get<uint16_t>();
            leaf.brushContents = l.at(2).get<int>();
            leaf.terrainContents = l.at(3).get<int>();
            leaf.mins = {l.at(4).get<float>(), l.at(5).get<float>(), l.at(6).get<float>()};
            leaf.maxs = {l.at(7).get<float>(), l.at(8).get<float>(), l.at(9).get<float>()};
            leaf.leafBrushNode = l.at(10).get<int>();
            leaf.cluster = l.at(11).get<int16_t>();
        }

        void ReadCModel(const json& m, cmodel_t& model)
        {
            ReadVec3(m.at("mins"), model.mins);
            ReadVec3(m.at("maxs"), model.maxs);
            model.radius = m.at("radius").get<float>();
            model.info = InfoRef(m.at("info"));
            ReadLeaf(m.at("leaf"), model.leaf);
        }

        void ReadBrush(const json& b, cbrush_t& brush, ClipInfo& info)
        {
            ReadVec3(b.at("mins"), brush.mins);
            brush.contents = b.at("contents").get<int>();
            ReadVec3(b.at("maxs"), brush.maxs);
            brush.numsides = b.at("numsides").get<unsigned>();
            brush.sides = PointerInto(b.at("sides"), info.brushsides, info.numBrushSides, brush.numsides, "brush sides");
            const auto& axialC = b.at("axialC");
            const auto& axialS = b.at("axialS");
            for (auto side = 0; side < 2; side++)
            {
                for (auto axis = 0; axis < 3; axis++)
                {
                    brush.axial_cflags[side][axis] = axialC.at(side * 3 + axis).get<int>();
                    brush.axial_sflags[side][axis] = axialS.at(side * 3 + axis).get<int>();
                }
            }
            brush.numverts = b.at("numverts").get<unsigned>();
            if (b.contains("vertsInline"))
            {
                const auto& verts = b.at("vertsInline");
                if (verts.size() != brush.numverts)
                    throw std::runtime_error("inline brush verts count differs from numverts");
                brush.verts = Alloc<vec3_t>(brush.numverts);
                for (auto v = 0u; v < brush.numverts; v++)
                    ReadVec3(verts[v], brush.verts[v]);
            }
            else
                brush.verts = PointerInto(b.at("verts"), info.brushVerts, info.numBrushVerts, brush.numverts, "brush verts");
        }

        void ReadInfo(const json& j, ClipInfo& info)
        {
            const auto& planes = j.at("planes");
            info.planeCount = static_cast<int>(planes.size());
            info.planes = Alloc<cplane_s>(info.planeCount);
            for (auto i = 0; i < info.planeCount; i++)
            {
                const auto& p = planes[i];
                info.planes[i].normal = {p.at(0).get<float>(), p.at(1).get<float>(), p.at(2).get<float>()};
                info.planes[i].dist = p.at(3).get<float>();
                info.planes[i].type = static_cast<char>(p.at(4).get<int>());
                info.planes[i].signbits = static_cast<char>(p.at(5).get<int>());
            }

            const auto& materials = j.at("materials");
            info.numMaterials = static_cast<unsigned>(materials.size());
            info.materials = Alloc<ClipMaterial>(info.numMaterials);
            for (auto i = 0u; i < info.numMaterials; i++)
            {
                info.materials[i].name = m_memory.Dup(materials[i].at(0).get<std::string>().c_str());
                info.materials[i].surfaceFlags = materials[i].at(1).get<int>();
                info.materials[i].contentFlags = materials[i].at(2).get<int>();
            }

            const auto& sides = j.at("brushsides");
            info.numBrushSides = static_cast<unsigned>(sides.size());
            info.brushsides = Alloc<cbrushside_t>(info.numBrushSides);
            for (auto i = 0u; i < info.numBrushSides; i++)
            {
                info.brushsides[i].plane = PointerInto(sides[i].at(0), info.planes, static_cast<size_t>(info.planeCount), 1, "brush side plane");
                info.brushsides[i].cflags = sides[i].at(1).get<int>();
                info.brushsides[i].sflags = sides[i].at(2).get<int>();
            }

            const auto& leafBrushes = j.at("leafbrushes");
            info.numLeafBrushes = static_cast<unsigned>(leafBrushes.size());
            info.leafbrushes = Alloc<LeafBrush>(info.numLeafBrushes);
            for (auto i = 0u; i < info.numLeafBrushes; i++)
                info.leafbrushes[i] = leafBrushes[i].get<LeafBrush>();

            const auto& nodes = j.at("leafbrushNodes");
            info.leafbrushNodesCount = static_cast<unsigned>(nodes.size());
            info.leafbrushNodes = Alloc<cLeafBrushNode_s>(info.leafbrushNodesCount);
            for (auto i = 0u; i < info.leafbrushNodesCount; i++)
            {
                const auto& n = nodes[i];
                auto& node = info.leafbrushNodes[i];
                node.axis = static_cast<char>(n.at("axis").get<int>());
                node.leafBrushCount = n.at("count").get<int16_t>();
                node.contents = n.at("contents").get<int>();
                if (node.leafBrushCount > 0)
                {
                    if (n.contains("brushesInline"))
                    {
                        // A list stored on its own, not as a range of the shared leafbrushes array.
                        const auto& list = n.at("brushesInline");
                        if (list.size() != static_cast<size_t>(node.leafBrushCount))
                            throw std::runtime_error("inline leaf brush list size differs from its count");
                        node.data.leaf.brushes = m_memory.Alloc<LeafBrush>(list.size());
                        for (auto b = 0u; b < list.size(); b++)
                            node.data.leaf.brushes[b] = list[b].get<LeafBrush>();
                    }
                    else
                        node.data.leaf.brushes =
                            PointerInto(n.at("brushes"), info.leafbrushes, info.numLeafBrushes, static_cast<size_t>(node.leafBrushCount), "leaf brush list");
                }
                else
                {
                    node.data.children.dist = n.at("dist").get<float>();
                    node.data.children.range = n.at("range").get<float>();
                    node.data.children.childOffset[0] = n.at("child").at(0).get<uint16_t>();
                    node.data.children.childOffset[1] = n.at("child").at(1).get<uint16_t>();
                }
            }

            const auto& brushVerts = j.at("brushVerts");
            info.numBrushVerts = static_cast<unsigned>(brushVerts.size());
            info.brushVerts = Alloc<vec3_t>(info.numBrushVerts);
            for (auto i = 0u; i < info.numBrushVerts; i++)
                ReadVec3(brushVerts[i], info.brushVerts[i]);

            const auto& uinds = j.at("uinds");
            info.nuinds = static_cast<unsigned>(uinds.size());
            info.uinds = Alloc<uint16_t>(info.nuinds);
            for (auto i = 0u; i < info.nuinds; i++)
                info.uinds[i] = uinds[i].get<uint16_t>();

            const auto& brushes = j.at("brushes");
            info.numBrushes = static_cast<uint16_t>(brushes.size());
            if (brushes.size() > 0xFFFF)
                throw std::runtime_error("more than 65535 brushes");
            info.brushes = Alloc<cbrush_array_t>(static_cast<size_t>(info.numBrushes));
            for (auto i = 0u; i < info.numBrushes; i++)
                ReadBrush(brushes[i], info.brushes[i], info);

            if (const auto& bounds = j.at("brushBounds"); !bounds.is_null())
            {
                if (bounds.size() != info.numBrushes)
                    throw std::runtime_error("brushBounds count differs from brush count");
                info.brushBounds = Alloc<BoundsArray>(static_cast<size_t>(info.numBrushes));
                for (auto i = 0u; i < info.numBrushes; i++)
                {
                    const auto& b = bounds[i];
                    info.brushBounds[i].midPoint = {b.at(0).get<float>(), b.at(1).get<float>(), b.at(2).get<float>()};
                    info.brushBounds[i].halfSize = {b.at(3).get<float>(), b.at(4).get<float>(), b.at(5).get<float>()};
                }
            }

            if (const auto& contents = j.at("brushContents"); !contents.is_null())
            {
                if (contents.size() != info.numBrushes)
                    throw std::runtime_error("brushContents count differs from brush count");
                info.brushContents = Alloc<int>(static_cast<size_t>(info.numBrushes));
                for (auto i = 0u; i < info.numBrushes; i++)
                    info.brushContents[i] = contents[i].get<int>();
            }
        }

        void ReadStaticModels(const json& models)
        {
            auto& cm = *m_clipMap;
            cm.numStaticModels = static_cast<unsigned>(models.size());
            cm.staticModelList = Alloc<cStaticModel_s>(cm.numStaticModels);
            for (auto i = 0u; i < cm.numStaticModels; i++)
            {
                const auto& m = models[i];
                auto& model = cm.staticModelList[i];
                model.writable.nextModelInWorldSector = m.at("writable").get<uint16_t>();
                if (const auto& xmodel = m.at("xmodel"); !xmodel.is_null())
                    model.xmodel = Dependency<AssetXModel>(xmodel.get<std::string>());
                model.contents = m.at("contents").get<int>();
                ReadVec3(m.at("origin"), model.origin);
                const auto& axis = m.at("invScaledAxis");
                for (auto row = 0; row < 3; row++)
                    model.invScaledAxis[row] = {axis.at(row * 3).get<float>(), axis.at(row * 3 + 1).get<float>(), axis.at(row * 3 + 2).get<float>()};
                ReadVec3(m.at("absmin"), model.absmin);
                ReadVec3(m.at("absmax"), model.absmax);
            }
        }

        void ReadNodes(const json& nodes)
        {
            auto& cm = *m_clipMap;
            cm.numNodes = static_cast<unsigned>(nodes.size());
            cm.nodes = Alloc<cNode_t>(cm.numNodes);
            for (auto i = 0u; i < cm.numNodes; i++)
            {
                cm.nodes[i].plane = PointerInto(nodes[i].at(0), cm.info.planes, static_cast<size_t>(cm.info.planeCount), 1, "node plane");
                cm.nodes[i].children[0] = nodes[i].at(1).get<int16_t>();
                cm.nodes[i].children[1] = nodes[i].at(2).get<int16_t>();
            }
        }

        template<typename AssetDef> typename AssetDef::Type* OptionalDependency(const json& value)
        {
            return value.is_null() ? nullptr : Dependency<AssetDef>(value.get<std::string>());
        }

        uint16_t ScriptString(const json& value)
        {
            if (value.is_null())
                return 0;
            const auto index = m_zone.m_script_strings.AddOrGetScriptString(value.get<std::string>());
            m_registration.AddScriptString(index);
            return static_cast<uint16_t>(index);
        }

        XModelPieces* ReadPieces(const json& p)
        {
            auto* pieces = m_memory.Alloc<XModelPieces>();
            pieces->name = OptionalString(p.at("name"));
            const auto& list = p.at("pieces");
            pieces->numpieces = static_cast<int>(list.size());
            pieces->pieces = Alloc<XModelPiece>(pieces->numpieces);
            for (auto i = 0; i < pieces->numpieces; i++)
            {
                pieces->pieces[i].model = OptionalDependency<AssetXModel>(list[i].at("model"));
                ReadVec3(list[i].at("offset"), pieces->pieces[i].offset);
            }
            return pieces;
        }

        void ReadDynEntDef(const json& j, DynEntityDef& def, const std::vector<XModelPieces*>& pieces)
        {
            def.type = static_cast<DynEntityType>(j.at("type").get<int>());
            for (auto i = 0; i < 4; i++)
                def.pose.quat.v[i] = j.at("quat").at(i).get<float>();
            ReadVec3(j.at("origin"), def.pose.origin);
            def.xModel = OptionalDependency<AssetXModel>(j.at("xModel"));
            def.destroyedxModel = OptionalDependency<AssetXModel>(j.at("destroyedxModel"));
            def.brushModel = j.at("brushModel").get<uint16_t>();
            def.physicsBrushModel = j.at("physicsBrushModel").get<uint16_t>();
            def.destroyFx = OptionalDependency<AssetFx>(j.at("destroyFx"));
            def.destroySound = j.at("destroySound").get<unsigned>();
            const auto piecesIndex = j.at("destroyPieces").get<int64_t>();
            if (piecesIndex >= static_cast<int64_t>(pieces.size()))
                throw std::runtime_error(std::format("destroy pieces index {} is out of range", piecesIndex));
            def.destroyPieces = piecesIndex < 0 ? nullptr : pieces[piecesIndex];
            def.physPreset = OptionalDependency<AssetPhysPreset>(j.at("physPreset"));
            for (auto i = 0; i < 4; i++)
                def.physConstraints[i] = j.at("physConstraints").at(i).get<int16_t>();
            def.health = j.at("health").get<int>();
            def.flags = j.at("flags").get<int>();
            def.contents = j.at("contents").get<int>();
            def.targetname = ScriptString(j.at("targetname"));
            def.target = ScriptString(j.at("target"));
        }

        const char* OptionalString(const json& value)
        {
            return value.is_null() ? nullptr : m_memory.Dup(value.get<std::string>().c_str());
        }

        void ReadConstraint(const json& c, PhysConstraint& constraint)
        {
            constraint.targetname = c.at("targetname").get<uint16_t>();
            constraint.type = static_cast<ConstraintType>(c.at("type").get<int>());
            constraint.attach_point_type1 = static_cast<AttachPointType>(c.at("attach_point_type1").get<int>());
            constraint.target_index1 = c.at("target_index1").get<int>();
            constraint.target_ent1 = c.at("target_ent1").get<uint16_t>();
            constraint.target_bone1 = OptionalString(c.at("target_bone1"));
            constraint.attach_point_type2 = static_cast<AttachPointType>(c.at("attach_point_type2").get<int>());
            constraint.target_index2 = c.at("target_index2").get<int>();
            constraint.target_ent2 = c.at("target_ent2").get<uint16_t>();
            constraint.target_bone2 = OptionalString(c.at("target_bone2"));
            ReadVec3(c.at("offset"), constraint.offset);
            ReadVec3(c.at("pos"), constraint.pos);
            ReadVec3(c.at("pos2"), constraint.pos2);
            ReadVec3(c.at("dir"), constraint.dir);
            constraint.flags = c.at("flags").get<int>();
            constraint.timeout = c.at("timeout").get<int>();
            constraint.min_health = c.at("min_health").get<int>();
            constraint.max_health = c.at("max_health").get<int>();
            constraint.distance = c.at("distance").get<float>();
            constraint.damp = c.at("damp").get<float>();
            constraint.power = c.at("power").get<float>();
            ReadVec3(c.at("scale"), constraint.scale);
            constraint.spin_scale = c.at("spin_scale").get<float>();
            constraint.minAngle = c.at("minAngle").get<float>();
            constraint.maxAngle = c.at("maxAngle").get<float>();
            if (const auto& material = c.at("material"); !material.is_null())
                constraint.material = Dependency<AssetMaterial>(material.get<std::string>());
            constraint.constraintHandle = c.at("constraintHandle").get<int>();
            constraint.rope_index = c.at("rope_index").get<int>();
            for (auto i = 0; i < 4; i++)
                constraint.centity_num[i] = c.at("centity_num").at(i).get<int>();
        }

        MemoryManager& m_memory;
        Zone& m_zone;
        AssetCreationContext& m_context;
        AssetRegistration<AssetType>& m_registration;
        clipMap_t* m_clipMap = nullptr;
    };

    template<typename AssetType> class ClipMapLoader final : public AssetCreator<AssetType>
    {
    public:
        ClipMapLoader(MemoryManager& memory, ISearchPath& searchPath, Zone& zone)
            : m_memory(memory),
              m_search_path(searchPath),
              m_zone(zone)
        {
        }

        AssetCreationResult CreateAsset(const std::string& assetName, AssetCreationContext& context) override
        {
            const auto fileName = clip_map::GetSourceFileNameForAssetNameT6(assetName);
            const auto file = m_search_path.Open(fileName);
            if (!file.IsOpen())
                return AssetCreationResult::NoAction();

            AssetRegistration<AssetType> registration(assetName);
            try
            {
                const auto root = json::parse(*file.m_stream);
                ClipMapReader<AssetType> reader(m_memory, m_zone, context, registration);
                registration.SetAsset(reader.Read(root));
            }
            catch (const std::exception& e)
            {
                con::error("clipMap \"{}\": could not read \"{}\": {}", assetName, fileName, e.what());
                return AssetCreationResult::Failure();
            }

            return AssetCreationResult::Success(context.AddAsset(std::move(registration)));
        }

    private:
        MemoryManager& m_memory;
        ISearchPath& m_search_path;
        Zone& m_zone;
    };
} // namespace

namespace clip_map
{
    std::unique_ptr<AssetCreator<AssetClipMap>> CreateLoaderT6(MemoryManager& memory, ISearchPath& searchPath, Zone& zone)
    {
        return std::make_unique<ClipMapLoader<AssetClipMap>>(memory, searchPath, zone);
    }

    std::unique_ptr<AssetCreator<AssetClipMapPvs>> CreatePvsLoaderT6(MemoryManager& memory, ISearchPath& searchPath, Zone& zone)
    {
        return std::make_unique<ClipMapLoader<AssetClipMapPvs>>(memory, searchPath, zone);
    }
} // namespace clip_map
