#include "ClipMapSourceWriterT6.h"

#include "Game/T6/Maps/ClipMapSourceT6.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

using namespace T6;
using ordered_json = nlohmann::ordered_json;

namespace
{
    template<typename T> int64_t IndexOrThrow(const T* element, const T* array, const size_t count, const char* what)
    {
        if (element == nullptr)
            return -1;
        if (array == nullptr || element < array || element >= array + count)
            throw std::runtime_error(std::format("{} points outside its array", what));
        return element - array;
    }

    // Index of element in either array, or -1 when it is in neither (the caller then stores the data inline).
    template<typename T> int64_t FindInEither(const T* element, const T* array, const size_t count, const T* otherArray, const size_t otherCount)
    {
        if (array && element >= array && element < array + count)
            return element - array;
        if (otherArray && element >= otherArray && element < otherArray + otherCount)
            return element - otherArray;
        return -1;
    }

    // When a zone is written, pInfo gets its own copy of the ClipInfo and some arrays (brushVerts, uinds)
    // are duplicated, so a pointer may point into either copy. Both copies hold the same data.
    template<typename T>
    int64_t IndexInEither(const T* element, const T* array, const size_t count, const T* otherArray, const size_t otherCount, const char* what)
    {
        if (element == nullptr)
            return -1;
        if (array && element >= array && element < array + count)
            return element - array;
        if (otherArray && element >= otherArray && element < otherArray + otherCount)
            return element - otherArray;

        // Relative positions in elements help tell a different array from an off-by-some pointer.
        const auto relative = [element](const T* base) -> std::string
        {
            if (!base)
                return "null";
            return std::to_string((reinterpret_cast<intptr_t>(element) - reinterpret_cast<intptr_t>(base)) / static_cast<intptr_t>(sizeof(T)));
        };
        throw std::runtime_error(std::format("{} points outside its array (at element {} of {} in the inline ClipInfo, {} of {} in pInfo)",
                                             what,
                                             relative(array),
                                             count,
                                             relative(otherArray),
                                             otherCount));
    }

    void Push3(ordered_json& out, const vec3_t& v)
    {
        out.push_back(v.x);
        out.push_back(v.y);
        out.push_back(v.z);
    }

    ordered_json Vec3(const vec3_t& v)
    {
        return {v.x, v.y, v.z};
    }

    std::string HexBytes(const void* data, const size_t size)
    {
        std::string out;
        out.reserve(size * 2);
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (auto i = 0u; i < size && bytes; i++)
            out += std::format("{:02x}", bytes[i]);
        return out;
    }

    ordered_json Leaf(const cLeaf_s& leaf)
    {
        auto out = ordered_json::array({leaf.firstCollAabbIndex, leaf.collAabbCount, leaf.brushContents, leaf.terrainContents});
        Push3(out, leaf.mins);
        Push3(out, leaf.maxs);
        out.push_back(leaf.leafBrushNode);
        out.push_back(leaf.cluster);
        return out;
    }

    ordered_json Brush(const cbrush_t& brush, const ClipInfo& info, const ClipInfo& other)
    {
        auto axialC = ordered_json::array();
        auto axialS = ordered_json::array();
        for (auto side = 0; side < 2; side++)
        {
            for (auto axis = 0; axis < 3; axis++)
            {
                axialC.push_back(brush.axial_cflags[side][axis]);
                axialS.push_back(brush.axial_sflags[side][axis]);
            }
        }

        ordered_json out = {
            {"mins", Vec3(brush.mins)},
            {"contents", brush.contents},
            {"maxs", Vec3(brush.maxs)},
            {"numsides", brush.numsides},
            {"sides", IndexInEither<cbrushside_t>(brush.sides, info.brushsides, info.numBrushSides, other.brushsides, other.numBrushSides, "brush sides")},
            {"axialC", axialC},
            {"axialS", axialS},
            {"numverts", brush.numverts},
        };

        // Some brushes keep their corners in their own small array instead of the shared one: store those inline.
        const auto vertsIndex = FindInEither<vec3_t>(brush.verts, info.brushVerts, info.numBrushVerts, other.brushVerts, other.numBrushVerts);
        if (brush.verts == nullptr || vertsIndex >= 0)
            out["verts"] = brush.verts ? vertsIndex : -1;
        else
        {
            auto verts = ordered_json::array();
            for (auto v = 0u; v < brush.numverts; v++)
                verts.push_back(Vec3(brush.verts[v]));
            out["vertsInline"] = verts;
        }
        return out;
    }

