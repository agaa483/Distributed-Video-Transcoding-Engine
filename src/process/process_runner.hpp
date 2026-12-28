#pragma once

#include <optional>
#include <string>
#include <vector>

namespace transcoder {

// How a child process ended, and everything it printed.
// Exactly one of exit_code and term_signal has a value.
struct ProcessResult {
    std::optional<int> exit_code;    // set if the process exited by itself
    std::optional<int> term_signal;  // set if a signal killed it
    std::string stdout_text;
    std::string stderr_text;

    bool succeeded() const { return exit_code == 0; }
};

// Runs args[0] (looked up in PATH) with the remaining arguments and blocks until
// it finishes. No shell is involved, and the child's stdin is empty.
//
// Throws std::invalid_argument if args is empty, and std::system_error if the
// process cannot be started or an operating system call fails. A process that
// starts and then fails is not an exception: check the result.
ProcessResult run_process(const std::vector<std::string>& args);

}  // namespace transcoder
