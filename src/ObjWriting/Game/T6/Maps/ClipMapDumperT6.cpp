#include "ClipMapDumperT6.h"

#include "ClipMapSourceWriterT6.h"
#include "Game/T6/Maps/ClipMapSourceT6.h"
#include "Maps/WorldGlb.h"
#include "Utils/Logging/Log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <unordered_map>

using namespace T6;
using ordered_json = nlohmann::ordered_json;

namespace
{
    // Distance (in game units) within which a vertex counts as lying on a plane.
    constexpr float PLANE_EPSILON = 0.1f;

    struct Plane
    {
        float normal[3];
        float dist;
    };

    float Dot(const float* a, const float* b)
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    void Cross(const float* a, const float* b, float* out)
    {
        out[0] = a[1] * b[2] - a[2] * b[1];
        out[1] = a[2] * b[0] - a[0] * b[2];
        out[2] = a[0] * b[1] - a[1] * b[0];
    }

    void Normalize(float* v)
    {
        const auto len = std::sqrt(Dot(v, v));
        if (len > 0.f)
        {
            v[0] /= len;
            v[1] /= len;
            v[2] /= len;
        }
    }

    ordered_json Vec3(const vec3_t& v)
    {
        return {v.x, v.y, v.z};
    }

    ordered_json Vec3(const float* v)
    {
        return {v[0], v[1], v[2]};
    }

    // Index of an element in an array, or -1 if the pointer does not point into it.
    template<typename T> int64_t IndexIn(const T* element, const T* array, const size_t count)
    {
        if (element == nullptr || array == nullptr || element < array || element >= array + count)
            return -1;
        return element - array;
    }

    const ClipInfo& GetClipInfo(const clipMap_t& clipMap)
    {
        return clipMap.pInfo ? *clipMap.pInfo : clipMap.info;
    }

    // All planes bounding a brush. The six axial planes are not stored as sides, they come from the bounds.
    // Assumption: axial index 0 is the min side, 1 the max side (as in earlier CoD engines).
    std::vector<Plane> GetBrushPlanes(const cbrush_t& brush)
    {
        std::vector<Plane> planes;
        for (auto axis = 0u; axis < 3; axis++)
        {
            Plane minPlane{
                {0, 0, 0},
                -brush.mins.v[axis]
            };
            minPlane.normal[axis] = -1.f;
            planes.emplace_back(minPlane);

            Plane maxPlane{
                {0, 0, 0},
                brush.maxs.v[axis]
            };
            maxPlane.normal[axis] = 1.f;
            planes.emplace_back(maxPlane);
        }

        for (auto i = 0u; i < brush.numsides; i++)
        {
            const auto* plane = brush.sides ? brush.sides[i].plane : nullptr;
            if (!plane)
                continue;

            planes.emplace_back(Plane{
                {plane->normal.x, plane->normal.y, plane->normal.z},
                plane->dist
            });
        }

        return planes;
    }

    // Brush corners: stored ones if present, otherwise every intersection of three planes inside all others.
    std::vector<std::array<float, 3>> GetBrushVerts(const cbrush_t& brush, const std::vector<Plane>& planes)
    {
        std::vector<std::array<float, 3>> verts;
        if (brush.numverts > 0 && brush.verts)
        {
            for (auto i = 0u; i < brush.numverts; i++)
                verts.push_back({brush.verts[i].x, brush.verts[i].y, brush.verts[i].z});
            return verts;
        }

        const auto planeCount = planes.size();
        for (auto a = 0u; a < planeCount; a++)
        {
            for (auto b = a + 1; b < planeCount; b++)
            {
                for (auto c = b + 1; c < planeCount; c++)
                {
                    // Solve n_a.p = d_a, n_b.p = d_b, n_c.p = d_c
                    float bc[3], ca[3], ab[3];
                    Cross(planes[b].normal, planes[c].normal, bc);
                    Cross(planes[c].normal, planes[a].normal, ca);
                    Cross(planes[a].normal, planes[b].normal, ab);
                    const auto det = Dot(planes[a].normal, bc);
                    if (std::abs(det) < 1e-6f)
                        continue;

                    std::array<float, 3> p{};
                    for (auto i = 0u; i < 3; i++)
                        p[i] = (planes[a].dist * bc[i] + planes[b].dist * ca[i] + planes[c].dist * ab[i]) / det;

                    const auto inside = std::ranges::all_of(planes,
                                                            [&p](const Plane& plane)
                                                            {
                                                                return Dot(plane.normal, p.data()) <= plane.dist + PLANE_EPSILON;
                                                            });
                    const auto duplicate = std::ranges::any_of(verts,
                                                               [&p](const std::array<float, 3>& v)
                                                               {
                                                                   return std::abs(v[0] - p[0]) < PLANE_EPSILON && std::abs(v[1] - p[1]) < PLANE_EPSILON
                                                                          && std::abs(v[2] - p[2]) < PLANE_EPSILON;
                                                               });
                    if (inside && !duplicate)
                        verts.push_back(p);
                }
            }
        }

        return verts;
    }

