#include "pipeline/pipeline.hpp"

#include "media/media_probe.hpp"
#include "test_media.hpp"

#include <fstream>
#include <utility>
#include <vector>

using transcoder::MediaError;
using transcoder::PipelineOptions;
using transcoder::run_pipeline;

class Pipeline : public MediaTest {
protected:
    static PipelineOptions fast_options() {
        PipelineOptions options;
        options.segment_seconds = 2.0;
        options.transcode.preset = "ultrafast";
        return options;
    }
};

TEST_F(Pipeline, TranscodesWholeVideoAndCleansUp) {
    const auto input = make_video("in.mp4");
    const auto output = dir_ / "out.mp4";
    PipelineOptions options = fast_options();
    options.transcode.video_codec = "libx265";
    std::vector<std::pair<std::size_t, std::size_t>> progress;
    options.on_progress = [&](std::size_t done, std::size_t total) {
        progress.emplace_back(done, total);
    };

    const auto result = run_pipeline(input, output, options);

    EXPECT_EQ(result.segment_count, 3u);
    EXPECT_EQ(result.frame_count, 150);
    EXPECT_GT(result.transcode_seconds, 0.0);
    EXPECT_EQ(progress, (std::vector<std::pair<std::size_t, std::size_t>>{{1, 3}, {2, 3}, {3, 3}}));

    EXPECT_EQ(transcoder::probe_media(output).video_codec, "hevc");
    EXPECT_EQ(count_frames(output), 150);  // decodes, so independent of the pipeline's check
    EXPECT_TRUE(has_audio(output));
    EXPECT_EQ(files_in_dir(), 2);  // only in.mp4 and out.mp4
}

// With open GOPs, frames after a cut can depend on the previous segment. FFmpeg
// drops them without an error, so the pipeline has to notice.
TEST_F(Pipeline, RejectsVideoThatLosesFramesWhenSplit) {
    const auto input = dir_ / "open_gop.mp4";
    transcoder::run_ffmpeg(
        {"-f", "lavfi", "-i", "testsrc2=size=320x240:rate=30:duration=6", "-c:v", "libx264",
         "-x264-params", "open-gop=1:keyint=30:min-keyint=30:scenecut=0:b-adapt=0:bframes=3",
         "-pix_fmt", "yuv420p", transcoder::file_argument(input)});
    const auto output = dir_ / "out.mp4";
    std::ofstream(output) << "previous result";

    EXPECT_THROW(run_pipeline(input, output, fast_options()), MediaError);

    EXPECT_EQ(std::filesystem::file_size(output), 15u);  // untouched
    EXPECT_EQ(files_in_dir(), 2);
}

// Splitting would bring back the frames that trimming hid.
TEST_F(Pipeline, RejectsVideoWithHiddenFrames) {
    const auto input = make_video("in.mp4");
    const auto trimmed = dir_ / "trimmed.mp4";
    transcoder::run_ffmpeg({"-ss", "1.5", "-i", transcoder::file_argument(input), "-c",
                            "copy", transcoder::file_argument(trimmed)});

    EXPECT_THROW(run_pipeline(trimmed, dir_ / "out.mp4", fast_options()), MediaError);
    EXPECT_FALSE(std::filesystem::exists(dir_ / "out.mp4"));
}

TEST_F(Pipeline, RejectsBadInput) {
    EXPECT_THROW(run_pipeline(dir_ / "missing.mp4", dir_ / "out.mp4"), MediaError);

    const auto input = make_video("in.mp4", false);
    EXPECT_THROW(run_pipeline(input, input), std::invalid_argument);
    EXPECT_THROW(run_pipeline(input, dir_ / "no_such_folder" / "out.mp4"), std::system_error);
}
