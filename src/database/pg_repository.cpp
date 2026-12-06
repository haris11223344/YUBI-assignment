#include "database/pg_repository.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <pqxx/pqxx>
#include <sstream>

namespace yubi::database {

namespace {

using json = nlohmann::json;
using yubi::cashflow::CashFlowPeriod;
using yubi::concurrency::BulkJobResult;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::market_data::ExtrapolationPolicy;
using yubi::market_data::InterpolationMethod;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::YieldCurve;
using yubi::market_data::YieldCurvePoint;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricingResult;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::kEngineVersion;
using yubi::pricing::StubConvention;

void prepare_statements(pqxx::connection& conn) {
    conn.prepare(
        "upsert_bond",
        "INSERT INTO bonds ("
        "  bond_id, bond_type, face_value, coupon_rate, redemption_value, issue_date, "
        "  maturity_date, coupon_frequency, day_count, business_day_convention, compounding, "
        "  end_of_month, stub_convention, first_coupon_date, penultimate_coupon_date, "
        "  currency, calendar_name, canonical_terms_hash"
        ") VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15,$16,$17,$18) "
        "ON CONFLICT (bond_id) DO UPDATE SET "
        "  bond_type = EXCLUDED.bond_type, face_value = EXCLUDED.face_value, "
        "  coupon_rate = EXCLUDED.coupon_rate, redemption_value = EXCLUDED.redemption_value, "
        "  issue_date = EXCLUDED.issue_date, maturity_date = EXCLUDED.maturity_date, "
        "  coupon_frequency = EXCLUDED.coupon_frequency, day_count = EXCLUDED.day_count, "
        "  business_day_convention = EXCLUDED.business_day_convention, "
        "  compounding = EXCLUDED.compounding, end_of_month = EXCLUDED.end_of_month, "
        "  stub_convention = EXCLUDED.stub_convention, "
        "  first_coupon_date = EXCLUDED.first_coupon_date, "
        "  penultimate_coupon_date = EXCLUDED.penultimate_coupon_date, "
        "  currency = EXCLUDED.currency, calendar_name = EXCLUDED.calendar_name, "
        "  canonical_terms_hash = EXCLUDED.canonical_terms_hash");

    conn.prepare(
        "select_bond",
        "SELECT bond_id, bond_type, face_value::text, coupon_rate::text, redemption_value::text, "
        "  issue_date::text, maturity_date::text, coupon_frequency, day_count, "
        "  business_day_convention, compounding, end_of_month, stub_convention, "
        "  first_coupon_date::text, penultimate_coupon_date::text, currency, calendar_name "
        "FROM bonds WHERE bond_id = $1");

    conn.prepare("delete_cash_flows", "DELETE FROM cash_flows WHERE bond_id = $1");
    conn.prepare(
        "insert_cash_flow",
        "INSERT INTO cash_flows ("
        "  bond_id, period_index, accrual_start, accrual_end, payment_date, is_irregular, "
        "  year_fraction, coupon_amount, principal_amount, total_amount"
        ") VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10)");

    conn.prepare(
        "select_cash_flows",
        "SELECT period_index, accrual_start::text, accrual_end::text, payment_date::text, "
        "  is_irregular, year_fraction::text, coupon_amount::text, principal_amount::text, "
        "  total_amount::text "
        "FROM cash_flows WHERE bond_id = $1 ORDER BY period_index ASC");

    conn.prepare(
        "insert_snapshot",
        "INSERT INTO market_data_snapshots "
        "  (snapshot_id, version, source, as_of_timestamp, max_staleness_seconds) "
        "VALUES ($1,$2,$3,$4::timestamptz,$5) "
        "ON CONFLICT (snapshot_id) DO NOTHING");

    conn.prepare(
        "insert_market_quote",
        "INSERT INTO market_data (snapshot_id, rate_id, rate_value, source, as_of_timestamp) "
        "VALUES ($1,$2,$3,$4,$5::timestamptz) "
        "ON CONFLICT (snapshot_id, rate_id) DO NOTHING");

    conn.prepare(
        "insert_yield_curve",
        "INSERT INTO yield_curves "
        "  (snapshot_id, curve_id, version, currency, compounding, interpolation, "
        "   extrapolation, points_json) "
        "VALUES ($1,$2,$3,$4,$5,$6,$7,$8::jsonb) "
        "ON CONFLICT (snapshot_id, curve_id) DO NOTHING");

    conn.prepare(
        "insert_pricing_request",
        "INSERT INTO pricing_requests "
        "  (request_id, idempotency_key, request_type, bond_id, snapshot_id, pricing_date, "
        "   status, total_items, succeeded_items, failed_items, payload_json, completed_at) "
        "VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11::jsonb,NOW())");

    conn.prepare(
        "insert_pricing_result",
        "INSERT INTO pricing_results ("
        "  request_id, bond_id, snapshot_id, snapshot_version, engine_version, pricing_date, "
        "  clean_price, dirty_price, accrued_interest, ytm, total_future_cashflows, "
        "  macaulay_duration, modified_duration, convexity, dv01, conventions_summary"
        ") VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15,$16)");

    conn.prepare(
        "insert_audit_log",
        "INSERT INTO system_audit_logs (request_id, event_type, severity, message, details_json) "
        "VALUES ($1,$2,$3,$4,$5::jsonb)");

    conn.prepare(
        "insert_benchmark_run",
        "INSERT INTO benchmark_runs ("
        "  run_id, suite_name, mode, dataset_size, concurrency_level, throughput_rps, "
        "  avg_latency_ms, p50_latency_ms, p95_latency_ms, p99_latency_ms, error_rate, "
        "  cache_hit_ratio, metadata_json"
        ") VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13::jsonb)");
}

BondInstrument row_to_bond(const pqxx::row& r) {
    BondInstrument b;
    b.id = r["bond_id"].as<std::string>();
    b.bond_type = yubi::pricing::parse_bond_type(r["bond_type"].as<std::string>());
    b.face_value = Decimal::from_string(r["face_value"].as<std::string>());
    b.coupon_rate = Decimal::from_string(r["coupon_rate"].as<std::string>());
    b.redemption_value = Decimal::from_string(r["redemption_value"].as<std::string>());
    b.issue_date = Date::parse_iso(r["issue_date"].as<std::string>());
    b.maturity_date = Date::parse_iso(r["maturity_date"].as<std::string>());
    b.coupon_frequency =
        yubi::pricing::parse_coupon_frequency(r["coupon_frequency"].as<std::string>());
    b.day_count = yubi::day_count::parse_day_count_convention(r["day_count"].as<std::string>());
    b.business_day_convention = yubi::day_count::parse_business_day_convention(
        r["business_day_convention"].as<std::string>());
    b.compounding =
        yubi::pricing::parse_compounding_convention(r["compounding"].as<std::string>());
    b.end_of_month = r["end_of_month"].as<bool>();
    b.stub_convention =
        yubi::pricing::parse_stub_convention(r["stub_convention"].as<std::string>());
    if (!r["first_coupon_date"].is_null()) {
        b.first_coupon_date = Date::parse_iso(r["first_coupon_date"].as<std::string>());
    }
    if (!r["penultimate_coupon_date"].is_null()) {
        b.penultimate_coupon_date =
            Date::parse_iso(r["penultimate_coupon_date"].as<std::string>());
    }
    b.currency = r["currency"].as<std::string>();
    b.calendar_name = r["calendar_name"].as<std::string>();
    return b;
}

std::string bulk_status_to_string(yubi::concurrency::BulkJobStatus status) {
    switch (status) {
        case yubi::concurrency::BulkJobStatus::Queued:
            return "Queued";
        case yubi::concurrency::BulkJobStatus::Running:
            return "Running";
        case yubi::concurrency::BulkJobStatus::Completed:
            return "Completed";
        case yubi::concurrency::BulkJobStatus::PartiallyCompleted:
            return "PartiallyCompleted";
        case yubi::concurrency::BulkJobStatus::TimedOut:
            return "TimedOut";
        case yubi::concurrency::BulkJobStatus::Failed:
            return "Failed";
    }
    return "Failed";
}

}  // namespace

PgConnectionLease::PgConnectionLease(PgConnectionPool& pool,
                                     std::unique_ptr<pqxx::connection> conn)
    : pool_(&pool), conn_(std::move(conn)) {}

PgConnectionLease::~PgConnectionLease() {
    if (pool_ && conn_) {
        pool_->release(std::move(conn_));
    }
}

PgConnectionLease::PgConnectionLease(PgConnectionLease&& other) noexcept
    : pool_(other.pool_), conn_(std::move(other.conn_)) {
    other.pool_ = nullptr;
}

pqxx::connection& PgConnectionLease::conn() {
    if (!conn_) {
        throw DatabaseUnavailableError("PostgreSQL connection lease is empty");
    }
    return *conn_;
}

PgConnectionPool::PgConnectionPool(PostgresConfig config) : config_(std::move(config)) {
    if (config_.connection_string.empty()) {
        throw std::invalid_argument("PostgresConfig connection_string cannot be empty");
    }
    if (config_.max_connections == 0) {
        throw std::invalid_argument("PostgresConfig max_connections must be >= 1");
    }
    config_.min_connections = std::min(config_.min_connections, config_.max_connections);
}

PgConnectionPool::~PgConnectionPool() {
    std::lock_guard<std::mutex> lock(mutex_);
    idle_.clear();
}

std::unique_ptr<pqxx::connection> PgConnectionPool::open_connection() {
    try {
        auto conn = std::make_unique<pqxx::connection>(config_.connection_string);
        if (!conn->is_open()) {
            throw DatabaseUnavailableError("PostgreSQL connection failed to open");
        }
        prepare_statements(*conn);
        return conn;
    } catch (const DatabaseUnavailableError&) {
        throw;
    } catch (const std::exception& ex) {
        throw DatabaseUnavailableError(std::string("PostgreSQL unavailable: ") + ex.what());
    }
}

PgConnectionLease PgConnectionPool::acquire() {
    std::unique_ptr<pqxx::connection> conn;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(config_.acquire_timeout_ms);

    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (idle_.empty() && total_checked_out_ >= config_.max_connections) {
            if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                throw DatabaseUnavailableError("Timed out waiting for PostgreSQL pool connection");
            }
        }
        if (!idle_.empty()) {
            conn = std::move(idle_.back());
            idle_.pop_back();
        }
        ++total_checked_out_;
    }

    try {
        if (!conn || !conn->is_open()) {
            conn = open_connection();
        }
        return PgConnectionLease{*this, std::move(conn)};
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (total_checked_out_ > 0) {
            --total_checked_out_;
        }
        cv_.notify_one();
        throw;
    }
}

