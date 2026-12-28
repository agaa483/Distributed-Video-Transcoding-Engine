#include "media/media_probe.hpp"

#include "test_media.hpp"

#include <fstream>

using transcoder::count_visible_frames;
using transcoder::MediaError;
using transcoder::MediaInfo;
using transcoder::probe_media;

class MediaProbe : public MediaTest {};

TEST_F(MediaProbe, ReadsVideoProperties) {
    const MediaInfo info = probe_media(make_video("in.mp4"));

    EXPECT_EQ(info.video_codec, "h264");
    EXPECT_EQ(info.width, 320);
    EXPECT_EQ(info.height, 240);
    EXPECT_NEAR(info.duration_seconds, 5.0, 0.1);
}

TEST_F(MediaProbe, ThrowsWhenFileIsMissing) {
    EXPECT_THROW(probe_media(dir_ / "missing.mp4"), MediaError);
}

TEST_F(MediaProbe, ThrowsWhenFileIsNotMedia) {
    const auto path = dir_ / "text.mp4";
    std::ofstream(path) << "this is not a video";
    EXPECT_THROW(probe_media(path), MediaError);
}

TEST_F(MediaProbe, ThrowsWhenFileHasNoVideo) {
    const auto path = dir_ / "sound.wav";
    transcoder::run_ffmpeg(
        {"-f", "lavfi", "-i", "sine=duration=1", transcoder::file_argument(path)});
    EXPECT_THROW(probe_media(path), MediaError);
}

TEST_F(MediaProbe, CountsFramesButNotHiddenOnes) {
    const auto input = make_video("in.mp4");
    EXPECT_EQ(count_visible_frames(input), 150);

    // Copying from 1.5 s has to start at the 1 s keyframe, so FFmpeg keeps the
    // extra half second in the file but marks it hidden.
    const auto trimmed = dir_ / "trimmed.mp4";
    transcoder::run_ffmpeg({"-ss", "1.5", "-i", transcoder::file_argument(input), "-c",
                            "copy", transcoder::file_argument(trimmed)});
    EXPECT_EQ(count_visible_frames(trimmed), 105);  // 3.5 s at 30 fps
}
