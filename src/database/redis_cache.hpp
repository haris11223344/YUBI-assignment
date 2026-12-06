#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

#include "day_count/date.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"

struct redisContext;

namespace yubi::database {

struct RedisConfig {
    std::string host{"127.0.0.1"};
    int port{6379};
    std::string password{};
    int db{0};
    int connect_timeout_ms{300};
    int command_timeout_ms{200};
    int default_ttl_seconds{300};
    int circuit_cooldown_seconds{5};
    bool enabled{true};
};

struct PricingCacheKeyInput {
    std::string bond_id;
    std::string canonical_bond_terms;
    yubi::day_count::Date pricing_date{yubi::day_count::Date::from_ymd(2024, 1, 1)};
    std::string snapshot_id;
    uint64_t snapshot_version{1};
    std::string rate_or_curve_id;
    uint64_t yield_curve_version{0};
    std::string conventions;
    yubi::pricing::RoundingMode rounding{yubi::pricing::RoundingMode::HalfEven};
    std::string engine_version{std::string(yubi::pricing::kEngineVersion)};
};

/// Builds a deterministic, staleness-safe Redis cache key incorporating bond terms,
/// pricing date, snapshot version, yield-curve version, conventions, and engine version.
[[nodiscard]] std::string build_pricing_cache_key(const PricingCacheKeyInput& input);

/// Deterministic SHA-256 hex digest helper.
[[nodiscard]] std::string sha256_hex(std::string_view data);

/// Non-authoritative Redis look-aside cache for BondPricingResult.
/// Safely degrades to cache-miss when Redis is disabled or unreachable.
class RedisPricingCache {
public:
    explicit RedisPricingCache(RedisConfig config = {});
    ~RedisPricingCache();

    RedisPricingCache(const RedisPricingCache&) = delete;
    RedisPricingCache& operator=(const RedisPricingCache&) = delete;

    [[nodiscard]] std::optional<yubi::pricing::BondPricingResult> get(
        const std::string& cache_key);

    /// Caches complete, valid pricing results only. Returns false if incomplete or Redis unavailable.
    bool put(const std::string& cache_key,
             const yubi::pricing::BondPricingResult& result,
             int ttl_seconds = -1);

    bool invalidate_key(const std::string& cache_key);
    std::size_t invalidate_prefix(const std::string& prefix);
    [[nodiscard]] bool ping();

    [[nodiscard]] uint64_t hits() const noexcept {
        return hits_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] uint64_t misses() const noexcept {
        return misses_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] uint64_t errors() const noexcept {
        return errors_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] double hit_ratio() const noexcept;
    [[nodiscard]] bool is_circuit_open() const noexcept;

private:
    bool ensure_connected_locked();
    void disconnect_locked();
    void trip_circuit_locked();

    RedisConfig config_;
    mutable std::mutex mutex_;
    redisContext* ctx_{nullptr};
    std::chrono::steady_clock::time_point circuit_open_until_{};

    std::atomic<uint64_t> hits_{0};
    std::atomic<uint64_t> misses_{0};
    std::atomic<uint64_t> errors_{0};
};

}  // namespace yubi::database

