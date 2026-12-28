#include "media/merger.hpp"

#include "media/media_probe.hpp"
#include "media/segmenter.hpp"
#include "media/video_transcoder.hpp"
#include "test_media.hpp"

using transcoder::merge_segments;
using transcoder::split_video;
using transcoder::transcode;

class Merger : public MediaTest {};

// Components 2-5 together: split, transcode each part, merge.
TEST_F(Merger, RebuildsWholeVideoFromTranscodedSegments) {
    const auto input = make_video("in.mp4");
    const auto output = dir_ / "out.mp4";

    std::vector<std::filesystem::path> transcoded;
    for (const auto& segment : split_video(input, dir_ / "parts", 2.0)) {
        transcoded.push_back(dir_ / ("new_" + segment.filename().string()));
        transcode(segment, transcoded.back(),
                  {.video_codec = "libx265", .preset = "ultrafast"});
    }
    merge_segments(transcoded, input, output);

    const auto info = transcoder::probe_media(output);
    EXPECT_EQ(info.video_codec, "hevc");
    EXPECT_NEAR(info.duration_seconds, 5.0, 0.1);
    EXPECT_EQ(count_frames(output), 150);
    EXPECT_TRUE(has_audio(output));
}

TEST_F(Merger, WorksWithoutAudioAndCleansUp) {
    const auto input = make_video("in.mp4", false);
    const auto segments = split_video(input, dir_ / "parts", 2.0);

    merge_segments(segments, input, dir_ / "out.mp4");

    EXPECT_EQ(count_frames(dir_ / "out.mp4"), 150);
    EXPECT_FALSE(has_audio(dir_ / "out.mp4"));
    EXPECT_EQ(files_in_dir(), 3);  // only in.mp4, parts and out.mp4
}

TEST_F(Merger, RejectsMissingOrNoSegments) {
    const auto input = make_video("in.mp4", false);
    auto segments = split_video(input, dir_ / "parts", 2.0);
    std::filesystem::remove(segments[1]);

    EXPECT_THROW(merge_segments(segments, input, dir_ / "out.mp4"), std::invalid_argument);
    EXPECT_THROW(merge_segments({}, input, dir_ / "out.mp4"), std::invalid_argument);
    EXPECT_FALSE(std::filesystem::exists(dir_ / "out.mp4"));
}
