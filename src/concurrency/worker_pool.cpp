#include "concurrency/worker_pool.hpp"

namespace yubi::concurrency {

BoundedWorkerPool::BoundedWorkerPool(WorkerPoolConfig config) : config_(config) {
    if (config_.worker_count == 0) {
        throw std::invalid_argument("BoundedWorkerPool requires worker_count >= 1");
    }
    if (config_.max_queue_depth == 0) {
        throw std::invalid_argument("BoundedWorkerPool requires max_queue_depth >= 1");
    }

    workers_.reserve(config_.worker_count);
    for (std::size_t i = 0; i < config_.worker_count; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
}

BoundedWorkerPool::~BoundedWorkerPool() {
    shutdown(true);
}

SubmitStatus BoundedWorkerPool::try_submit(std::function<void()> task,
                                           std::shared_ptr<CancellationToken> token,
                                           std::function<void()> on_cancel) {
    if (!task) {
        throw std::invalid_argument("Cannot submit an empty task to BoundedWorkerPool");
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return SubmitStatus::ShuttingDown;
        }
        if (queue_.size() >= config_.max_queue_depth) {
            rejected_queue_full_count_.fetch_add(1, std::memory_order_relaxed);
            return SubmitStatus::QueueFull;
        }
        queue_.push_back(QueuedTask{std::move(task), std::move(token), std::move(on_cancel)});
        submitted_count_.fetch_add(1, std::memory_order_relaxed);
    }
    cv_.notify_one();
    return SubmitStatus::Accepted;
}

void BoundedWorkerPool::shutdown(bool drain_pending) {
    std::deque<QueuedTask> discarded;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ && drain_pending == drain_on_stop_) {
            // Still ensure threads are joined below if called concurrently.
        } else {
            stopping_ = true;
            drain_on_stop_ = drain_pending;
            if (!drain_pending) {
                discarded.swap(queue_);
            }
        }
    }

    for (auto& item : discarded) {
        if (item.token) {
            item.token->cancel();
        }
        timed_out_or_cancelled_count_.fetch_add(1, std::memory_order_relaxed);
        if (item.on_cancel) {
            try {
                item.on_cancel();
            } catch (...) {
            }
        }
    }

    cv_.notify_all();
    std::lock_guard<std::mutex> join_lock(join_mutex_);
    for (auto& t : workers_) {
        if (t.joinable()) {
            t.join();
        }
    }
}

bool BoundedWorkerPool::is_shutting_down() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
}

WorkerPoolStats BoundedWorkerPool::stats() const noexcept {
    std::size_t q_size = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        q_size = queue_.size();
    }
    return WorkerPoolStats{
        .worker_count = config_.worker_count,
        .max_queue_depth = config_.max_queue_depth,
        .queued_tasks = q_size,
        .active_workers = active_workers_.load(std::memory_order_relaxed),
        .submitted_count = submitted_count_.load(std::memory_order_relaxed),
        .rejected_queue_full_count = rejected_queue_full_count_.load(std::memory_order_relaxed),
        .completed_count = completed_count_.load(std::memory_order_relaxed),
        .failed_count = failed_count_.load(std::memory_order_relaxed),
        .timed_out_or_cancelled_count =
            timed_out_or_cancelled_count_.load(std::memory_order_relaxed),
    };
}

void BoundedWorkerPool::worker_loop() {
    while (true) {
        QueuedTask item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });

            if (stopping_ && (!drain_on_stop_ || queue_.empty())) {
                return;
            }
            if (queue_.empty()) {
                continue;
            }
            item = std::move(queue_.front());
            queue_.pop_front();
        }

        if (item.token && item.token->is_cancelled_or_expired()) {
            timed_out_or_cancelled_count_.fetch_add(1, std::memory_order_relaxed);
            if (item.on_cancel) {
                try {
                    item.on_cancel();
                } catch (...) {
                }
            }
            continue;
        }

        active_workers_.fetch_add(1, std::memory_order_relaxed);
        try {
            item.fn();
            completed_count_.fetch_add(1, std::memory_order_relaxed);
        } catch (...) {
            failed_count_.fetch_add(1, std::memory_order_relaxed);
        }
        active_workers_.fetch_sub(1, std::memory_order_relaxed);
    }
}

}  // namespace yubi::concurrency