    // Builds a closed convex mesh for a brush: one polygon per plane, ordered counter-clockwise seen from outside.
    void BuildBrushMesh(const cbrush_t& brush, world_glb::Mesh& mesh)
    {
        const auto planes = GetBrushPlanes(brush);
        const auto verts = GetBrushVerts(brush, planes);
        std::vector<Plane> usedPlanes;

        for (const auto& plane : planes)
        {
            // Skip planes that coincide with one already emitted
            const auto alreadyUsed =
                std::ranges::any_of(usedPlanes,
                                    [&plane](const Plane& other)
                                    {
                                        return Dot(plane.normal, other.normal) > 0.9999f && std::abs(plane.dist - other.dist) < PLANE_EPSILON;
                                    });
            if (alreadyUsed)
                continue;

            std::vector<std::array<float, 3>> faceVerts;
            for (const auto& v : verts)
            {
                if (std::abs(Dot(plane.normal, v.data()) - plane.dist) < PLANE_EPSILON)
                    faceVerts.push_back(v);
            }
            if (faceVerts.size() < 3)
                continue;
            usedPlanes.push_back(plane);

            float center[3]{0, 0, 0};
            for (const auto& v : faceVerts)
                for (auto i = 0u; i < 3; i++)
                    center[i] += v[i] / static_cast<float>(faceVerts.size());

            // Basis (u, w) in the plane with u x w = normal, so increasing angle is counter-clockwise from outside.
            float helper[3]{0, 0, 1};
            if (std::abs(plane.normal[2]) > 0.9f)
                helper[0] = 1, helper[2] = 0;
            float u[3], w[3];
            Cross(helper, plane.normal, u);
            Normalize(u);
            Cross(plane.normal, u, w);

            std::ranges::sort(faceVerts,
                              [&](const std::array<float, 3>& a, const std::array<float, 3>& b)
                              {
                                  const float da[3]{a[0] - center[0], a[1] - center[1], a[2] - center[2]};
                                  const float db[3]{b[0] - center[0], b[1] - center[1], b[2] - center[2]};
                                  return std::atan2(Dot(da, w), Dot(da, u)) < std::atan2(Dot(db, w), Dot(db, u));
                              });

            const auto firstIndex = static_cast<uint32_t>(mesh.positions.size() / 3);
            for (const auto& v : faceVerts)
            {
                mesh.positions.insert(mesh.positions.end(), v.begin(), v.end());
                mesh.normals.insert(mesh.normals.end(), plane.normal, plane.normal + 3);
            }
            for (auto i = 1u; i + 1 < faceVerts.size(); i++)
            {
                mesh.indices.push_back(firstIndex);
                mesh.indices.push_back(firstIndex + i);
                mesh.indices.push_back(firstIndex + i + 1);
            }
        }
    }