void PgConnectionPool::release(std::unique_ptr<pqxx::connection> conn) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (total_checked_out_ > 0) {
            --total_checked_out_;
        }
        if (conn && conn->is_open() && idle_.size() < config_.max_connections) {
            idle_.push_back(std::move(conn));
        }
    }
    cv_.notify_one();
}

bool PgConnectionPool::ping() {
    try {
        auto lease = acquire();
        pqxx::nontransaction ntx(lease.conn());
        const auto res = ntx.exec("SELECT 1");
        return !res.empty();
    } catch (...) {
        return false;
    }
}

PostgresRepository::PostgresRepository(PostgresConfig config) : pool_(std::move(config)) {}

bool PostgresRepository::ping() {
    return pool_.ping();
}

void PostgresRepository::apply_migrations(const std::string& migrations_dir) {
    namespace fs = std::filesystem;
    if (!fs::exists(migrations_dir) || !fs::is_directory(migrations_dir)) {
        throw DatabaseError("Migrations directory not found: " + migrations_dir);
    }

    std::vector<fs::path> sql_files;
    for (const auto& entry : fs::directory_iterator(migrations_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".sql") {
            sql_files.push_back(entry.path());
        }
    }
    std::sort(sql_files.begin(), sql_files.end());

    auto lease = pool_.acquire();
    for (const auto& path : sql_files) {
        const std::string version = path.filename().string();
        std::ifstream ifs(path);
        if (!ifs) {
            throw DatabaseError("Failed to read migration file: " + path.string());
        }
        std::ostringstream buf;
        buf << ifs.rdbuf();

        pqxx::work tx(lease.conn());
        const auto exists_tbl =
            tx.exec("SELECT to_regclass('public.schema_migrations')::text AS tbl");
        bool already_applied = false;
        if (!exists_tbl.empty() && !exists_tbl[0]["tbl"].is_null()) {
            const auto applied = tx.exec(
                "SELECT 1 FROM schema_migrations WHERE version = " + tx.quote(version));
            already_applied = !applied.empty();
        }
        if (!already_applied) {
            tx.exec(buf.str());
            tx.exec("INSERT INTO schema_migrations (version) VALUES (" + tx.quote(version) +
                    ") ON CONFLICT (version) DO NOTHING");
        }
        tx.commit();
    }
}