    ordered_json InfoRef(const ClipInfo* ref, const clipMap_t& clipMap)
    {
        if (ref == nullptr)
            return nullptr;
        if (ref == &clipMap.info || ref == clipMap.pInfo)
            return "info";
        throw std::runtime_error("a ClipInfo pointer that is not the map's own ClipInfo is not supported yet");
    }

    ordered_json CModel(const cmodel_t& model, const clipMap_t& clipMap)
    {
        return {
            {"mins", Vec3(model.mins)},
            {"maxs", Vec3(model.maxs)},
            {"radius", model.radius},
            {"info", InfoRef(model.info, clipMap)},
            {"leaf", Leaf(model.leaf)},
        };
    }

    ordered_json DumpInfo(const ClipInfo& info, const ClipInfo& other)
    {
        ordered_json out;

        auto planes = ordered_json::array();
        for (auto i = 0; i < info.planeCount; i++)
        {
            const auto& p = info.planes[i];
            planes.push_back({p.normal.x, p.normal.y, p.normal.z, p.dist, static_cast<int>(p.type), static_cast<int>(p.signbits)});
        }
        out["planes"] = planes;

        auto materials = ordered_json::array();
        for (auto i = 0u; i < info.numMaterials; i++)
        {
            const auto& m = info.materials[i];
            materials.push_back({m.name ? m.name : "", m.surfaceFlags, m.contentFlags});
        }
        out["materials"] = materials;

        auto sides = ordered_json::array();
        for (auto i = 0u; i < info.numBrushSides; i++)
        {
            const auto& s = info.brushsides[i];
            sides.push_back(
                {IndexInEither<cplane_s>(s.plane, info.planes, info.planeCount, other.planes, other.planeCount, "brush side plane"), s.cflags, s.sflags});
        }
        out["brushsides"] = sides;

        auto nodes = ordered_json::array();
        for (auto i = 0u; i < info.leafbrushNodesCount; i++)
        {
            const auto& n = info.leafbrushNodes[i];
            ordered_json node = {
                {"axis",     static_cast<int>(n.axis)},
                {"count",    n.leafBrushCount        },
                {"contents", n.contents              },
            };
            if (n.leafBrushCount > 0)
            {
                // Lists are usually ranges of the shared leafbrushes array, but some are stored on their own.
                const auto index = FindInEither<LeafBrush>(n.data.leaf.brushes, info.leafbrushes, info.numLeafBrushes, other.leafbrushes, other.numLeafBrushes);
                if (index >= 0)
                    node["brushes"] = index;
                else
                {
                    auto brushes = ordered_json::array();
                    for (auto b = 0; b < n.leafBrushCount; b++)
                        brushes.push_back(n.data.leaf.brushes[b]);
                    node["brushesInline"] = brushes;
                }
            }
            else
            {
                node["dist"] = n.data.children.dist;
                node["range"] = n.data.children.range;
                node["child"] = {n.data.children.childOffset[0], n.data.children.childOffset[1]};
            }
            nodes.push_back(std::move(node));
        }
        out["leafbrushNodes"] = nodes;

        auto leafBrushes = ordered_json::array();
        for (auto i = 0u; i < info.numLeafBrushes; i++)
            leafBrushes.push_back(info.leafbrushes[i]);
        out["leafbrushes"] = leafBrushes;

        auto brushVerts = ordered_json::array();
        for (auto i = 0u; i < info.numBrushVerts; i++)
            brushVerts.push_back(Vec3(info.brushVerts[i]));
        out["brushVerts"] = brushVerts;

        auto uinds = ordered_json::array();
        for (auto i = 0u; i < info.nuinds; i++)
            uinds.push_back(info.uinds[i]);
        out["uinds"] = uinds;

        auto brushes = ordered_json::array();
        for (auto i = 0u; i < info.numBrushes; i++)
            brushes.push_back(Brush(info.brushes[i], info, other));
        out["brushes"] = brushes;

        if (info.brushBounds)
        {
            auto bounds = ordered_json::array();
            for (auto i = 0u; i < info.numBrushes; i++)
            {
                auto b = ordered_json::array();
                Push3(b, info.brushBounds[i].midPoint);
                Push3(b, info.brushBounds[i].halfSize);
                bounds.push_back(std::move(b));
            }
            out["brushBounds"] = bounds;
        }
        else
            out["brushBounds"] = nullptr;

        if (info.brushContents)
        {
            auto contents = ordered_json::array();
            for (auto i = 0u; i < info.numBrushes; i++)
                contents.push_back(info.brushContents[i]);
            out["brushContents"] = contents;
        }
        else
            out["brushContents"] = nullptr;

        return out;
    }

