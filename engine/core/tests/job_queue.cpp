#include <kinetik/core/job_queue.hpp>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using kinetik::core::JobError;
using kinetik::core::JobQueue;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void batchOrder()
{
    JobQueue queue{2};
    std::vector<int> order;
    const auto empty = queue.enqueue({});
    require(!empty && empty.error() == JobError::emptyTask, "Empty task accepted");

    queue.enqueue([&] {
        order.push_back(1);
        const auto nested = queue.executePending();
        require(!nested && nested.error() == JobError::executionInProgress, "Nested execution started");
        queue.enqueue([&] { order.push_back(3); }).value();
    }).value();
    queue.enqueue([&] { order.push_back(2); }).value();
    JobQueue::Task excess = [&] { order.push_back(4); };
    const auto overflow = queue.enqueue(std::move(excess));
    require(!overflow && overflow.error() == JobError::queueFull && excess, "Full queue consumed a task");

    require(queue.executePending().value() == 2 && order == std::vector{1, 2}, "Unexpected first batch");
    require(queue.executePending().value() == 1 && order == std::vector{1, 2, 3}, "New task was not deferred");
    queue.enqueue(std::move(excess)).value();
    require(queue.executePending().value() == 1 && order == std::vector{1, 2, 3, 4}, "Retry lost a rejected task");
    require(queue.executePending().value() == 0, "Completed task remained queued");
}

void exceptionAndLifetime()
{
    struct TaskFailure {};
    std::weak_ptr<int> pending;
    {
        JobQueue queue{3};
        auto resource = std::make_shared<int>(42);
        pending = resource;
        queue.enqueue([resource = std::move(resource)] { require(*resource == 42, "Captured resource is invalid"); }).value();
        queue.enqueue([] { throw TaskFailure{}; }).value();
        bool finalTaskRan = false;
        queue.enqueue([token = std::make_unique<int>(7), &finalTaskRan] { finalTaskRan = *token == 7; }).value();
        try {
            static_cast<void>(queue.executePending());
            require(false, "Task exception did not propagate");
        } catch (const TaskFailure&) {
            require(pending.expired() && !finalTaskRan, "Queue did not stop at the failing task");
        }
        require(queue.executePending().value() == 1 && finalTaskRan, "Pending task was lost after exception");
        auto remaining = std::make_shared<int>(9);
        pending = remaining;
        queue.enqueue([remaining = std::move(remaining)] { if (remaining) { std::abort(); } }).value();
    }
    require(pending.expired(), "Destroying the queue retained a pending task");
}

} // namespace

int main() try
{
    batchOrder();
    exceptionAndLifetime();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
