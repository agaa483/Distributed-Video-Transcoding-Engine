#include "pipeline/pipeline.hpp"

#include "media/ffmpeg_command.hpp"
#include "media/media_probe.hpp"
#include "media/merger.hpp"
#include "media/segmenter.hpp"

#include <stdlib.h>  // mkdtemp
#include <unistd.h>  // mkdtemp on macOS

#include <cerrno>
#include <chrono>
#include <set>
#include <stdexcept>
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

void check_outputs(const std::filesystem::path& input,
                   const std::vector<PipelineOutput>& outputs) {
    if (outputs.empty()) {
        throw std::invalid_argument("run_pipeline: no outputs");
    }
    std::set<std::filesystem::path> files;
    for (const PipelineOutput& output : outputs) {
        require_different_files(input, output.file);
        if (output.file.parent_path() != outputs.front().file.parent_path()) {
            throw std::invalid_argument("outputs must be in the same folder");
        }
        if (!files.insert(output.file).second) {  // false if it was already there
            throw std::invalid_argument("duplicate output: " + output.file.string());
        }
    }
}

void check_frame_count(const std::filesystem::path& file, int expected) {
    const int actual = count_visible_frames(file);
    if (actual != expected) {
        throw MediaError("frame count changed from " + std::to_string(expected) + " to " +
                         std::to_string(actual) +
                         "; this video cannot be split safely, so no output was written");
    }
}

}  // namespace

PipelineResult run_pipeline(const std::filesystem::path& input,
                            const std::vector<PipelineOutput>& outputs,
                            const PipelineOptions& options) {
    check_outputs(input, outputs);
    probe_media(input);  // fail early if this is not a usable video

    // Next to the outputs, so that the final renames stay on one disk.
    const TemporaryDirectory work(
        std::filesystem::absolute(outputs.front().file).parent_path());

    PipelineResult result;
    Stopwatch stopwatch;

    const auto segments =
        split_video(input, work.path() / "source", options.segment_seconds);
    result.segment_count = segments.size();
    result.split_seconds = stopwatch.lap();

    // transcoded[i] holds the segments of outputs[i], in playback order.
    std::vector<std::vector<std::filesystem::path>> transcoded(outputs.size());
    const std::size_t total = outputs.size() * segments.size();
    std::size_t done = 0;
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        const std::filesystem::path folder = work.path() / ("output_" + std::to_string(i));
        std::filesystem::create_directory(folder);
        TranscodeOptions transcode_options = options.transcode;
        transcode_options.quality = outputs[i].quality;

        for (const auto& segment : segments) {
            transcoded[i].push_back(folder / segment.filename());
            transcode(segment, transcoded[i].back(), transcode_options);
            ++done;
            if (options.on_progress) {
                options.on_progress(done, total);
            }
        }
    }
    result.transcode_seconds = stopwatch.lap();

    // Merge into the temporary folder first, so a bad result is never published.
    std::vector<std::filesystem::path> merged;
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        merged.push_back(work.path() / ("merged_" + std::to_string(i) +
                                        outputs[i].file.extension().string()));
        merge_segments(transcoded[i], input, merged.back());
    }
    result.merge_seconds = stopwatch.lap();

    result.frame_count = count_visible_frames(input);
    for (const auto& file : merged) {
        check_frame_count(file, result.frame_count);
    }

    for (std::size_t i = 0; i < outputs.size(); ++i) {
        std::filesystem::rename(merged[i], outputs[i].file);
    }
    return result;
}

}  // namespace transcoder
