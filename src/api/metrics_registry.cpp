#include "api/metrics_registry.hpp"

#include <algorithm>
#include <sstream>
#include <vector>

namespace yubi::api {

namespace {

double percentile_sorted(const std::vector<uint64_t>& sorted_us, double p) {
    if (sorted_us.empty()) {
        return 0.0;
    }
    const double idx = p * static_cast<double>(sorted_us.size() - 1);
    const auto lo = static_cast<std::size_t>(idx);
    const auto hi = std::min(lo + 1, sorted_us.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    const double val_us = static_cast<double>(sorted_us[lo]) * (1.0 - frac) +
                          static_cast<double>(sorted_us[hi]) * frac;
    return val_us / 1000.0;
}

}  // namespace

MetricsRegistry::MetricsRegistry(std::size_t max_latency_samples)
    : start_time_(std::chrono::steady_clock::now()),
      max_latency_samples_(max_latency_samples == 0 ? 1024 : max_latency_samples) {}

void MetricsRegistry::record_request(const std::string& method,
                                     const std::string& route,
                                     int status_code,
                                     uint64_t latency_micros) {
    total_requests_.fetch_add(1, std::memory_order_relaxed);
    if (status_code >= 500) {
        total_errors_5xx_.fetch_add(1, std::memory_order_relaxed);
    } else if (status_code >= 400) {
        total_errors_4xx_.fetch_add(1, std::memory_order_relaxed);
    }

    const auto now = std::chrono::steady_clock::now();
    const auto window_cutoff = now - std::chrono::seconds(60);

    std::lock_guard<std::mutex> lock(mutex_);
    if (latency_samples_us_.size() >= max_latency_samples_) {
        latency_sum_us_ -= latency_samples_us_.front();
        latency_samples_us_.pop_front();
    }
    latency_samples_us_.push_back(latency_micros);
    latency_sum_us_ += latency_micros;

    recent_request_times_.push_back(now);
    while (!recent_request_times_.empty() && recent_request_times_.front() < window_cutoff) {
        recent_request_times_.pop_front();
    }

    ++route_counts_[RouteKey{.method = method, .route = route, .status_code = status_code}];
}

void MetricsRegistry::record_queue_rejection() noexcept {
    queue_rejections_.fetch_add(1, std::memory_order_relaxed);
}

void MetricsRegistry::update_cache_metrics(uint64_t hits,
                                           uint64_t misses,
                                           uint64_t errors,
                                           double hit_ratio,
                                           bool circuit_open) noexcept {
    cache_hits_.store(hits, std::memory_order_relaxed);
    cache_misses_.store(misses, std::memory_order_relaxed);
    cache_errors_.store(errors, std::memory_order_relaxed);
    cache_hit_ratio_.store(hit_ratio, std::memory_order_relaxed);
    redis_circuit_open_.store(circuit_open, std::memory_order_relaxed);
}

void MetricsRegistry::update_pool_metrics(
    const yubi::concurrency::WorkerPoolStats& stats) noexcept {
    worker_queued_tasks_.store(stats.queued_tasks, std::memory_order_relaxed);
    worker_active_workers_.store(stats.active_workers, std::memory_order_relaxed);
    worker_completed_.store(stats.completed_count, std::memory_order_relaxed);
    worker_failed_.store(stats.failed_count, std::memory_order_relaxed);
}

PerformanceSnapshot MetricsRegistry::snapshot() const {
    PerformanceSnapshot snap;
    const auto now = std::chrono::steady_clock::now();
    const double uptime =
        std::chrono::duration<double>(now - start_time_).count();
    snap.uptime_seconds = uptime;

    snap.total_requests = total_requests_.load(std::memory_order_relaxed);
    snap.total_errors_4xx = total_errors_4xx_.load(std::memory_order_relaxed);
    snap.total_errors_5xx = total_errors_5xx_.load(std::memory_order_relaxed);
    snap.queue_rejections = queue_rejections_.load(std::memory_order_relaxed);

    snap.error_rate =
        snap.total_requests == 0
            ? 0.0
            : static_cast<double>(snap.total_errors_5xx + snap.total_errors_4xx) /
                  static_cast<double>(snap.total_requests);

    snap.cache_hits = cache_hits_.load(std::memory_order_relaxed);
    snap.cache_misses = cache_misses_.load(std::memory_order_relaxed);
    snap.cache_errors = cache_errors_.load(std::memory_order_relaxed);
    snap.cache_hit_ratio = cache_hit_ratio_.load(std::memory_order_relaxed);
    snap.redis_circuit_open = redis_circuit_open_.load(std::memory_order_relaxed);

    snap.worker_queued_tasks = worker_queued_tasks_.load(std::memory_order_relaxed);
    snap.worker_active_workers = worker_active_workers_.load(std::memory_order_relaxed);
    snap.worker_completed = worker_completed_.load(std::memory_order_relaxed);
    snap.worker_failed = worker_failed_.load(std::memory_order_relaxed);

    std::vector<uint64_t> sorted_samples;
    std::size_t recent_count = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sorted_samples.assign(latency_samples_us_.begin(), latency_samples_us_.end());
        const auto cutoff = now - std::chrono::seconds(60);
        for (const auto& t : recent_request_times_) {
            if (t >= cutoff) {
                ++recent_count;
            }
        }
        if (!latency_samples_us_.empty()) {
            snap.avg_latency_ms =
                (static_cast<double>(latency_sum_us_) /
                 static_cast<double>(latency_samples_us_.size())) /
                1000.0;
        }
    }

