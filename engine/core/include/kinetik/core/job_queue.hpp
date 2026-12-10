#pragma once

#include <cstddef>
#include <deque>
#include <expected>
#include <functional>

namespace kinetik::core {

enum class JobError {
    emptyTask,
    queueFull,
    executionInProgress,
};

// Single-threaded queue. The owner outlives any active calls, including callbacks.
// Destruction releases queued tasks without executing them.
class JobQueue final {
public:
    using Task = std::move_only_function<void()>;

    explicit JobQueue(std::size_t capacity) : capacity_{capacity} {}

    JobQueue(const JobQueue&) = delete;
    JobQueue& operator=(const JobQueue&) = delete;
    JobQueue(JobQueue&&) = delete;
    JobQueue& operator=(JobQueue&&) = delete;

    // A rejected submission leaves the task with its caller.
    [[nodiscard]] std::expected<void, JobError> enqueue(Task&& task);

    // Executes the tasks present at entry in submission order. Tasks enqueued
    // by a running task wait for the next call. A throwing task is removed, its
    // exception propagates, and the remaining tasks stay in the queue.
    [[nodiscard]] std::expected<std::size_t, JobError> executePending();

private:
    const std::size_t capacity_;
    std::deque<Task> tasks_;
    bool executing_ = false;
};

} // namespace kinetik::core
