#pragma once

#include <filesystem>
#include <string>

namespace transcoder {

struct TranscodeOptions {
    std::string video_codec = "libx264";  // FFmpeg encoder name
    int crf = 23;                         // quality: lower is better and larger
    std::string preset = "medium";        // speed: slower gives smaller files
};

// Re-encodes the video in `input` and writes it to `output`, whose extension
// selects the file format. Audio, if any, is copied unchanged.
// Throws MediaError on failure, leaving any existing `output` untouched.
void transcode(const std::filesystem::path& input, const std::filesystem::path& output,
               const TranscodeOptions& options = {});

}  // namespace transcoder
