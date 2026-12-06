#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace yubi::concurrency {

enum class SubmitStatus {
    Accepted,
    QueueFull,
    ShuttingDown
};

struct WorkerPoolConfig {
    std::size_t worker_count{4};
    std::size_t max_queue_depth{1024};
};

struct WorkerPoolStats {
    std::size_t worker_count{0};
    std::size_t max_queue_depth{0};
    std::size_t queued_tasks{0};
    std::size_t active_workers{0};
    uint64_t submitted_count{0};
    uint64_t rejected_queue_full_count{0};
    uint64_t completed_count{0};
    uint64_t failed_count{0};
    uint64_t timed_out_or_cancelled_count{0};
};

class PoolRejectedError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class TaskTimedOutError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Cooperative cancellation and deadline token shared safely across threads.
class CancellationToken {
public:
    explicit CancellationToken(
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) noexcept
        : deadline_(deadline) {}

    void cancel() noexcept { cancelled_.store(true, std::memory_order_release); }

    [[nodiscard]] bool is_cancelled() const noexcept {
        return cancelled_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool is_expired() const noexcept {
        return deadline_.has_value() && std::chrono::steady_clock::now() >= *deadline_;
    }

    [[nodiscard]] bool is_cancelled_or_expired() const noexcept {
        return is_cancelled() || is_expired();
    }

    [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> deadline() const noexcept {
        return deadline_;
    }

private:
    std::atomic<bool> cancelled_{false};
    std::optional<std::chrono::steady_clock::time_point> deadline_;
};

/// Bounded thread pool with fixed worker count, bounded FIFO queue, non-blocking
/// backpressure, cooperative timeouts, exception isolation, and RAII graceful shutdown.
class BoundedWorkerPool {
public:
    explicit BoundedWorkerPool(WorkerPoolConfig config);
    ~BoundedWorkerPool();

    BoundedWorkerPool(const BoundedWorkerPool&) = delete;
    BoundedWorkerPool& operator=(const BoundedWorkerPool&) = delete;
    BoundedWorkerPool(BoundedWorkerPool&&) = delete;
    BoundedWorkerPool& operator=(BoundedWorkerPool&&) = delete;

    /// Non-blocking submission of a unit of work. Returns QueueFull immediately on saturation.
    /// Optional `on_cancel` is invoked if the task is skipped due to cancellation/timeout or
    /// non-draining shutdown.
    SubmitStatus try_submit(
        std::function<void()> task,
        std::shared_ptr<CancellationToken> token = nullptr,
        std::function<void()> on_cancel = nullptr);

    /// Submits a callable returning R and yields a std::future<R> alongside SubmitStatus.
    template <typename Fn>
    auto try_submit_future(Fn&& fn, std::shared_ptr<CancellationToken> token = nullptr)
        -> std::pair<SubmitStatus, std::future<std::invoke_result_t<std::decay_t<Fn>>>> {
        using R = std::invoke_result_t<std::decay_t<Fn>>;
        auto task_ptr = std::make_shared<std::packaged_task<R()>>(std::forward<Fn>(fn));
        std::future<R> fut = task_ptr->get_future();

        const SubmitStatus status = try_submit([task_ptr]() { (*task_ptr)(); }, std::move(token));
        return {status, std::move(fut)};
    }

    /// Initiates graceful shutdown. When `drain_pending` is true, queued tasks run before exit;
    /// when false, unstarted queued tasks are cancelled immediately.
    void shutdown(bool drain_pending = true);

    [[nodiscard]] bool is_shutting_down() const noexcept;
    [[nodiscard]] WorkerPoolStats stats() const noexcept;

private:
    struct QueuedTask {
        std::function<void()> fn;
        std::shared_ptr<CancellationToken> token;
        std::function<void()> on_cancel;
    };

    void worker_loop();

    WorkerPoolConfig config_;
    mutable std::mutex mutex_;
    std::mutex join_mutex_;
    std::condition_variable cv_;
    std::deque<QueuedTask> queue_;
    std::vector<std::thread> workers_;
    bool stopping_{false};
    bool drain_on_stop_{true};

    std::atomic<std::size_t> active_workers_{0};
    std::atomic<uint64_t> submitted_count_{0};
    std::atomic<uint64_t> rejected_queue_full_count_{0};
    std::atomic<uint64_t> completed_count_{0};
    std::atomic<uint64_t> failed_count_{0};
    std::atomic<uint64_t> timed_out_or_cancelled_count_{0};
};

}  // namespace yubi::concurrency

