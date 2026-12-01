#pragma once

#include "Asset/IAssetCreator.h"
#include "Game/T6/T6.h"
#include "SearchPath/ISearchPath.h"
#include "Utils/MemoryManager.h"

#include <memory>

namespace map_ents
{
    // Loads T6 map ents from <name>.ents plus the trigger shapes in <name>.ents.triggers.json.
    std::unique_ptr<AssetCreator<T6::AssetMapEnts>> CreateLoaderT6(MemoryManager& memory, ISearchPath& searchPath);
} // namespace map_ents
