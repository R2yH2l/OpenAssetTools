#pragma once

#include "Maps/MapEntsCommon.h"

#include <string>

namespace map_ents
{
    // T6 map ents carry trigger shapes (models -> hulls -> slabs) next to the entity string.
    // They are stored in a json file next to the .ents file.
    inline std::string GetTriggersFileNameForAssetNameT6(const std::string& assetName)
    {
        return GetEntsFileNameForAssetName(assetName) + ".triggers.json";
    }
} // namespace map_ents