    template<typename T> ordered_json NameOf(const T* asset)
    {
        return asset && asset->name ? ordered_json(asset->name) : ordered_json();
    }

    ordered_json ScriptString(const uint16_t value, const ZoneScriptStrings* scriptStrings)
    {
        if (value == 0 && (!scriptStrings || scriptStrings->Count() == 0 || (*scriptStrings)[0].empty()))
            return nullptr;
        if (!scriptStrings || value >= scriptStrings->Count())
            throw std::runtime_error(std::format("script string {} is not in the zone's script string list", value));
        return (*scriptStrings)[value];
    }

    // Destroy piece lists can be shared between definitions, so they are stored once in a table.
    int64_t PiecesIndex(const XModelPieces* pieces, std::vector<const XModelPieces*>& table)
    {
        if (!pieces)
            return -1;
        for (auto i = 0u; i < table.size(); i++)
        {
            if (table[i] == pieces)
                return i;
        }
        table.push_back(pieces);
        return static_cast<int64_t>(table.size() - 1);
    }

    ordered_json DumpDynEntDef(const DynEntityDef& d, const ZoneScriptStrings* scriptStrings, std::vector<const XModelPieces*>& piecesTable)
    {
        const auto& q = d.pose.quat;
        return {
            {"type", static_cast<int>(d.type)},
            {"quat", {q.v[0], q.v[1], q.v[2], q.v[3]}},
            {"origin", Vec3(d.pose.origin)},
            {"xModel", NameOf(d.xModel)},
            {"destroyedxModel", NameOf(d.destroyedxModel)},
            {"brushModel", d.brushModel},
            {"physicsBrushModel", d.physicsBrushModel},
            {"destroyFx", NameOf(d.destroyFx)},
            {"destroySound", d.destroySound},
            {"destroyPieces", PiecesIndex(d.destroyPieces, piecesTable)},
            {"physPreset", NameOf(d.physPreset)},
            {"physConstraints", {d.physConstraints[0], d.physConstraints[1], d.physConstraints[2], d.physConstraints[3]}},
            {"health", d.health},
            {"flags", d.flags},
            {"contents", d.contents},
            {"targetname", ScriptString(d.targetname, scriptStrings)},
            {"target", ScriptString(d.target, scriptStrings)},
        };
    }

    ordered_json DumpConstraint(const PhysConstraint& c)
    {
        auto centities = ordered_json::array();
        for (const auto e : c.centity_num)
            centities.push_back(e);

        return {
            {"targetname",         c.targetname                                                                              },
            {"type",               static_cast<int>(c.type)                                                                  },
            {"attach_point_type1", static_cast<int>(c.attach_point_type1)                                                    },
            {"target_index1",      c.target_index1                                                                           },
            {"target_ent1",        c.target_ent1                                                                             },
            {"target_bone1",       c.target_bone1 ? ordered_json(c.target_bone1) : ordered_json()                            },
            {"attach_point_type2", static_cast<int>(c.attach_point_type2)                                                    },
            {"target_index2",      c.target_index2                                                                           },
            {"target_ent2",        c.target_ent2                                                                             },
            {"target_bone2",       c.target_bone2 ? ordered_json(c.target_bone2) : ordered_json()                            },
            {"offset",             Vec3(c.offset)                                                                            },
            {"pos",                Vec3(c.pos)                                                                               },
            {"pos2",               Vec3(c.pos2)                                                                              },
            {"dir",                Vec3(c.dir)                                                                               },
            {"flags",              c.flags                                                                                   },
            {"timeout",            c.timeout                                                                                 },
            {"min_health",         c.min_health                                                                              },
            {"max_health",         c.max_health                                                                              },
            {"distance",           c.distance                                                                                },
            {"damp",               c.damp                                                                                    },
            {"power",              c.power                                                                                   },
            {"scale",              Vec3(c.scale)                                                                             },
            {"spin_scale",         c.spin_scale                                                                              },
            {"minAngle",           c.minAngle                                                                                },
            {"maxAngle",           c.maxAngle                                                                                },
            {"material",           c.material && c.material->info.name ? ordered_json(c.material->info.name) : ordered_json()},
            {"constraintHandle",   c.constraintHandle                                                                        },
            {"rope_index",         c.rope_index                                                                              },
            {"centity_num",        centities                                                                                 },
        };
    }

