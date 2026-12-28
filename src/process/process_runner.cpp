#include "process/process_runner.hpp"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <stdexcept>
#include <system_error>
#include <utility>

extern char** environ;  // this process's environment variables

namespace transcoder {
namespace {

[[noreturn]] void throw_system_error(int error, const std::string& what) {
    throw std::system_error(error, std::generic_category(), what);
}

// Owns one file descriptor and closes it when destroyed.
class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) : fd_(fd) {}
    ~UniqueFd() { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset();
            fd_ = std::exchange(other.fd_, -1);
        }
        return *this;
    }

    int get() const { return fd_; }

    void reset() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_;
};

struct Pipe {
    UniqueFd read_end;
    UniqueFd write_end;
};

Pipe make_pipe() {
    int fds[2];
    if (::pipe(fds) == -1) {
        throw_system_error(errno, "pipe");
    }
    Pipe result{UniqueFd(fds[0]), UniqueFd(fds[1])};

    // Close-on-exec: the child must not inherit these originals. It only gets
    // the copies that SpawnActions::redirect makes.
    for (int fd : fds) {
        if (::fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
            throw_system_error(errno, "fcntl");
        }
    }
    return result;
}

// Owns the list of file descriptor changes posix_spawn makes in the child.
class SpawnActions {
public:
    SpawnActions() { check(::posix_spawn_file_actions_init(&actions_)); }
    ~SpawnActions() { ::posix_spawn_file_actions_destroy(&actions_); }

    SpawnActions(const SpawnActions&) = delete;
    SpawnActions& operator=(const SpawnActions&) = delete;

    void redirect(int from, int to) {
        check(::posix_spawn_file_actions_adddup2(&actions_, from, to));
    }

    void open_for_reading(int fd, const char* path) {
        check(::posix_spawn_file_actions_addopen(&actions_, fd, path, O_RDONLY, 0));
    }

    const posix_spawn_file_actions_t* get() const { return &actions_; }

private:
    static void check(int error) {
        if (error != 0) {
            throw_system_error(error, "posix_spawn_file_actions");
        }
    }

    posix_spawn_file_actions_t actions_;
};

pid_t spawn_child(const std::vector<std::string>& args, int stdout_fd, int stderr_fd) {
    SpawnActions actions;
    actions.open_for_reading(STDIN_FILENO, "/dev/null");
    actions.redirect(stdout_fd, STDOUT_FILENO);
    actions.redirect(stderr_fd, STDERR_FILENO);

    // The C API wants a null-terminated array of char*. It does not modify the
    // strings, so the const_cast is safe.
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    pid_t pid = -1;
    const int error =
        ::posix_spawnp(&pid, argv[0], actions.get(), nullptr, argv.data(), environ);
    if (error != 0) {
        throw_system_error(error, "cannot start '" + args[0] + "'");
    }
    return pid;
}

// Reads both pipes until the child has closed them. Waiting on both at once
// prevents a deadlock when the child fills one while we are reading the other.
void read_output(int stdout_fd, int stderr_fd, ProcessResult& result) {
    std::array<pollfd, 2> polls{{{stdout_fd, POLLIN, 0}, {stderr_fd, POLLIN, 0}}};
    const std::array<std::string*, 2> outputs{&result.stdout_text, &result.stderr_text};
    std::array<char, 4096> buffer;

    std::size_t open_pipes = polls.size();
    while (open_pipes > 0) {
        if (::poll(polls.data(), polls.size(), -1) == -1) {
            if (errno == EINTR) continue;  // interrupted by a signal: try again
            throw_system_error(errno, "poll");
        }

        for (std::size_t i = 0; i < polls.size(); ++i) {
            if (polls[i].revents == 0) continue;  // nothing happened on this pipe

            const ssize_t count = ::read(polls[i].fd, buffer.data(), buffer.size());
            if (count > 0) {
                outputs[i]->append(buffer.data(), static_cast<std::size_t>(count));
            } else if (count == 0) {  // end of file: every write end is closed
                polls[i].fd = -1;     // poll() skips negative descriptors
                polls[i].revents = 0;
                --open_pipes;
            } else if (errno != EINTR) {
                throw_system_error(errno, "read");
            }
        }
    }
}

// Blocks until the child ends, and lets the OS discard its process entry.
int wait_for_child(pid_t pid) {
    int status = 0;
    while (::waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) {
            throw_system_error(errno, "waitpid");
        }
    }
    return status;
}

}  // namespace

ProcessResult run_process(const std::vector<std::string>& args) {
    if (args.empty()) {
        throw std::invalid_argument("run_process: args must contain a program name");
    }

    Pipe stdout_pipe = make_pipe();
    Pipe stderr_pipe = make_pipe();
    const pid_t pid =
        spawn_child(args, stdout_pipe.write_end.get(), stderr_pipe.write_end.get());

    // Close our write ends. While any write end is open, read() never reports
    // end of file, so we would wait forever.
    stdout_pipe.write_end.reset();
    stderr_pipe.write_end.reset();

    ProcessResult result;
    try {
        read_output(stdout_pipe.read_end.get(), stderr_pipe.read_end.get(), result);
    } catch (...) {
        // Do not leave the child running or unreaped if reading fails.
        ::kill(pid, SIGKILL);
        wait_for_child(pid);
        throw;
    }

    const int status = wait_for_child(pid);
    if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.term_signal = WTERMSIG(status);
    }
    return result;
}

}  // namespace transcoder
