#include "api/app_service.hpp"

#include <chrono>
#include <filesystem>

#include "api/json_codecs.hpp"
#include "cashflow/cashflow.hpp"
#include "day_count/calendar.hpp"
#include "risk/risk_analytics.hpp"

namespace yubi::api {

namespace {

using json = nlohmann::json;
using yubi::cashflow::CashFlowGenerator;
using yubi::concurrency::BulkJobResult;
using yubi::concurrency::BulkPricingItem;
using yubi::concurrency::BulkPricingRequest;
using yubi::concurrency::PoolRejectedError;
using yubi::concurrency::ResourceLimitExceededError;
using yubi::concurrency::SubmitStatus;
using yubi::database::BenchmarkRunRecord;
using yubi::database::DatabaseError;
using yubi::database::DatabaseUnavailableError;
using yubi::database::PostgresConfig;
using yubi::database::PostgresRepository;
using yubi::database::PricingCacheKeyInput;
using yubi::database::build_pricing_cache_key;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::day_count::HolidayCalendar;
using yubi::market_data::ExtrapolationPolicy;
using yubi::market_data::InterpolationMethod;
using yubi::market_data::MarketDataError;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::MissingMarketDataError;
using yubi::market_data::StaleMarketDataError;
using yubi::market_data::YieldCurve;
using yubi::market_data::YieldCurvePoint;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondPricingResult;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::PricingError;
using yubi::pricing::RoundingMode;
using yubi::pricing::kEngineVersion;
using yubi::risk::RiskAnalytics;

std::string make_conventions_summary(const BondInstrument& bond) {
    return std::string(yubi::day_count::to_string(bond.day_count)) + ";" +
           std::string(yubi::pricing::to_string(bond.coupon_frequency)) + ";" +
           std::string(yubi::pricing::to_string(bond.compounding));
}

}  // namespace

AppService::AppService(AppServiceConfig config)
    : config_(std::move(config)),
      metrics_(4096),
      worker_pool_(config_.worker_pool),
      bulk_coordinator_(worker_pool_, config_.bulk_limits),
      redis_cache_(config_.redis) {
    if (!config_.pg_dsn.empty()) {
        pg_repo_ = std::make_unique<PostgresRepository>(PostgresConfig{
            .connection_string = config_.pg_dsn,
            .min_connections = 1,
            .max_connections = 16,
            .acquire_timeout_ms = 2000,
        });
        if (pg_repo_->ping() && std::filesystem::exists(config_.migrations_dir)) {
            pg_repo_->apply_migrations(config_.migrations_dir);
        }
    } else if (config_.seed_evaluation_data_in_memory) {
        seed_evaluation_fixtures();
    }
    refresh_telemetry();
}

AppService::~AppService() {
    worker_pool_.shutdown(true);
}

void AppService::seed_evaluation_fixtures() {
    // Explicit sample evaluation dataset matching scripts/migrations/002_seed_evaluation_data.sql
    BondInstrument ust;
    ust.id = "EVAL-UST-5Y-5PCT";
    ust.bond_type = BondType::FixedRate;
    ust.face_value = Decimal::from_int(1000);
    ust.coupon_rate = Decimal::from_string("0.05");
    ust.issue_date = Date::parse_iso("2024-01-15");
    ust.maturity_date = Date::parse_iso("2029-01-15");
    ust.coupon_frequency = CouponFrequency::Semiannual;
    ust.day_count = DayCountConvention::ActActICMA;
    ust.business_day_convention = BusinessDayConvention::Following;
    ust.compounding = CompoundingConvention::Semiannual;
    ust.currency = "USD";
    ust.calendar_name = "WEEKENDS_ONLY";

    BondInstrument corp;
    corp.id = "EVAL-CORP-10Y-625";
    corp.bond_type = BondType::FixedRate;
    corp.face_value = Decimal::from_int(1000);
    corp.coupon_rate = Decimal::from_string("0.0625");
    corp.issue_date = Date::parse_iso("2024-03-01");
    corp.maturity_date = Date::parse_iso("2034-03-01");
    corp.coupon_frequency = CouponFrequency::Quarterly;
    corp.day_count = DayCountConvention::Thirty360US;
    corp.business_day_convention = BusinessDayConvention::ModifiedFollowing;
    corp.compounding = CompoundingConvention::Quarterly;
    corp.end_of_month = true;
    corp.currency = "USD";
    corp.calendar_name = "US_SAMPLE";

    BondInstrument zcb;
    zcb.id = "EVAL-ZCB-3Y";
    zcb.bond_type = BondType::ZeroCoupon;
    zcb.face_value = Decimal::from_int(1000);
    zcb.coupon_rate = Decimal::zero();
    zcb.issue_date = Date::parse_iso("2025-01-15");
    zcb.maturity_date = Date::parse_iso("2028-01-15");
    zcb.coupon_frequency = CouponFrequency::Zero;
    zcb.day_count = DayCountConvention::Act365F;
    zcb.business_day_convention = BusinessDayConvention::Unadjusted;
    zcb.compounding = CompoundingConvention::Continuous;
    zcb.currency = "USD";
    zcb.calendar_name = "WEEKENDS_ONLY";

    std::map<std::string, MarketRateQuote> quotes{
        {"USD_TREASURY_5Y",
         MarketRateQuote{.rate_id = "USD_TREASURY_5Y",
                         .rate = Decimal::from_string("0.0475"),
                         .source = "YUBI_EVALUATION_DATASET",
                         .as_of_timestamp = "2026-01-15T10:00:00Z"}},
        {"USD_CORP_AA_10Y",
         MarketRateQuote{.rate_id = "USD_CORP_AA_10Y",
                         .rate = Decimal::from_string("0.0565"),
                         .source = "YUBI_EVALUATION_DATASET",
                         .as_of_timestamp = "2026-01-15T10:00:00Z"}},
        {"USD_ZERO_3Y",
         MarketRateQuote{.rate_id = "USD_ZERO_3Y",
                         .rate = Decimal::from_string("0.0450"),
                         .source = "YUBI_EVALUATION_DATASET",
                         .as_of_timestamp = "2026-01-15T10:00:00Z"}},
    };

    YieldCurve curve(
        "USD_EVAL_CURVE",
        1,
        "USD",
        CompoundingConvention::Semiannual,
        InterpolationMethod::LogLinearDiscount,
        ExtrapolationPolicy::Flat,
        {
            {.tenor_years = Decimal::from_string("0.25"), .rate = Decimal::from_string("0.0435")},
            {.tenor_years = Decimal::from_string("1.0"), .rate = Decimal::from_string("0.0445")},
            {.tenor_years = Decimal::from_string("2.0"), .rate = Decimal::from_string("0.0455")},
            {.tenor_years = Decimal::from_string("5.0"), .rate = Decimal::from_string("0.0475")},
            {.tenor_years = Decimal::from_string("10.0"), .rate = Decimal::from_string("0.0510")},
            {.tenor_years = Decimal::from_string("30.0"), .rate = Decimal::from_string("0.0535")},
        });

    auto snap = std::make_shared<const MarketDataSnapshot>(
        "EVAL-SNAP-2026-01",
        1,
        "YUBI_EVALUATION_DATASET",
        "2026-01-15T10:00:00Z",
        int64_t{1768471200},
        int64_t{315360000},
        std::move(quotes),
        std::map<std::string, YieldCurve>{{"USD_EVAL_CURVE", std::move(curve)}});

    std::lock_guard<std::mutex> lock(state_mutex_);
    mem_bonds_.emplace(ust.id, ust);
    mem_bonds_.emplace(corp.id, corp);
    mem_bonds_.emplace(zcb.id, zcb);
    mem_snapshots_.emplace(snap->snapshot_id(), std::move(snap));
}

void AppService::refresh_telemetry() {
    metrics_.update_cache_metrics(redis_cache_.hits(),
                                  redis_cache_.misses(),
                                  redis_cache_.errors(),
                                  redis_cache_.hit_ratio(),
                                  redis_cache_.is_circuit_open());
    metrics_.update_pool_metrics(worker_pool_.stats());
}

std::string AppService::next_id(const char* prefix) {
    const uint64_t seq = id_seq_.fetch_add(1, std::memory_order_relaxed) + 1;
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    return std::string(prefix) + "-" + std::to_string(now_ms) + "-" + std::to_string(seq);
}

json AppService::health_status() {
    refresh_telemetry();
    const bool pg_configured = (pg_repo_ != nullptr);
    const bool pg_ok = pg_configured ? pg_repo_->ping() : false;
    const bool redis_ok = redis_cache_.ping();
    const auto pool_stats = worker_pool_.stats();
    const bool healthy = (!pg_configured || pg_ok) && !worker_pool_.is_shutting_down();

    return json{
        {"status", healthy ? "ok" : "degraded"},
        {"engine_version", std::string(kEngineVersion)},
        {"postgres",
         {
             {"configured", pg_configured},
             {"reachable", pg_ok},
             {"mode", pg_configured ? "postgresql" : "standalone_in_memory"},
         }},
        {"redis",
         {
             {"enabled", config_.redis.enabled},
             {"reachable", redis_ok},
             {"circuit_open", redis_cache_.is_circuit_open()},
             {"hit_ratio", redis_cache_.hit_ratio()},
         }},
        {"worker_pool",
         {
             {"worker_count", pool_stats.worker_count},
             {"max_queue_depth", pool_stats.max_queue_depth},
             {"queued_tasks", pool_stats.queued_tasks},
             {"active_workers", pool_stats.active_workers},
         }},
    };
}

std::string AppService::prometheus_metrics() {
    refresh_telemetry();
    return metrics_.render_prometheus();
}

json AppService::create_bond(const json& body) {
    BondInstrument bond = parse_bond_instrument_json(body, true);
    if (bond.id.empty()) {
        bond.id = next_id("BOND");
    }
    bond.validate();

    const HolidayCalendar cal = resolve_calendar_or_throw(bond.calendar_name);
    const auto schedule = CashFlowGenerator::generate(bond, cal);

    if (pg_repo_) {
        try {
            pg_repo_->save_bond_with_schedule(bond, schedule);
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        } catch (const DatabaseError& ex) {
            throw ApiError(500, "DATABASE_ERROR", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        mem_bonds_[bond.id] = bond;
    }

    json cfs = json::array();
    for (const auto& cf : schedule) {
        cfs.push_back(cashflow_to_json(cf));
    }

    return json{
        {"bond", bond_to_json(bond)},
        {"cash_flow_count", schedule.size()},
        {"cash_flows", std::move(cfs)},
    };
}

json AppService::list_bonds(std::size_t limit) {
    std::vector<BondInstrument> bonds;
    if (pg_repo_) {
        try {
            bonds = pg_repo_->list_bonds(limit);
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (const auto& [id, b] : mem_bonds_) {
            (void)id;
            bonds.push_back(b);
            if (bonds.size() >= limit) {
                break;
            }
        }
    }

    json arr = json::array();
    for (const auto& b : bonds) {
        arr.push_back(bond_to_json(b));
    }
    return json{
        {"count", arr.size()},
        {"bonds", std::move(arr)},
    };
}

json AppService::get_bond(const std::string& bond_id) {
    std::optional<BondInstrument> bond;
    if (pg_repo_) {
        try {
            bond = pg_repo_->get_bond(bond_id);
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        const auto it = mem_bonds_.find(bond_id);
        if (it != mem_bonds_.end()) {
            bond = it->second;
        }
    }

    if (!bond.has_value()) {
        throw ApiError(404, "BOND_NOT_FOUND", "Bond not found: " + bond_id);
    }
    return json{{"bond", bond_to_json(*bond)}};
}

json AppService::get_bond_cashflows(const std::string& bond_id) {
    std::optional<BondInstrument> bond;
    std::vector<yubi::cashflow::CashFlowPeriod> schedule;
    if (pg_repo_) {
        try {
            bond = pg_repo_->get_bond(bond_id);
            if (bond.has_value()) {
                schedule = pg_repo_->get_bond_cashflows(bond_id);
                if (schedule.empty()) {
                    schedule = CashFlowGenerator::generate(
                        *bond, resolve_calendar_or_throw(bond->calendar_name));
                }
            }
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        const auto it = mem_bonds_.find(bond_id);
        if (it != mem_bonds_.end()) {
            bond = it->second;
        }
    }

    if (!bond.has_value()) {
        throw ApiError(404, "BOND_NOT_FOUND", "Bond not found: " + bond_id);
    }
    if (schedule.empty()) {
        schedule =
            CashFlowGenerator::generate(*bond, resolve_calendar_or_throw(bond->calendar_name));
    }

    json cfs = json::array();
    Decimal total_coupons = Decimal::zero();
    Decimal total_principal = Decimal::zero();
    for (const auto& cf : schedule) {
        cfs.push_back(cashflow_to_json(cf));
        total_coupons += cf.coupon_amount;
        total_principal += cf.principal_amount;
    }

    return json{
        {"bond_id", bond->id},
        {"currency", bond->currency},
        {"day_count", std::string(yubi::day_count::to_string(bond->day_count))},
        {"coupon_frequency", std::string(yubi::pricing::to_string(bond->coupon_frequency))},
        {"count", schedule.size()},
        {"total_coupons", total_coupons.to_string()},
        {"total_principal", total_principal.to_string()},
        {"cash_flows", std::move(cfs)},
    };
}

json AppService::list_snapshots() {
    json arr = json::array();
    if (pg_repo_) {
        try {
            if (auto snap = pg_repo_->get_market_snapshot("EVAL-SNAP-2026-01")) {
                arr.push_back(snapshot_to_json(*snap));
            }
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (const auto& [sid, snap] : mem_snapshots_) {
            (void)sid;
            arr.push_back(snapshot_to_json(*snap));
        }
    }
    return json{
        {"count", arr.size()},
        {"snapshots", std::move(arr)},
    };
}

json AppService::create_snapshot(const json& body) {
    MarketDataSnapshot snap = parse_market_snapshot_json(body);
    if (pg_repo_) {
        try {
            pg_repo_->save_market_snapshot(snap);
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (mem_snapshots_.count(snap.snapshot_id()) > 0) {
            throw ApiError(409, "SNAPSHOT_EXISTS",
                           "MarketDataSnapshot is immutable and already exists: " +
                               snap.snapshot_id());
        }
        mem_snapshots_.emplace(
            snap.snapshot_id(), std::make_shared<const MarketDataSnapshot>(snap));
    }
    return json{{"snapshot", snapshot_to_json(snap)}};
}

BondInstrument AppService::resolve_bond_from_request(const json& body, bool persist_inline_if_pg) {
    if (body.contains("bond") && body["bond"].is_object()) {
        BondInstrument bond = parse_bond_instrument_json(body["bond"], true);
        if (bond.id.empty()) {
            bond.id = next_id("INLINE-BOND");
        }
        bond.validate();
        if (persist_inline_if_pg && pg_repo_) {
            const auto sched =
                CashFlowGenerator::generate(bond, resolve_calendar_or_throw(bond.calendar_name));
            pg_repo_->save_bond_with_schedule(bond, sched);
        }
        return bond;
    }

    if (body.contains("bond_id") && body["bond_id"].is_string() &&
        !body["bond_id"].get<std::string>().empty()) {
        const std::string bond_id = body["bond_id"].get<std::string>();
        if (pg_repo_) {
            try {
                auto found = pg_repo_->get_bond(bond_id);
                if (!found.has_value()) {
                    throw ApiError(404, "BOND_NOT_FOUND", "Bond not found: " + bond_id);
                }
                return *found;
            } catch (const DatabaseUnavailableError& ex) {
                throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
            }
        }
        std::lock_guard<std::mutex> lock(state_mutex_);
        const auto it = mem_bonds_.find(bond_id);
        if (it == mem_bonds_.end()) {
            throw ApiError(404, "BOND_NOT_FOUND", "Bond not found: " + bond_id);
        }
        return it->second;
    }

    throw ApiError(400, "MISSING_BOND", "Provide either 'bond_id' or inline 'bond' object");
}

std::shared_ptr<const MarketDataSnapshot> AppService::resolve_snapshot(
    const std::string& snapshot_id) {
    if (pg_repo_) {
        try {
            auto s = pg_repo_->get_market_snapshot(snapshot_id);
            if (!s) {
                throw ApiError(404, "SNAPSHOT_NOT_FOUND",
                               "Market data snapshot not found: " + snapshot_id);
            }
            return s;
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    const auto it = mem_snapshots_.find(snapshot_id);
    if (it == mem_snapshots_.end()) {
        throw ApiError(404, "SNAPSHOT_NOT_FOUND",
                       "Market data snapshot not found: " + snapshot_id);
    }
    return it->second;
}

json AppService::calculate_pricing(const json& body, const std::string& request_id) {
    if (!body.is_object()) {
        throw ApiError(400, "INVALID_PAYLOAD", "Request body must be a JSON object");
    }

    const std::string idem_key = body.value("idempotency_key", std::string{});
    if (!idem_key.empty()) {
        if (pg_repo_) {
            try {
                if (auto prior = pg_repo_->get_pricing_by_idempotency_key(idem_key);
                    prior.has_value() && !prior->results.empty()) {
                    return json{
                        {"request_id", prior->request_id},
                        {"idempotency_key", idem_key},
                        {"idempotent_replay", true},
                        {"cache_hit", false},
                        {"result", pricing_result_to_json(prior->results[0], false)},
                    };
                }
            } catch (const DatabaseUnavailableError& ex) {
                throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
            }
        } else {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (const auto it = mem_single_req_by_idem_.find(idem_key);
                it != mem_single_req_by_idem_.end()) {
                const auto& rec = mem_single_by_req_.at(it->second);
                return json{
                    {"request_id", rec.request_id},
                    {"idempotency_key", idem_key},
                    {"idempotent_replay", true},
                    {"cache_hit", rec.cache_hit},
                    {"result", pricing_result_to_json(rec.result, true)},
                };
            }
        }
    }

    const BondInstrument bond = resolve_bond_from_request(body, true);

    Date pricing_date = Date::from_ymd(2026, 1, 15);
    if (body.contains("pricing_date") && body["pricing_date"].is_string() &&
        !body["pricing_date"].get<std::string>().empty()) {
        try {
            pricing_date = Date::parse_iso(body["pricing_date"].get<std::string>());
        } catch (const std::exception& ex) {
            throw ApiError(400, "INVALID_PRICING_DATE", ex.what());
        }
    } else if (bond.pricing_date.has_value()) {
        pricing_date = *bond.pricing_date;
    } else {
        throw ApiError(400, "MISSING_FIELD", "Missing required 'pricing_date'");
    }

    const RoundingMode rounding = parse_rounding_mode_or_throw(body);
    const std::string calendar_name = body.value("calendar_name", bond.calendar_name);
    const HolidayCalendar cal = resolve_calendar_or_throw(calendar_name);
    const bool bypass_cache = body.value("bypass_cache", false);

    const bool has_direct_rate = body.contains("discount_rate") && !body["discount_rate"].is_null();
    const bool has_snapshot =
        body.contains("snapshot_id") && body["snapshot_id"].is_string() &&
        !body["snapshot_id"].get<std::string>().empty();
    if (!has_direct_rate && !has_snapshot) {
        throw ApiError(400, "MISSING_MARKET_DATA",
                       "Provide either 'discount_rate' or 'snapshot_id' + 'rate_or_curve_id'");
    }

    std::optional<Decimal> direct_rate;
    std::shared_ptr<const MarketDataSnapshot> snap;
    std::string rate_or_curve_id;
    bool use_curve = false;
    std::optional<int64_t> eval_epoch;

    PricingCacheKeyInput key_in;
    key_in.bond_id = bond.id;
    key_in.canonical_bond_terms = bond.canonical_terms_string();
    key_in.pricing_date = pricing_date;
    key_in.conventions = make_conventions_summary(bond) + "|" + calendar_name;
    key_in.rounding = rounding;

    if (has_direct_rate) {
        direct_rate = parse_decimal_field(body, "discount_rate");
        key_in.snapshot_id = "DIRECT_RATE";
        key_in.snapshot_version = 1;
        key_in.rate_or_curve_id = direct_rate->to_string();
        key_in.yield_curve_version = 0;
    } else {
        const std::string snap_id = body["snapshot_id"].get<std::string>();
        snap = resolve_snapshot(snap_id);
        if (!body.contains("rate_or_curve_id") || !body["rate_or_curve_id"].is_string() ||
            body["rate_or_curve_id"].get<std::string>().empty()) {
            throw ApiError(400, "MISSING_FIELD",
                           "rate_or_curve_id is required when pricing against a snapshot");
        }
        rate_or_curve_id = body["rate_or_curve_id"].get<std::string>();
        use_curve = body.value("use_curve", false);
        if (body.contains("evaluation_epoch_seconds") &&
            body["evaluation_epoch_seconds"].is_number_integer()) {
            eval_epoch = body["evaluation_epoch_seconds"].get<int64_t>();
        }

        key_in.snapshot_id = snap->snapshot_id();
        key_in.snapshot_version = snap->version();
        key_in.rate_or_curve_id = rate_or_curve_id;
        if (use_curve) {
            try {
                key_in.yield_curve_version = snap->get_curve(rate_or_curve_id).version();
            } catch (const MissingMarketDataError& ex) {
                throw ApiError(422, "MISSING_YIELD_CURVE", ex.what());
            }
        }
    }

    const std::string cache_key = build_pricing_cache_key(key_in);
    if (!bypass_cache) {
        if (auto cached = redis_cache_.get(cache_key); cached.has_value()) {
            refresh_telemetry();
            return json{
                {"request_id", request_id},
                {"idempotency_key", idem_key},
                {"idempotent_replay", false},
                {"cache_hit", true},
                {"cache_key", cache_key},
                {"result", pricing_result_to_json(*cached, false)},
            };
        }
    }

    auto [submit_status, fut] = worker_pool_.try_submit_future(
        [bond, pricing_date, direct_rate, snap, rate_or_curve_id, use_curve, eval_epoch, cal,
         rounding]() -> BondPricingResult {
            if (direct_rate.has_value()) {
                return BondPricer::price_with_rate(bond, pricing_date, *direct_rate,
                                                   "DIRECT_RATE", 1, cal, rounding);
            }
            return BondPricer::price_with_snapshot(bond, pricing_date, snap, rate_or_curve_id,
                                                   use_curve, eval_epoch, cal, rounding);
        });

    if (submit_status == SubmitStatus::QueueFull) {
        metrics_.record_queue_rejection();
        refresh_telemetry();
        throw ApiError(503, "QUEUE_SATURATED",
                       "Pricing engine queue is at capacity; retry after cooldown");
    }
    if (submit_status == SubmitStatus::ShuttingDown) {
        throw ApiError(503, "SERVICE_SHUTTING_DOWN", "Pricing engine is shutting down");
    }

    BondPricingResult result = [&]() {
        try {
            return fut.get();
        } catch (const StaleMarketDataError& ex) {
            throw ApiError(422, "STALE_MARKET_DATA", ex.what());
        } catch (const MissingMarketDataError& ex) {
            throw ApiError(422, "MISSING_MARKET_DATA", ex.what());
        } catch (const MarketDataError& ex) {
            throw ApiError(422, "INVALID_MARKET_DATA", ex.what());
        } catch (const PricingError& ex) {
            throw ApiError(422, "PRICING_ERROR", ex.what());
        } catch (const std::invalid_argument& ex) {
            throw ApiError(400, "INVALID_INPUT", ex.what());
        }
    }();

    (void)redis_cache_.put(cache_key, result);

    if (pg_repo_) {
        try {
            pg_repo_->save_single_pricing(request_id, idem_key, result, body.dump());
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        mem_single_by_req_.emplace(
            request_id, StandaloneSingleRecord{.request_id = request_id,
                                               .idempotency_key = idem_key,
                                               .cache_hit = false,
                                               .result = result});
        if (!idem_key.empty()) {
            mem_single_req_by_idem_[idem_key] = request_id;
        }
        mem_recent_request_ids_.push_back(request_id);
        if (mem_recent_request_ids_.size() > 500) {
            mem_recent_request_ids_.erase(mem_recent_request_ids_.begin());
        }
    }

    refresh_telemetry();
    return json{
        {"request_id", request_id},
        {"idempotency_key", idem_key},
        {"idempotent_replay", false},
        {"cache_hit", false},
        {"cache_key", cache_key},
        {"result", pricing_result_to_json(result, true)},
    };
}

std::pair<int, json> AppService::calculate_bulk_pricing(const json& body,
                                                        const std::string& request_id) {
    if (!body.is_object() || !body.contains("items") || !body["items"].is_array()) {
        throw ApiError(400, "INVALID_PAYLOAD", "Bulk request must include an 'items' array");
    }

    const auto& items_json = body["items"];
    if (items_json.empty()) {
        throw ApiError(400, "EMPTY_BATCH", "Bulk 'items' array cannot be empty");
    }
    if (items_json.size() > config_.bulk_limits.max_items_per_request) {
        throw ApiError(413, "BATCH_LIMIT_EXCEEDED",
                       "Bulk batch exceeds max_items_per_request limit of " +
                           std::to_string(config_.bulk_limits.max_items_per_request));
    }

    std::optional<Date> default_pricing_date;
    if (body.contains("pricing_date") && body["pricing_date"].is_string() &&
        !body["pricing_date"].get<std::string>().empty()) {
        try {
            default_pricing_date = Date::parse_iso(body["pricing_date"].get<std::string>());
        } catch (const std::exception& ex) {
            throw ApiError(400, "INVALID_PRICING_DATE", ex.what());
        }
    }

    std::shared_ptr<const MarketDataSnapshot> snap;
    if (body.contains("snapshot_id") && body["snapshot_id"].is_string() &&
        !body["snapshot_id"].get<std::string>().empty()) {
        snap = resolve_snapshot(body["snapshot_id"].get<std::string>());
    }

    std::optional<Decimal> default_discount_rate;
    if (body.contains("discount_rate") && !body["discount_rate"].is_null()) {
        default_discount_rate = parse_decimal_field(body, "discount_rate");
    }

    const std::string default_rate_or_curve_id = body.value("rate_or_curve_id", std::string{});
    const bool default_use_curve = body.value("use_curve", false);
    const std::string calendar_name = body.value("calendar_name", std::string("WEEKENDS_ONLY"));
    const HolidayCalendar cal = resolve_calendar_or_throw(calendar_name);
    const RoundingMode rounding = parse_rounding_mode_or_throw(body);
    const bool async_mode = body.value("async", false);
    const std::string idem_key = body.value("idempotency_key", std::string{});

    std::vector<BulkPricingItem> parsed_items;
    parsed_items.reserve(items_json.size());

    for (std::size_t i = 0; i < items_json.size(); ++i) {
        const auto& item = items_json[i];
        if (!item.is_object()) {
            throw ApiError(400, "INVALID_BULK_ITEM",
                           "Bulk item at index " + std::to_string(i) + " must be an object");
        }

        BondInstrument bond = resolve_bond_from_request(item, false);
        Date pdate = Date::from_ymd(2026, 1, 15);
        if (item.contains("pricing_date") && item["pricing_date"].is_string() &&
            !item["pricing_date"].get<std::string>().empty()) {
            try {
                pdate = Date::parse_iso(item["pricing_date"].get<std::string>());
            } catch (const std::exception& ex) {
                throw ApiError(400, "INVALID_PRICING_DATE", ex.what());
            }
        } else if (default_pricing_date.has_value()) {
            pdate = *default_pricing_date;
        } else if (bond.pricing_date.has_value()) {
            pdate = *bond.pricing_date;
        } else {
            throw ApiError(400, "MISSING_FIELD",
                           "Item " + std::to_string(i) + " missing pricing_date");
        }

        BulkPricingItem bi;
        bi.bond = std::move(bond);
        bi.pricing_date = pdate;
        if (item.contains("discount_rate") && !item["discount_rate"].is_null()) {
            bi.override_discount_rate = parse_decimal_field(item, "discount_rate");
        } else if (default_discount_rate.has_value() &&
                   !(item.contains("rate_or_curve_id") && item["rate_or_curve_id"].is_string())) {
            bi.override_discount_rate = default_discount_rate;
        }
        bi.rate_or_curve_id = item.value("rate_or_curve_id", default_rate_or_curve_id);
        bi.use_curve = item.value("use_curve", default_use_curve);
        parsed_items.push_back(std::move(bi));
    }

    BulkPricingRequest req;
    req.job_id = request_id;
    req.idempotency_key = idem_key;
    req.snapshot = snap;
    req.items = std::move(parsed_items);
    req.calendar = cal;
    req.rounding = rounding;
    if (body.contains("evaluation_epoch_seconds") &&
        body["evaluation_epoch_seconds"].is_number_integer()) {
        req.evaluation_epoch_seconds = body["evaluation_epoch_seconds"].get<int64_t>();
    }
    if (body.contains("timeout_ms") && body["timeout_ms"].is_number_integer()) {
        const int64_t t_ms = body["timeout_ms"].get<int64_t>();
        if (t_ms > 0) {
            req.timeout = std::chrono::milliseconds(t_ms);
        }
    }

    const Date ledger_date =
        default_pricing_date.value_or(req.items.front().pricing_date);
    const std::string snap_id = snap ? snap->snapshot_id() : std::string("DIRECT_RATE");

    try {
        if (async_mode) {
            auto handle = bulk_coordinator_.submit(std::move(req));
            refresh_telemetry();
            const auto snap_res = handle->snapshot();
            return {202, json{
                             {"request_id", request_id},
                             {"job_id", handle->job_id()},
                             {"status_url", "/api/v1/pricing/" + handle->job_id()},
                             {"bulk_result", bulk_result_to_json(snap_res, false)},
                         }};
        }

        const BulkJobResult result = bulk_coordinator_.price_bulk_sync(std::move(req));
        if (pg_repo_) {
            pg_repo_->save_bulk_pricing(result, snap_id, ledger_date, body.dump());
        } else {
            std::lock_guard<std::mutex> lock(state_mutex_);
            mem_recent_request_ids_.push_back(result.job_id);
            if (mem_recent_request_ids_.size() > 500) {
                mem_recent_request_ids_.erase(mem_recent_request_ids_.begin());
            }
        }
        refresh_telemetry();
        return {200, json{
                         {"request_id", request_id},
                         {"job_id", result.job_id},
                         {"bulk_result", bulk_result_to_json(result, false)},
                     }};
    } catch (const ResourceLimitExceededError& ex) {
        throw ApiError(413, "BATCH_LIMIT_EXCEEDED", ex.what());
    } catch (const PoolRejectedError& ex) {
        metrics_.record_queue_rejection();
        refresh_telemetry();
        throw ApiError(503, "QUEUE_SATURATED", ex.what());
    }
}

json AppService::get_pricing_by_id(const std::string& id) {
    if (auto job = bulk_coordinator_.find_job(id)) {
        const auto res = job->snapshot();
        return json{
            {"request_id", id},
            {"request_type", "Bulk"},
            {"bulk_result", bulk_result_to_json(res, false)},
        };
    }

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (const auto it = mem_single_by_req_.find(id); it != mem_single_by_req_.end()) {
            return json{
                {"request_id", id},
                {"request_type", "Single"},
                {"cache_hit", it->second.cache_hit},
                {"result", pricing_result_to_json(it->second.result, true)},
            };
        }
    }

    if (pg_repo_) {
        try {
            if (auto rec = pg_repo_->get_pricing_by_request_id(id); rec.has_value()) {
                json items = json::array();
                for (const auto& r : rec->results) {
                    items.push_back(pricing_result_to_json(r, false));
                }
                return json{
                    {"request_id", rec->request_id},
                    {"request_type", rec->request_type},
                    {"status", rec->status},
                    {"pricing_date", rec->pricing_date},
                    {"total_items", rec->total_items},
                    {"succeeded_items", rec->succeeded_items},
                    {"failed_items", rec->failed_items},
                    {"results", std::move(items)},
                };
            }
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    }

    throw ApiError(404, "PRICING_NOT_FOUND", "Pricing request or job not found: " + id);
}

json AppService::compute_scenarios(const json& body) {
    if (!body.is_object()) {
        throw ApiError(400, "INVALID_PAYLOAD", "Request body must be a JSON object");
    }
    const BondInstrument bond = resolve_bond_from_request(body, false);
    if (!body.contains("pricing_date") || !body["pricing_date"].is_string()) {
        throw ApiError(400, "MISSING_FIELD", "pricing_date is required");
    }
    Date pdate = Date::from_ymd(2026, 1, 15);
    try {
        pdate = Date::parse_iso(body["pricing_date"].get<std::string>());
    } catch (const std::exception& ex) {
        throw ApiError(400, "INVALID_PRICING_DATE", ex.what());
    }

    const Decimal base_rate = parse_decimal_field(body, "base_rate");
    if (!body.contains("rate_shifts_bps") || !body["rate_shifts_bps"].is_array() ||
        body["rate_shifts_bps"].empty()) {
        throw ApiError(400, "MISSING_FIELD", "rate_shifts_bps must be a non-empty array");
    }

    std::vector<Decimal> shifts;
    shifts.reserve(body["rate_shifts_bps"].size());
    for (const auto& item : body["rate_shifts_bps"]) {
        json wrap = {{"shift", item}};
        shifts.push_back(parse_decimal_field(wrap, "shift"));
    }

    const HolidayCalendar cal =
        resolve_calendar_or_throw(body.value("calendar_name", bond.calendar_name));
    const RoundingMode rounding = parse_rounding_mode_or_throw(body);

    try {
        const auto rep =
            RiskAnalytics::compute_scenarios(bond, pdate, base_rate, shifts, cal, rounding);
        return json{{"scenario_report", scenario_report_to_json(rep)}};
    } catch (const std::exception& ex) {
        throw ApiError(422, "SCENARIO_ERROR", ex.what());
    }
}

json AppService::estimate_elasticity(const json& body) {
    if (!body.is_object() || !body.contains("observations")) {
        throw ApiError(400, "MISSING_FIELD", "Request must include 'observations' array");
    }
    const auto obs = parse_demand_observations_json(body["observations"]);
    const RoundingMode rounding = parse_rounding_mode_or_throw(body);
    try {
        const auto rep = RiskAnalytics::estimate_demand_elasticity(obs, rounding);
        return json{{"elasticity_report", elasticity_report_to_json(rep)}};
    } catch (const std::exception& ex) {
        throw ApiError(422, "ELASTICITY_ERROR", ex.what());
    }
}

void AppService::record_benchmark_run(const BenchmarkRunRecord& run) {
    if (pg_repo_) {
        pg_repo_->save_benchmark_run(run);
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        mem_benchmarks_.push_back(run);
    }
}

json AppService::get_performance_analytics() {
    refresh_telemetry();
    const auto snap = metrics_.snapshot();

    std::vector<BenchmarkRunRecord> runs;
    if (pg_repo_) {
        try {
            runs = pg_repo_->list_benchmark_runs(50);
        } catch (...) {
            runs = {};
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        runs = mem_benchmarks_;
    }

    json runs_json = json::array();
    for (const auto& r : runs) {
        runs_json.push_back({
            {"run_id", r.run_id},
            {"suite_name", r.suite_name},
            {"mode", r.mode},
            {"dataset_size", r.dataset_size},
            {"concurrency_level", r.concurrency_level},
            {"throughput_rps", r.throughput_rps},
            {"avg_latency_ms", r.avg_latency_ms},
            {"p50_latency_ms", r.p50_latency_ms},
            {"p95_latency_ms", r.p95_latency_ms},
            {"p99_latency_ms", r.p99_latency_ms},
            {"error_rate", r.error_rate},
            {"cache_hit_ratio", r.cache_hit_ratio},
            {"recorded_at", r.recorded_at},
        });
    }

    return json{
        {"live_metrics",
         {
             {"uptime_seconds", snap.uptime_seconds},
             {"total_requests", snap.total_requests},
             {"total_errors_4xx", snap.total_errors_4xx},
             {"total_errors_5xx", snap.total_errors_5xx},
             {"queue_rejections", snap.queue_rejections},
             {"throughput_rps", snap.throughput_rps},
             {"error_rate", snap.error_rate},
             {"avg_latency_ms", snap.avg_latency_ms},
             {"p50_latency_ms", snap.p50_latency_ms},
             {"p95_latency_ms", snap.p95_latency_ms},
             {"p99_latency_ms", snap.p99_latency_ms},
             {"cache_hits", snap.cache_hits},
             {"cache_misses", snap.cache_misses},
             {"cache_errors", snap.cache_errors},
             {"cache_hit_ratio", snap.cache_hit_ratio},
             {"redis_circuit_open", snap.redis_circuit_open},
             {"worker_queued_tasks", snap.worker_queued_tasks},
             {"worker_active_workers", snap.worker_active_workers},
             {"worker_completed", snap.worker_completed},
             {"worker_failed", snap.worker_failed},
         }},
        {"benchmark_runs", std::move(runs_json)},
    };
}

json AppService::get_dashboard_summary() {
    refresh_telemetry();
    const auto perf = metrics_.snapshot();

    uint64_t total_bonds = 0;
    uint64_t total_requests = 0;
    uint64_t succeeded_items = 0;
    uint64_t failed_items = 0;
    json recent_arr = json::array();

    if (pg_repo_) {
        try {
            const auto stats = pg_repo_->get_dashboard_stats();
            total_bonds = stats.total_bonds;
            total_requests = stats.total_pricing_requests;
            succeeded_items = stats.succeeded_pricing_items;
            failed_items = stats.failed_pricing_items;
            for (const auto& r : pg_repo_->list_recent_pricing(15)) {
                recent_arr.push_back({
                    {"request_id", r.request_id},
                    {"request_type", r.request_type},
                    {"status", r.status},
                    {"pricing_date", r.pricing_date},
                    {"total_items", r.total_items},
                    {"succeeded_items", r.succeeded_items},
                    {"failed_items", r.failed_items},
                });
            }
        } catch (const DatabaseUnavailableError& ex) {
            throw ApiError(503, "DATABASE_UNAVAILABLE", ex.what());
        }
    } else {
        std::lock_guard<std::mutex> lock(state_mutex_);
        total_bonds = mem_bonds_.size();
        total_requests = mem_recent_request_ids_.size();
        for (auto it = mem_recent_request_ids_.rbegin();
             it != mem_recent_request_ids_.rend() && recent_arr.size() < 15; ++it) {
            if (const auto s_it = mem_single_by_req_.find(*it);
                s_it != mem_single_by_req_.end()) {
                ++succeeded_items;
                recent_arr.push_back({
                    {"request_id", s_it->second.request_id},
                    {"request_type", "Single"},
                    {"status", "Completed"},
                    {"pricing_date", s_it->second.result.pricing_date.to_iso_string()},
                    {"bond_id", s_it->second.result.bond_id},
                    {"clean_price", s_it->second.result.clean_price.to_string()},
                    {"dirty_price", s_it->second.result.dirty_price.to_string()},
                    {"ytm", s_it->second.result.ytm.to_string()},
                    {"total_items", 1},
                    {"succeeded_items", 1},
                    {"failed_items", 0},
                });
            } else if (const auto job = bulk_coordinator_.find_job(*it)) {
                const auto bres = job->snapshot();
                succeeded_items += bres.succeeded_count;
                failed_items += bres.failed_count;
                recent_arr.push_back({
                    {"request_id", bres.job_id},
                    {"request_type", "Bulk"},
                    {"status", bulk_result_to_json(bres, false).at("status")},
                    {"total_items", bres.total_items},
                    {"succeeded_items", bres.succeeded_count},
                    {"failed_items", bres.failed_count},
                });
            }
        }
    }

    return json{
        {"kpis",
         {
             {"total_bonds", total_bonds},
             {"total_pricing_requests", total_requests},
             {"succeeded_pricing_items", succeeded_items},
             {"failed_pricing_items", failed_items},
             {"avg_latency_ms", perf.avg_latency_ms},
             {"throughput_rps", perf.throughput_rps},
             {"cache_hit_ratio", perf.cache_hit_ratio},
         }},
        {"recent_activity", std::move(recent_arr)},
        {"snapshots", list_snapshots().at("snapshots")},
    };
}

}  // namespace yubi::api