    // One array element per line keeps big arrays diffable without blowing up the file size.
    void WriteValue(std::ostream& stream, const ordered_json& value, const int depth)
    {
        const std::string indent(depth, '\t');
        if (value.is_object() && depth < 2)
        {
            stream << "{\n";
            auto first = true;
            for (const auto& [key, element] : value.items())
            {
                if (!first)
                    stream << ",\n";
                first = false;
                stream << indent << '\t' << ordered_json(key).dump() << ": ";
                WriteValue(stream, element, depth + 1);
            }
            stream << '\n' << indent << '}';
        }
        else if (value.is_array() && !value.empty() && (value[0].is_array() || value[0].is_object()))
        {
            stream << "[\n";
            for (auto i = 0u; i < value.size(); i++)
                stream << indent << '\t' << value[i].dump() << (i + 1 < value.size() ? ",\n" : "\n");
            stream << indent << ']';
        }
        else
            stream << value.dump();
    }
} // namespace

namespace clip_map
{
    void WriteClipMapSourceT6(std::ostream& stream, const clipMap_t& clipMap, const ZoneScriptStrings* scriptStrings)
    {

        // The inline ClipInfo is canonical; pInfo normally points at it or at a copy of it.
        const auto useInline = clipMap.info.numBrushes > 0 || clipMap.info.planeCount > 0 || !clipMap.pInfo;
        const auto& info = useInline ? clipMap.info : *clipMap.pInfo;
        const auto& other = clipMap.pInfo ? *clipMap.pInfo : clipMap.info;

        ordered_json root;
        root["_version"] = CLIPMAP_SOURCE_VERSION;
        root["_comment"] = "Lossless T6 clipMap source written by the bo2zm OAT fork. Pointers are array indices (-1 = null).";
        root["name"] = clipMap.name ? clipMap.name : "";
        root["isInUse"] = clipMap.isInUse;
        root["pInfo"] = InfoRef(clipMap.pInfo, clipMap);
        root["info"] = DumpInfo(info, other);

        auto staticModels = ordered_json::array();
        for (auto i = 0u; i < clipMap.numStaticModels; i++)
        {
            const auto& m = clipMap.staticModelList[i];
            auto axis = ordered_json::array();
            for (const auto& row : m.invScaledAxis)
                Push3(axis, row);
            staticModels.push_back({
                {"writable",      m.writable.nextModelInWorldSector                                         },
                {"xmodel",        m.xmodel && m.xmodel->name ? ordered_json(m.xmodel->name) : ordered_json()},
                {"contents",      m.contents                                                                },
                {"origin",        Vec3(m.origin)                                                            },
                {"invScaledAxis", axis                                                                      },
                {"absmin",        Vec3(m.absmin)                                                            },
                {"absmax",        Vec3(m.absmax)                                                            },
            });
        }
        root["staticModels"] = staticModels;

        auto nodes = ordered_json::array();
        for (auto i = 0u; i < clipMap.numNodes; i++)
        {
            const auto& n = clipMap.nodes[i];
            nodes.push_back(
                {IndexInEither<cplane_s>(n.plane, info.planes, info.planeCount, other.planes, other.planeCount, "node plane"), n.children[0], n.children[1]});
        }
        root["nodes"] = nodes;

        auto leafs = ordered_json::array();
        for (auto i = 0u; i < clipMap.numLeafs; i++)
            leafs.push_back(Leaf(clipMap.leafs[i]));
        root["leafs"] = leafs;

        auto verts = ordered_json::array();
        for (auto i = 0u; i < clipMap.vertCount; i++)
            verts.push_back(Vec3(clipMap.verts[i]));
        root["verts"] = verts;

        auto tris = ordered_json::array();
        for (auto i = 0; i < clipMap.triCount; i++)
            tris.push_back({clipMap.triIndices[i][0], clipMap.triIndices[i][1], clipMap.triIndices[i][2]});
        root["triIndices"] = tris;
        root["triEdgeIsWalkable"] = HexBytes(clipMap.triEdgeIsWalkable, ((3 * clipMap.triCount + 31) / 32) * 4);

        auto partitions = ordered_json::array();
        for (auto i = 0; i < clipMap.partitionCount; i++)
        {
            const auto& p = clipMap.partitions[i];
            partitions.push_back({static_cast<int>(p.triCount), p.firstTri, p.nuinds, p.fuind});
        }
        root["partitions"] = partitions;

        auto trees = ordered_json::array();
        for (auto i = 0; i < clipMap.aabbTreeCount; i++)
        {
            const auto& t = clipMap.aabbTrees[i];
            trees.push_back({t.origin.x, t.origin.y, t.origin.z, t.materialIndex, t.childCount, t.halfSize.x, t.halfSize.y, t.halfSize.z, t.u.firstChildIndex});
        }
        root["aabbTrees"] = trees;

        auto cmodels = ordered_json::array();
        for (auto i = 0u; i < clipMap.numSubModels; i++)
            cmodels.push_back(CModel(clipMap.cmodels[i], clipMap));
        root["cmodels"] = cmodels;

        root["numClusters"] = clipMap.numClusters;
        root["clusterBytes"] = clipMap.clusterBytes;
        root["visibility"] = HexBytes(clipMap.visibility, static_cast<size_t>(std::max(clipMap.numClusters * clipMap.clusterBytes, 0)));
        root["vised"] = clipMap.vised;
        root["mapEnts"] = clipMap.mapEnts && clipMap.mapEnts->name ? ordered_json(clipMap.mapEnts->name) : ordered_json();

        if (clipMap.box_brush == nullptr)
            root["box_brush"] = nullptr;
        else if (clipMap.box_brush >= info.brushes && clipMap.box_brush < info.brushes + info.numBrushes)
            root["box_brush"] = {
                {"index", clipMap.box_brush - info.brushes}
            };
        else
            root["box_brush"] = {
                {"brush", Brush(*clipMap.box_brush, info, other)}
            };
        root["box_model"] = CModel(clipMap.box_model, clipMap);

        auto constraints = ordered_json::array();
        for (auto i = 0; i < clipMap.num_constraints; i++)
            constraints.push_back(DumpConstraint(clipMap.constraints[i]));
        root["constraints"] = constraints;
        root["originalDynEntCount"] = clipMap.originalDynEntCount;
        root["dynEntCount"] = {clipMap.dynEntCount[0], clipMap.dynEntCount[1], clipMap.dynEntCount[2], clipMap.dynEntCount[3]};
        // Definitions (lists 0 and 1) are stored in full; the pose/client/server/coll lists are runtime memory, so only
        // whether they were allocated is recorded.
        std::vector<const XModelPieces*> piecesTable;
        auto defLists = ordered_json::array();
        for (auto list = 0; list < 2; list++)
        {
            if (!clipMap.dynEntDefList[list])
            {
                defLists.push_back(nullptr);
                continue;
            }
            auto defs = ordered_json::array();
            for (auto i = 0u; i < clipMap.dynEntCount[list]; i++)
                defs.push_back(DumpDynEntDef(clipMap.dynEntDefList[list][i], scriptStrings, piecesTable));
            defLists.push_back(std::move(defs));
        }
        root["dynEntDefs"] = defLists;

        auto pieces = ordered_json::array();
        for (const auto* p : piecesTable)
        {
            auto list = ordered_json::array();
            for (auto i = 0; i < p->numpieces; i++)
                list.push_back({
                    {"model",  NameOf(p->pieces[i].model)},
                    {"offset", Vec3(p->pieces[i].offset) }
                });
            pieces.push_back({
                {"name",   p->name ? ordered_json(p->name) : ordered_json()},
                {"pieces", list                                            }
            });
        }
        root["dynEntPieces"] = pieces;

        root["dynEntRuntimeLists"] = {
            {"pose",   {clipMap.dynEntPoseList[0] != nullptr, clipMap.dynEntPoseList[1] != nullptr}    },
            {"client", {clipMap.dynEntClientList[0] != nullptr, clipMap.dynEntClientList[1] != nullptr}},
            {"server", {clipMap.dynEntServerList[0] != nullptr, clipMap.dynEntServerList[1] != nullptr}},
            {"coll",
             {clipMap.dynEntCollList[0] != nullptr,
              clipMap.dynEntCollList[1] != nullptr,
              clipMap.dynEntCollList[2] != nullptr,
              clipMap.dynEntCollList[3] != nullptr}                                                    },
        };
        root["max_ropes"] = clipMap.max_ropes;
        root["checksum"] = clipMap.checksum;

        WriteValue(stream, root, 0);
        stream << '\n';
    }
} // namespace clip_map
