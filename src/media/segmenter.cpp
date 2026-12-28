#include "media/segmenter.hpp"

#include "media/ffmpeg_command.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace transcoder {
namespace {

// FFmpeg replaces %06d in the output name with the segment number, so a literal
// % in the directory name has to be written as %%.
std::string escape_percent(const std::string& text) {
    std::string escaped;
    for (char c : text) {
        escaped += c;
        if (c == '%') escaped += '%';
    }
    return escaped;
}

}  // namespace

std::vector<std::filesystem::path> split_video(const std::filesystem::path& input,
                                               const std::filesystem::path& output_dir,
                                               double segment_seconds) {
    if (!(segment_seconds > 0)) {  // written this way to reject NaN too
        throw std::invalid_argument("segment_seconds must be positive");
    }
    std::filesystem::create_directories(output_dir);
    if (!std::filesystem::is_empty(output_dir)) {
        // Old segments would get mixed up with the new ones.
        throw std::invalid_argument("directory is not empty: " + output_dir.string());
    }

    const std::string pattern =
        escape_percent(file_argument(output_dir)) + "/segment_%06d.mp4";
    run_ffmpeg({"-i", file_argument(input),
                "-map", "0:V:0", "-c", "copy",
                "-f", "segment",
                "-segment_time", std::to_string(segment_seconds),
                // Accept keyframes up to 50 ms early. Without this, FFmpeg can skip a
                // keyframe exactly on the boundary and make the segment too long.
                "-segment_time_delta", "0.05",
                "-reset_timestamps", "1",  // each segment starts at time 0
                pattern});

    std::vector<std::filesystem::path> segments;
    for (const auto& entry : std::filesystem::directory_iterator(output_dir)) {
        segments.push_back(entry.path());
    }
    if (segments.empty()) {
        throw MediaError("no segments were produced from " + input.string());
    }
    // Directory order is unspecified. Zero-padded names sort in playback order.
    std::sort(segments.begin(), segments.end());
    return segments;
}

}  // namespace transcoder