void PostgresRepository::save_bond_with_schedule(const BondInstrument& bond,
                                                 const std::vector<CashFlowPeriod>& schedule) {
    bond.validate();
    auto lease = pool_.acquire();
    try {
        pqxx::work tx(lease.conn());
        const std::optional<std::string> first_cpn =
            bond.first_coupon_date ? std::optional<std::string>(bond.first_coupon_date->to_iso_string())
                                   : std::nullopt;
        const std::optional<std::string> penult_cpn =
            bond.penultimate_coupon_date
                ? std::optional<std::string>(bond.penultimate_coupon_date->to_iso_string())
                : std::nullopt;

        tx.exec(pqxx::prepped{"upsert_bond"},
                pqxx::params{
                    bond.id,
                    std::string(yubi::pricing::to_string(bond.bond_type)),
                    bond.face_value.to_string(),
                    bond.coupon_rate.to_string(),
                    bond.effective_redemption().to_string(),
                    bond.issue_date.to_iso_string(),
                    bond.maturity_date.to_iso_string(),
                    std::string(yubi::pricing::to_string(bond.coupon_frequency)),
                    std::string(yubi::day_count::to_string(bond.day_count)),
                    std::string(yubi::day_count::to_string(bond.business_day_convention)),
                    std::string(yubi::pricing::to_string(bond.compounding)),
                    bond.end_of_month,
                    std::string(yubi::pricing::to_string(bond.stub_convention)),
                    first_cpn,
                    penult_cpn,
                    bond.currency,
                    bond.calendar_name,
                    bond.canonical_terms_string(),
                });

        tx.exec(pqxx::prepped{"delete_cash_flows"}, pqxx::params{bond.id});
        for (const auto& cf : schedule) {
            tx.exec(pqxx::prepped{"insert_cash_flow"},
                    pqxx::params{
                        bond.id,
                        static_cast<int>(cf.period_index),
                        cf.accrual_start.to_iso_string(),
                        cf.accrual_end.to_iso_string(),
                        cf.payment_date.to_iso_string(),
                        cf.is_irregular,
                        cf.year_fraction.to_string(),
                        cf.coupon_amount.to_string(),
                        cf.principal_amount.to_string(),
                        cf.total_amount.to_string(),
                    });
        }

        tx.exec(pqxx::prepped{"insert_audit_log"},
                pqxx::params{
                    std::optional<std::string>{},
                    std::string("BOND_SAVED"),
                    std::string("INFO"),
                    std::string("Persisted bond instrument and cash-flow schedule"),
                    json({{"bond_id", bond.id}, {"cash_flows", schedule.size()}}).dump(),
                });
        tx.commit();
    } catch (const DatabaseError&) {
        throw;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("save_bond_with_schedule failed: ") + ex.what());
    }
}

