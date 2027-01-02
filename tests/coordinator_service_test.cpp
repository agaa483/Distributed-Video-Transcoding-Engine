#include "coordinator/coordinator_service.hpp"

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using transcoder::CoordinatorService;
using transcoder::TaskManager;
using transcoder::TranscodeOptions;
namespace rpc = transcoder::rpc;

// The worker's side of the connection, reduced to the three calls.
class Client {
public:
    explicit Client(const std::string& address)
        : stub_(rpc::Coordinator::NewStub(
              grpc::CreateChannel(address, grpc::InsecureChannelCredentials()))) {}

    grpc::Status register_worker(rpc::RegisterReply& reply) {
        grpc::ClientContext context;
        set_deadline(context);
        return stub_->Register(&context, {}, &reply);
    }

    grpc::Status request_task(int worker, rpc::RequestTaskReply& reply) {
        grpc::ClientContext context;
        set_deadline(context);
        rpc::RequestTaskRequest request;
        request.set_worker_id(worker);
        return stub_->RequestTask(&context, request, &reply);
    }

    grpc::Status report(int worker, int task, std::optional<std::string> error = {}) {
        grpc::ClientContext context;
        set_deadline(context);
        rpc::ReportResultRequest request;
        request.set_worker_id(worker);
        request.set_task_id(task);
        if (error) {
            request.set_error(*error);
        }
        rpc::ReportResultReply reply;
        return stub_->ReportResult(&context, request, &reply);
    }

private:
    // Makes a call fail instead of waiting forever if something is broken.
    static void set_deadline(grpc::ClientContext& context) {
        context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(5));
    }

    std::unique_ptr<rpc::Coordinator::Stub> stub_;
};

// A real server on this computer, on a free port picked by the operating system.
class TestServer {
public:
    explicit TestServer(TaskManager& tasks, TranscodeOptions options = {})
        : service_(tasks, std::move(options)) {
        int port = 0;
        grpc::ServerBuilder builder;
        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(&service_);
        server_ = builder.BuildAndStart();
        address_ = "127.0.0.1:" + std::to_string(port);
    }

    ~TestServer() { server_->Shutdown(); }

    const std::string& address() const { return address_; }

private:
    CoordinatorService service_;
    std::unique_ptr<grpc::Server> server_;
    std::string address_;
};

TEST(CoordinatorService, HandsOutTasksOnceAllWorkersHaveRegistered) {
    TaskManager tasks({"c0.mp4", "c1.mp4"}, {360}, 2);
    TestServer server(tasks, {.video_codec = "libx265", .crf = 28, .preset = "fast"});
    Client client(server.address());

    rpc::RegisterReply registered;
    ASSERT_TRUE(client.register_worker(registered).ok());
    EXPECT_EQ(registered.worker_id(), 0);

    rpc::RequestTaskReply reply;
    ASSERT_TRUE(client.request_task(0, reply).ok());
    EXPECT_TRUE(reply.has_wait());

    ASSERT_TRUE(client.register_worker(registered).ok());
    EXPECT_EQ(registered.worker_id(), 1);

    ASSERT_TRUE(client.request_task(1, reply).ok());
    ASSERT_TRUE(reply.has_task());
    EXPECT_EQ(reply.task().task_id(), 1);
    EXPECT_EQ(reply.task().input_file(), "source/c1.mp4");
    EXPECT_EQ(reply.task().output_file(), "360p/c1.mp4");
    EXPECT_EQ(reply.task().quality(), 360);
    EXPECT_EQ(reply.task().codec(), "libx265");
    EXPECT_EQ(reply.task().crf(), 28);
    EXPECT_EQ(reply.task().preset(), "fast");

    ASSERT_TRUE(client.report(1, 1).ok());
    ASSERT_TRUE(client.request_task(1, reply).ok());
    EXPECT_TRUE(reply.has_finished());
}

