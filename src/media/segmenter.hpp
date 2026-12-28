#pragma once

#include <filesystem>
#include <vector>

namespace transcoder {

// Splits the video in `input` into files in `output_dir` and returns them in
// playback order. Audio is left out: merge_segments takes it from the original.
//
// The video is cut without re-encoding, which is only possible at keyframes, so
// segments can be longer than `segment_seconds`.
//
// `output_dir` is created if needed and must be empty. Throws
// std::invalid_argument for bad arguments and MediaError if FFmpeg fails.
std::vector<std::filesystem::path> split_video(const std::filesystem::path& input,
                                               const std::filesystem::path& output_dir,
                                               double segment_seconds);

}  // namespace transcoder