std::optional<BondInstrument> PostgresRepository::get_bond(const std::string& bond_id) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto res = tx.exec(pqxx::prepped{"select_bond"}, pqxx::params{bond_id});
        if (res.empty()) {
            return std::nullopt;
        }
        return row_to_bond(res[0]);
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("get_bond failed: ") + ex.what());
    }
}

std::vector<BondInstrument> PostgresRepository::list_bonds(std::size_t limit) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto res = tx.exec(
            "SELECT bond_id, bond_type, face_value::text, coupon_rate::text, "
            "  redemption_value::text, issue_date::text, maturity_date::text, "
            "  coupon_frequency, day_count, business_day_convention, compounding, "
            "  end_of_month, stub_convention, first_coupon_date::text, "
            "  penultimate_coupon_date::text, currency, calendar_name "
            "FROM bonds ORDER BY created_at DESC LIMIT " +
            std::to_string(limit));
        std::vector<BondInstrument> out;
        out.reserve(static_cast<std::size_t>(res.size()));
        for (const auto& r : res) {
            out.push_back(row_to_bond(r));
        }
        return out;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("list_bonds failed: ") + ex.what());
    }
}

std::vector<CashFlowPeriod> PostgresRepository::get_bond_cashflows(const std::string& bond_id) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto res = tx.exec(pqxx::prepped{"select_cash_flows"}, pqxx::params{bond_id});
        std::vector<CashFlowPeriod> out;
        out.reserve(static_cast<std::size_t>(res.size()));
        for (const auto& r : res) {
            out.push_back(CashFlowPeriod{
                .period_index = static_cast<std::size_t>(r["period_index"].as<int>()),
                .accrual_start = Date::parse_iso(r["accrual_start"].as<std::string>()),
                .accrual_end = Date::parse_iso(r["accrual_end"].as<std::string>()),
                .payment_date = Date::parse_iso(r["payment_date"].as<std::string>()),
                .is_irregular = r["is_irregular"].as<bool>(),
                .is_back_stub = false,
                .year_fraction = Decimal::from_string(r["year_fraction"].as<std::string>()),
                .coupon_amount = Decimal::from_string(r["coupon_amount"].as<std::string>()),
                .principal_amount = Decimal::from_string(r["principal_amount"].as<std::string>()),
                .total_amount = Decimal::from_string(r["total_amount"].as<std::string>()),
            });
        }
        return out;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("get_bond_cashflows failed: ") + ex.what());
    }
}

void PostgresRepository::save_market_snapshot(const MarketDataSnapshot& snapshot) {
    auto lease = pool_.acquire();
    try {
        pqxx::work tx(lease.conn());
        tx.exec(pqxx::prepped{"insert_snapshot"},
                pqxx::params{
                    snapshot.snapshot_id(),
                    static_cast<int64_t>(snapshot.version()),
                    snapshot.source(),
                    snapshot.as_of_timestamp(),
                    snapshot.max_staleness_seconds(),
                });

        for (const auto& [rate_id, quote] : snapshot.rates()) {
            tx.exec(pqxx::prepped{"insert_market_quote"},
                    pqxx::params{
                        snapshot.snapshot_id(),
                        rate_id,
                        quote.rate.to_string(),
                        quote.source,
                        quote.as_of_timestamp,
                    });
        }

        for (const auto& [curve_id, curve] : snapshot.yield_curves()) {
            json pts = json::array();
            for (const auto& pt : curve.points()) {
                pts.push_back({
                    {"tenor_years", pt.tenor_years.to_string()},
                    {"rate", pt.rate.to_string()},
                });
            }
            tx.exec(pqxx::prepped{"insert_yield_curve"},
                    pqxx::params{
                        snapshot.snapshot_id(),
                        curve_id,
                        static_cast<int64_t>(curve.version()),
                        curve.currency(),
                        std::string(yubi::pricing::to_string(curve.compounding())),
                        std::string(yubi::market_data::to_string(curve.interpolation())),
                        std::string(yubi::market_data::to_string(curve.extrapolation())),
                        pts.dump(),
                    });
        }

        tx.commit();
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("save_market_snapshot failed: ") + ex.what());
    }
}

