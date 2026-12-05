#include "GameWorldLoaderT6.h"

#include "Asset/AssetRegistration.h"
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
using json = nlohmann::json;

namespace
{
    template<typename AssetType> class GameWorldReader
    {
    public:
        GameWorldReader(MemoryManager& memory, Zone& zone, AssetRegistration<AssetType>& registration)
            : m_memory(memory),
              m_zone(zone),
              m_registration(registration)
        {
        }

        typename AssetType::Type* Read(const json& root)
        {
            if (root.at("_version").get<int>() != game_world::GAMEWORLD_SOURCE_VERSION)
                throw std::runtime_error("unsupported game world source version");

            auto* world = m_memory.Alloc<typename AssetType::Type>();
            world->name = m_memory.Dup(root.at("name").get<std::string>().c_str());
            auto& path = world->path;
            m_path = &path;
            path.originalNodeCount = root.at("originalNodeCount").get<unsigned>();

            if (const auto& nodes = root.at("nodes"); nodes.is_null())
            {
                path.nodes = nullptr;
                path.nodeCount = root.at("nodeCount").get<unsigned>();
                m_slots = path.nodeCount + game_world::GAMEWORLD_SPARE_NODES;
            }
            else
            {
                path.nodeCount = static_cast<unsigned>(nodes.size());
                m_slots = path.nodeCount + game_world::GAMEWORLD_SPARE_NODES;
                path.nodes = m_memory.Alloc<pathnode_t>(m_slots);
                for (auto i = 0u; i < path.nodeCount; i++)
                    ReadNode(nodes[i], path.nodes[i], i);

                if (const auto& spare = root.at("spare"); !spare.is_null())
                {
                    if (spare.size() != game_world::GAMEWORLD_SPARE_NODES)
                        throw std::runtime_error(std::format("'spare' has {} nodes, expected {}", spare.size(), game_world::GAMEWORLD_SPARE_NODES));
                    for (auto i = 0u; i < game_world::GAMEWORLD_SPARE_NODES; i++)
                        ReadNode(spare[i], path.nodes[path.nodeCount + i], path.nodeCount + i);
                }
            }

            // The game fills these in at load time; the zone only reserves the space.
            path.basenodes = root.at("basenodes").get<bool>() ? m_memory.Alloc<pathbasenode_t>(m_slots) : nullptr;

            path.visBytes = root.at("visBytes").get<int>();
            path.pathVis = ReadHex(root.at("pathVis"), path.visBytes, "pathVis");
            path.smoothBytes = root.at("smoothBytes").get<int>();
            path.smoothCache = ReadHex(root.at("smoothCache"), path.smoothBytes, "smoothCache");

            if (const auto& trees = root.at("nodeTree"); trees.is_null())
            {
                path.nodeTree = nullptr;
                path.nodeTreeCount = root.at("nodeTreeCount").get<int>();
            }
            else
            {
                path.nodeTreeCount = static_cast<int>(trees.size());
                path.nodeTree = path.nodeTreeCount > 0 ? m_memory.Alloc<pathnode_tree_t>(path.nodeTreeCount) : nullptr;
                for (auto i = 0; i < path.nodeTreeCount; i++)
                    ReadTree(trees[i], path.nodeTree[i], 0);
            }

            return world;
        }

    private:
        uint16_t ScriptString(const json& value)
        {
            if (value.is_null())
                return 0;
            const auto index = m_zone.m_script_strings.AddOrGetScriptString(value.get<std::string>());
            m_registration.AddScriptString(index);
            return static_cast<uint16_t>(index);
        }

        uint16_t NodeIndex(const json& value, const char* what) const
        {
            const auto index = value.get<int64_t>();
            if (index < 0 || index >= static_cast<int64_t>(m_slots) || index > UINT16_MAX)
                throw std::runtime_error(std::format("{} names node {}, out of range (nodes {})", what, index, m_slots));
            return static_cast<uint16_t>(index);
        }

        static char Byte(const json& value)
        {
            return static_cast<char>(static_cast<uint8_t>(value.get<int>()));
        }

        void ReadNode(const json& j, pathnode_t& node, const unsigned index)
        {
            auto& c = node.constant;
            c.type = static_cast<nodeType>(j.at("type").get<int>());
            c.spawnflags = j.at("spawnflags").get<int>();
            c.targetname = ScriptString(j.at("targetname"));
            c.script_linkName = ScriptString(j.at("script_linkName"));
            c.script_noteworthy = ScriptString(j.at("script_noteworthy"));
            c.target = ScriptString(j.at("target"));
            c.animscript = ScriptString(j.at("animscript"));
            c.animscriptfunc = j.at("animscriptfunc").get<int>();
            const auto& origin = j.at("origin");
            c.vOrigin = {origin.at(0).get<float>(), origin.at(1).get<float>(), origin.at(2).get<float>()};
            c.fAngle = j.at("angle").get<float>();
            c.forward = {j.at("forward").at(0).get<float>(), j.at("forward").at(1).get<float>()};
            c.fRadius = j.at("radius").get<float>();
            c.minUseDistSq = j.at("minUseDistSq").get<float>();
            c.wOverlapNode[0] = j.at("overlap").at(0).get<int16_t>();
            c.wOverlapNode[1] = j.at("overlap").at(1).get<int16_t>();

            if (const auto& links = j.at("links"); links.is_null())
            {
                c.Links = nullptr;
                c.totalLinkCount = j.contains("totalLinkCount") ? j.at("totalLinkCount").get<uint16_t>() : 0;
            }
            else
            {
                if (links.size() > UINT16_MAX)
                    throw std::runtime_error(std::format("node {} has too many links", index));
                c.totalLinkCount = static_cast<uint16_t>(links.size());
                c.Links = m_memory.Alloc<pathlink_s>(std::max<size_t>(links.size(), 1));
                for (auto i = 0u; i < links.size(); i++)
                {
                    const auto& l = links[i];
                    auto& link = c.Links[i];
                    link.fDist = l.at(0).get<float>();
                    link.nodeNum = NodeIndex(l.at(1), "a link");
                    link.disconnectCount = Byte(l.at(2));
                    link.negotiationLink = Byte(l.at(3));
                    link.flags = Byte(l.at(4));
                    for (auto b = 0; b < 5; b++)
                        link.ubBadPlaceCount[b] = Byte(l.at(5).at(b));
                }
            }

            if (const auto& d = j.at("dynamic"); !d.is_null())
            {
                auto& dyn = node.dynamic;
                dyn.pOwner.number = d.at(0).get<uint16_t>();
                dyn.pOwner.infoIndex = d.at(1).get<uint16_t>();
                dyn.iFreeTime = d.at(2).get<int>();
                for (auto k = 0; k < 3; k++)
                {
                    dyn.iValidTime[k] = d.at(3 + k).get<int>();
                    dyn.dangerousNodeTime[k] = d.at(6 + k).get<int>();
                }
                dyn.inPlayerLOSTime = d.at(9).get<int>();
                dyn.wLinkCount = d.at(10).get<int16_t>();
                dyn.wOverlapCount = d.at(11).get<int16_t>();
                dyn.turretEntNumber = d.at(12).get<int16_t>();
                dyn.userCount = d.at(13).get<int16_t>();
                dyn.hasBadPlaceLink = d.at(14).get<int>() != 0;
            }

            if (j.contains("transient"))
            {
                const auto* bytes = ReadHex(j.at("transient"), sizeof(node.transient), "transient");
                std::memcpy(&node.transient, bytes, sizeof(node.transient));
            }
        }

        void ReadTree(const json& j, pathnode_tree_t& tree, const int depth)
        {
            if (depth > 64)
                throw std::runtime_error("path node tree is too deep");
            tree.axis = j.at("axis").get<int>();
            tree.dist = j.at("dist").get<float>();
            if (tree.axis < 0)
            {
                if (const auto& nodes = j.at("nodes"); nodes.is_null())
                {
                    tree.u.s.nodes = nullptr;
                    tree.u.s.nodeCount = j.at("nodeCount").get<int>();
                }
                else
                {
                    tree.u.s.nodeCount = static_cast<int>(nodes.size());
                    tree.u.s.nodes = m_memory.Alloc<uint16_t>(std::max<size_t>(nodes.size(), 1));
                    for (auto i = 0u; i < nodes.size(); i++)
                        tree.u.s.nodes[i] = NodeIndex(nodes[i], "a path tree leaf");
                }
            }
            else
            {
                for (auto k = 0; k < 2; k++)
                    tree.u.child[k] = Child(j.at("child").at(k), depth);
            }
        }

        pathnode_tree_t* Child(const json& value, const int depth)
        {
            if (value.is_object())
            {
                auto* child = m_memory.Alloc<pathnode_tree_t>();
                ReadTree(value.at("inline"), *child, depth + 1);
                return child;
            }
            const auto index = value.get<int64_t>();
            if (index < 0)
                return nullptr;
            if (index >= m_path->nodeTreeCount)
                throw std::runtime_error(std::format("path tree child {} is out of range (count {})", index, m_path->nodeTreeCount));
            return &m_path->nodeTree[index];
        }

        char* ReadHex(const json& value, const int expected, const char* what)
        {
            if (value.is_null())
                return nullptr;
            const auto size = static_cast<size_t>(std::max(expected, 0));
            const auto text = value.get<std::string>();
            if (text.size() != size * 2)
                throw std::runtime_error(std::format("{} has {} bytes, expected {}", what, text.size() / 2, size));
            auto* data = m_memory.Alloc<char>(std::max<size_t>(size, 1));
            for (auto i = 0u; i < size; i++)
                data[i] = static_cast<char>(std::stoi(text.substr(i * 2, 2), nullptr, 16));
            return data;
        }

        MemoryManager& m_memory;
        Zone& m_zone;
        AssetRegistration<AssetType>& m_registration;
        PathData* m_path = nullptr;
        unsigned m_slots = 0;
    };

