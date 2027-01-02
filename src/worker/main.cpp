#include "worker/worker.hpp"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr const char* kUsage =
    "Usage: worker --coordinator HOST:PORT --shared-dir FOLDER\n"
    "\n"
    "Transcodes segments for a coordinator until it has nothing left to do.\n"
    "FOLDER must be the same folder that the coordinator uses.\n";

transcoder::WorkerOptions parse_command_line(const std::vector<std::string>& args) {
    transcoder::WorkerOptions options;
    for (std::size_t i = 0; i < args.size(); i += 2) {
        if (i + 1 == args.size()) {
            throw std::invalid_argument("missing value for " + args[i]);
        }
        if (args[i] == "--coordinator") {
            options.coordinator_address = args[i + 1];
        } else if (args[i] == "--shared-dir") {
            options.shared_dir = args[i + 1];
        } else {
            throw std::invalid_argument("unknown option: " + args[i]);
        }
    }
    if (options.coordinator_address.empty() || options.shared_dir.empty()) {
        throw std::invalid_argument("--coordinator and --shared-dir are required");
    }
    return options;
}

}  // namespace

// Exit codes: 0 finished, 1 something failed, 2 wrong usage.
int main(int argc, char* argv[]) {
    transcoder::WorkerOptions options;
    try {
        options = parse_command_line(std::vector<std::string>(argv + 1, argv + argc));
    } catch (const std::invalid_argument& error) {
        std::cerr << "Error: " << error.what() << "\n\n" << kUsage;
        return 2;
    }

    try {
        transcoder::run_worker(options, std::cout);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