std::shared_ptr<const MarketDataSnapshot> PostgresRepository::get_market_snapshot(
    const std::string& snapshot_id) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto hdr = tx.exec(
            "SELECT snapshot_id, version, source, "
            "  to_char(as_of_timestamp AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS ts, "
            "  EXTRACT(EPOCH FROM as_of_timestamp)::bigint AS epoch_s, "
            "  max_staleness_seconds "
            "FROM market_data_snapshots WHERE snapshot_id = " +
            tx.quote(snapshot_id));
        if (hdr.empty()) {
            return nullptr;
        }

        std::map<std::string, MarketRateQuote> quotes;
        const auto q_rows = tx.exec(
            "SELECT rate_id, rate_value::text, source, "
            "  to_char(as_of_timestamp AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS ts "
            "FROM market_data WHERE snapshot_id = " +
            tx.quote(snapshot_id));
        for (const auto& qr : q_rows) {
            const std::string rid = qr["rate_id"].as<std::string>();
            quotes.emplace(
                rid,
                MarketRateQuote{
                    .rate_id = rid,
                    .rate = Decimal::from_string(qr["rate_value"].as<std::string>()),
                    .source = qr["source"].as<std::string>(),
                    .as_of_timestamp = qr["ts"].as<std::string>(),
                });
        }

        std::map<std::string, YieldCurve> curves;
        const auto c_rows = tx.exec(
            "SELECT curve_id, version, currency, compounding, interpolation, extrapolation, "
            "  points_json::text "
            "FROM yield_curves WHERE snapshot_id = " +
            tx.quote(snapshot_id));
        for (const auto& cr : c_rows) {
            const std::string cid = cr["curve_id"].as<std::string>();
            const auto j_pts = json::parse(cr["points_json"].as<std::string>());
            std::vector<YieldCurvePoint> pts;
            for (const auto& item : j_pts) {
                pts.push_back(YieldCurvePoint{
                    .tenor_years = Decimal::from_string(item.at("tenor_years").get<std::string>()),
                    .rate = Decimal::from_string(item.at("rate").get<std::string>()),
                });
            }
            curves.emplace(
                cid,
                YieldCurve(
                    cid,
                    static_cast<uint64_t>(cr["version"].as<int64_t>()),
                    cr["currency"].as<std::string>(),
                    yubi::pricing::parse_compounding_convention(cr["compounding"].as<std::string>()),
                    yubi::market_data::parse_interpolation_method(
                        cr["interpolation"].as<std::string>()),
                    yubi::market_data::parse_extrapolation_policy(
                        cr["extrapolation"].as<std::string>()),
                    std::move(pts)));
        }

        const auto& h = hdr[0];
        return std::make_shared<const MarketDataSnapshot>(
            h["snapshot_id"].as<std::string>(),
            static_cast<uint64_t>(h["version"].as<int64_t>()),
            h["source"].as<std::string>(),
            h["ts"].as<std::string>(),
            h["epoch_s"].as<int64_t>(),
            h["max_staleness_seconds"].as<int64_t>(),
            std::move(quotes),
            std::move(curves));
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("get_market_snapshot failed: ") + ex.what());
    }
}

