#include "media/media_probe.hpp"

#include "media/ffmpeg_command.hpp"

#include <map>
#include <sstream>

namespace transcoder {
namespace {

// Parses lines such as "width=1920" into a map.
std::map<std::string, std::string> parse_key_values(const std::string& text) {
    std::map<std::string, std::string> values;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const std::size_t equals = line.find('=');
        if (equals != std::string::npos) {
            values[line.substr(0, equals)] = line.substr(equals + 1);
        }
    }
    return values;
}

}  // namespace

MediaInfo probe_media(const std::filesystem::path& input) {
    // Capital V means real video streams only, not embedded cover art.
    const ProcessResult result = run_checked(
        {"ffprobe", "-v", "error", "-select_streams", "V:0", "-show_entries",
         "stream=codec_name,width,height:format=duration", "-of",
         "default=noprint_wrappers=1", "-i", file_argument(input)});

    const auto values = parse_key_values(result.stdout_text);
    if (!values.contains("codec_name")) {
        throw MediaError("no video stream in " + input.string());
    }

    try {
        MediaInfo info;
        info.video_codec = values.at("codec_name");
        info.width = std::stoi(values.at("width"));
        info.height = std::stoi(values.at("height"));
        info.duration_seconds = std::stod(values.at("duration"));
        return info;
    } catch (const std::logic_error&) {
        // at() found no such key, or stoi/stod got text such as "N/A".
        throw MediaError("incomplete video information for " + input.string());
    }
}

int count_visible_frames(const std::filesystem::path& input) {
    const ProcessResult result = run_checked(
        {"ffprobe", "-v", "error", "-select_streams", "V:0", "-show_entries",
         "packet=flags", "-of", "csv=p=0", "-i", file_argument(input)});

    // One line of flags per frame. D (discard) marks frames that are stored but
    // hidden, which happens when a video was trimmed without re-encoding.
    int count = 0;
    std::istringstream lines(result.stdout_text);
    std::string flags;
    while (std::getline(lines, flags)) {
        if (!flags.empty() && flags.find('D') == std::string::npos) {
            ++count;
        }
    }
    return count;
}

}  // namespace transcoder
