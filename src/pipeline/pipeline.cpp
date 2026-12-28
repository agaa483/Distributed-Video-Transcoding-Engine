#include "pipeline/pipeline.hpp"

#include "media/ffmpeg_command.hpp"
#include "media/media_probe.hpp"
#include "media/merger.hpp"
#include "media/segmenter.hpp"

#include <stdlib.h>  // mkdtemp
#include <unistd.h>  // mkdtemp on macOS

#include <cerrno>
#include <chrono>
#include <string>
#include <system_error>
#include <vector>

namespace transcoder {
namespace {

// Creates a uniquely named folder inside `parent`, and deletes it with everything
// in it when destroyed.
class TemporaryDirectory {
public:
    explicit TemporaryDirectory(const std::filesystem::path& parent) {
        // mkdtemp replaces the X's with characters that make the name unique.
        std::string name = (parent / "transcoder-XXXXXX").string();
        if (::mkdtemp(name.data()) == nullptr) {
            throw std::system_error(errno, std::generic_category(),
                                    "cannot create a folder in " + parent.string());
        }
        path_ = name;
    }

    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

// Measures the time since it was created or last read.
class Stopwatch {
public:
    double lap() {
        const auto now = Clock::now();
        const std::chrono::duration<double> elapsed = now - start_;
        start_ = now;
        return elapsed.count();
    }

private:
    // steady_clock never jumps, unlike the wall clock, which can be adjusted.
    using Clock = std::chrono::steady_clock;
    Clock::time_point start_ = Clock::now();
};

}  // namespace

PipelineResult run_pipeline(const std::filesystem::path& input,
                            const std::filesystem::path& output,
                            const PipelineOptions& options) {
    require_different_files(input, output);
    probe_media(input);  // fail early if this is not a usable video

    // Next to the output, so that the final rename stays on one disk.
    const TemporaryDirectory work(std::filesystem::absolute(output).parent_path());
    const std::filesystem::path transcoded_dir = work.path() / "transcoded";
    std::filesystem::create_directory(transcoded_dir);

    PipelineResult result;
    Stopwatch stopwatch;

    const auto segments =
        split_video(input, work.path() / "source", options.segment_seconds);
    result.segment_count = segments.size();
    result.split_seconds = stopwatch.lap();

    std::vector<std::filesystem::path> transcoded;
    for (const auto& segment : segments) {
        transcoded.push_back(transcoded_dir / segment.filename());
        transcode(segment, transcoded.back(), options.transcode);
        if (options.on_progress) {
            options.on_progress(transcoded.size(), segments.size());
        }
    }
    result.transcode_seconds = stopwatch.lap();

    // Merge into the temporary folder first, so a bad result is never published.
    const std::filesystem::path merged = work.path() / ("merged" + output.extension().string());
    merge_segments(transcoded, input, merged);
    result.merge_seconds = stopwatch.lap();

    const int expected_frames = count_visible_frames(input);
    result.frame_count = count_visible_frames(merged);
    if (result.frame_count != expected_frames) {
        throw MediaError("frame count changed from " + std::to_string(expected_frames) +
                         " to " + std::to_string(result.frame_count) +
                         "; this video cannot be split safely, so no output was written");
    }

    std::filesystem::rename(merged, output);
    return result;
}

}  // namespace transcoder