    const double effective_window = std::min(std::max(uptime, 0.001), 60.0);
    snap.throughput_rps = static_cast<double>(recent_count) / effective_window;

    std::sort(sorted_samples.begin(), sorted_samples.end());
    snap.p50_latency_ms = percentile_sorted(sorted_samples, 0.50);
    snap.p95_latency_ms = percentile_sorted(sorted_samples, 0.95);
    snap.p99_latency_ms = percentile_sorted(sorted_samples, 0.99);
    return snap;
}

std::string MetricsRegistry::render_prometheus() const {
    const auto snap = snapshot();
    std::map<RouteKey, uint64_t> routes_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        routes_copy = route_counts_;
    }

    std::ostringstream oss;
    oss << "# HELP yubi_http_requests_total Total HTTP requests handled by route and status\n"
        << "# TYPE yubi_http_requests_total counter\n";
    for (const auto& [k, count] : routes_copy) {
        oss << "yubi_http_requests_total{method=\"" << k.method << "\",route=\"" << k.route
            << "\",status=\"" << k.status_code << "\"} " << count << "\n";
    }

    oss << "# HELP yubi_http_throughput_rps Requests per second over recent window\n"
        << "# TYPE yubi_http_throughput_rps gauge\n"
        << "yubi_http_throughput_rps " << snap.throughput_rps << "\n"
        << "# HELP yubi_http_latency_ms HTTP latency percentiles in milliseconds\n"
        << "# TYPE yubi_http_latency_ms gauge\n"
        << "yubi_http_latency_ms{quantile=\"avg\"} " << snap.avg_latency_ms << "\n"
        << "yubi_http_latency_ms{quantile=\"0.5\"} " << snap.p50_latency_ms << "\n"
        << "yubi_http_latency_ms{quantile=\"0.95\"} " << snap.p95_latency_ms << "\n"
        << "yubi_http_latency_ms{quantile=\"0.99\"} " << snap.p99_latency_ms << "\n"
        << "# HELP yubi_queue_rejections_total Bounded worker queue 503 rejections\n"
        << "# TYPE yubi_queue_rejections_total counter\n"
        << "yubi_queue_rejections_total " << snap.queue_rejections << "\n"
        << "# HELP yubi_redis_cache_hits_total Redis pricing cache hits\n"
        << "# TYPE yubi_redis_cache_hits_total counter\n"
        << "yubi_redis_cache_hits_total " << snap.cache_hits << "\n"
        << "# HELP yubi_redis_cache_misses_total Redis pricing cache misses\n"
        << "# TYPE yubi_redis_cache_misses_total counter\n"
        << "yubi_redis_cache_misses_total " << snap.cache_misses << "\n"
        << "# HELP yubi_redis_cache_hit_ratio Redis pricing cache hit ratio\n"
        << "# TYPE yubi_redis_cache_hit_ratio gauge\n"
        << "yubi_redis_cache_hit_ratio " << snap.cache_hit_ratio << "\n"
        << "# HELP yubi_worker_pool_queued Current queued bulk pricing tasks\n"
        << "# TYPE yubi_worker_pool_queued gauge\n"
        << "yubi_worker_pool_queued " << snap.worker_queued_tasks << "\n"
        << "# HELP yubi_worker_pool_active Active worker threads\n"
        << "# TYPE yubi_worker_pool_active gauge\n"
        << "yubi_worker_pool_active " << snap.worker_active_workers << "\n";
    return oss.str();
}

}  // namespace yubi::api

