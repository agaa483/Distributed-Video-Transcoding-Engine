#include "media/media_probe.hpp"
#include "pipeline/pipeline.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr const char* kUsage =
    "Usage: transcoder <input> <output file> [options]\n"
    "       transcoder <input> <output folder> --qualities 1080,720,480,360 [options]\n"
    "\n"
    "Options:\n"
    "  --qualities LIST      make one file per quality, such as 720p.mp4\n"
    "  --segment-seconds N   approximate segment length (default 10)\n"
    "  --codec NAME          FFmpeg video encoder (default libx264)\n"
    "  --crf N               quality, lower is better (default 23)\n"
    "  --preset NAME         encoder speed (default medium)\n";

struct CommandLine {
    std::string input;
    std::string output;
    std::vector<int> qualities;  // empty: one output file at the original size
    transcoder::PipelineOptions options;
};

// Converts text to a number with `convert` (std::stoi or std::stod), rejecting
// leftovers such as the "abc" in "12abc".
template <typename Convert>
auto parse_number(const std::string& option, const std::string& text, Convert convert) {
    try {
        std::size_t used = 0;
        const auto value = convert(text, &used);
        if (used == text.size()) return value;
    } catch (const std::logic_error&) {
        // Not a number, or out of range: report it below.
    }
    throw std::invalid_argument("invalid value for " + option + ": " + text);
}

int parse_int(const std::string& option, const std::string& text) {
    return parse_number(option, text,
                        [](const std::string& s, std::size_t* n) { return std::stoi(s, n); });
}

// Parses a list such as "1080,720".
std::vector<int> parse_qualities(const std::string& option, const std::string& text) {
    std::vector<int> qualities;
    std::istringstream items(text);
    std::string item;
    while (std::getline(items, item, ',')) {
        const int quality = parse_int(option, item);
        if (quality <= 0 || quality % 2 != 0) {  // most encoders need even sizes
            throw std::invalid_argument("quality must be a positive even number: " + item);
        }
        qualities.push_back(quality);
    }
    if (qualities.empty()) {
        throw std::invalid_argument("missing value for " + option);
    }
    return qualities;
}

CommandLine parse_command_line(const std::vector<std::string>& args) {
    CommandLine command;
    std::vector<std::string> files;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (!arg.starts_with("--")) {
            files.push_back(arg);
            continue;
        }
        if (i + 1 == args.size()) {
            throw std::invalid_argument("missing value for " + arg);
        }
        const std::string& value = args[++i];

        if (arg == "--segment-seconds") {
            command.options.segment_seconds = parse_number(
                arg, value, [](const std::string& s, std::size_t* n) { return std::stod(s, n); });
        } else if (arg == "--crf") {
            command.options.transcode.crf = parse_int(arg, value);
        } else if (arg == "--qualities") {
            command.qualities = parse_qualities(arg, value);
        } else if (arg == "--codec") {
            command.options.transcode.video_codec = value;
        } else if (arg == "--preset") {
            command.options.transcode.preset = value;
        } else {
            throw std::invalid_argument("unknown option: " + arg);
        }
    }

    if (files.size() != 2) {
        throw std::invalid_argument("expected one input and one output file");
    }
    command.input = files[0];
    command.output = files[1];
    return command;
}

// Decides which files to make. Qualities above the original are skipped, because
// enlarging a video makes the file bigger without adding detail.
std::vector<transcoder::PipelineOutput> choose_outputs(const CommandLine& command) {
    if (command.qualities.empty()) {
        return {transcoder::PipelineOutput{command.output}};
    }

    const transcoder::MediaInfo info = transcoder::probe_media(command.input);
    const int original = std::min(info.width, info.height);

    std::vector<transcoder::PipelineOutput> outputs;
    for (int quality : command.qualities) {
        const std::string name = std::to_string(quality) + "p";
        if (quality > original) {
            std::cout << "Skipping " << name << ": the original is only " << original << "p\n";
        } else {
            outputs.push_back({std::filesystem::path(command.output) / (name + ".mp4"), quality});
        }
    }
    if (outputs.empty()) {
        throw std::runtime_error("every requested quality is larger than the original");
    }
    std::filesystem::create_directories(command.output);
    return outputs;
}

}  // namespace

// Exit codes: 0 success, 1 transcoding failed, 2 wrong usage.
int main(int argc, char* argv[]) {
    CommandLine command;
    try {
        command = parse_command_line(std::vector<std::string>(argv + 1, argv + argc));
    } catch (const std::invalid_argument& error) {
        std::cerr << "Error: " << error.what() << "\n\n" << kUsage;
        return 2;
    }

    command.options.on_progress = [](std::size_t done, std::size_t total) {
        std::cout << "Transcoded " << done << "/" << total << std::endl;
    };

    try {
        const auto outputs = choose_outputs(command);
        const transcoder::PipelineResult result =
            transcoder::run_pipeline(command.input, outputs, command.options);
        for (const auto& output : outputs) {
            std::cout << "Wrote " << output.file.string() << '\n';
        }
        std::cout << result.frame_count << " frames, " << result.segment_count << " segments\n"
                  << "Split:     " << result.split_seconds << " s\n"
                  << "Transcode: " << result.transcode_seconds << " s\n"
                  << "Merge:     " << result.merge_seconds << " s\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
