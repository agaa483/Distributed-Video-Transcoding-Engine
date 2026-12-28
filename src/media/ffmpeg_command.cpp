#include "media/ffmpeg_command.hpp"

#include <utility>

namespace transcoder {

std::string file_argument(const std::filesystem::path& path) {
    return "file:" + path.string();
}

ProcessResult run_checked(const std::vector<std::string>& args) {
    ProcessResult result = run_process(args);
    if (result.succeeded()) {
        return result;
    }

    std::string message = args[0];
    if (result.term_signal) {
        message += " was killed by signal " + std::to_string(*result.term_signal);
    } else {
        message += " failed with exit code " + std::to_string(result.exit_code.value_or(-1));
    }
    throw MediaError(message + ": " + result.stderr_text);
}

void run_ffmpeg(const std::vector<std::string>& args) {
    // -y: overwrite existing files instead of asking.
    std::vector<std::string> command{"ffmpeg", "-hide_banner", "-loglevel", "error", "-y"};
    command.insert(command.end(), args.begin(), args.end());
    run_checked(command);
}

void run_ffmpeg_to_file(std::vector<std::string> args, const std::filesystem::path& output) {
    // Keep the extension last: FFmpeg uses it to choose the file format.
    std::filesystem::path partial_path = output;
    partial_path.replace_filename(output.stem().string() + ".partial" +
                                  output.extension().string());
    const TemporaryFile partial(partial_path);

    args.push_back(file_argument(partial.path()));
    run_ffmpeg(args);
    std::filesystem::rename(partial.path(), output);
}

void require_different_files(const std::filesystem::path& input,
                             const std::filesystem::path& output) {
    std::error_code ignored;  // set when either file does not exist
    if (std::filesystem::equivalent(input, output, ignored)) {
        throw std::invalid_argument("output would overwrite input: " + input.string());
    }
}

}  // namespace transcoder
