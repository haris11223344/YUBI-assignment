#include "database/redis_cache.hpp"

#include <hiredis/hiredis.h>

#include <array>
#include <cstring>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <sstream>

namespace yubi::database {

namespace {

using json = nlohmann::json;
using yubi::day_count::Date;
using yubi::pricing::BondPricingResult;
using yubi::pricing::Decimal;
using yubi::pricing::RoundingMode;

constexpr uint32_t rotr32(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32 - n));
}

constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

std::string rounding_mode_name(RoundingMode mode) {
    switch (mode) {
        case RoundingMode::HalfEven:
            return "HalfEven";
        case RoundingMode::HalfUp:
            return "HalfUp";
        case RoundingMode::HalfDown:
            return "HalfDown";
        case RoundingMode::Up:
            return "Up";
        case RoundingMode::Down:
            return "Down";
        case RoundingMode::Ceiling:
            return "Ceiling";
        case RoundingMode::Floor:
            return "Floor";
    }
    return "HalfEven";
}

bool is_complete_cacheable_result(const BondPricingResult& r) noexcept {
    return !r.bond_id.empty() && !r.snapshot_id.empty() && r.snapshot_version >= 1 &&
           !r.engine_version.empty() && r.dirty_price.is_positive() &&
           !r.conventions_summary.empty();
}

std::string serialize_result(const BondPricingResult& r) {
    json j = {
        {"bond_id", r.bond_id},
        {"pricing_date", r.pricing_date.to_iso_string()},
        {"snapshot_id", r.snapshot_id},
        {"snapshot_version", r.snapshot_version},
        {"engine_version", r.engine_version},
        {"clean_price", r.clean_price.to_string()},
        {"dirty_price", r.dirty_price.to_string()},
        {"accrued_interest", r.accrued_interest.to_string()},
        {"ytm", r.ytm.to_string()},
        {"total_future_cashflows", r.total_future_cashflows.to_string()},
        {"macaulay_duration", r.macaulay_duration.to_string()},
        {"modified_duration", r.modified_duration.to_string()},
        {"convexity", r.convexity.to_string()},
        {"dv01", r.dv01.to_string()},
        {"conventions_summary", r.conventions_summary},
    };
    return j.dump();
}

std::optional<BondPricingResult> deserialize_result(const std::string& payload) {
    try {
        const json j = json::parse(payload);
        BondPricingResult r{
            .bond_id = j.at("bond_id").get<std::string>(),
            .pricing_date = Date::parse_iso(j.at("pricing_date").get<std::string>()),
            .snapshot_id = j.at("snapshot_id").get<std::string>(),
            .snapshot_version = j.at("snapshot_version").get<uint64_t>(),
            .engine_version = j.at("engine_version").get<std::string>(),
            .clean_price = Decimal::from_string(j.at("clean_price").get<std::string>()),
            .dirty_price = Decimal::from_string(j.at("dirty_price").get<std::string>()),
            .accrued_interest = Decimal::from_string(j.at("accrued_interest").get<std::string>()),
            .ytm = Decimal::from_string(j.at("ytm").get<std::string>()),
            .total_future_cashflows =
                Decimal::from_string(j.at("total_future_cashflows").get<std::string>()),
            .macaulay_duration = Decimal::from_string(j.at("macaulay_duration").get<std::string>()),
            .modified_duration = Decimal::from_string(j.at("modified_duration").get<std::string>()),
            .convexity = Decimal::from_string(j.at("convexity").get<std::string>()),
            .dv01 = Decimal::from_string(j.at("dv01").get<std::string>()),
            .cash_flows = {},
            .conventions_summary = j.at("conventions_summary").get<std::string>(),
        };
        if (!is_complete_cacheable_result(r)) {
            return std::nullopt;
        }
        return r;
    } catch (...) {
        return std::nullopt;
    }
}

struct RedisReplyGuard {
    redisReply* reply{nullptr};
    ~RedisReplyGuard() {
        if (reply != nullptr) {
            freeReplyObject(reply);
        }
    }
};

timeval ms_to_timeval(int ms) {
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return tv;
}

}  // namespace

