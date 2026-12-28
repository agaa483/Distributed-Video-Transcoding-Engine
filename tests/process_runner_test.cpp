#include "process/process_runner.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {

using transcoder::ProcessResult;
using transcoder::run_process;

TEST(ProcessRunner, CapturesStdoutAndStderrSeparately) {
    const ProcessResult result = run_process({"sh", "-c", "echo out; echo err >&2"});

    EXPECT_TRUE(result.succeeded());
    EXPECT_EQ(result.stdout_text, "out\n");
    EXPECT_EQ(result.stderr_text, "err\n");
}

TEST(ProcessRunner, ReportsNonZeroExitCode) {
    const ProcessResult result = run_process({"sh", "-c", "exit 3"});

    EXPECT_FALSE(result.succeeded());
    EXPECT_EQ(result.exit_code, 3);
    EXPECT_FALSE(result.term_signal.has_value());
}

TEST(ProcessRunner, ReportsDeathBySignal) {
    const ProcessResult result = run_process({"sh", "-c", "kill -TERM $$"});

    EXPECT_FALSE(result.succeeded());
    EXPECT_EQ(result.term_signal, SIGTERM);
    EXPECT_FALSE(result.exit_code.has_value());
}

TEST(ProcessRunner, ThrowsWhenProgramDoesNotExist) {
    try {
        run_process({"no-such-program-12345"});
        FAIL() << "expected std::system_error";
    } catch (const std::system_error& error) {
        EXPECT_EQ(error.code().value(), ENOENT);
    }
}

TEST(ProcessRunner, ThrowsWhenArgsAreEmpty) {
    EXPECT_THROW(run_process({}), std::invalid_argument);
}

TEST(ProcessRunner, PassesArgumentsWithoutShellInterpretation) {
    const ProcessResult result =
        run_process({"printf", "%s\n", "two words", "$HOME", "a; echo injected"});

    EXPECT_EQ(result.stdout_text, "two words\n$HOME\na; echo injected\n");
}

// Each stream gets far more than a pipe can hold, stderr first. Reading all of
// stdout before stderr would hang here.
TEST(ProcessRunner, DoesNotDeadlockOnLargeOutput) {
    const ProcessResult result = run_process(
        {"sh", "-c", "head -c 1000000 /dev/zero >&2; head -c 1000000 /dev/zero"});

    EXPECT_TRUE(result.succeeded());
    EXPECT_EQ(result.stdout_text.size(), 1'000'000u);
    EXPECT_EQ(result.stderr_text.size(), 1'000'000u);
}

// cat copies stdin until end of file, so it would hang if it inherited a terminal.
TEST(ProcessRunner, GivesChildEmptyStdin) {
    const ProcessResult result = run_process({"cat"});

    EXPECT_TRUE(result.succeeded());
    EXPECT_EQ(result.stdout_text, "");
}

// The OS always hands out the lowest free descriptor, so a leak would raise it.
int lowest_free_fd() {
    const int fd = ::open("/dev/null", O_RDONLY);
    ::close(fd);
    return fd;
}

TEST(ProcessRunner, DoesNotLeakFileDescriptors) {
    const int before = lowest_free_fd();

    run_process({"true"});
    EXPECT_THROW(run_process({"no-such-program-12345"}), std::system_error);

    EXPECT_EQ(lowest_free_fd(), before);
}

}  // namespace
