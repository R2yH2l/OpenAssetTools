#pragma once

#include <string>

namespace game_world
{
    // Lossless source form of a T6 GameWorldSp / GameWorldMp (the AI path network): every field,
    // pointers stored as array indices. Written by the unlinker next to the map's .clipmap.json, read by the linker.
    constexpr int GAMEWORLD_SOURCE_VERSION = 1;

    // The zone stores this many unused node slots after the real nodes (ZoneCode: nodeCount + 128).
    constexpr unsigned GAMEWORLD_SPARE_NODES = 128;

    inline std::string GetSourceFileNameForAssetNameT6(const std::string& assetName)
    {
        return assetName + ".gameworld.json";
    }
} // namespace game_world
