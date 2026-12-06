#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "cashflow/cashflow.hpp"
#include "database/pg_repository.hpp"
#include "database/redis_cache.hpp"

namespace {

using yubi::cashflow::CashFlowGenerator;
using yubi::database::build_pricing_cache_key;
using yubi::database::DatabaseUnavailableError;
using yubi::database::PgConnectionPool;
using yubi::database::PostgresConfig;
using yubi::database::PostgresRepository;
using yubi::database::PricingCacheKeyInput;
using yubi::database::RedisConfig;
using yubi::database::RedisPricingCache;
using yubi::database::sha256_hex;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondPricingResult;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::RoundingMode;

TEST(DatabaseAndCacheTest, Sha256KnownVectors) {
    EXPECT_EQ(sha256_hex(""),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256_hex("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(DatabaseAndCacheTest, CacheKeyPreventsStalenessAcrossAllDimensions) {
    PricingCacheKeyInput base;
    base.bond_id = "UST-5Y";
    base.canonical_bond_terms = "UST-5Y|FixedRate|1000|0.05";
    base.pricing_date = Date::parse_iso("2026-01-15");
    base.snapshot_id = "SNAP-1";
    base.snapshot_version = 1;
    base.rate_or_curve_id = "USD_CURVE";
    base.yield_curve_version = 1;
    base.conventions = "ACT/ACT (ICMA);Semiannual";
    base.rounding = RoundingMode::HalfEven;
    base.engine_version = "1.0.0";

    const std::string base_key = build_pricing_cache_key(base);
    EXPECT_EQ(base_key, build_pricing_cache_key(base));

    auto diff_terms = base;
    diff_terms.canonical_bond_terms = "UST-5Y|FixedRate|1000|0.06";
    EXPECT_NE(build_pricing_cache_key(diff_terms), base_key);

    auto diff_date = base;
    diff_date.pricing_date = Date::parse_iso("2026-01-16");
    EXPECT_NE(build_pricing_cache_key(diff_date), base_key);

    auto diff_snap_ver = base;
    diff_snap_ver.snapshot_version = 2;
    EXPECT_NE(build_pricing_cache_key(diff_snap_ver), base_key);

    auto diff_curve_ver = base;
    diff_curve_ver.yield_curve_version = 2;
    EXPECT_NE(build_pricing_cache_key(diff_curve_ver), base_key);

    auto diff_conv = base;
    diff_conv.conventions = "30/360;Semiannual";
    EXPECT_NE(build_pricing_cache_key(diff_conv), base_key);

    auto diff_engine = base;
    diff_engine.engine_version = "1.0.1";
    EXPECT_NE(build_pricing_cache_key(diff_engine), base_key);
}

TEST(DatabaseAndCacheTest, RedisDegradesSafelyOnOutageAndRejectsIncompleteResults) {
    // Disabled mode
    RedisConfig disabled_cfg;
    disabled_cfg.enabled = false;
    RedisPricingCache disabled_cache(disabled_cfg);
    EXPECT_FALSE(disabled_cache.ping());
    EXPECT_EQ(disabled_cache.get("any-key"), std::nullopt);

    // Unreachable Redis port triggers safe degradation & circuit breaker
    RedisConfig bad_cfg;
    bad_cfg.host = "127.0.0.1";
    bad_cfg.port = 59998;
    bad_cfg.connect_timeout_ms = 50;
    bad_cfg.command_timeout_ms = 50;
    bad_cfg.circuit_cooldown_seconds = 5;

    RedisPricingCache bad_cache(bad_cfg);
    EXPECT_FALSE(bad_cache.ping());
    EXPECT_TRUE(bad_cache.is_circuit_open());
    EXPECT_EQ(bad_cache.get("yubi:price:v1:test"), std::nullopt);
    EXPECT_EQ(bad_cache.misses(), 1U);
    EXPECT_EQ(bad_cache.errors(), 1U);
    EXPECT_DOUBLE_EQ(bad_cache.hit_ratio(), 0.0);

    // Incomplete or failed pricing results must never be cached
    BondPricingResult incomplete{
        .bond_id = "",
        .pricing_date = Date::parse_iso("2026-01-15"),
        .snapshot_id = "SNAP-1",
        .snapshot_version = 1,
        .engine_version = "1.0.0",
        .clean_price = Decimal::zero(),
        .dirty_price = Decimal::zero(),
        .accrued_interest = Decimal::zero(),
        .ytm = Decimal::zero(),
        .total_future_cashflows = Decimal::zero(),
        .macaulay_duration = Decimal::zero(),
        .modified_duration = Decimal::zero(),
        .convexity = Decimal::zero(),
        .dv01 = Decimal::zero(),
        .cash_flows = {},
        .conventions_summary = "",
    };
    EXPECT_FALSE(bad_cache.put("k1", incomplete));
}

TEST(DatabaseAndCacheTest, PostgresRejectsInvalidConfigAndHandlesOutageGracefully) {
    EXPECT_THROW((void)PgConnectionPool(PostgresConfig{.connection_string = ""}),
                 std::invalid_argument);
    EXPECT_THROW((void)PgConnectionPool(PostgresConfig{
                     .connection_string = "host=127.0.0.1", .max_connections = 0}),
                 std::invalid_argument);

    PostgresRepository repo(PostgresConfig{
        .connection_string = "host=127.0.0.1 port=59999 dbname=yubi connect_timeout=1",
        .min_connections = 1,
        .max_connections = 2,
        .acquire_timeout_ms = 500,
    });
    EXPECT_FALSE(repo.ping());

    BondInstrument b;
    b.id = "TEST-OFFLINE";
    b.face_value = Decimal::from_int(1000);
    b.coupon_rate = Decimal::from_string("0.05");
    b.issue_date = Date::parse_iso("2024-01-15");
    b.maturity_date = Date::parse_iso("2026-01-15");
    b.coupon_frequency = CouponFrequency::Semiannual;
    b.day_count = DayCountConvention::ActActICMA;
    b.business_day_convention = BusinessDayConvention::Unadjusted;
    b.compounding = CompoundingConvention::Semiannual;
    const auto cf = CashFlowGenerator::generate(b);

    EXPECT_THROW(repo.save_bond_with_schedule(b, cf), DatabaseUnavailableError);
    EXPECT_THROW((void)repo.get_bond("TEST-OFFLINE"), DatabaseUnavailableError);
}

TEST(DatabaseAndCacheTest, MigrationSqlDefinesAllNineRequiredTables) {
    const std::filesystem::path schema_path =
        std::filesystem::path(YUBI_SOURCE_DIR) / "scripts/migrations/001_initial_schema.sql";
    ASSERT_TRUE(std::filesystem::exists(schema_path));
    std::ifstream ifs(schema_path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string sql = oss.str();

    const char* required_tables[] = {
        "CREATE TABLE IF NOT EXISTS bonds",
        "CREATE TABLE IF NOT EXISTS market_data",
        "CREATE TABLE IF NOT EXISTS market_data_snapshots",
        "CREATE TABLE IF NOT EXISTS yield_curves",
        "CREATE TABLE IF NOT EXISTS pricing_requests",
        "CREATE TABLE IF NOT EXISTS pricing_results",
        "CREATE TABLE IF NOT EXISTS cash_flows",
        "CREATE TABLE IF NOT EXISTS benchmark_runs",
        "CREATE TABLE IF NOT EXISTS system_audit_logs",
    };
    for (const char* tbl : required_tables) {
        EXPECT_NE(sql.find(tbl), std::string::npos) << "Missing table DDL: " << tbl;
    }
}

TEST(DatabaseAndCacheTest, LivePostgresAndRedisRoundTripIfConfigured) {
    const char* pg_dsn = std::getenv("YUBI_TEST_PG_DSN");
    const char* redis_host = std::getenv("YUBI_TEST_REDIS_HOST");
    if (pg_dsn == nullptr && redis_host == nullptr) {
        GTEST_SKIP() << "YUBI_TEST_PG_DSN and YUBI_TEST_REDIS_HOST not set; skipping live DB/Redis test";
    }

    BondInstrument bond;
    bond.id = "ITEST-BOND-01";
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.05");
    bond.issue_date = Date::parse_iso("2024-01-15");
    bond.maturity_date = Date::parse_iso("2026-01-15");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::ActActICMA;
    bond.business_day_convention = BusinessDayConvention::Unadjusted;
    bond.compounding = CompoundingConvention::Semiannual;

    const auto schedule = CashFlowGenerator::generate(bond);
    const Date pricing_date = Date::parse_iso("2024-04-15");
    const BondPricingResult priced =
        BondPricer::price_with_rate(bond, pricing_date, Decimal::from_string("0.055"));

    if (pg_dsn != nullptr) {
        PostgresRepository repo(PostgresConfig{.connection_string = pg_dsn});
        ASSERT_TRUE(repo.ping());
        repo.apply_migrations((std::filesystem::path(YUBI_SOURCE_DIR) / "scripts/migrations").string());
        repo.save_bond_with_schedule(bond, schedule);
        const auto loaded = repo.get_bond(bond.id);
        ASSERT_TRUE(loaded.has_value());
        EXPECT_EQ(loaded->id, bond.id);
        EXPECT_EQ(loaded->face_value, bond.face_value);

        const std::string req_id = "itest-req-001";
        repo.save_single_pricing(req_id, "", priced, "{}");
        const auto rec = repo.get_pricing_by_request_id(req_id);
        ASSERT_TRUE(rec.has_value());
        ASSERT_EQ(rec->results.size(), 1U);
        EXPECT_EQ(rec->results[0].dirty_price, priced.dirty_price);
    }

    if (redis_host != nullptr) {
        RedisConfig rcfg;
        rcfg.host = redis_host;
        RedisPricingCache cache(rcfg);
        ASSERT_TRUE(cache.ping());

        PricingCacheKeyInput k_in;
        k_in.bond_id = bond.id;
        k_in.canonical_bond_terms = bond.canonical_terms_string();
        k_in.pricing_date = pricing_date;
        k_in.snapshot_id = priced.snapshot_id;
        k_in.snapshot_version = priced.snapshot_version;
        k_in.conventions = priced.conventions_summary;
        const std::string key = build_pricing_cache_key(k_in);

        cache.invalidate_key(key);
        EXPECT_EQ(cache.get(key), std::nullopt);
        ASSERT_TRUE(cache.put(key, priced, 60));
        const auto cached = cache.get(key);
        ASSERT_TRUE(cached.has_value());
        EXPECT_EQ(cached->dirty_price, priced.dirty_price);
        EXPECT_EQ(cached->clean_price, priced.clean_price);
        EXPECT_GT(cache.hit_ratio(), 0.0);
        EXPECT_TRUE(cache.invalidate_key(key));
    }
}

}  // namespace

