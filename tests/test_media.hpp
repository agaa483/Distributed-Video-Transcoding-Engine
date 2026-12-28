#pragma once

#include "media/ffmpeg_command.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <filesystem>
#include <string>

// Gives each test its own folder, deleted afterwards, and small generated videos.
class MediaTest : public ::testing::Test {
protected:
    void SetUp() override {
        // The quote, space and % check that awkward paths work everywhere.
        dir_ = std::filesystem::temp_directory_path() /
               ("it's 100% test " + std::to_string(::getpid()));
        std::filesystem::create_directories(dir_);
    }

    void TearDown() override { std::filesystem::remove_all(dir_); }

    // 5 seconds of 320x240 H.264 at 30 fps (150 frames), one keyframe per second.
    std::filesystem::path make_video(const std::string& name, bool with_audio = true) {
        const std::filesystem::path path = dir_ / name;
        std::vector<std::string> args{"-f", "lavfi", "-i",
                                      "testsrc2=size=320x240:rate=30:duration=5"};
        if (with_audio) {
            args.insert(args.end(), {"-f", "lavfi", "-i", "sine=duration=5", "-c:a", "aac"});
        }
        args.insert(args.end(), {"-c:v", "libx264", "-g", "30", "-pix_fmt", "yuv420p",
                                 transcoder::file_argument(path)});
        transcoder::run_ffmpeg(args);
        return path;
    }

    // Decodes the whole video and counts its frames.
    static int count_frames(const std::filesystem::path& path) {
        const auto result = transcoder::run_checked(
            {"ffprobe", "-v", "error", "-count_frames", "-select_streams", "V:0",
             "-show_entries", "stream=nb_read_frames", "-of", "csv=p=0", "-i",
             transcoder::file_argument(path)});
        return std::stoi(result.stdout_text);
    }

    static bool has_audio(const std::filesystem::path& path) {
        const auto result = transcoder::run_checked(
            {"ffprobe", "-v", "error", "-select_streams", "a", "-show_entries",
             "stream=index", "-of", "csv=p=0", "-i", transcoder::file_argument(path)});
        return !result.stdout_text.empty();
    }

    int files_in_dir() const {
        int count = 0;
        for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(dir_)) {
            ++count;
        }
        return count;
    }

    std::filesystem::path dir_;
};
