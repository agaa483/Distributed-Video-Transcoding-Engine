#include "media/merger.hpp"

#include "media/ffmpeg_command.hpp"

#include <fstream>
#include <stdexcept>
#include <string>

namespace transcoder {
namespace {

// Quotes a path for FFmpeg's list file. A quote inside the path becomes '\''.
std::string quote(const std::string& text) {
    std::string quoted = "'";
    for (char c : text) {
        if (c == '\'') {
            quoted += "'\\''";
        } else {
            quoted += c;
        }
    }
    return quoted + "'";
}

void write_segment_list(const std::vector<std::filesystem::path>& segments,
                        const std::filesystem::path& list_path) {
    std::ofstream list(list_path);
    for (const auto& segment : segments) {
        // Absolute, because FFmpeg resolves relative paths from the list's folder.
        list << "file " << quote(std::filesystem::absolute(segment).string()) << '\n';
    }
    list.close();
    if (!list) {
        throw std::runtime_error("cannot write " + list_path.string());
    }
}

}  // namespace

void merge_segments(const std::vector<std::filesystem::path>& segments,
                    const std::filesystem::path& audio_source,
                    const std::filesystem::path& output) {
    if (segments.empty()) {
        throw std::invalid_argument("merge_segments: no segments");
    }
    // A missing segment must be an error, never a silent gap in the video.
    for (const auto& segment : segments) {
        if (!std::filesystem::exists(segment)) {
            throw std::invalid_argument("missing segment: " + segment.string());
        }
    }
    require_different_files(audio_source, output);

    const TemporaryFile list(output.string() + ".segments.txt");
    write_segment_list(segments, list.path());

    // Input 0 is the joined segments and input 1 is the audio source.
    // "-safe 0" allows absolute paths in the list.
    run_ffmpeg_to_file({"-f", "concat", "-safe", "0", "-i", file_argument(list.path()),
                        "-i", file_argument(audio_source),
                        "-map", "0:V:0", "-map", "1:a?",
                        "-c", "copy"},
                       output);
}

}  // namespace transcoder