    // Which clip material each collision triangle uses, found through the leaves of the collision aabb trees.
    std::vector<int> GetTriangleMaterials(const clipMap_t& clipMap)
    {
        std::vector<int> materials(std::max(clipMap.triCount, 0), -1);
        if (!clipMap.aabbTrees || !clipMap.partitions)
            return materials;

        for (auto i = 0; i < clipMap.aabbTreeCount; i++)
        {
            const auto& tree = clipMap.aabbTrees[i];
            if (tree.childCount != 0)
                continue;

            const auto partitionIndex = tree.u.partitionIndex;
            if (partitionIndex < 0 || partitionIndex >= clipMap.partitionCount)
                continue;

            const auto& partition = clipMap.partitions[partitionIndex];
            const auto triCount = static_cast<unsigned char>(partition.triCount);
            for (auto t = 0; t < triCount; t++)
            {
                const auto triIndex = partition.firstTri + t;
                if (triIndex >= 0 && triIndex < clipMap.triCount)
                    materials[triIndex] = tree.materialIndex;
            }
        }

        return materials;
    }

    std::string MaterialName(const ClipInfo& info, const int index)
    {
        if (index < 0 || static_cast<unsigned>(index) >= info.numMaterials || !info.materials || !info.materials[index].name)
            return "unassigned";
        return info.materials[index].name;
    }

    ordered_json DumpBrushes(const ClipInfo& info)
    {
        auto brushes = ordered_json::array();
        for (auto i = 0u; i < info.numBrushes; i++)
        {
            const auto& brush = info.brushes[i];
            ordered_json jBrush;
            jBrush["index"] = i;
            jBrush["contents"] = std::format("0x{:08x}", static_cast<unsigned>(brush.contents));
            jBrush["mins"] = Vec3(brush.mins);
            jBrush["maxs"] = Vec3(brush.maxs);

            ordered_json axial = ordered_json::array();
            for (auto side = 0u; side < 2; side++)
            {
                for (auto axis = 0u; axis < 3; axis++)
                {
                    axial.push_back({
                        {"side", side == 0 ? "min" : "max"},
                        {"axis", std::string(1, "xyz"[axis])},
                        {"cflags", std::format("0x{:08x}", static_cast<unsigned>(brush.axial_cflags[side][axis]))},
                        {"sflags", std::format("0x{:08x}", static_cast<unsigned>(brush.axial_sflags[side][axis]))},
                    });
                }
            }
            jBrush["axial"] = axial;

            auto sides = ordered_json::array();
            for (auto s = 0u; s < brush.numsides && brush.sides; s++)
            {
                const auto& side = brush.sides[s];
                ordered_json jSide;
                jSide["plane"] = IndexIn<cplane_s>(side.plane, info.planes, info.planeCount);
                if (side.plane)
                {
                    jSide["normal"] = Vec3(side.plane->normal);
                    jSide["dist"] = side.plane->dist;
                }
                jSide["cflags"] = std::format("0x{:08x}", static_cast<unsigned>(side.cflags));
                jSide["sflags"] = std::format("0x{:08x}", static_cast<unsigned>(side.sflags));
                sides.push_back(std::move(jSide));
            }
            jBrush["sides"] = sides;

            auto verts = ordered_json::array();
            for (auto v = 0u; v < brush.numverts && brush.verts; v++)
                verts.push_back(Vec3(brush.verts[v]));
            jBrush["verts"] = verts;

            brushes.push_back(std::move(jBrush));
        }
        return brushes;
    }

    ordered_json DumpLeafBrushNodes(const ClipInfo& info)
    {
        auto nodes = ordered_json::array();
        for (auto i = 0u; i < info.leafbrushNodesCount && info.leafbrushNodes; i++)
        {
            const auto& node = info.leafbrushNodes[i];
            ordered_json jNode;
            jNode["axis"] = static_cast<int>(node.axis);
            jNode["leafBrushCount"] = node.leafBrushCount;
            jNode["contents"] = std::format("0x{:08x}", static_cast<unsigned>(node.contents));

            // The data union holds either a pointer to leaf brushes or child info. Only trust the pointer
            // if it really points into the leaf brush array.
            const auto first = node.leafBrushCount > 0 ? IndexIn<LeafBrush>(node.data.leaf.brushes, info.leafbrushes, info.numLeafBrushes) : -1;
            if (first >= 0 && first + node.leafBrushCount <= static_cast<int64_t>(info.numLeafBrushes))
            {
                auto brushes = ordered_json::array();
                for (auto b = 0; b < node.leafBrushCount; b++)
                    brushes.push_back(info.leafbrushes[first + b]);
                jNode["brushes"] = brushes;
            }
            else
            {
                jNode["dist"] = node.data.children.dist;
                jNode["range"] = node.data.children.range;
                jNode["childOffset"] = {node.data.children.childOffset[0], node.data.children.childOffset[1]};
            }
            nodes.push_back(std::move(jNode));
        }
        return nodes;
    }

