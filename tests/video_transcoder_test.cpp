#include "media/video_transcoder.hpp"

#include "media/media_probe.hpp"
#include "test_media.hpp"

#include <fstream>

using transcoder::MediaError;
using transcoder::transcode;
using transcoder::TranscodeOptions;

class VideoTranscoder : public MediaTest {};

TEST_F(VideoTranscoder, ChangesCodecAndKeepsEverythingElse) {
    const auto input = make_video("in.mp4");
    const auto output = dir_ / "out.mp4";

    transcode(input, output, {.video_codec = "libx265", .crf = 28, .preset = "ultrafast"});

    const auto info = transcoder::probe_media(output);
    EXPECT_EQ(info.video_codec, "hevc");
    EXPECT_EQ(info.width, 320);
    EXPECT_EQ(info.height, 240);
    EXPECT_EQ(count_frames(output), 150);
    EXPECT_TRUE(has_audio(output));
}

TEST_F(VideoTranscoder, HigherCrfGivesSmallerFile) {
    const auto input = make_video("in.mp4", false);

    transcode(input, dir_ / "good.mp4", {.crf = 18});
    transcode(input, dir_ / "small.mp4", {.crf = 40});

    EXPECT_LT(std::filesystem::file_size(dir_ / "small.mp4"),
              std::filesystem::file_size(dir_ / "good.mp4"));
}

TEST_F(VideoTranscoder, FailureKeepsExistingOutputAndLeavesNoPartialFile) {
    const auto input = make_video("in.mp4", false);
    const auto output = dir_ / "out.mp4";
    std::ofstream(output) << "previous result";

    EXPECT_THROW(transcode(input, output, {.video_codec = "no-such-codec"}), MediaError);

    EXPECT_EQ(std::filesystem::file_size(output), 15u);
    EXPECT_EQ(files_in_dir(), 2);  // only in.mp4 and out.mp4
}

TEST_F(VideoTranscoder, RefusesToOverwriteItsInput) {
    const auto input = make_video("in.mp4", false);
    EXPECT_THROW(transcode(input, input), std::invalid_argument);
}
