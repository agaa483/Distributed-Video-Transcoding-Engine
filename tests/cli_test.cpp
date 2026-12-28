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