    ordered_json DumpLeaf(const cLeaf_s& leaf)
    {
        return {
            {"firstCollAabbIndex", leaf.firstCollAabbIndex},
            {"collAabbCount", leaf.collAabbCount},
            {"brushContents", std::format("0x{:08x}", static_cast<unsigned>(leaf.brushContents))},
            {"terrainContents", std::format("0x{:08x}", static_cast<unsigned>(leaf.terrainContents))},
            {"mins", Vec3(leaf.mins)},
            {"maxs", Vec3(leaf.maxs)},
            {"leafBrushNode", leaf.leafBrushNode},
            {"cluster", leaf.cluster},
        };
    }

    ordered_json DumpStaticModels(const clipMap_t& clipMap)
    {
        auto models = ordered_json::array();
        for (auto i = 0u; i < clipMap.numStaticModels && clipMap.staticModelList; i++)
        {
            const auto& model = clipMap.staticModelList[i];
            ordered_json jModel;
            jModel["xmodel"] = model.xmodel && model.xmodel->name ? model.xmodel->name : "";
            jModel["contents"] = std::format("0x{:08x}", static_cast<unsigned>(model.contents));
            jModel["origin"] = Vec3(model.origin);

            // invScaledAxis rows are axis / scale, so the scale is the inverse of their length.
            auto axis = ordered_json::array();
            auto scale = ordered_json::array();
            for (const auto& row : model.invScaledAxis)
            {
                const auto len = std::sqrt(Dot(row.v, row.v));
                scale.push_back(len > 0.f ? 1.f / len : 0.f);
                axis.push_back(len > 0.f ? ordered_json{row.x / len, row.y / len, row.z / len} : Vec3(row));
            }
            jModel["axis"] = axis;
            jModel["scale"] = scale;
            jModel["absmin"] = Vec3(model.absmin);
            jModel["absmax"] = Vec3(model.absmax);
            models.push_back(std::move(jModel));
        }
        return models;
    }

    ordered_json DumpSubModels(const clipMap_t& clipMap, const ClipInfo& info)
    {
        auto submodels = ordered_json::array();
        for (auto i = 0u; i < clipMap.numSubModels && clipMap.cmodels; i++)
        {
            const auto& cmodel = clipMap.cmodels[i];
            submodels.push_back({
                {"index", i},
                {"name", std::format("*{}", i)},
                {"mins", Vec3(cmodel.mins)},
                {"maxs", Vec3(cmodel.maxs)},
                {"radius", cmodel.radius},
                {"ownClipInfo", cmodel.info != nullptr && cmodel.info != &info},
                {"leaf", DumpLeaf(cmodel.leaf)},
            });
        }
        return submodels;
    }

    // Walkable bits are stored one per triangle edge; written as one digit (0-7) per triangle.
    std::string DumpWalkableEdges(const clipMap_t& clipMap)
    {
        std::string result;
        if (!clipMap.triEdgeIsWalkable)
            return result;

        result.reserve(clipMap.triCount);
        for (auto tri = 0; tri < clipMap.triCount; tri++)
        {
            auto mask = 0;
            for (auto edge = 0; edge < 3; edge++)
            {
                const auto bit = tri * 3 + edge;
                if (clipMap.triEdgeIsWalkable[bit >> 3] & (1 << (bit & 7)))
                    mask |= 1 << edge;
            }
            result.push_back(static_cast<char>('0' + mask));
        }
        return result;
    }