std::string sha256_hex(std::string_view data) {
    std::array<uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    std::vector<uint8_t> padded(data.begin(), data.end());
    const uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8ULL;
    padded.push_back(0x80u);
    while ((padded.size() % 64) != 56) {
        padded.push_back(0x00u);
    }
    for (int shift = 56; shift >= 0; shift -= 8) {
        padded.push_back(static_cast<uint8_t>((bit_len >> shift) & 0xffu));
    }

    for (std::size_t offset = 0; offset < padded.size(); offset += 64) {
        std::array<uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            const std::size_t j = offset + i * 4;
            w[i] = (static_cast<uint32_t>(padded[j]) << 24) |
                   (static_cast<uint32_t>(padded[j + 1]) << 16) |
                   (static_cast<uint32_t>(padded[j + 2]) << 8) |
                   static_cast<uint32_t>(padded[j + 3]);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

        for (std::size_t i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
            const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;

            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (uint32_t word : h) {
        oss << std::setw(8) << word;
    }
    return oss.str();
}

std::string build_pricing_cache_key(const PricingCacheKeyInput& input) {
    std::ostringstream material;
    material << "bond_id=" << input.bond_id
             << "|terms=" << input.canonical_bond_terms
             << "|date=" << input.pricing_date.to_iso_string()
             << "|snap=" << input.snapshot_id
             << "|snap_ver=" << input.snapshot_version
             << "|rate_or_curve=" << input.rate_or_curve_id
             << "|curve_ver=" << input.yield_curve_version
             << "|conv=" << input.conventions
             << "|rnd=" << rounding_mode_name(input.rounding)
             << "|eng=" << input.engine_version;

    const std::string digest = sha256_hex(material.str());
    const std::string bond_tag = input.bond_id.empty() ? "anon" : input.bond_id;
    const std::string snap_tag = input.snapshot_id.empty() ? "nosnap" : input.snapshot_id;

    std::ostringstream key;
    key << "yubi:price:v1:" << bond_tag << ":" << input.pricing_date.to_iso_string() << ":"
        << snap_tag << "@v" << input.snapshot_version << ":cv" << input.yield_curve_version
        << ":" << digest.substr(0, 24);
    return key.str();
}

RedisPricingCache::RedisPricingCache(RedisConfig config) : config_(std::move(config)) {}

RedisPricingCache::~RedisPricingCache() {
    std::lock_guard<std::mutex> lock(mutex_);
    disconnect_locked();
}

void RedisPricingCache::disconnect_locked() {
    if (ctx_ != nullptr) {
        redisFree(ctx_);
        ctx_ = nullptr;
    }
}

void RedisPricingCache::trip_circuit_locked() {
    disconnect_locked();
    circuit_open_until_ = std::chrono::steady_clock::now() +
                          std::chrono::seconds(config_.circuit_cooldown_seconds);
}

bool RedisPricingCache::ensure_connected_locked() {
    if (!config_.enabled) {
        return false;
    }
    if (ctx_ != nullptr && ctx_->err == 0) {
        return true;
    }
    disconnect_locked();

    const auto now = std::chrono::steady_clock::now();
    if (now < circuit_open_until_) {
        return false;
    }

    const timeval c_tv = ms_to_timeval(config_.connect_timeout_ms);
    ctx_ = redisConnectWithTimeout(config_.host.c_str(), config_.port, c_tv);
    if (ctx_ == nullptr || ctx_->err != 0) {
        trip_circuit_locked();
        return false;
    }

    const timeval cmd_tv = ms_to_timeval(config_.command_timeout_ms);
    redisSetTimeout(ctx_, cmd_tv);

    if (!config_.password.empty()) {
        RedisReplyGuard auth{static_cast<redisReply*>(
            redisCommand(ctx_, "AUTH %s", config_.password.c_str()))};
        if (!auth.reply || auth.reply->type == REDIS_REPLY_ERROR) {
            trip_circuit_locked();
            return false;
        }
    }

    if (config_.db != 0) {
        RedisReplyGuard sel{
            static_cast<redisReply*>(redisCommand(ctx_, "SELECT %d", config_.db))};
        if (!sel.reply || sel.reply->type == REDIS_REPLY_ERROR) {
            trip_circuit_locked();
            return false;
        }
    }

    return true;
}

std::optional<BondPricingResult> RedisPricingCache::get(const std::string& cache_key) {
    if (!config_.enabled || cache_key.empty()) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!ensure_connected_locked()) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        misses_.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }

    RedisReplyGuard reply{
        static_cast<redisReply*>(redisCommand(ctx_, "GET %s", cache_key.c_str()))};
    if (reply.reply == nullptr) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        misses_.fetch_add(1, std::memory_order_relaxed);
        trip_circuit_locked();
        return std::nullopt;
    }
    if (reply.reply->type == REDIS_REPLY_NIL) {
        misses_.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }
    if (reply.reply->type != REDIS_REPLY_STRING || reply.reply->str == nullptr) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        misses_.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }

    const std::string raw(reply.reply->str, reply.reply->len);
    auto parsed = deserialize_result(raw);
    if (!parsed.has_value()) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        misses_.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }

    hits_.fetch_add(1, std::memory_order_relaxed);
    return parsed;
}

