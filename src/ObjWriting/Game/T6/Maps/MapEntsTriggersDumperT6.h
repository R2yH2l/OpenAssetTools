#pragma once

#include "Dumping/AbstractAssetDumper.h"
#include "Game/T6/T6.h"

namespace map_ents
{
    // Writes the trigger shapes of T6 map ents to <ents file>.triggers.json.
    // The entity string itself is written by the shared map ents dumper.
    class TriggersDumperT6 final : public AbstractAssetDumper<T6::AssetMapEnts>
    {
    protected:
        void DumpAsset(AssetDumpingContext& context, const XAssetInfo<T6::AssetMapEnts::Type>& asset) override;
    };
} // namespace map_ents
