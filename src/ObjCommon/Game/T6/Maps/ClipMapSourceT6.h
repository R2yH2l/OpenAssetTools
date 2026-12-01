#pragma once

#include <string>

namespace clip_map
{
    // Lossless source form of a T6 clipMap: every field, pointers stored as array indices.
    // Written by the unlinker next to the map's .ents, read by the linker.
    constexpr int CLIPMAP_SOURCE_VERSION = 1;

    inline std::string GetSourceFileNameForAssetNameT6(const std::string& assetName)
    {
        return assetName + ".clipmap.json";
    }
} // namespace clip_map