    void WriteCollisionGlb(AssetDumpingContext& context, const clipMap_t& clipMap, const ClipInfo& info, const std::string& assetName)
    {
        std::vector<world_glb::Mesh> meshes;

        // One mesh per brush so they stay individually editable; material groups them by contents.
        for (auto i = 0u; i < info.numBrushes && info.brushes; i++)
        {
            const auto& brush = info.brushes[i];
            world_glb::Mesh mesh;
            mesh.name = std::format("brush_{}", i);
            mesh.material = std::format("contents_{:08x}", static_cast<unsigned>(brush.contents));
            BuildBrushMesh(brush, mesh);
            if (mesh.indices.empty())
                con::warn("clipMap {}: brush {} produced no faces", assetName, i);
            meshes.emplace_back(std::move(mesh));
        }

        // Collision triangles, one mesh per clip material.
        if (clipMap.verts && clipMap.triIndices && clipMap.triCount > 0)
        {
            const auto triMaterials = GetTriangleMaterials(clipMap);
            std::unordered_map<int, size_t> meshForMaterial;
            std::unordered_map<size_t, std::unordered_map<uint16_t, uint32_t>> remap;
            auto badIndices = 0u;

            for (auto tri = 0; tri < clipMap.triCount; tri++)
            {
                const auto& indices = clipMap.triIndices[tri];
                if (indices[0] >= clipMap.vertCount || indices[1] >= clipMap.vertCount || indices[2] >= clipMap.vertCount)
                {
                    badIndices++;
                    continue;
                }

                const auto material = triMaterials[tri];
                auto found = meshForMaterial.find(material);
                if (found == meshForMaterial.end())
                {
                    world_glb::Mesh mesh;
                    mesh.name = std::format("tris_{}", MaterialName(info, material));
                    mesh.material = MaterialName(info, material);
                    meshes.emplace_back(std::move(mesh));
                    found = meshForMaterial.emplace(material, meshes.size() - 1).first;
                }

                auto& mesh = meshes[found->second];
                auto& vertexMap = remap[found->second];
                uint32_t corner[3];
                for (auto c = 0u; c < 3; c++)
                {
                    auto existing = vertexMap.find(indices[c]);
                    if (existing == vertexMap.end())
                    {
                        const auto& v = clipMap.verts[indices[c]];
                        mesh.positions.insert(mesh.positions.end(), {v.x, v.y, v.z});
                        existing = vertexMap.emplace(indices[c], static_cast<uint32_t>(mesh.positions.size() / 3 - 1)).first;
                    }
                    corner[c] = existing->second;
                }

                // Game triangles are clockwise (D3D); flip to counter-clockwise like the xmodel writer does.
                mesh.indices.insert(mesh.indices.end(), {corner[2], corner[1], corner[0]});
            }

            if (badIndices > 0)
                con::warn("clipMap {}: skipped {} collision triangles with out of range indices", assetName, badIndices);
        }

        const auto file = context.OpenAssetFile(std::format("{}.collision.glb", assetName));
        if (!file)
            return;
        world_glb::Write(*file, meshes, "OpenAssetTools clipMap dumper");
    }

