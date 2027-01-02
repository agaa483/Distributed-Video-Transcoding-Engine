#pragma once

#include <chrono>
#include <filesystem>
#include <iosfwd>
#include <stdexcept>
#include <string>

namespace transcoder {

// The coordinator cannot be reached, or refused a request.
class CoordinatorError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct WorkerOptions {
    std::string coordinator_address;   // such as "localhost:50051"
    std::filesystem::path shared_dir;  // task file names are relative to this

    // How long to wait for the coordinator to start.
    std::chrono::milliseconds connect_timeout = std::chrono::seconds(30);
};

// Registers with the coordinator, then asks for tasks, transcodes them one at a time
// and reports the results until the coordinator has nothing left. Writes one line per
// task to `log`.
//
// A failed transcode is reported to the coordinator and is not an exception. Throws
// std::invalid_argument if the shared folder does not exist, and CoordinatorError if
// the connection fails.
void run_worker(const WorkerOptions& options, std::ostream& log);

}  // namespace transcoder
