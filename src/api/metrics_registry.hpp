#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>

#include "concurrency/worker_pool.hpp"

namespace yubi::api {

struct RouteKey {
    std::string method;
    std::string route;
    int status_code{200};

    friend bool operator<(const RouteKey& a, const RouteKey& b) {
        if (a.method != b.method) {
            return a.method < b.method;
        }
        if (a.route != b.route) {
            return a.route < b.route;
        }
        return a.status_code < b.status_code;
    }
};

struct PerformanceSnapshot {
    double uptime_seconds{0.0};
    uint64_t total_requests{0};
    uint64_t total_errors_4xx{0};
    uint64_t total_errors_5xx{0};
    uint64_t queue_rejections{0};
    double throughput_rps{0.0};
    double error_rate{0.0};
    double avg_latency_ms{0.0};
    double p50_latency_ms{0.0};
    double p95_latency_ms{0.0};
    double p99_latency_ms{0.0};
    uint64_t cache_hits{0};
    uint64_t cache_misses{0};
    uint64_t cache_errors{0};
    double cache_hit_ratio{0.0};
    bool redis_circuit_open{false};
    std::size_t worker_queued_tasks{0};
    std::size_t worker_active_workers{0};
    uint64_t worker_completed{0};
    uint64_t worker_failed{0};
};

/// Thread-safe telemetry collector for REST endpoint latency percentiles,
/// throughput, error rates, queue saturation, cache hit ratio, and Prometheus output.
class MetricsRegistry {
public:
    explicit MetricsRegistry(std::size_t max_latency_samples = 4096);

    void record_request(const std::string& method,
                        const std::string& route,
                        int status_code,
                        uint64_t latency_micros);

    void record_queue_rejection() noexcept;

    void update_cache_metrics(uint64_t hits,
                              uint64_t misses,
                              uint64_t errors,
                              double hit_ratio,
                              bool circuit_open) noexcept;

    void update_pool_metrics(const yubi::concurrency::WorkerPoolStats& stats) noexcept;

    [[nodiscard]] PerformanceSnapshot snapshot() const;
    [[nodiscard]] std::string render_prometheus() const;

private:
    std::chrono::steady_clock::time_point start_time_;
    std::size_t max_latency_samples_;

    mutable std::mutex mutex_;
    std::deque<uint64_t> latency_samples_us_;
    std::deque<std::chrono::steady_clock::time_point> recent_request_times_;
    std::map<RouteKey, uint64_t> route_counts_;
    uint64_t latency_sum_us_{0};

    std::atomic<uint64_t> total_requests_{0};
    std::atomic<uint64_t> total_errors_4xx_{0};
    std::atomic<uint64_t> total_errors_5xx_{0};
    std::atomic<uint64_t> queue_rejections_{0};

    std::atomic<uint64_t> cache_hits_{0};
    std::atomic<uint64_t> cache_misses_{0};
    std::atomic<uint64_t> cache_errors_{0};
    std::atomic<double> cache_hit_ratio_{0.0};
    std::atomic<bool> redis_circuit_open_{false};

    std::atomic<std::size_t> worker_queued_tasks_{0};
    std::atomic<std::size_t> worker_active_workers_{0};
    std::atomic<uint64_t> worker_completed_{0};
    std::atomic<uint64_t> worker_failed_{0};
};

}  // namespace yubi::api

