#pragma once

#include "Game/T6/T6.h"
#include "Zone/ZoneScriptStrings.h"

#include <ostream>

namespace clip_map
{
    // Writes the lossless clipMap source (see ClipMapSourceT6.h).
    // scriptStrings resolves script string fields (dynamic entity targetnames); may be null if there are none.
    // Throws std::runtime_error for data it cannot represent (e.g. foreign pointers).
    void WriteClipMapSourceT6(std::ostream& stream, const T6::clipMap_t& clipMap, const ZoneScriptStrings* scriptStrings);
} // namespace clip_map
