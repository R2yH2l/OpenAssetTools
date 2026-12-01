#pragma once

#include "Asset/IAssetCreator.h"
#include "Game/T6/T6.h"
#include "SearchPath/ISearchPath.h"
#include "Utils/MemoryManager.h"

#include <memory>

namespace clip_map
{
    // Builds a T6 clipMap from the lossless <name>.clipmap.json written by the unlinker.
    std::unique_ptr<AssetCreator<T6::AssetClipMap>> CreateLoaderT6(MemoryManager& memory, ISearchPath& searchPath);
    std::unique_ptr<AssetCreator<T6::AssetClipMapPvs>> CreatePvsLoaderT6(MemoryManager& memory, ISearchPath& searchPath);
} // namespace clip_map
