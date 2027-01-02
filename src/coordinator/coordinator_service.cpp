#include "coordinator/coordinator_service.hpp"

#include <stdexcept>
#include <utility>

namespace transcoder {

std::string source_file(const std::string& segment) {
    return "source/" + segment;
}

std::string transcoded_file(const std::string& segment, std::optional<int> quality) {
    const std::string folder = quality ? std::to_string(*quality) + "p" : "original";
    return folder + "/" + segment;
}

CoordinatorService::CoordinatorService(TaskManager& tasks, TranscodeOptions options)
    : tasks_(tasks), options_(std::move(options)) {}

grpc::Status CoordinatorService::Register(grpc::ServerContext* /*context*/,
                                          const rpc::RegisterRequest* /*request*/,
                                          rpc::RegisterReply* reply) {
    const std::lock_guard lock(mutex_);
    if (registered_count_ == tasks_.worker_count()) {
        return {grpc::StatusCode::RESOURCE_EXHAUSTED,
                "all " + std::to_string(registered_count_) + " workers have registered"};
    }
    reply->set_worker_id(registered_count_);
    ++registered_count_;
    return grpc::Status::OK;
}

grpc::Status CoordinatorService::RequestTask(grpc::ServerContext* /*context*/,
                                             const rpc::RequestTaskRequest* request,
                                             rpc::RequestTaskReply* reply) {
    const int worker = request->worker_id();
    {
        const std::lock_guard lock(mutex_);
        if (worker < 0 || worker >= registered_count_) {
            return {grpc::StatusCode::INVALID_ARGUMENT,
                    "unknown worker " + std::to_string(worker)};
        }
        if (registered_count_ < tasks_.worker_count()) {
            reply->mutable_wait();  // selects "wait" in the oneof
            return grpc::Status::OK;
        }
    }

    const std::optional<Task> task = tasks_.request_task(worker);
    if (!task) {
        reply->mutable_finished();
        return grpc::Status::OK;
    }

    rpc::Task* message = reply->mutable_task();
    message->set_task_id(task->id);
    message->set_input_file(source_file(task->segment));
    message->set_output_file(transcoded_file(task->segment, task->quality));
    if (task->quality) {
        message->set_quality(*task->quality);
    }
    message->set_codec(options_.video_codec);
    message->set_crf(options_.crf);
    message->set_preset(options_.preset);
    return grpc::Status::OK;
}

grpc::Status CoordinatorService::ReportResult(grpc::ServerContext* /*context*/,
                                              const rpc::ReportResultRequest* request,
                                              rpc::ReportResultReply* /*reply*/) {
    try {
        if (request->has_error()) {
            tasks_.report_failure(request->worker_id(), request->task_id(), request->error());
        } else {
            tasks_.report_success(request->worker_id(), request->task_id());
        }
        return grpc::Status::OK;
    } catch (const std::invalid_argument& error) {
        // gRPC would turn an exception into a vague "unknown error".
        return {grpc::StatusCode::INVALID_ARGUMENT, error.what()};
    }
}

}  // namespace transcoder
