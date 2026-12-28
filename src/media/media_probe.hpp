#pragma once

#include <filesystem>
#include <string>

namespace transcoder {

struct MediaInfo {
    double duration_seconds = 0.0;
    std::string video_codec;
    int width = 0;
    int height = 0;
};

// Reads the properties of a file's first video stream using FFprobe.
// Throws MediaError if the file cannot be read or contains no video.
MediaInfo probe_media(const std::filesystem::path& input);

// Counts the frames a player would show, without decoding the video.
// Throws MediaError if the file cannot be read.
int count_visible_frames(const std::filesystem::path& input);

}  // namespace transcoder
