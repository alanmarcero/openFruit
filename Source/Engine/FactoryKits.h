#pragma once

#include "Sample.h"
#include "Types.h"

#include <array>

namespace openfruit::engine {

using Kit = std::array<SamplePtr, kMaxTracks>;

// The 16 synthesised "Citrus" sounds (session factoryKit = 2). Built once, shared, immutable.
[[nodiscard]] const Kit& citrusKit();

// The original kit ("808 kick" ...), used by sessions without factoryKit or with factoryKit = 1.
[[nodiscard]] const Kit& legacyKit();

} // namespace openfruit::engine