    template<typename AssetType> class GameWorldLoader final : public AssetCreator<AssetType>
    {
    public:
        GameWorldLoader(MemoryManager& memory, ISearchPath& searchPath, Zone& zone)
            : m_memory(memory),
              m_search_path(searchPath),
              m_zone(zone)
        {
        }

        AssetCreationResult CreateAsset(const std::string& assetName, AssetCreationContext& context) override
        {
            const auto fileName = game_world::GetSourceFileNameForAssetNameT6(assetName);
            const auto file = m_search_path.Open(fileName);
            if (!file.IsOpen())
                return AssetCreationResult::NoAction();

            AssetRegistration<AssetType> registration(assetName);
            try
            {
                const auto root = json::parse(*file.m_stream);
                GameWorldReader<AssetType> reader(m_memory, m_zone, registration);
                registration.SetAsset(reader.Read(root));
            }
            catch (const std::exception& e)
            {
                con::error("gameWorld \"{}\": could not read \"{}\": {}", assetName, fileName, e.what());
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

namespace game_world
{
    std::unique_ptr<AssetCreator<AssetGameWorldSp>> CreateSpLoaderT6(MemoryManager& memory, ISearchPath& searchPath, Zone& zone)
    {
        return std::make_unique<GameWorldLoader<AssetGameWorldSp>>(memory, searchPath, zone);
    }

    std::unique_ptr<AssetCreator<AssetGameWorldMp>> CreateMpLoaderT6(MemoryManager& memory, ISearchPath& searchPath, Zone& zone)
    {
        return std::make_unique<GameWorldLoader<AssetGameWorldMp>>(memory, searchPath, zone);
    }
} // namespace game_world
