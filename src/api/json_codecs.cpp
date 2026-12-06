#include "api/json_codecs.hpp"

#include <cctype>

namespace yubi::api {

namespace {

using json = nlohmann::json;
using yubi::cashflow::CashFlowPeriod;
using yubi::concurrency::BulkJobStatus;
using yubi::day_count::Date;
using yubi::day_count::HolidayCalendar;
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
using yubi::pricing::PricedCashFlow;
using yubi::pricing::RoundingMode;
using yubi::pricing::StubConvention;
using yubi::risk::DemandObservation;
using yubi::risk::ElasticityReport;
using yubi::risk::ScenarioReport;

std::string require_non_empty_string(const json& obj, const char* key) {
    if (!obj.contains(key) || !obj[key].is_string()) {
        throw ApiError(400, "INVALID_FIELD",
                       std::string("Missing or non-string field: ") + key);
    }
    const std::string val = obj[key].get<std::string>();
    if (val.empty()) {
        throw ApiError(400, "INVALID_FIELD", std::string("Field cannot be empty: ") + key);
    }
    return val;
}

std::string bulk_status_string(BulkJobStatus s) {
    switch (s) {
        case BulkJobStatus::Queued:
            return "Queued";
        case BulkJobStatus::Running:
            return "Running";
        case BulkJobStatus::Completed:
            return "Completed";
        case BulkJobStatus::PartiallyCompleted:
            return "PartiallyCompleted";
        case BulkJobStatus::TimedOut:
            return "TimedOut";
        case BulkJobStatus::Failed:
            return "Failed";
    }
    return "Failed";
}

}  // namespace

json make_error_envelope(const std::string& request_id,
                         const std::string& error_code,
                         const std::string& message,
                         const json& details) {
    return json{
        {"request_id", request_id},
        {"error",
         {
             {"code", error_code},
             {"message", message},
             {"details", details},
         }},
    };
}

Decimal parse_decimal_field(const json& parent, const char* field_name) {
    if (!parent.contains(field_name)) {
        throw ApiError(400, "MISSING_FIELD", std::string("Missing decimal field: ") + field_name);
    }
    const auto& v = parent[field_name];
    try {
        if (v.is_string()) {
            return Decimal::from_string(v.get<std::string>());
        }
        if (v.is_number_integer()) {
            return Decimal::from_int(v.get<int64_t>());
        }
        if (v.is_number_unsigned()) {
            const uint64_t u = v.get<uint64_t>();
            if (u > static_cast<uint64_t>(INT64_MAX)) {
                return Decimal::from_string(v.dump());
            }
            return Decimal::from_int(static_cast<int64_t>(u));
        }
        if (v.is_number_float()) {
            return Decimal::from_string(v.dump());
        }
    } catch (const std::exception& ex) {
        throw ApiError(400, "INVALID_DECIMAL",
                       std::string("Invalid decimal for '") + field_name + "': " + ex.what());
    }
    throw ApiError(400, "INVALID_DECIMAL",
                   std::string("Field '") + field_name + "' must be a decimal string or number");
}

RoundingMode parse_rounding_mode_or_throw(const json& parent, const char* field_name) {
    if (!parent.contains(field_name) || parent[field_name].is_null()) {
        return RoundingMode::HalfEven;
    }
    if (!parent[field_name].is_string()) {
        throw ApiError(400, "INVALID_ROUNDING_MODE", "rounding_mode must be a string");
    }
    const std::string mode = parent[field_name].get<std::string>();
    if (mode == "HalfEven" || mode == "HALF_EVEN") return RoundingMode::HalfEven;
    if (mode == "HalfUp" || mode == "HALF_UP") return RoundingMode::HalfUp;
    if (mode == "HalfDown" || mode == "HALF_DOWN") return RoundingMode::HalfDown;
    if (mode == "Up" || mode == "UP") return RoundingMode::Up;
    if (mode == "Down" || mode == "DOWN") return RoundingMode::Down;
    if (mode == "Ceiling" || mode == "CEILING") return RoundingMode::Ceiling;
    if (mode == "Floor" || mode == "FLOOR") return RoundingMode::Floor;
    throw ApiError(400, "INVALID_ROUNDING_MODE", "Unknown rounding_mode: " + mode);
}

HolidayCalendar resolve_calendar_or_throw(const std::string& name) {
    if (name.empty() || name == "WEEKENDS_ONLY") {
        return HolidayCalendar::weekends_only();
    }
    if (name == "US_SAMPLE" || name == "US_NYSE_SAMPLE") {
        return HolidayCalendar::us_nyse_sample();
    }
    throw ApiError(400, "UNKNOWN_CALENDAR", "Unsupported holiday calendar: " + name);
}

BondInstrument parse_bond_instrument_json(const json& j, bool allow_generated_id) {
    if (!j.is_object()) {
        throw ApiError(400, "INVALID_PAYLOAD", "Bond payload must be a JSON object");
    }

    BondInstrument b;
    if (j.contains("bond_id") && j["bond_id"].is_string() && !j["bond_id"].get<std::string>().empty()) {
        b.id = j["bond_id"].get<std::string>();
    } else if (j.contains("id") && j["id"].is_string() && !j["id"].get<std::string>().empty()) {
        b.id = j["id"].get<std::string>();
    } else if (!allow_generated_id) {
        throw ApiError(400, "MISSING_FIELD", "Missing required bond_id");
    }

    try {
        if (j.contains("bond_type") && !j["bond_type"].is_null()) {
            b.bond_type = yubi::pricing::parse_bond_type(require_non_empty_string(j, "bond_type"));
        } else {
            b.bond_type = BondType::FixedRate;
        }

        b.face_value = parse_decimal_field(j, "face_value");
        b.coupon_rate = j.contains("coupon_rate") ? parse_decimal_field(j, "coupon_rate")
                                                  : Decimal::zero();
        if (j.contains("redemption_value") && !j["redemption_value"].is_null()) {
            b.redemption_value = parse_decimal_field(j, "redemption_value");
        }

        b.issue_date = Date::parse_iso(require_non_empty_string(j, "issue_date"));
        b.maturity_date = Date::parse_iso(require_non_empty_string(j, "maturity_date"));

        if (j.contains("pricing_date") && !j["pricing_date"].is_null()) {
            b.pricing_date = Date::parse_iso(require_non_empty_string(j, "pricing_date"));
        }

        if (j.contains("coupon_frequency") && !j["coupon_frequency"].is_null()) {
            b.coupon_frequency = yubi::pricing::parse_coupon_frequency(
                require_non_empty_string(j, "coupon_frequency"));
        } else {
            b.coupon_frequency = (b.bond_type == BondType::ZeroCoupon)
                                     ? yubi::day_count::CouponFrequency::Zero
                                     : yubi::day_count::CouponFrequency::Semiannual;
        }

        b.day_count = yubi::day_count::parse_day_count_convention(
            require_non_empty_string(j, "day_count"));

        if (j.contains("business_day_convention") && !j["business_day_convention"].is_null()) {
            b.business_day_convention = yubi::day_count::parse_business_day_convention(
                require_non_empty_string(j, "business_day_convention"));
        }

        if (j.contains("compounding") && !j["compounding"].is_null()) {
            b.compounding = yubi::pricing::parse_compounding_convention(
                require_non_empty_string(j, "compounding"));
        }

        if (j.contains("end_of_month") && j["end_of_month"].is_boolean()) {
            b.end_of_month = j["end_of_month"].get<bool>();
        } else if (j.contains("end_of_month") && !j["end_of_month"].is_null()) {
            throw ApiError(400, "INVALID_FIELD", "end_of_month must be a boolean");
        }

        if (j.contains("stub_convention") && !j["stub_convention"].is_null()) {
            b.stub_convention = yubi::pricing::parse_stub_convention(
                require_non_empty_string(j, "stub_convention"));
        }

        if (j.contains("first_coupon_date") && !j["first_coupon_date"].is_null()) {
            b.first_coupon_date = Date::parse_iso(require_non_empty_string(j, "first_coupon_date"));
        }
        if (j.contains("penultimate_coupon_date") && !j["penultimate_coupon_date"].is_null()) {
            b.penultimate_coupon_date =
                Date::parse_iso(require_non_empty_string(j, "penultimate_coupon_date"));
        }

        if (j.contains("currency") && !j["currency"].is_null()) {
            b.currency = require_non_empty_string(j, "currency");
        }
        if (j.contains("calendar_name") && !j["calendar_name"].is_null()) {
            b.calendar_name = require_non_empty_string(j, "calendar_name");
            (void)resolve_calendar_or_throw(b.calendar_name);
        }

        if (!b.id.empty()) {
            b.validate();
        }
        return b;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& ex) {
        throw ApiError(422, "INVALID_BOND_TERMS", ex.what());
    }
}

MarketDataSnapshot parse_market_snapshot_json(const json& j) {
    if (!j.is_object()) {
        throw ApiError(400, "INVALID_PAYLOAD", "Market snapshot must be a JSON object");
    }
    try {
        const std::string snapshot_id = require_non_empty_string(j, "snapshot_id");
        const uint64_t version = j.value("version", uint64_t{1});
        const std::string source = j.value("source", std::string("API_UPLOAD"));
        const std::string as_of_ts =
            j.value("as_of_timestamp", std::string("2026-01-15T10:00:00Z"));
        const int64_t as_of_epoch = j.value("as_of_epoch_seconds", int64_t{1768471200});
        const int64_t max_staleness = j.value("max_staleness_seconds", int64_t{315360000});

        std::map<std::string, MarketRateQuote> rates;
        if (j.contains("rates") && j["rates"].is_array()) {
            for (const auto& item : j["rates"]) {
                const std::string rate_id = require_non_empty_string(item, "rate_id");
                rates.emplace(rate_id,
                              MarketRateQuote{
                                  .rate_id = rate_id,
                                  .rate = parse_decimal_field(item, "rate"),
                                  .source = item.value("source", source),
                                  .as_of_timestamp = item.value("as_of_timestamp", as_of_ts),
                              });
            }
        } else if (j.contains("rates") && j["rates"].is_object()) {
            for (const auto& [rid, val] : j["rates"].items()) {
                json wrap = {{"rate", val}};
                rates.emplace(rid,
                              MarketRateQuote{
                                  .rate_id = rid,
                                  .rate = parse_decimal_field(wrap, "rate"),
                                  .source = source,
                                  .as_of_timestamp = as_of_ts,
                              });
            }
        }

        std::map<std::string, YieldCurve> curves;
        if (j.contains("yield_curves") && j["yield_curves"].is_array()) {
            for (const auto& c : j["yield_curves"]) {
                const std::string cid = require_non_empty_string(c, "curve_id");
                std::vector<YieldCurvePoint> pts;
                if (!c.contains("points") || !c["points"].is_array()) {
                    throw ApiError(400, "INVALID_YIELD_CURVE",
                                   "Yield curve '" + cid + "' must include points array");
                }
                for (const auto& p : c["points"]) {
                    pts.push_back(YieldCurvePoint{
                        .tenor_years = parse_decimal_field(p, "tenor_years"),
                        .rate = parse_decimal_field(p, "rate"),
                    });
                }
                curves.emplace(
                    cid,
                    YieldCurve(
                        cid,
                        c.value("version", uint64_t{1}),
                        c.value("currency", std::string("USD")),
                        yubi::pricing::parse_compounding_convention(
                            c.value("compounding", std::string("Semiannual"))),
                        yubi::market_data::parse_interpolation_method(
                            c.value("interpolation", std::string("LogLinearDiscount"))),
                        yubi::market_data::parse_extrapolation_policy(
                            c.value("extrapolation", std::string("Flat"))),
                        std::move(pts)));
            }
        }

        return MarketDataSnapshot(snapshot_id, version, source, as_of_ts, as_of_epoch,
                                  max_staleness, std::move(rates), std::move(curves));
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& ex) {
        throw ApiError(422, "INVALID_MARKET_DATA", ex.what());
    }
}

std::vector<DemandObservation> parse_demand_observations_json(const json& j) {
    if (!j.is_array()) {
        throw ApiError(400, "INVALID_PAYLOAD", "observations must be a JSON array");
    }
    std::vector<DemandObservation> out;
    out.reserve(j.size());
    try {
        for (std::size_t i = 0; i < j.size(); ++i) {
            const auto& item = j[i];
            if (!item.is_object()) {
                throw ApiError(400, "INVALID_OBSERVATION", "Each observation must be an object");
            }
            out.push_back(DemandObservation{
                .observation_id =
                    item.value("observation_id", "obs-" + std::to_string(i + 1)),
                .price = parse_decimal_field(item, "price"),
                .quantity = parse_decimal_field(item, "quantity"),
                .source = yubi::risk::parse_observation_source(
                    item.value("source", std::string("HistoricalObserved"))),
            });
        }
        return out;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& ex) {
        throw ApiError(422, "INVALID_ELASTICITY_INPUT", ex.what());
    }
}

json bond_to_json(const BondInstrument& bond) {
    return json{
        {"bond_id", bond.id},
        {"bond_type", std::string(yubi::pricing::to_string(bond.bond_type))},
        {"face_value", bond.face_value.to_string()},
        {"coupon_rate", bond.coupon_rate.to_string()},
        {"redemption_value", bond.effective_redemption().to_string()},
        {"issue_date", bond.issue_date.to_iso_string()},
        {"maturity_date", bond.maturity_date.to_iso_string()},
        {"coupon_frequency", std::string(yubi::pricing::to_string(bond.coupon_frequency))},
        {"day_count", std::string(yubi::day_count::to_string(bond.day_count))},
        {"business_day_convention",
         std::string(yubi::day_count::to_string(bond.business_day_convention))},
        {"compounding", std::string(yubi::pricing::to_string(bond.compounding))},
        {"end_of_month", bond.end_of_month},
        {"stub_convention", std::string(yubi::pricing::to_string(bond.stub_convention))},
        {"first_coupon_date",
         bond.first_coupon_date ? json(bond.first_coupon_date->to_iso_string()) : json(nullptr)},
        {"penultimate_coupon_date",
         bond.penultimate_coupon_date ? json(bond.penultimate_coupon_date->to_iso_string())
                                      : json(nullptr)},
        {"currency", bond.currency},
        {"calendar_name", bond.calendar_name},
        {"canonical_terms", bond.canonical_terms_string()},
    };
}

json cashflow_to_json(const CashFlowPeriod& cf) {
    return json{
        {"period_index", cf.period_index},
        {"accrual_start", cf.accrual_start.to_iso_string()},
        {"accrual_end", cf.accrual_end.to_iso_string()},
        {"payment_date", cf.payment_date.to_iso_string()},
        {"is_irregular", cf.is_irregular},
        {"is_back_stub", cf.is_back_stub},
        {"year_fraction", cf.year_fraction.to_string()},
        {"coupon_amount", cf.coupon_amount.to_string()},
        {"principal_amount", cf.principal_amount.to_string()},
        {"total_amount", cf.total_amount.to_string()},
    };
}

json priced_cashflow_to_json(const PricedCashFlow& pcf) {
    json j = cashflow_to_json(pcf.period);
    j["time_years"] = pcf.time_years.to_string();
    j["discount_factor"] = pcf.discount_factor.to_string();
    j["present_value"] = pcf.present_value.to_string();
    return j;
}

json pricing_result_to_json(const BondPricingResult& res, bool include_cashflows) {
    json j = {
        {"bond_id", res.bond_id},
        {"pricing_date", res.pricing_date.to_iso_string()},
        {"snapshot_id", res.snapshot_id},
        {"snapshot_version", res.snapshot_version},
        {"engine_version", res.engine_version},
        {"clean_price", res.clean_price.to_string()},
        {"dirty_price", res.dirty_price.to_string()},
        {"accrued_interest", res.accrued_interest.to_string()},
        {"ytm", res.ytm.to_string()},
        {"total_future_cashflows", res.total_future_cashflows.to_string()},
        {"macaulay_duration", res.macaulay_duration.to_string()},
        {"modified_duration", res.modified_duration.to_string()},
        {"convexity", res.convexity.to_string()},
        {"dv01", res.dv01.to_string()},
        {"conventions_summary", res.conventions_summary},
    };
    if (include_cashflows) {
        json cfs = json::array();
        for (const auto& pcf : res.cash_flows) {
            cfs.push_back(priced_cashflow_to_json(pcf));
        }
        j["cash_flows"] = std::move(cfs);
    }
    return j;
}

json bulk_result_to_json(const yubi::concurrency::BulkJobResult& res, bool include_cashflows) {
    json ok = json::array();
    for (const auto& item : res.succeeded) {
        ok.push_back(pricing_result_to_json(item, include_cashflows));
    }
    json errs = json::array();
    for (const auto& e : res.failed) {
        errs.push_back({
            {"index", e.index},
            {"bond_id", e.bond_id},
            {"error_code", e.error_code},
            {"message", e.message},
        });
    }
    return json{
        {"job_id", res.job_id},
        {"idempotency_key", res.idempotency_key},
        {"status", bulk_status_string(res.status)},
        {"total_items", res.total_items},
        {"succeeded_count", res.succeeded_count},
        {"failed_count", res.failed_count},
        {"elapsed_micros", res.elapsed_micros},
        {"succeeded", std::move(ok)},
        {"failed", std::move(errs)},
    };
}

json snapshot_to_json(const MarketDataSnapshot& snap) {
    json rates_arr = json::array();
    for (const auto& [rid, q] : snap.rates()) {
        rates_arr.push_back({
            {"rate_id", rid},
            {"rate", q.rate.to_string()},
            {"source", q.source},
            {"as_of_timestamp", q.as_of_timestamp},
        });
    }
    json curves_arr = json::array();
    for (const auto& [cid, c] : snap.yield_curves()) {
        json pts = json::array();
        for (const auto& pt : c.points()) {
            pts.push_back({
                {"tenor_years", pt.tenor_years.to_string()},
                {"rate", pt.rate.to_string()},
            });
        }
        curves_arr.push_back({
            {"curve_id", cid},
            {"version", c.version()},
            {"currency", c.currency()},
            {"compounding", std::string(yubi::pricing::to_string(c.compounding()))},
            {"interpolation", std::string(yubi::market_data::to_string(c.interpolation()))},
            {"extrapolation", std::string(yubi::market_data::to_string(c.extrapolation()))},
            {"points", std::move(pts)},
        });
    }
    return json{
        {"snapshot_id", snap.snapshot_id()},
        {"version", snap.version()},
        {"source", snap.source()},
        {"as_of_timestamp", snap.as_of_timestamp()},
        {"as_of_epoch_seconds", snap.as_of_epoch_seconds()},
        {"max_staleness_seconds", snap.max_staleness_seconds()},
        {"rates", std::move(rates_arr)},
        {"yield_curves", std::move(curves_arr)},
    };
}

json scenario_report_to_json(const ScenarioReport& rep) {
    json pts = json::array();
    for (const auto& s : rep.scenarios) {
        pts.push_back({
            {"rate_shift_bps", s.rate_shift_bps.to_string()},
            {"applied_rate", s.applied_rate.to_string()},
            {"clean_price", s.clean_price.to_string()},
            {"dirty_price", s.dirty_price.to_string()},
            {"clean_price_delta", s.clean_price_delta.to_string()},
            {"dirty_price_delta", s.dirty_price_delta.to_string()},
            {"macaulay_duration", s.macaulay_duration.to_string()},
            {"modified_duration", s.modified_duration.to_string()},
            {"convexity", s.convexity.to_string()},
            {"dv01", s.dv01.to_string()},
        });
    }
    return json{
        {"bond_id", rep.bond_id},
        {"pricing_date", rep.pricing_date.to_iso_string()},
        {"base_rate", rep.base_rate.to_string()},
        {"base_clean_price", rep.base_clean_price.to_string()},
        {"base_dirty_price", rep.base_dirty_price.to_string()},
        {"scenarios", std::move(pts)},
    };
}

json elasticity_report_to_json(const ElasticityReport& rep) {
    json arcs = json::array();
    for (const auto& seg : rep.arc_segments) {
        arcs.push_back({
            {"price_1", seg.price_1.to_string()},
            {"quantity_1", seg.quantity_1.to_string()},
            {"price_2", seg.price_2.to_string()},
            {"quantity_2", seg.quantity_2.to_string()},
            {"arc_elasticity", seg.arc_elasticity.to_string()},
        });
    }
    return json{
        {"source_type", std::string(yubi::risk::to_string(rep.source_type))},
        {"observation_count", rep.observation_count},
        {"log_log_elasticity", rep.log_log_elasticity.to_string()},
        {"log_intercept", rep.log_intercept.to_string()},
        {"r_squared", rep.r_squared.to_string()},
        {"arc_segments", std::move(arcs)},
        {"methodology_note", rep.methodology_note},
    };
}

}  // namespace yubi::api

