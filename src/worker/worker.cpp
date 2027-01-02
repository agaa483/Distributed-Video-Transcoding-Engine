#include "worker/worker.hpp"

#include "coordinator.grpc.pb.h"
#include "media/video_transcoder.hpp"

#include <grpcpp/grpcpp.h>

#include <algorithm>
#include <exception>
#include <memory>
#include <optional>
#include <ostream>
#include <thread>

namespace transcoder {
namespace {

constexpr std::chrono::seconds kCallTimeout(10);
constexpr std::chrono::milliseconds kWaitBetweenRequests(200);
constexpr std::size_t kMaxErrorLength = 4000;

// The worker's side of the connection. Every function throws CoordinatorError if the
// call fails.
class CoordinatorClient {
public:
    explicit CoordinatorClient(const std::string& address) {
        // While the coordinator is not up yet, try to connect at least once a second.
        // By default, gRPC waits longer and longer between attempts.
        grpc::ChannelArguments arguments;
        arguments.SetInt(GRPC_ARG_INITIAL_RECONNECT_BACKOFF_MS, 200);
        arguments.SetInt(GRPC_ARG_MIN_RECONNECT_BACKOFF_MS, 200);
        arguments.SetInt(GRPC_ARG_MAX_RECONNECT_BACKOFF_MS, 1000);
        stub_ = rpc::Coordinator::NewStub(grpc::CreateCustomChannel(
            address, grpc::InsecureChannelCredentials(), arguments));
    }

    int register_worker(std::chrono::milliseconds timeout) {
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + timeout);
        context.set_wait_for_ready(true);  // wait for the coordinator to start
        rpc::RegisterReply reply;
        check(stub_->Register(&context, {}, &reply), "cannot register");
        return reply.worker_id();
    }

    rpc::RequestTaskReply request_task(int worker) {
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + kCallTimeout);
        rpc::RequestTaskRequest request;
        request.set_worker_id(worker);
        rpc::RequestTaskReply reply;
        check(stub_->RequestTask(&context, request, &reply), "cannot request a task");
        return reply;
    }

    // No error means that the task succeeded.
    void report_result(int worker, int task, const std::optional<std::string>& error) {
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + kCallTimeout);
        rpc::ReportResultRequest request;
        request.set_worker_id(worker);
        request.set_task_id(task);
        if (error) {
            request.set_error(*error);
        }
        rpc::ReportResultReply reply;
        check(stub_->ReportResult(&context, request, &reply), "cannot report a result");
    }

private:
    static void check(const grpc::Status& status, const std::string& what) {
        if (!status.ok()) {
            throw CoordinatorError(what + ": " + status.error_message());
        }
    }

    std::unique_ptr<rpc::Coordinator::Stub> stub_;
};

// Returns an error message, or nothing if the transcode succeeded.
std::optional<std::string> run_task(const rpc::Task& task,
                                    const std::filesystem::path& shared_dir) {
    TranscodeOptions options;
    options.video_codec = task.codec();
    options.crf = task.crf();
    options.preset = task.preset();
    if (task.has_quality()) {
        options.quality = task.quality();
    }

    try {
        const std::filesystem::path output = shared_dir / task.output_file();
        std::filesystem::create_directories(output.parent_path());
        transcode(shared_dir / task.input_file(), output, options);
        return std::nullopt;
    } catch (const std::exception& error) {
        // FFmpeg can print a lot for a damaged video. Keep the message small enough
        // to send.
        const std::string message = error.what();
        return message.substr(0, std::min(message.size(), kMaxErrorLength));
    }
}

}  // namespace

void run_worker(const WorkerOptions& options, std::ostream& log) {
    if (!std::filesystem::is_directory(options.shared_dir)) {
        throw std::invalid_argument("shared folder does not exist: " +
                                    options.shared_dir.string());
    }

    CoordinatorClient coordinator(options.coordinator_address);
    const int worker = coordinator.register_worker(options.connect_timeout);
    log << "Registered as worker " << worker << std::endl;

    while (true) {
        const rpc::RequestTaskReply reply = coordinator.request_task(worker);
        switch (reply.reply_case()) {
            case rpc::RequestTaskReply::kTask: {
                const rpc::Task& task = reply.task();
                const std::optional<std::string> error = run_task(task, options.shared_dir);
                log << "Task " << task.task_id() << ": " << task.output_file()
                    << (error ? " failed: " + *error : " done") << std::endl;
                coordinator.report_result(worker, task.task_id(), error);
                break;
            }
            case rpc::RequestTaskReply::kWait:
                std::this_thread::sleep_for(kWaitBetweenRequests);
                break;
            case rpc::RequestTaskReply::kFinished:
                log << "Nothing left to do" << std::endl;
                return;
            case rpc::RequestTaskReply::REPLY_NOT_SET:
                throw CoordinatorError("the coordinator sent an empty reply");
        }
    }
}

}  // namespace transcoder
