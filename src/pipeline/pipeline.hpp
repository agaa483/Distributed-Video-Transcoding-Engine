#pragma once

#include "media/video_transcoder.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>

namespace transcoder {

struct PipelineOptions {
    double segment_seconds = 10.0;
    TranscodeOptions transcode;

    // If set, called after each segment with (segments done, segments in total).
    std::function<void(std::size_t, std::size_t)> on_progress;
};

struct PipelineResult {
    std::size_t segment_count = 0;
    int frame_count = 0;

    // Wall-clock time of each step: the baseline for later phases.
    double split_seconds = 0.0;
    double transcode_seconds = 0.0;
    double merge_seconds = 0.0;
};

// Splits `input`, transcodes the segments one after another, and merges them into
// `output`. Temporary files go in a folder next to `output` and are deleted.
//
// `output` is only created or replaced if every step succeeds and no frames were
// lost. Throws std::invalid_argument for bad arguments, and MediaError,
// std::system_error or std::filesystem::filesystem_error on failure.
PipelineResult run_pipeline(const std::filesystem::path& input,
                            const std::filesystem::path& output,
                            const PipelineOptions& options = {});

}  // namespace transcoder
