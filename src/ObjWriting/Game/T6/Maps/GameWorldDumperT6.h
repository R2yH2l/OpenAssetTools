#pragma once

#include "Dumping/AbstractAssetDumper.h"
#include "Game/T6/T6.h"
#include "Zone/ZoneScriptStrings.h"

#include <ostream>

namespace game_world
{
    // Writes the lossless path network source (see GameWorldSourceT6.h).
    // Throws std::runtime_error for data it cannot represent (e.g. foreign pointers).
    void WriteGameWorldSourceT6(std::ostream& stream, const char* name, const T6::PathData& path, const ZoneScriptStrings* scriptStrings);

    void DumpGameWorldT6(AssetDumpingContext& context, const char* name, const T6::PathData& path, const std::string& assetName);

    class SpDumperT6 final : public AbstractAssetDumper<T6::AssetGameWorldSp>
    {
    protected:
        void DumpAsset(AssetDumpingContext& context, const XAssetInfo<T6::AssetGameWorldSp::Type>& asset) override;
    };

    class MpDumperT6 final : public AbstractAssetDumper<T6::AssetGameWorldMp>
    {
    protected:
        void DumpAsset(AssetDumpingContext& context, const XAssetInfo<T6::AssetGameWorldMp::Type>& asset) override;
    };
} // namespace game_world
