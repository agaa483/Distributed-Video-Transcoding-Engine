#pragma once

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace transcoder {

// One transcode: one segment at one quality.
struct Task {
    int id = 0;
    std::string segment;         // file name of the segment
    std::optional<int> quality;  // see TranscodeOptions::quality
};

// The coordinator's list of tasks. Hands them out round-robin and tracks their
// progress. All member functions can be called from several threads at once.
class TaskManager {
public:
    // Creates a task for every segment at every quality, ordered by quality: all
    // segments at the first quality, then all at the second, and so on.
    // Workers are numbered from 0 to worker_count - 1.
    TaskManager(const std::vector<std::string>& segments,
                const std::vector<std::optional<int>>& qualities, int worker_count);

    int worker_count() const { return worker_count_; }

    // Marks the worker's next task as running and returns it. Returns nothing if
    // the worker has no tasks left, or if any task has failed.
    std::optional<Task> request_task(int worker);

    // Records how a task ended. Throws std::invalid_argument if this worker is not
    // currently running this task.
    void report_success(int worker, int task_id);
    void report_failure(int worker, int task_id, const std::string& error);

    // Blocks until every task is done or, after a failure, until no task is
    // running any more. Returns the first error, or nothing if all succeeded.
    std::optional<std::string> wait_until_finished();

private:
    enum class State { waiting, running, done, failed };

    struct Entry {
        Task task;
        State state = State::waiting;
    };

    // These expect the caller to hold mutex_.
    void check_worker(int worker) const;
    Entry& running_entry(int worker, int task_id);
    bool finished() const;

    const int worker_count_;

    std::mutex mutex_;  // protects everything below
    std::condition_variable finished_changed_;
    std::vector<Entry> entries_;  // the task with id i is at index i
    std::size_t waiting_count_ = 0;
    std::size_t running_count_ = 0;
    std::optional<std::string> first_error_;
};

}  // namespace transcoder