bool RedisPricingCache::put(const std::string& cache_key,
                            const BondPricingResult& result,
                            int ttl_seconds) {
    if (!config_.enabled || cache_key.empty() || !is_complete_cacheable_result(result)) {
        return false;
    }

    const int effective_ttl = (ttl_seconds > 0) ? ttl_seconds : config_.default_ttl_seconds;
    if (effective_ttl <= 0) {
        return false;
    }

    const std::string payload = serialize_result(result);

    std::lock_guard<std::mutex> lock(mutex_);
    if (!ensure_connected_locked()) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    RedisReplyGuard reply{static_cast<redisReply*>(
        redisCommand(ctx_, "SETEX %s %d %b", cache_key.c_str(), effective_ttl,
                     payload.data(), payload.size()))};
    if (reply.reply == nullptr || reply.reply->type == REDIS_REPLY_ERROR) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        trip_circuit_locked();
        return false;
    }
    return true;
}

bool RedisPricingCache::invalidate_key(const std::string& cache_key) {
    if (!config_.enabled || cache_key.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ensure_connected_locked()) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    RedisReplyGuard reply{
        static_cast<redisReply*>(redisCommand(ctx_, "DEL %s", cache_key.c_str()))};
    if (reply.reply == nullptr || reply.reply->type == REDIS_REPLY_ERROR) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        trip_circuit_locked();
        return false;
    }
    return true;
}

std::size_t RedisPricingCache::invalidate_prefix(const std::string& prefix) {
    if (!config_.enabled || prefix.empty()) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ensure_connected_locked()) {
        errors_.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }

    const std::string pattern = prefix + "*";
    std::size_t deleted = 0;
    std::string cursor = "0";
    do {
        RedisReplyGuard scan{static_cast<redisReply*>(
            redisCommand(ctx_, "SCAN %s MATCH %s COUNT 100", cursor.c_str(), pattern.c_str()))};
        if (scan.reply == nullptr || scan.reply->type != REDIS_REPLY_ARRAY ||
            scan.reply->elements < 2) {
            errors_.fetch_add(1, std::memory_order_relaxed);
            trip_circuit_locked();
            break;
        }
        if (scan.reply->element[0]->str != nullptr) {
            cursor = scan.reply->element[0]->str;
        } else {
            cursor = "0";
        }
        const redisReply* keys = scan.reply->element[1];
        if (keys != nullptr && keys->type == REDIS_REPLY_ARRAY) {
            for (std::size_t i = 0; i < keys->elements; ++i) {
                const redisReply* k = keys->element[i];
                if (k != nullptr && k->str != nullptr) {
                    RedisReplyGuard del{
                        static_cast<redisReply*>(redisCommand(ctx_, "DEL %s", k->str))};
                    if (del.reply != nullptr && del.reply->type == REDIS_REPLY_INTEGER) {
                        deleted += static_cast<std::size_t>(del.reply->integer);
                    }
                }
            }
        }
    } while (cursor != "0");

    return deleted;
}

bool RedisPricingCache::ping() {
    if (!config_.enabled) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ensure_connected_locked()) {
        return false;
    }
    RedisReplyGuard reply{static_cast<redisReply*>(redisCommand(ctx_, "PING"))};
    if (reply.reply == nullptr || reply.reply->type == REDIS_REPLY_ERROR) {
        trip_circuit_locked();
        return false;
    }
    return true;
}

double RedisPricingCache::hit_ratio() const noexcept {
    const uint64_t h = hits_.load(std::memory_order_relaxed);
    const uint64_t m = misses_.load(std::memory_order_relaxed);
    const uint64_t total = h + m;
    if (total == 0) {
        return 0.0;
    }
    return static_cast<double>(h) / static_cast<double>(total);
}

bool RedisPricingCache::is_circuit_open() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::chrono::steady_clock::now() < circuit_open_until_;
}

}  // namespace yubi::database

