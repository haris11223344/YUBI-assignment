#pragma once

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "cashflow/cashflow.hpp"
#include "concurrency/bulk_pricing.hpp"
#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"
#include "risk/risk_analytics.hpp"

namespace yubi::api {

class ApiError : public std::runtime_error {
public:
    ApiError(int http_status,
             std::string error_code,
             std::string message,
             nlohmann::json details = nlohmann::json::object())
        : std::runtime_error(message),
          http_status_(http_status),
          error_code_(std::move(error_code)),
          details_(std::move(details)) {}

    [[nodiscard]] int http_status() const noexcept { return http_status_; }
    [[nodiscard]] const std::string& error_code() const noexcept { return error_code_; }
    [[nodiscard]] const nlohmann::json& details() const noexcept { return details_; }

private:
    int http_status_;
    std::string error_code_;
    nlohmann::json details_;
};

[[nodiscard]] nlohmann::json make_error_envelope(const std::string& request_id,
                                                 const std::string& error_code,
                                                 const std::string& message,
                                                 const nlohmann::json& details = nlohmann::json::object());

[[nodiscard]] yubi::pricing::Decimal parse_decimal_field(const nlohmann::json& parent,
                                                         const char* field_name);

[[nodiscard]] yubi::pricing::RoundingMode parse_rounding_mode_or_throw(const nlohmann::json& parent,
                                                                       const char* field_name = "rounding_mode");

[[nodiscard]] yubi::day_count::HolidayCalendar resolve_calendar_or_throw(const std::string& name);

[[nodiscard]] yubi::pricing::BondInstrument parse_bond_instrument_json(const nlohmann::json& j,
                                                                       bool allow_generated_id = false);

[[nodiscard]] yubi::market_data::MarketDataSnapshot parse_market_snapshot_json(
    const nlohmann::json& j);

[[nodiscard]] std::vector<yubi::risk::DemandObservation> parse_demand_observations_json(
    const nlohmann::json& j);

[[nodiscard]] nlohmann::json bond_to_json(const yubi::pricing::BondInstrument& bond);
[[nodiscard]] nlohmann::json cashflow_to_json(const yubi::cashflow::CashFlowPeriod& cf);
[[nodiscard]] nlohmann::json priced_cashflow_to_json(const yubi::pricing::PricedCashFlow& pcf);
[[nodiscard]] nlohmann::json pricing_result_to_json(const yubi::pricing::BondPricingResult& res,
                                                    bool include_cashflows = true);
[[nodiscard]] nlohmann::json bulk_result_to_json(const yubi::concurrency::BulkJobResult& res,
                                                 bool include_cashflows = false);
[[nodiscard]] nlohmann::json snapshot_to_json(const yubi::market_data::MarketDataSnapshot& snap);
[[nodiscard]] nlohmann::json scenario_report_to_json(const yubi::risk::ScenarioReport& rep);
[[nodiscard]] nlohmann::json elasticity_report_to_json(const yubi::risk::ElasticityReport& rep);

}  // namespace yubi::api

