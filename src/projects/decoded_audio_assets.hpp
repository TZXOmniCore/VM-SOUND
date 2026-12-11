#pragma once

#include "audio/wav_decoder.hpp"

#include <memory>
#include <string>
#include <unordered_map>

namespace vmsound::projects {

// Immutable decoded media is shared across regions and runtime tracks.
using DecodedAudioAssetMap =
    std::unordered_map<std::string, std::shared_ptr<const audio::DecodedAudioClip>>;

} // namespace vmsound::projects