void PostgresRepository::save_single_pricing(const std::string& request_id,
                                             const std::string& idempotency_key,
                                             const BondPricingResult& result,
                                             const std::string& payload_json) {
    auto lease = pool_.acquire();
    try {
        pqxx::work tx(lease.conn());
        const std::optional<std::string> idem =
            idempotency_key.empty() ? std::nullopt : std::optional<std::string>(idempotency_key);
        const std::optional<std::string> snap_fk = std::nullopt;  // Optional FK when ad-hoc rate

        // Verify if bond_id / snapshot_id exist before binding FKs or ensure caller persisted bond.
        const auto bond_chk = tx.exec(
            "SELECT 1 FROM bonds WHERE bond_id = " + tx.quote(result.bond_id));
        if (bond_chk.empty()) {
            throw DatabaseQueryError("Cannot persist pricing result for unregistered bond_id: " +
                                     result.bond_id);
        }
        const auto snap_chk = tx.exec(
            "SELECT 1 FROM market_data_snapshots WHERE snapshot_id = " +
            tx.quote(result.snapshot_id));
        const std::optional<std::string> snap_id_fk =
            snap_chk.empty() ? snap_fk : std::optional<std::string>(result.snapshot_id);

        tx.exec(pqxx::prepped{"insert_pricing_request"},
                pqxx::params{
                    request_id,
                    idem,
                    std::string("Single"),
                    std::optional<std::string>(result.bond_id),
                    snap_id_fk,
                    result.pricing_date.to_iso_string(),
                    std::string("Completed"),
                    1,
                    1,
                    0,
                    payload_json.empty() ? std::string("{}") : payload_json,
                });

        tx.exec(pqxx::prepped{"insert_pricing_result"},
                pqxx::params{
                    request_id,
                    result.bond_id,
                    result.snapshot_id,
                    static_cast<int64_t>(result.snapshot_version),
                    result.engine_version,
                    result.pricing_date.to_iso_string(),
                    result.clean_price.to_string(),
                    result.dirty_price.to_string(),
                    result.accrued_interest.to_string(),
                    result.ytm.to_string(),
                    result.total_future_cashflows.to_string(),
                    result.macaulay_duration.to_string(),
                    result.modified_duration.to_string(),
                    result.convexity.to_string(),
                    result.dv01.to_string(),
                    result.conventions_summary,
                });

        tx.exec(pqxx::prepped{"insert_audit_log"},
                pqxx::params{
                    std::optional<std::string>(request_id),
                    std::string("SINGLE_PRICING_COMPLETED"),
                    std::string("INFO"),
                    std::string("Persisted single bond pricing result"),
                    json({{"bond_id", result.bond_id}, {"clean_price", result.clean_price.to_string()}})
                        .dump(),
                });

        tx.commit();
    } catch (const DatabaseError&) {
        throw;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("save_single_pricing failed: ") + ex.what());
    }
}

void PostgresRepository::save_bulk_pricing(const BulkJobResult& bulk_result,
                                           const std::string& snapshot_id,
                                           const Date& pricing_date,
                                           const std::string& payload_json) {
    auto lease = pool_.acquire();
    try {
        pqxx::work tx(lease.conn());
        const std::optional<std::string> idem =
            bulk_result.idempotency_key.empty()
                ? std::nullopt
                : std::optional<std::string>(bulk_result.idempotency_key);
        const auto snap_chk = tx.exec(
            "SELECT 1 FROM market_data_snapshots WHERE snapshot_id = " + tx.quote(snapshot_id));
        const std::optional<std::string> snap_id_fk =
            snap_chk.empty() ? std::nullopt : std::optional<std::string>(snapshot_id);

        tx.exec(pqxx::prepped{"insert_pricing_request"},
                pqxx::params{
                    bulk_result.job_id,
                    idem,
                    std::string("Bulk"),
                    std::optional<std::string>{},
                    snap_id_fk,
                    pricing_date.to_iso_string(),
                    bulk_status_to_string(bulk_result.status),
                    static_cast<int>(bulk_result.total_items),
                    static_cast<int>(bulk_result.succeeded_count),
                    static_cast<int>(bulk_result.failed_count),
                    payload_json.empty() ? std::string("{}") : payload_json,
                });

        for (const auto& item : bulk_result.succeeded) {
            const auto bond_chk = tx.exec(
                "SELECT 1 FROM bonds WHERE bond_id = " + tx.quote(item.bond_id));
            if (bond_chk.empty()) {
                continue;
            }
            tx.exec(pqxx::prepped{"insert_pricing_result"},
                    pqxx::params{
                        bulk_result.job_id,
                        item.bond_id,
                        item.snapshot_id,
                        static_cast<int64_t>(item.snapshot_version),
                        item.engine_version,
                        item.pricing_date.to_iso_string(),
                        item.clean_price.to_string(),
                        item.dirty_price.to_string(),
                        item.accrued_interest.to_string(),
                        item.ytm.to_string(),
                        item.total_future_cashflows.to_string(),
                        item.macaulay_duration.to_string(),
                        item.modified_duration.to_string(),
                        item.convexity.to_string(),
                        item.dv01.to_string(),
                        item.conventions_summary,
                    });
        }

        tx.exec(pqxx::prepped{"insert_audit_log"},
                pqxx::params{
                    std::optional<std::string>(bulk_result.job_id),
                    std::string("BULK_PRICING_COMPLETED"),
                    bulk_result.failed_count > 0 ? std::string("WARN") : std::string("INFO"),
                    std::string("Persisted bulk pricing execution"),
                    json({{"total", bulk_result.total_items},
                          {"succeeded", bulk_result.succeeded_count},
                          {"failed", bulk_result.failed_count}})
                        .dump(),
                });

        tx.commit();
    } catch (const DatabaseError&) {
        throw;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("save_bulk_pricing failed: ") + ex.what());
    }
}

