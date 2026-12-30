#include "process/process_runner.hpp"
#include "test_media.hpp"

using transcoder::run_process;

class Cli : public MediaTest {};

TEST_F(Cli, TranscodesFile) {
    const auto input = make_video("in.mp4");
    const auto output = dir_ / "out.mp4";

    const auto result = run_process({TRANSCODER_PATH, input.string(), output.string(),
                                     "--segment-seconds", "2", "--preset", "ultrafast"});

    EXPECT_EQ(result.exit_code, 0) << result.stderr_text;
    EXPECT_NE(result.stdout_text.find("150 frames, 3 segments"), std::string::npos);
    EXPECT_EQ(count_frames(output), 150);
}

TEST_F(Cli, WrongUsageExitsWithTwo) {
    const std::vector<std::vector<std::string>> bad_commands{
        {TRANSCODER_PATH},
        {TRANSCODER_PATH, "in.mp4"},
        {TRANSCODER_PATH, "in.mp4", "out.mp4", "--crf"},
        {TRANSCODER_PATH, "in.mp4", "out.mp4", "--crf", "12abc"},
        {TRANSCODER_PATH, "in.mp4", "out.mp4", "--no-such-option", "1"},
        {TRANSCODER_PATH, "in.mp4", "out", "--qualities", "720,abc"},
        {TRANSCODER_PATH, "in.mp4", "out", "--qualities", "721"},
        {TRANSCODER_PATH, "in.mp4", "out", "--qualities", ""},
    };
    for (const auto& command : bad_commands) {
        const auto result = run_process(command);
        EXPECT_EQ(result.exit_code, 2);
        EXPECT_NE(result.stderr_text.find("Usage:"), std::string::npos);
    }
}

TEST_F(Cli, FailureExitsWithOne) {
    const auto result = run_process(
        {TRANSCODER_PATH, (dir_ / "missing.mp4").string(), (dir_ / "out.mp4").string()});
    EXPECT_EQ(result.exit_code, 1);
    EXPECT_NE(result.stderr_text.find("Error:"), std::string::npos);
}

TEST_F(Cli, MakesOneFilePerQualityAndSkipsLargerOnes) {
    const auto input = make_video("in.mp4");  // 240p
    const auto folder = dir_ / "out";

    const auto result = run_process({TRANSCODER_PATH, input.string(), folder.string(),
                                     "--qualities", "480,240,120", "--preset", "ultrafast"});

    EXPECT_EQ(result.exit_code, 0) << result.stderr_text;
    EXPECT_NE(result.stdout_text.find("Skipping 480p"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(folder / "480p.mp4"));
    EXPECT_EQ(count_frames(folder / "240p.mp4"), 150);
    EXPECT_EQ(count_frames(folder / "120p.mp4"), 150);
}

TEST_F(Cli, FailsIfEveryQualityIsLargerThanOriginal) {
    const auto input = make_video("in.mp4", false);
    const auto result = run_process(
        {TRANSCODER_PATH, input.string(), (dir_ / "out").string(), "--qualities", "1080"});
    EXPECT_EQ(result.exit_code, 1);
}
