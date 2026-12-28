#include "media/segmenter.hpp"

#include "test_media.hpp"

#include <fstream>

using transcoder::MediaError;
using transcoder::split_video;

class Segmenter : public MediaTest {};

TEST_F(Segmenter, SplitsAtKeyframesWithoutLosingFrames) {
    const auto segments = split_video(make_video("in.mp4"), dir_ / "parts", 2.0);

    // Keyframes are at 0, 1, 2, 3 and 4 s, so the cuts land at 2 s and 4 s.
    ASSERT_EQ(segments.size(), 3u);
    EXPECT_EQ(count_frames(segments[0]), 60);
    EXPECT_EQ(count_frames(segments[1]), 60);
    EXPECT_EQ(count_frames(segments[2]), 30);
    EXPECT_FALSE(has_audio(segments[0]));
}

TEST_F(Segmenter, SegmentsCannotBeShorterThanKeyframeSpacing) {
    const auto segments = split_video(make_video("in.mp4", false), dir_ / "parts", 0.25);
    EXPECT_EQ(segments.size(), 5u);  // one per keyframe, not 20
}

TEST_F(Segmenter, ShortVideoGivesOneSegment) {
    const auto segments = split_video(make_video("in.mp4", false), dir_ / "parts", 60.0);
    EXPECT_EQ(segments.size(), 1u);
}

TEST_F(Segmenter, RejectsBadArguments) {
    const auto input = make_video("in.mp4", false);
    EXPECT_THROW(split_video(input, dir_ / "parts", 0.0), std::invalid_argument);
    EXPECT_THROW(split_video(input, dir_, 2.0), std::invalid_argument);  // not empty
}

TEST_F(Segmenter, ThrowsWhenInputIsMissing) {
    EXPECT_THROW(split_video(dir_ / "missing.mp4", dir_ / "parts", 2.0), MediaError);
}
