#include "worker/worker.hpp"

#include "media/media_probe.hpp"
#include "media/segmenter.hpp"
#include "test_media.hpp"
#include "test_server.hpp"

#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <sstream>
#include <thread>

using transcoder::CoordinatorError;
using transcoder::run_worker;
using transcoder::TaskManager;
using transcoder::WorkerOptions;
using namespace std::chrono_literals;

class Worker : public MediaTest {
protected:
    // Splits a 5-second video into 3 segments in the shared folder.
    std::vector<std::string> make_segments() {
        std::vector<std::string> names;
        for (const auto& path :
             transcoder::split_video(make_video("in.mp4"), dir_ / "source", 2.0)) {
            names.push_back(path.filename().string());
        }
        return names;
    }

    std::ostringstream log_;
};

TEST_F(Worker, TranscodesEveryTask) {
    const auto segments = make_segments();
    TaskManager tasks(segments, {240, 120}, 1);
    TestServer server(tasks, {.preset = "ultrafast"});

    run_worker({server.address(), dir_}, log_);

    EXPECT_EQ(tasks.wait_until_finished(), std::nullopt);
    for (const auto& [folder, height] : {std::pair{"240p", 240}, std::pair{"120p", 120}}) {
        int frames = 0;
        for (const auto& segment : segments) {
            const auto file = dir_ / folder / segment;
            EXPECT_EQ(transcoder::probe_media(file).height, height);
            frames += count_frames(file);
        }
        EXPECT_EQ(frames, 150);
    }
}

TEST_F(Worker, ReportsFailedTranscodeAndExitsNormally) {
    std::filesystem::create_directory(dir_ / "source");
    std::ofstream(dir_ / "source" / "broken.mp4") << "this is not a video";
    TaskManager tasks({"broken.mp4"}, {120}, 1);
    TestServer server(tasks);

    run_worker({server.address(), dir_}, log_);

    const auto error = tasks.wait_until_finished();
    ASSERT_TRUE(error);
    EXPECT_NE(error->find("ffmpeg failed"), std::string::npos);
}

TEST_F(Worker, WaitsForCoordinatorToStart) {
    TaskManager tasks({}, {}, 1);
    // Borrow a free port, then close it again so that nothing is listening.
    const int port = std::make_unique<TestServer>(tasks)->port();
    const std::string address = "127.0.0.1:" + std::to_string(port);
    auto worker =
        std::async(std::launch::async, [&] { run_worker({address, dir_}, log_); });

    EXPECT_EQ(worker.wait_for(500ms), std::future_status::timeout);
    TestServer server(tasks, {}, port);
    ASSERT_EQ(worker.wait_for(10s), std::future_status::ready);
    EXPECT_NO_THROW(worker.get());
}

TEST_F(Worker, GivesUpIfCoordinatorNeverStarts) {
    EXPECT_THROW(run_worker({"127.0.0.1:1", dir_, 300ms}, log_), CoordinatorError);
}

TEST_F(Worker, StopsIfConnectionIsLost) {
    TaskManager tasks({"c0.mp4"}, {120}, 2);  // expects 2 workers, so this one waits
    auto server = std::make_unique<TestServer>(tasks);
    auto worker = std::async(std::launch::async,
                             [&, address = server->address()] { run_worker({address, dir_}, log_); });
    EXPECT_EQ(worker.wait_for(500ms), std::future_status::timeout);

    server.reset();
    ASSERT_EQ(worker.wait_for(15s), std::future_status::ready);
    EXPECT_THROW(worker.get(), CoordinatorError);
}

TEST_F(Worker, RejectsMissingSharedFolder) {
    EXPECT_THROW(run_worker({"127.0.0.1:1", dir_ / "missing"}, log_), std::invalid_argument);
}

// The real program, twice at the same time.
TEST_F(Worker, TwoProgramsShareTheWork) {
    const auto segments = make_segments();
    TaskManager tasks(segments, {240, 120}, 2);
    TestServer server(tasks, {.preset = "ultrafast"});

    // In the script, $0 is the program, $1 the address and $2 the folder.
    const auto result = transcoder::run_process(
        {"sh", "-c",
         "\"$0\" --coordinator \"$1\" --shared-dir \"$2\" & "
         "\"$0\" --coordinator \"$1\" --shared-dir \"$2\" & wait",
         WORKER_PATH, server.address(), dir_.string()});

    EXPECT_EQ(result.stderr_text, "");
    EXPECT_NE(result.stdout_text.find("Registered as worker 0"), std::string::npos);
    EXPECT_NE(result.stdout_text.find("Registered as worker 1"), std::string::npos);
    EXPECT_EQ(tasks.wait_until_finished(), std::nullopt);
    for (const char* folder : {"240p", "120p"}) {
        for (const auto& segment : segments) {
            EXPECT_TRUE(std::filesystem::exists(dir_ / folder / segment));
        }
    }
}

TEST_F(Worker, WrongUsageExitsWithTwo) {
    EXPECT_EQ(transcoder::run_process({WORKER_PATH}).exit_code, 2);
    EXPECT_EQ(transcoder::run_process({WORKER_PATH, "--coordinator"}).exit_code, 2);
}
