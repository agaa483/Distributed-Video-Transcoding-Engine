#pragma once

#include "process/process_runner.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

// Helpers shared by the media components.
namespace transcoder {

// FFmpeg or FFprobe ran but failed, or produced something we cannot use.
class MediaError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Deletes a file when destroyed. Does nothing if the file no longer exists.
class TemporaryFile {
public:
    explicit TemporaryFile(std::filesystem::path path) : path_(std::move(path)) {}
    ~TemporaryFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

// Formats a path so FFmpeg cannot mistake it for an option ("-x.mp4") or a
// protocol ("a:b.mp4").
std::string file_argument(const std::filesystem::path& path);

// Runs a command and returns its result. Throws MediaError if it fails.
ProcessResult run_checked(const std::vector<std::string>& args);

// Runs "ffmpeg <common options> <args>".
void run_ffmpeg(const std::vector<std::string>& args);

// Like run_ffmpeg, but writes to a temporary file that is renamed to `output`
// only on success, so `output` is never half-written.
void run_ffmpeg_to_file(std::vector<std::string> args, const std::filesystem::path& output);

// Throws std::invalid_argument if both paths are the same existing file.
void require_different_files(const std::filesystem::path& input,
                             const std::filesystem::path& output);

}  // namespace transcoder
