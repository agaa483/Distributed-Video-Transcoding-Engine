#include "pipeline/pipeline.hpp"

#include <cstddef>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr const char* kUsage =
    "Usage: transcoder <input> <output> [options]\n"
    "\n"
    "Options:\n"
    "  --segment-seconds N   approximate segment length (default 10)\n"
    "  --codec NAME          FFmpeg video encoder (default libx264)\n"
    "  --crf N               quality, lower is better (default 23)\n"
    "  --preset NAME         encoder speed (default medium)\n";

struct CommandLine {
    std::string input;
    std::string output;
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
            command.options.transcode.crf = parse_number(
                arg, value, [](const std::string& s, std::size_t* n) { return std::stoi(s, n); });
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
        std::cout << "Transcoded segment " << done << "/" << total << std::endl;
    };

    try {
        const transcoder::PipelineResult result =
            transcoder::run_pipeline(command.input, command.output, command.options);
        std::cout << "Wrote " << command.output << " (" << result.frame_count << " frames, "
                  << result.segment_count << " segments)\n"
                  << "Split:     " << result.split_seconds << " s\n"
                  << "Transcode: " << result.transcode_seconds << " s\n"
                  << "Merge:     " << result.merge_seconds << " s\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
