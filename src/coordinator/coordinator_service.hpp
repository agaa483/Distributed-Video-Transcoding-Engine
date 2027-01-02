#pragma once

#include "coordinator.grpc.pb.h"
#include "coordinator/task_manager.hpp"
#include "media/video_transcoder.hpp"

#include <mutex>
#include <optional>
#include <string>

namespace transcoder {

// Where segments are stored, relative to the folder shared with the workers.
std::string source_file(const std::string& segment);
std::string transcoded_file(const std::string& segment, std::optional<int> quality);

// Answers the workers' calls using a TaskManager. gRPC runs each call on one of its
// own threads, so several can be active at once.
class CoordinatorService final : public rpc::Coordinator::Service {
public:
    // `tasks` must outlive this object. `options` applies to every task, except for
    // the quality, which comes from the task.
    CoordinatorService(TaskManager& tasks, TranscodeOptions options);

    // Gives the worker its ID, or refuses it if all expected workers are here.
    grpc::Status Register(grpc::ServerContext* context, const rpc::RegisterRequest* request,
                          rpc::RegisterReply* reply) override;

    // Replies "wait" until all expected workers have registered.
    grpc::Status RequestTask(grpc::ServerContext* context,
                             const rpc::RequestTaskRequest* request,
                             rpc::RequestTaskReply* reply) override;

    grpc::Status ReportResult(grpc::ServerContext* context,
                              const rpc::ReportResultRequest* request,
                              rpc::ReportResultReply* reply) override;

private:
    TaskManager& tasks_;
    const TranscodeOptions options_;

    std::mutex mutex_;  // protects registered_count_
    int registered_count_ = 0;
};

}  // namespace transcoder