std::optional<PersistedPricingRecord> PostgresRepository::get_pricing_by_request_id(
    const std::string& request_id) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto req = tx.exec(
            "SELECT request_id, COALESCE(idempotency_key, '') AS idempotency_key, request_type, "
            "  status, pricing_date::text, total_items, succeeded_items, failed_items, "
            "  payload_json::text "
            "FROM pricing_requests WHERE request_id = " +
            tx.quote(request_id));
        if (req.empty()) {
            return std::nullopt;
        }

        const auto& rr = req[0];
        PersistedPricingRecord rec{
            .request_id = rr["request_id"].as<std::string>(),
            .idempotency_key = rr["idempotency_key"].as<std::string>(),
            .request_type = rr["request_type"].as<std::string>(),
            .status = rr["status"].as<std::string>(),
            .pricing_date = rr["pricing_date"].as<std::string>(),
            .total_items = rr["total_items"].as<int>(),
            .succeeded_items = rr["succeeded_items"].as<int>(),
            .failed_items = rr["failed_items"].as<int>(),
            .results = {},
            .payload_json = rr["payload_json"].as<std::string>(),
        };

        const auto res_rows = tx.exec(
            "SELECT bond_id, snapshot_id, snapshot_version, engine_version, pricing_date::text, "
            "  clean_price::text, dirty_price::text, accrued_interest::text, ytm::text, "
            "  total_future_cashflows::text, macaulay_duration::text, modified_duration::text, "
            "  convexity::text, dv01::text, conventions_summary "
            "FROM pricing_results WHERE request_id = " +
            tx.quote(request_id) + " ORDER BY result_id ASC");

        for (const auto& r : res_rows) {
            rec.results.push_back(BondPricingResult{
                .bond_id = r["bond_id"].as<std::string>(),
                .pricing_date = Date::parse_iso(r["pricing_date"].as<std::string>()),
                .snapshot_id = r["snapshot_id"].as<std::string>(),
                .snapshot_version = static_cast<uint64_t>(r["snapshot_version"].as<int64_t>()),
                .engine_version = r["engine_version"].as<std::string>(),
                .clean_price = Decimal::from_string(r["clean_price"].as<std::string>()),
                .dirty_price = Decimal::from_string(r["dirty_price"].as<std::string>()),
                .accrued_interest = Decimal::from_string(r["accrued_interest"].as<std::string>()),
                .ytm = Decimal::from_string(r["ytm"].as<std::string>()),
                .total_future_cashflows =
                    Decimal::from_string(r["total_future_cashflows"].as<std::string>()),
                .macaulay_duration =
                    Decimal::from_string(r["macaulay_duration"].as<std::string>()),
                .modified_duration =
                    Decimal::from_string(r["modified_duration"].as<std::string>()),
                .convexity = Decimal::from_string(r["convexity"].as<std::string>()),
                .dv01 = Decimal::from_string(r["dv01"].as<std::string>()),
                .cash_flows = {},
                .conventions_summary = r["conventions_summary"].as<std::string>(),
            });
        }
        return rec;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("get_pricing_by_request_id failed: ") + ex.what());
    }
}

std::optional<PersistedPricingRecord> PostgresRepository::get_pricing_by_idempotency_key(
    const std::string& idempotency_key) {
    if (idempotency_key.empty()) {
        return std::nullopt;
    }
    auto lease = pool_.acquire();
    std::string req_id;
    {
        pqxx::read_transaction tx(lease.conn());
        const auto res = tx.exec(
            "SELECT request_id FROM pricing_requests WHERE idempotency_key = " +
            tx.quote(idempotency_key));
        if (res.empty()) {
            return std::nullopt;
        }
        req_id = res[0]["request_id"].as<std::string>();
    }
    return get_pricing_by_request_id(req_id);
}

std::vector<PersistedPricingRecord> PostgresRepository::list_recent_pricing(std::size_t limit) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto rows = tx.exec(
            "SELECT request_id, COALESCE(idempotency_key, '') AS idempotency_key, request_type, "
            "  status, pricing_date::text, total_items, succeeded_items, failed_items, "
            "  payload_json::text "
            "FROM pricing_requests ORDER BY created_at DESC LIMIT " +
            std::to_string(limit));
        std::vector<PersistedPricingRecord> out;
        out.reserve(static_cast<std::size_t>(rows.size()));
        for (const auto& rr : rows) {
            out.push_back(PersistedPricingRecord{
                .request_id = rr["request_id"].as<std::string>(),
                .idempotency_key = rr["idempotency_key"].as<std::string>(),
                .request_type = rr["request_type"].as<std::string>(),
                .status = rr["status"].as<std::string>(),
                .pricing_date = rr["pricing_date"].as<std::string>(),
                .total_items = rr["total_items"].as<int>(),
                .succeeded_items = rr["succeeded_items"].as<int>(),
                .failed_items = rr["failed_items"].as<int>(),
                .results = {},
                .payload_json = rr["payload_json"].as<std::string>(),
            });
        }
        return out;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("list_recent_pricing failed: ") + ex.what());
    }
}

