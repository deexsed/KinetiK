#include <kinetik/core/job_queue.hpp>

#include <utility>

namespace kinetik::core {

std::expected<void, JobError> JobQueue::enqueue(Task&& task)
{
    if (!task) {
        return std::unexpected{JobError::emptyTask};
    }
    if (tasks_.size() >= capacity_) {
        return std::unexpected{JobError::queueFull};
    }
    tasks_.push_back(std::move(task));
    return {};
}

std::expected<std::size_t, JobError> JobQueue::executePending()
{
    if (executing_) {
        return std::unexpected{JobError::executionInProgress};
    }
    executing_ = true;
    struct ResetOnExit {
        bool& flag;
        ~ResetOnExit() { flag = false; }
    } guard{executing_};

    const auto count = tasks_.size();
    for (std::size_t index = 0; index < count; ++index) {
        auto task = std::move(tasks_.front());
        tasks_.pop_front();
        task();
    }
    return count;
}

} // namespace kinetik::core
