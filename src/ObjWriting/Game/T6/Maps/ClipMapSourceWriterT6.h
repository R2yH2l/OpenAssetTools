#pragma once

#include "Game/T6/T6.h"

#include <ostream>

namespace clip_map
{
    // Writes the lossless clipMap source (see ClipMapSourceT6.h).
    // Throws std::runtime_error for data it cannot represent (e.g. dynamic entities, foreign pointers).
    void WriteClipMapSourceT6(std::ostream& stream, const T6::clipMap_t& clipMap);
} // namespace clip_map