void PostgresRepository::save_benchmark_run(const BenchmarkRunRecord& run) {
    auto lease = pool_.acquire();
    try {
        pqxx::work tx(lease.conn());
        tx.exec(pqxx::prepped{"insert_benchmark_run"},
                pqxx::params{
                    run.run_id,
                    run.suite_name,
                    run.mode,
                    run.dataset_size,
                    run.concurrency_level,
                    run.throughput_rps,
                    run.avg_latency_ms,
                    run.p50_latency_ms,
                    run.p95_latency_ms,
                    run.p99_latency_ms,
                    run.error_rate,
                    run.cache_hit_ratio,
                    run.metadata_json.empty() ? std::string("{}") : run.metadata_json,
                });
        tx.commit();
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("save_benchmark_run failed: ") + ex.what());
    }
}

std::vector<BenchmarkRunRecord> PostgresRepository::list_benchmark_runs(std::size_t limit) {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto rows = tx.exec(
            "SELECT run_id, suite_name, mode, dataset_size, concurrency_level, throughput_rps, "
            "  avg_latency_ms, p50_latency_ms, p95_latency_ms, p99_latency_ms, error_rate, "
            "  cache_hit_ratio, metadata_json::text, "
            "  to_char(recorded_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS ts "
            "FROM benchmark_runs ORDER BY recorded_at DESC LIMIT " +
            std::to_string(limit));
        std::vector<BenchmarkRunRecord> out;
        out.reserve(static_cast<std::size_t>(rows.size()));
        for (const auto& r : rows) {
            out.push_back(BenchmarkRunRecord{
                .run_id = r["run_id"].as<std::string>(),
                .suite_name = r["suite_name"].as<std::string>(),
                .mode = r["mode"].as<std::string>(),
                .dataset_size = r["dataset_size"].as<int>(),
                .concurrency_level = r["concurrency_level"].as<int>(),
                .throughput_rps = r["throughput_rps"].as<double>(),
                .avg_latency_ms = r["avg_latency_ms"].as<double>(),
                .p50_latency_ms = r["p50_latency_ms"].as<double>(),
                .p95_latency_ms = r["p95_latency_ms"].as<double>(),
                .p99_latency_ms = r["p99_latency_ms"].as<double>(),
                .error_rate = r["error_rate"].as<double>(),
                .cache_hit_ratio = r["cache_hit_ratio"].as<double>(),
                .metadata_json = r["metadata_json"].as<std::string>(),
                .recorded_at = r["ts"].as<std::string>(),
            });
        }
        return out;
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("list_benchmark_runs failed: ") + ex.what());
    }
}

void PostgresRepository::record_audit_log(const std::optional<std::string>& request_id,
                                          const std::string& event_type,
                                          const std::string& severity,
                                          const std::string& message,
                                          const std::string& details_json) {
    auto lease = pool_.acquire();
    try {
        pqxx::work tx(lease.conn());
        tx.exec(pqxx::prepped{"insert_audit_log"},
                pqxx::params{
                    request_id,
                    event_type,
                    severity,
                    message,
                    details_json.empty() ? std::string("{}") : details_json,
                });
        tx.commit();
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("record_audit_log failed: ") + ex.what());
    }
}

DashboardStatsRecord PostgresRepository::get_dashboard_stats() {
    auto lease = pool_.acquire();
    try {
        pqxx::read_transaction tx(lease.conn());
        const auto rows = tx.exec(
            "SELECT "
            "  (SELECT COUNT(*) FROM bonds) AS total_bonds, "
            "  (SELECT COUNT(*) FROM pricing_requests) AS total_requests, "
            "  (SELECT COALESCE(SUM(succeeded_items), 0) FROM pricing_requests) AS ok_items, "
            "  (SELECT COALESCE(SUM(failed_items), 0) FROM pricing_requests) AS fail_items");
        if (rows.empty()) {
            return {};
        }
        return DashboardStatsRecord{
            .total_bonds = static_cast<uint64_t>(rows[0]["total_bonds"].as<int64_t>()),
            .total_pricing_requests =
                static_cast<uint64_t>(rows[0]["total_requests"].as<int64_t>()),
            .succeeded_pricing_items = static_cast<uint64_t>(rows[0]["ok_items"].as<int64_t>()),
            .failed_pricing_items = static_cast<uint64_t>(rows[0]["fail_items"].as<int64_t>()),
        };
    } catch (const std::exception& ex) {
        throw DatabaseQueryError(std::string("get_dashboard_stats failed: ") + ex.what());
    }
}

}  // namespace yubi::database

