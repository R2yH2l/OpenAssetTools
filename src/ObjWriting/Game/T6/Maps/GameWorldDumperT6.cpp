#include "GameWorldDumperT6.h"

#include "Game/T6/Maps/GameWorldSourceT6.h"
#include "Utils/Logging/Log.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

using namespace T6;
using ordered_json = nlohmann::ordered_json;

namespace
{
    std::string HexBytes(const void* data, const size_t size)
    {
        std::string out;
        out.reserve(size * 2);
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (auto i = 0u; i < size && bytes; i++)
            out += std::format("{:02x}", bytes[i]);
        return out;
    }

    bool AllZero(const void* data, const size_t size)
    {
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (auto i = 0u; i < size; i++)
        {
            if (bytes[i] != 0)
                return false;
        }
        return true;
    }

    ordered_json ScriptString(const uint16_t value, const ZoneScriptStrings* scriptStrings)
    {
        if (value == 0 && (!scriptStrings || scriptStrings->Count() == 0 || (*scriptStrings)[0].empty()))
            return nullptr;
        if (!scriptStrings || value >= scriptStrings->Count())
            throw std::runtime_error(std::format("script string {} is not in the zone's script string list", value));
        return (*scriptStrings)[value];
    }

    int Byte(const char c)
    {
        return static_cast<uint8_t>(c);
    }

    ordered_json Link(const pathlink_s& link)
    {
        auto badPlace = ordered_json::array();
        for (const auto c : link.ubBadPlaceCount)
            badPlace.push_back(Byte(c));
        return ordered_json::array({link.fDist, link.nodeNum, Byte(link.disconnectCount), Byte(link.negotiationLink), Byte(link.flags), badPlace});
    }

    ordered_json Dynamic(const pathnode_dynamic_t& d)
    {
        ordered_json out = ordered_json::array({d.pOwner.number,
                                                d.pOwner.infoIndex,
                                                d.iFreeTime,
                                                d.iValidTime[0],
                                                d.iValidTime[1],
                                                d.iValidTime[2],
                                                d.dangerousNodeTime[0],
                                                d.dangerousNodeTime[1],
                                                d.dangerousNodeTime[2],
                                                d.inPlayerLOSTime,
                                                d.wLinkCount,
                                                d.wOverlapCount,
                                                d.turretEntNumber,
                                                d.userCount,
                                                d.hasBadPlaceLink ? 1 : 0});
        for (const auto& v : out)
        {
            if (v != 0)
                return out;
        }
        return nullptr;
    }

    ordered_json Node(const pathnode_t& node, const ZoneScriptStrings* scriptStrings)
    {
        const auto& c = node.constant;
        ordered_json out = {
            {"type", static_cast<int>(c.type)},
            {"spawnflags", c.spawnflags},
            {"targetname", ScriptString(c.targetname, scriptStrings)},
            {"script_linkName", ScriptString(c.script_linkName, scriptStrings)},
            {"script_noteworthy", ScriptString(c.script_noteworthy, scriptStrings)},
            {"target", ScriptString(c.target, scriptStrings)},
            {"animscript", ScriptString(c.animscript, scriptStrings)},
            {"animscriptfunc", c.animscriptfunc},
            {"origin", {c.vOrigin.x, c.vOrigin.y, c.vOrigin.z}},
            {"angle", c.fAngle},
            {"forward", {c.forward.x, c.forward.y}},
            {"radius", c.fRadius},
            {"minUseDistSq", c.minUseDistSq},
            {"overlap", {c.wOverlapNode[0], c.wOverlapNode[1]}},
        };

        if (c.Links)
        {
            auto links = ordered_json::array();
            for (auto i = 0u; i < c.totalLinkCount; i++)
                links.push_back(Link(c.Links[i]));
            out["links"] = links;
        }
        else
        {
            out["links"] = nullptr;
            if (c.totalLinkCount != 0)
                out["totalLinkCount"] = c.totalLinkCount;
        }

        out["dynamic"] = Dynamic(node.dynamic);
        // Runtime search state; never followed when the zone is written but its bytes are.
        if (!AllZero(&node.transient, sizeof(node.transient)))
            out["transient"] = HexBytes(&node.transient, sizeof(node.transient));
        return out;
    }

    ordered_json Tree(const pathnode_tree_t& tree, const PathData& path, int depth);

    ordered_json Child(const pathnode_tree_t* child, const PathData& path, const int depth)
    {
        if (!child)
            return -1;
        if (path.nodeTree && child >= path.nodeTree && child < path.nodeTree + path.nodeTreeCount)
            return child - path.nodeTree;
        // A child outside the array: store it inline.
        if (depth > 64)
            throw std::runtime_error("path node tree is too deep (cycle?)");
        return {
            {"inline", Tree(*child, path, depth + 1)}
        };
    }

