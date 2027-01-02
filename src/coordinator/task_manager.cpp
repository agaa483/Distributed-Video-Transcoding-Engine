#include "coordinator/task_manager.hpp"

#include <stdexcept>

namespace transcoder {

TaskManager::TaskManager(const std::vector<std::string>& segments,
                         const std::vector<std::optional<int>>& qualities, int worker_count)
    : worker_count_(worker_count) {
    if (worker_count <= 0) {
        throw std::invalid_argument("worker_count must be positive");
    }
    for (const auto& quality : qualities) {
        for (const auto& segment : segments) {
            const int id = static_cast<int>(entries_.size());
            entries_.push_back({Task{id, segment, quality}});
        }
    }
    waiting_count_ = entries_.size();
}

std::optional<Task> TaskManager::request_task(int worker) {
    const std::lock_guard lock(mutex_);
    check_worker(worker);
    if (first_error_) {
        return std::nullopt;
    }

    // Round-robin: task i belongs to worker i % worker_count_, so this worker's
    // tasks are worker, worker + worker_count_, worker + 2 * worker_count_, ...
    for (std::size_t i = worker; i < entries_.size(); i += worker_count_) {
        Entry& entry = entries_[i];
        if (entry.state == State::waiting) {
            entry.state = State::running;
            --waiting_count_;
            ++running_count_;
            return entry.task;
        }
    }
    return std::nullopt;
}

void TaskManager::report_success(int worker, int task_id) {
    const std::lock_guard lock(mutex_);
    running_entry(worker, task_id).state = State::done;
    --running_count_;
    if (finished()) {
        finished_changed_.notify_all();
    }
}

void TaskManager::report_failure(int worker, int task_id, const std::string& error) {
    const std::lock_guard lock(mutex_);
    running_entry(worker, task_id).state = State::failed;
    --running_count_;
    if (!first_error_) {
        first_error_ = error;
    }
    if (finished()) {
        finished_changed_.notify_all();
    }
}

std::optional<std::string> TaskManager::wait_until_finished() {
    std::unique_lock lock(mutex_);
    // Releases the mutex while asleep, and takes it again before checking.
    finished_changed_.wait(lock, [this] { return finished(); });
    return first_error_;
}

void TaskManager::check_worker(int worker) const {
    if (worker < 0 || worker >= worker_count_) {
        throw std::invalid_argument("unknown worker " + std::to_string(worker));
    }
}

TaskManager::Entry& TaskManager::running_entry(int worker, int task_id) {
    check_worker(worker);
    if (task_id < 0 || static_cast<std::size_t>(task_id) >= entries_.size()) {
        throw std::invalid_argument("unknown task " + std::to_string(task_id));
    }
    Entry& entry = entries_[task_id];
    if (entry.state != State::running || task_id % worker_count_ != worker) {
        throw std::invalid_argument("worker " + std::to_string(worker) +
                                    " is not running task " + std::to_string(task_id));
    }
    return entry;
}

bool TaskManager::finished() const {
    return running_count_ == 0 && (waiting_count_ == 0 || first_error_.has_value());
}

}  // namespace transcoder