    void WriteCollisionJson(AssetDumpingContext& context, const clipMap_t& clipMap, const ClipInfo& info, const std::string& assetName)
    {
        ordered_json root;
        root["_comment"] = "T6 clipMap dump. Units are inches, z up. Flags are raw engine values.";
        root["name"] = assetName;
        root["counts"] = {
            {"planes",         info.planeCount            },
            {"materials",      info.numMaterials          },
            {"brushSides",     info.numBrushSides         },
            {"brushes",        info.numBrushes            },
            {"brushVerts",     info.numBrushVerts         },
            {"leafBrushNodes", info.leafbrushNodesCount   },
            {"leafBrushes",    info.numLeafBrushes        },
            {"staticModels",   clipMap.numStaticModels    },
            {"nodes",          clipMap.numNodes           },
            {"leafs",          clipMap.numLeafs           },
            {"verts",          clipMap.vertCount          },
            {"tris",           clipMap.triCount           },
            {"partitions",     clipMap.partitionCount     },
            {"aabbTrees",      clipMap.aabbTreeCount      },
            {"submodels",      clipMap.numSubModels       },
            {"clusters",       clipMap.numClusters        },
            {"dynEnts",        clipMap.originalDynEntCount},
            {"ropes",          clipMap.max_ropes          },
            {"constraints",    clipMap.num_constraints    },
        };

        auto materials = ordered_json::array();
        for (auto i = 0u; i < info.numMaterials && info.materials; i++)
        {
            const auto& material = info.materials[i];
            materials.push_back({
                {"name", material.name ? material.name : ""},
                {"surfaceFlags", std::format("0x{:08x}", static_cast<unsigned>(material.surfaceFlags))},
                {"contentFlags", std::format("0x{:08x}", static_cast<unsigned>(material.contentFlags))},
            });
        }
        root["materials"] = materials;

        auto planes = ordered_json::array();
        for (auto i = 0; i < info.planeCount && info.planes; i++)
            planes.push_back({info.planes[i].normal.x, info.planes[i].normal.y, info.planes[i].normal.z, info.planes[i].dist});
        root["planes"] = planes;

        root["brushes"] = DumpBrushes(info);

        auto nodes = ordered_json::array();
        for (auto i = 0u; i < clipMap.numNodes && clipMap.nodes; i++)
        {
            const auto& node = clipMap.nodes[i];
            nodes.push_back({
                {"plane", IndexIn<cplane_s>(node.plane, info.planes, info.planeCount)},
                {"children", {node.children[0], node.children[1]}},
            });
        }
        root["nodes"] = nodes;

        auto leafs = ordered_json::array();
        for (auto i = 0u; i < clipMap.numLeafs && clipMap.leafs; i++)
            leafs.push_back(DumpLeaf(clipMap.leafs[i]));
        root["leafs"] = leafs;

        root["leafBrushNodes"] = DumpLeafBrushNodes(info);

        auto leafBrushes = ordered_json::array();
        for (auto i = 0u; i < info.numLeafBrushes && info.leafbrushes; i++)
            leafBrushes.push_back(info.leafbrushes[i]);
        root["leafBrushes"] = leafBrushes;

        root["submodels"] = DumpSubModels(clipMap, info);
        root["staticModels"] = DumpStaticModels(clipMap);

        const auto triMaterials = GetTriangleMaterials(clipMap);
        auto triMaterialJson = ordered_json::array();
        for (const auto m : triMaterials)
            triMaterialJson.push_back(m);
        root["triangleMaterials"] = triMaterialJson;
        root["walkableEdges"] = DumpWalkableEdges(clipMap);

        auto partitions = ordered_json::array();
        for (auto i = 0; i < clipMap.partitionCount && clipMap.partitions; i++)
        {
            const auto& partition = clipMap.partitions[i];
            partitions.push_back({static_cast<unsigned char>(partition.triCount), partition.firstTri, partition.nuinds, partition.fuind});
        }
        root["partitions"] = partitions;

        const auto file = context.OpenAssetFile(std::format("{}.collision.json", assetName));
        if (!file)
            return;
        *file << root.dump(1, '\t') << '\n';
    }
} // namespace

namespace clip_map
{
    void DumpClipMapT6(AssetDumpingContext& context, const clipMap_t& clipMap, const std::string& assetName)
    {
        const auto& info = GetClipInfo(clipMap);

        con::info("clipMap {}: {} brushes, {} planes, {} collision tris ({} verts), {} submodels, {} static models",
                  assetName,
                  info.numBrushes,
                  info.planeCount,
                  clipMap.triCount,
                  clipMap.vertCount,
                  clipMap.numSubModels,
                  clipMap.numStaticModels);

        WriteCollisionJson(context, clipMap, info, assetName);

        // Lossless source the linker can rebuild the asset from
        if (const auto file = context.OpenAssetFile(clip_map::GetSourceFileNameForAssetNameT6(assetName)))
        {
            try
            {
                WriteClipMapSourceT6(*file, clipMap, &context.m_zone.m_script_strings);
            }
            catch (const std::exception& e)
            {
                con::error("clipMap {}: could not write lossless source: {}", assetName, e.what());
            }
        }
        WriteCollisionGlb(context, clipMap, info, assetName);
    }

    void DumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetClipMap::Type>& asset)
    {
        DumpClipMapT6(context, *asset.Asset(), asset.m_name);
    }

    void PvsDumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetClipMapPvs::Type>& asset)
    {
        DumpClipMapT6(context, *asset.Asset(), asset.m_name);
    }
} // namespace clip_map