TEST(CoordinatorService, LeavesQualityUnsetForOriginalSize) {
    TaskManager tasks({"c0.mp4"}, {std::nullopt}, 1);
    TestServer server(tasks);
    Client client(server.address());
    rpc::RegisterReply registered;
    ASSERT_TRUE(client.register_worker(registered).ok());

    rpc::RequestTaskReply reply;
    ASSERT_TRUE(client.request_task(0, reply).ok());
    EXPECT_FALSE(reply.task().has_quality());
    EXPECT_EQ(reply.task().output_file(), "original/c0.mp4");
}

TEST(CoordinatorService, RefusesMoreWorkersThanExpected) {
    TaskManager tasks({"c0.mp4"}, {360}, 1);
    TestServer server(tasks);
    Client client(server.address());

    rpc::RegisterReply registered;
    EXPECT_TRUE(client.register_worker(registered).ok());
    EXPECT_EQ(client.register_worker(registered).error_code(),
              grpc::StatusCode::RESOURCE_EXHAUSTED);
}

TEST(CoordinatorService, AnswersInvalidRequestsWithClearErrors) {
    TaskManager tasks({"c0.mp4"}, {360}, 1);
    TestServer server(tasks);
    Client client(server.address());
    rpc::RequestTaskReply reply;
    EXPECT_EQ(client.request_task(0, reply).error_code(),  // has not registered
              grpc::StatusCode::INVALID_ARGUMENT);

    rpc::RegisterReply registered;
    ASSERT_TRUE(client.register_worker(registered).ok());
    EXPECT_EQ(client.request_task(7, reply).error_code(), grpc::StatusCode::INVALID_ARGUMENT);

    const grpc::Status status = client.report(0, 0);  // has not been handed out
    EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(status.error_message(), "worker 0 is not running task 0");

    EXPECT_TRUE(client.request_task(0, reply).ok());  // the server still works
    EXPECT_TRUE(reply.has_task());
}

TEST(CoordinatorService, PassesFailureToCoordinatorAndStopsWorkers) {
    TaskManager tasks({"c0.mp4", "c1.mp4"}, {360}, 1);
    TestServer server(tasks);
    Client client(server.address());
    rpc::RegisterReply registered;
    ASSERT_TRUE(client.register_worker(registered).ok());
    rpc::RequestTaskReply reply;
    ASSERT_TRUE(client.request_task(0, reply).ok());

    ASSERT_TRUE(client.report(0, 0, "ffmpeg failed").ok());

    EXPECT_EQ(tasks.wait_until_finished(), "ffmpeg failed");
    ASSERT_TRUE(client.request_task(0, reply).ok());
    EXPECT_TRUE(reply.has_finished());
}

TEST(CoordinatorService, ServesSeveralWorkersAtOnce) {
    constexpr int kWorkers = 4;
    const std::vector<std::string> segments(50, "segment.mp4");
    TaskManager tasks(segments, {720, 360}, kWorkers);
    TestServer server(tasks);

    std::atomic<int> completed = 0;
    std::atomic<int> errors = 0;
    std::vector<std::thread> workers;
    for (int i = 0; i < kWorkers; ++i) {
        workers.emplace_back([&] {
            Client client(server.address());
            rpc::RegisterReply registered;
            if (!client.register_worker(registered).ok()) {
                ++errors;
                return;
            }
            while (true) {
                rpc::RequestTaskReply reply;
                if (!client.request_task(registered.worker_id(), reply).ok()) {
                    ++errors;
                    return;
                }
                if (reply.has_finished()) {
                    return;
                }
                if (reply.has_wait()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                if (!client.report(registered.worker_id(), reply.task().task_id()).ok()) {
                    ++errors;
                    return;
                }
                ++completed;
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }

    // Checked first: if these are wrong, the wait below might never end.
    ASSERT_EQ(errors, 0);
    ASSERT_EQ(completed, 100);
    EXPECT_EQ(tasks.wait_until_finished(), std::nullopt);
}

}  // namespace
