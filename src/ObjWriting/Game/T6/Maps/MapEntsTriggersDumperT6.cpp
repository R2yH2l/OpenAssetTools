#include "MapEntsTriggersDumperT6.h"

#include "Game/T6/Maps/MapEntsTriggersT6.h"

#include <format>
#include <nlohmann/json.hpp>

using namespace T6;
using ordered_json = nlohmann::ordered_json;

namespace
{
    std::string Hex(const int value)
    {
        return std::format("0x{:08x}", static_cast<unsigned>(value));
    }

    ordered_json Vec3(const vec3_t& v)
    {
        // Floats are widened to double, which nlohmann writes with enough digits to read back exactly.
        return {v.x, v.y, v.z};
    }
} // namespace

namespace map_ents
{
    void TriggersDumperT6::DumpAsset(AssetDumpingContext& context, const XAssetInfo<AssetMapEnts::Type>& asset)
    {
        const auto& trigger = asset.Asset()->trigger;

        ordered_json root;
        root["_comment"] = "T6 map ents trigger shapes. Model i is used by entities with \"model\" \"*i\"; "
                           "hulls are convex shapes made of slabs (pairs of parallel planes).";

        auto models = ordered_json::array();
        for (auto i = 0u; i < trigger.count && trigger.models; i++)
        {
            const auto& model = trigger.models[i];
            models.push_back({
                {"contents",  Hex(model.contents)},
                {"hullCount", model.hullCount    },
                {"firstHull", model.firstHull    },
            });
        }
        root["models"] = models;

        auto hulls = ordered_json::array();
        for (auto i = 0u; i < trigger.hullCount && trigger.hulls; i++)
        {
            const auto& hull = trigger.hulls[i];
            hulls.push_back({
                {"midPoint",  Vec3(hull.bounds.midPoint)},
                {"halfSize",  Vec3(hull.bounds.halfSize)},
                {"contents",  Hex(hull.contents)        },
                {"slabCount", hull.slabCount            },
                {"firstSlab", hull.firstSlab            },
            });
        }
        root["hulls"] = hulls;

        auto slabs = ordered_json::array();
        for (auto i = 0u; i < trigger.slabCount && trigger.slabs; i++)
        {
            const auto& slab = trigger.slabs[i];
            slabs.push_back({
                {"dir",      Vec3(slab.dir)},
                {"midPoint", slab.midPoint },
                {"halfSize", slab.halfSize },
            });
        }
        root["slabs"] = slabs;

        const auto file = context.OpenAssetFile(GetTriggersFileNameForAssetNameT6(asset.m_name));
        if (!file)
            return;
        *file << root.dump(1, '\t') << '\n';
    }
} // namespace map_ents
