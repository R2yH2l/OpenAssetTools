#include "MapEntsLoaderT6.h"

#include "Game/T6/Maps/MapEntsTriggersT6.h"
#include "Game/T6/T6.h"
#include "Utils/Logging/Log.h"

#include <exception>
#include <nlohmann/json.hpp>
#include <sstream>

using namespace T6;
using json = nlohmann::json;

namespace
{
    int ParseContents(const json& value)
    {
        if (value.is_string())
            return static_cast<int>(std::stoul(value.get<std::string>(), nullptr, 16));
        return value.get<int>();
    }

    void ReadVec3(const json& value, vec3_t& out)
    {
        out.x = value.at(0).get<float>();
        out.y = value.at(1).get<float>();
        out.z = value.at(2).get<float>();
    }

    bool ReadTriggers(const json& root, MapTriggers& trigger, MemoryManager& memory, const std::string& fileName)
    {
        const auto& models = root.at("models");
        const auto& hulls = root.at("hulls");
        const auto& slabs = root.at("slabs");

        trigger.count = static_cast<unsigned>(models.size());
        trigger.models = trigger.count ? memory.Alloc<TriggerModel>(trigger.count) : nullptr;
        for (auto i = 0u; i < trigger.count; i++)
        {
            auto& model = trigger.models[i];
            model.contents = ParseContents(models[i].at("contents"));
            model.hullCount = models[i].at("hullCount").get<uint16_t>();
            model.firstHull = models[i].at("firstHull").get<uint16_t>();
            if (static_cast<size_t>(model.firstHull) + model.hullCount > hulls.size())
            {
                con::error("{}: trigger model {} uses hulls past the end of the hull list", fileName, i);
                return false;
            }
        }

        trigger.hullCount = static_cast<unsigned>(hulls.size());
        trigger.hulls = trigger.hullCount ? memory.Alloc<TriggerHull>(trigger.hullCount) : nullptr;
        for (auto i = 0u; i < trigger.hullCount; i++)
        {
            auto& hull = trigger.hulls[i];
            ReadVec3(hulls[i].at("midPoint"), hull.bounds.midPoint);
            ReadVec3(hulls[i].at("halfSize"), hull.bounds.halfSize);
            hull.contents = ParseContents(hulls[i].at("contents"));
            hull.slabCount = hulls[i].at("slabCount").get<uint16_t>();
            hull.firstSlab = hulls[i].at("firstSlab").get<uint16_t>();
            if (static_cast<size_t>(hull.firstSlab) + hull.slabCount > slabs.size())
            {
                con::error("{}: trigger hull {} uses slabs past the end of the slab list", fileName, i);
                return false;
            }
        }

        trigger.slabCount = static_cast<unsigned>(slabs.size());
        trigger.slabs = trigger.slabCount ? memory.Alloc<TriggerSlab>(trigger.slabCount) : nullptr;
        for (auto i = 0u; i < trigger.slabCount; i++)
        {
            auto& slab = trigger.slabs[i];
            ReadVec3(slabs[i].at("dir"), slab.dir);
            slab.midPoint = slabs[i].at("midPoint").get<float>();
            slab.halfSize = slabs[i].at("halfSize").get<float>();
        }

        return true;
    }

    class MapEntsLoader final : public AssetCreator<AssetMapEnts>
    {
    public:
        MapEntsLoader(MemoryManager& memory, ISearchPath& searchPath)
            : m_memory(memory),
              m_search_path(searchPath)
        {
        }

        AssetCreationResult CreateAsset(const std::string& assetName, AssetCreationContext& context) override
        {
            const auto entsFile = m_search_path.Open(map_ents::GetEntsFileNameForAssetName(assetName));
            if (!entsFile.IsOpen())
                return AssetCreationResult::NoAction();

            auto* mapEnts = m_memory.Alloc<MapEnts>();
            mapEnts->name = m_memory.Dup(assetName.c_str());

            const auto length = static_cast<size_t>(entsFile.m_length);
            auto* entityString = m_memory.Alloc<char>(length + 1);
            entsFile.m_stream->read(entityString, static_cast<std::streamsize>(length));
            if (static_cast<size_t>(entsFile.m_stream->gcount()) != length)
                return AssetCreationResult::Failure();
            entityString[length] = '\0';
            mapEnts->entityString = entityString;
            mapEnts->numEntityChars = static_cast<int>(length + 1);

            // Without its trigger shapes every brush trigger and zone volume of the map would break,
            // so refuse to build instead of silently writing an empty list.
            const auto triggersFileName = map_ents::GetTriggersFileNameForAssetNameT6(assetName);
            const auto triggersFile = m_search_path.Open(triggersFileName);
            if (!triggersFile.IsOpen())
            {
                con::error("Map ents \"{}\": missing trigger file \"{}\" (written by the unlinker next to the .ents)", assetName, triggersFileName);
                return AssetCreationResult::Failure();
            }

            try
            {
                const auto root = json::parse(*triggersFile.m_stream);
                if (!ReadTriggers(root, mapEnts->trigger, m_memory, triggersFileName))
                    return AssetCreationResult::Failure();
            }
            catch (const std::exception& e)
            {
                con::error("Map ents \"{}\": could not read \"{}\": {}", assetName, triggersFileName, e.what());
                return AssetCreationResult::Failure();
            }

            return AssetCreationResult::Success(context.AddAsset<AssetMapEnts>(assetName, mapEnts));
        }

    private:
        MemoryManager& m_memory;
        ISearchPath& m_search_path;
    };
} // namespace

namespace map_ents
{
    std::unique_ptr<AssetCreator<AssetMapEnts>> CreateLoaderT6(MemoryManager& memory, ISearchPath& searchPath)
    {
        return std::make_unique<MapEntsLoader>(memory, searchPath);
    }
} // namespace map_ents
