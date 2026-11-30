#pragma once

#include "Dumping/AbstractAssetDumper.h"
#include "Game/T6/T6.h"

namespace clip_map
{
    // Writes <name>.collision.json (brushes, planes, bsp, submodels, static models)
    // and <name>.collision.glb (brush hulls and collision triangles).
    void DumpClipMapT6(AssetDumpingContext& context, const T6::clipMap_t& clipMap, const std::string& assetName);

    class DumperT6 final : public AbstractAssetDumper<T6::AssetClipMap>
    {
    protected:
        void DumpAsset(AssetDumpingContext& context, const XAssetInfo<T6::AssetClipMap::Type>& asset) override;
    };

    class PvsDumperT6 final : public AbstractAssetDumper<T6::AssetClipMapPvs>
    {
    protected:
        void DumpAsset(AssetDumpingContext& context, const XAssetInfo<T6::AssetClipMapPvs::Type>& asset) override;
    };
} // namespace clip_map
