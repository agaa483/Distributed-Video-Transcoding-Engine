#pragma once

#include "coordinator/coordinator_service.hpp"

#include <grpcpp/grpcpp.h>

#include <memory>
#include <string>
#include <utility>

// A real coordinator service on this computer. Port 0 lets the operating system pick
// a free port.
class TestServer {
public:
    explicit TestServer(transcoder::TaskManager& tasks,
                        transcoder::TranscodeOptions options = {}, int port = 0)
        : service_(tasks, std::move(options)) {
        grpc::ServerBuilder builder;
        builder.AddListeningPort("127.0.0.1:" + std::to_string(port),
                                 grpc::InsecureServerCredentials(), &port_);
        builder.RegisterService(&service_);
        server_ = builder.BuildAndStart();
    }

    ~TestServer() { server_->Shutdown(); }

    int port() const { return port_; }
    std::string address() const { return "127.0.0.1:" + std::to_string(port_); }

private:
    transcoder::CoordinatorService service_;
    int port_ = 0;
    std::unique_ptr<grpc::Server> server_;
};
