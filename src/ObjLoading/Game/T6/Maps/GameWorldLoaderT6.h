#pragma once

#include "Asset/IAssetCreator.h"
#include "Game/T6/T6.h"
#include "SearchPath/ISearchPath.h"
#include "Utils/MemoryManager.h"
#include "Zone/Zone.h"

#include <memory>

namespace game_world
{
    // Builds a T6 GameWorldSp / GameWorldMp from the lossless <name>.gameworld.json written by the unlinker.
    std::unique_ptr<AssetCreator<T6::AssetGameWorldSp>> CreateSpLoaderT6(MemoryManager& memory, ISearchPath& searchPath, Zone& zone);
    std::unique_ptr<AssetCreator<T6::AssetGameWorldMp>> CreateMpLoaderT6(MemoryManager& memory, ISearchPath& searchPath, Zone& zone);
} // namespace game_world
