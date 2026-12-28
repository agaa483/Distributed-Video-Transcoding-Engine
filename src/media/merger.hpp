#pragma once

#include <filesystem>
#include <vector>

namespace transcoder {

// Joins `segments`, in the given order, into `output` without re-encoding, and
// adds the audio (if any) from `audio_source`, normally the original video.
//
// All segments must have been encoded with the same settings. Throws
// std::invalid_argument for bad arguments and MediaError if FFmpeg fails.
void merge_segments(const std::vector<std::filesystem::path>& segments,
                    const std::filesystem::path& audio_source,
                    const std::filesystem::path& output);

}  // namespace transcoder