    ordered_json Tree(const pathnode_tree_t& tree, const PathData& path, const int depth)
    {
        ordered_json out = {
            {"axis", tree.axis},
            {"dist", tree.dist},
        };
        if (tree.axis < 0)
        {
            if (tree.u.s.nodes)
            {
                auto nodes = ordered_json::array();
                for (auto i = 0; i < tree.u.s.nodeCount; i++)
                    nodes.push_back(tree.u.s.nodes[i]);
                out["nodes"] = nodes;
            }
            else
            {
                out["nodes"] = nullptr;
                out["nodeCount"] = tree.u.s.nodeCount;
            }
        }
        else
        {
            out["child"] = {Child(tree.u.child[0], path, depth), Child(tree.u.child[1], path, depth)};
        }
        return out;
    }
} // namespace

namespace game_world
{
    void WriteGameWorldSourceT6(std::ostream& stream, const char* name, const PathData& path, const ZoneScriptStrings* scriptStrings)
    {
        ordered_json root;
        root["_version"] = GAMEWORLD_SOURCE_VERSION;
        root["_comment"] = "Lossless T6 game world (AI path network) source written by the bo2zm OAT fork. "
                           "Links and tree leaves name nodes by index. 'spare' is the 128 unused node slots the zone keeps after the nodes.";
        root["name"] = name ? name : "";
        root["originalNodeCount"] = path.originalNodeCount;

        if (path.nodes)
        {
            auto nodes = ordered_json::array();
            for (auto i = 0u; i < path.nodeCount; i++)
                nodes.push_back(Node(path.nodes[i], scriptStrings));
            root["nodes"] = nodes;

            const auto* spare = path.nodes + path.nodeCount;
            if (AllZero(spare, sizeof(pathnode_t) * GAMEWORLD_SPARE_NODES))
                root["spare"] = nullptr;
            else
            {
                auto spareNodes = ordered_json::array();
                for (auto i = 0u; i < GAMEWORLD_SPARE_NODES; i++)
                    spareNodes.push_back(Node(spare[i], scriptStrings));
                root["spare"] = spareNodes;
            }
        }
        else
        {
            root["nodes"] = nullptr;
            root["nodeCount"] = path.nodeCount;
        }

        // Allocated by the game at load time (runtime block): only whether it exists is stored.
        root["basenodes"] = path.basenodes != nullptr;
        root["visBytes"] = path.visBytes;
        root["pathVis"] = path.pathVis ? ordered_json(HexBytes(path.pathVis, static_cast<size_t>(std::max(path.visBytes, 0)))) : ordered_json();
        root["smoothBytes"] = path.smoothBytes;
        root["smoothCache"] = path.smoothCache ? ordered_json(HexBytes(path.smoothCache, static_cast<size_t>(std::max(path.smoothBytes, 0)))) : ordered_json();

        if (path.nodeTree)
        {
            auto trees = ordered_json::array();
            for (auto i = 0; i < path.nodeTreeCount; i++)
                trees.push_back(Tree(path.nodeTree[i], path, 0));
            root["nodeTree"] = trees;
        }
        else
        {
            root["nodeTree"] = nullptr;
            root["nodeTreeCount"] = path.nodeTreeCount;
        }

        stream << root.dump(1, '\t') << '\n';
    }

    void DumpGameWorldT6(AssetDumpingContext& context, const char* name, const PathData& path, const std::string& assetName)
    {
        auto links = 0u;
        for (auto i = 0u; path.nodes && i < path.nodeCount; i++)
            links += path.nodes[i].constant.totalLinkCount;
        con::info("gameWorld {}: {} path nodes ({} originally), {} links, {} tree nodes, {} vis bytes",
                  assetName,
                  path.nodeCount,
                  path.originalNodeCount,
                  links,
                  path.nodeTreeCount,
                  path.visBytes);

        if (const auto file = context.OpenAssetFile(GetSourceFileNameForAssetNameT6(assetName)))
        {
            try
            {
                WriteGameWorldSourceT6(*file, name, path, &context.m_zone.m_script_strings);
            }
            catch (const std::exception& e)
            {
                con::error("gameWorld {}: could not write lossless source: {}", assetName, e.what());
            }
        }
    }

    void SpDumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetGameWorldSp::Type>& asset)
    {
        DumpGameWorldT6(context, asset.Asset()->name, asset.Asset()->path, asset.m_name);
    }

    void MpDumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetGameWorldMp::Type>& asset)
    {
        DumpGameWorldT6(context, asset.Asset()->name, asset.Asset()->path, asset.m_name);
    }
} // namespace game_world
