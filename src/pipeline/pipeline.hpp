#pragma once

#include "media/video_transcoder.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace transcoder {

// One file to produce. See TranscodeOptions::quality.
struct PipelineOutput {
    std::filesystem::path file;
    std::optional<int> quality = std::nullopt;
};

struct PipelineOptions {
    double segment_seconds = 10.0;
    TranscodeOptions transcode;  // shared by all outputs, except for the quality

    // If set, called after each transcode with (transcodes done, transcodes in total).
    std::function<void(std::size_t, std::size_t)> on_progress;
};

struct PipelineResult {
    std::size_t segment_count = 0;
    int frame_count = 0;  // the same for every output

    // Wall-clock time of each step: the baseline for later phases.
    double split_seconds = 0.0;
    double transcode_seconds = 0.0;
    double merge_seconds = 0.0;
};

// Splits `input` once, transcodes every segment for every output one after another,
// and merges each output. Temporary files go in a folder next to the outputs and
// are deleted.
//
// The outputs must be different files in the same folder. They are only created or
// replaced once all of them are finished and none has lost frames. Throws std::invalid_argument for bad arguments, and MediaError,
// std::system_error or std::filesystem::filesystem_error on failure.
PipelineResult run_pipeline(const std::filesystem::path& input,
                            const std::vector<PipelineOutput>& outputs,
                            const PipelineOptions& options = {});

}  // namespace transcoder
