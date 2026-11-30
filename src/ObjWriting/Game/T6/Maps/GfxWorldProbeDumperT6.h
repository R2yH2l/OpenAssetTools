#pragma once

#include "Dumping/AbstractAssetDumper.h"
#include "Game/T6/T6.h"

namespace gfx_world
{
    // Research dumper: writes <name>.gfxworld_probe.txt with counts, raw vertex bytes and
    // tests of vertex layout hypotheses against surface bounds. Not a real export yet.
    class ProbeDumperT6 final : public AbstractAssetDumper<T6::AssetGfxWorld>
    {
    protected:
        void DumpAsset(AssetDumpingContext& context, const XAssetInfo<T6::AssetGfxWorld::Type>& asset) override;
    };
} // namespace gfx_world
