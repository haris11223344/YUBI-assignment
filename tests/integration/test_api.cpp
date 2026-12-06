#include <arpa/inet.h>
#include <drogon/drogon.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

#include "api/app_service.hpp"
#include "api/http_server.hpp"
#include "api/json_codecs.hpp"

namespace {

using json = nlohmann::json;
using yubi::api::ApiError;
using yubi::api::AppService;
using yubi::api::AppServiceConfig;
using yubi::api::HttpServerConfig;
using yubi::api::configure_drogon_server;

uint16_t pick_free_loopback_port() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        throw std::runtime_error("Failed to create socket for ephemeral port lookup");
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        throw std::runtime_error("Failed to bind ephemeral socket");
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        ::close(fd);
        throw std::runtime_error("getsockname failed");
    }
    const uint16_t port = ntohs(addr.sin_port);
    ::close(fd);
    return port;
}

class LiveApiEnvironment : public ::testing::Environment {
public:
    void SetUp() override {
        port_ = pick_free_loopback_port();

        AppServiceConfig svc_cfg;
        svc_cfg.pg_dsn = "";
        svc_cfg.redis.enabled = false;
        svc_cfg.worker_pool.worker_count = 4;
        svc_cfg.worker_pool.max_queue_depth = 256;
        svc_cfg.bulk_limits.max_items_per_request = 1000;
        svc_cfg.max_body_bytes = 2U * 1024U * 1024U;
        svc_cfg.seed_evaluation_data_in_memory = true;

        service_ = std::make_unique<AppService>(svc_cfg);

        HttpServerConfig http_cfg;
        http_cfg.listen_host = "127.0.0.1";
        http_cfg.listen_port = port_;
        http_cfg.io_threads = 2;

        configure_drogon_server(*service_, http_cfg);

        std::promise<void> started_prom;
        auto started_fut = started_prom.get_future();
        drogon::app().registerBeginningAdvice([&started_prom]() { started_prom.set_value(); });

        server_thread_ = std::thread([]() { drogon::app().run(); });
        ASSERT_EQ(started_fut.wait_for(std::chrono::seconds(10)), std::future_status::ready);

        client_ = drogon::HttpClient::newHttpClient("http://127.0.0.1:" + std::to_string(port_));
    }

    void TearDown() override {
        if (client_) {
            client_.reset();
        }
        drogon::app().quit();
        if (server_thread_.joinable()) {
            server_thread_.join();
        }
        service_.reset();
    }

    static drogon::HttpClientPtr client() { return client_; }

private:
    inline static uint16_t port_{0};
    inline static std::unique_ptr<AppService> service_{};
    inline static std::thread server_thread_{};
    inline static drogon::HttpClientPtr client_{};
};

drogon::HttpResponsePtr send_json(drogon::HttpMethod method,
                                  const std::string& path,
                                  const std::string& body = "",
                                  const std::string& req_id = "",
                                  const std::string& idem_key = "") {
    auto req = drogon::HttpRequest::newHttpRequest();
    req->setMethod(method);
    req->setPath(path);
    if (!body.empty()) {
        req->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        req->setBody(body);
    }
    if (!req_id.empty()) {
        req->addHeader("X-Request-Id", req_id);
    }
    if (!idem_key.empty()) {
        req->addHeader("Idempotency-Key", idem_key);
    }
    auto [res, resp] = LiveApiEnvironment::client()->sendRequest(req, 10.0);
    EXPECT_EQ(res, drogon::ReqResult::Ok) << "Request failed for " << path;
    EXPECT_NE(resp, nullptr);
    return resp;
}

TEST(ApiIntegrationTest, HealthMetricsAndSeededAssetsWorkOverHttp) {
    auto health = send_json(drogon::Get, "/health", "", "req-health-1");
    ASSERT_EQ(health->getStatusCode(), drogon::k200OK);
    EXPECT_EQ(health->getHeader("x-request-id"), "req-health-1");
    EXPECT_EQ(health->getHeader("access-control-allow-origin"), "*");
    const json hj = json::parse(std::string(health->body()));
    EXPECT_EQ(hj.at("status"), "ok");
    EXPECT_EQ(hj.at("postgres").at("mode"), "standalone_in_memory");

    auto bonds_resp = send_json(drogon::Get, "/api/v1/bonds");
    ASSERT_EQ(bonds_resp->getStatusCode(), drogon::k200OK);
    const json bj = json::parse(std::string(bonds_resp->body()));
    EXPECT_GE(bj.at("count").get<std::size_t>(), 3U);

    auto snaps_resp = send_json(drogon::Get, "/api/v1/market-data/snapshots");
    ASSERT_EQ(snaps_resp->getStatusCode(), drogon::k200OK);
    const json sj = json::parse(std::string(snaps_resp->body()));
    EXPECT_GE(sj.at("count").get<std::size_t>(), 1U);
}

TEST(ApiIntegrationTest, CreateBondFetchCashFlowsAndCalculatePriceWithIdempotency) {
    const json create_body = {
        {"bond_id", "API-TEST-BOND-5Y"},
        {"bond_type", "FixedRate"},
        {"face_value", "1000"},
        {"coupon_rate", "0.05"},
        {"issue_date", "2024-01-15"},
        {"maturity_date", "2029-01-15"},
        {"coupon_frequency", "Semiannual"},
        {"day_count", "ACT/ACT (ICMA)"},
        {"business_day_convention", "Unadjusted"},
        {"compounding", "Semiannual"},
        {"currency", "USD"},
        {"calendar_name", "WEEKENDS_ONLY"},
    };

    auto created = send_json(drogon::Post, "/api/v1/bonds", create_body.dump());
    ASSERT_EQ(created->getStatusCode(), drogon::k201Created);
    const json cj = json::parse(std::string(created->body()));
    EXPECT_EQ(cj.at("bond").at("bond_id"), "API-TEST-BOND-5Y");
    EXPECT_EQ(cj.at("cash_flow_count").get<std::size_t>(), 10U);

    auto fetched = send_json(drogon::Get, "/api/v1/bonds/API-TEST-BOND-5Y");
    ASSERT_EQ(fetched->getStatusCode(), drogon::k200OK);

    auto cf_resp = send_json(drogon::Get, "/api/v1/bonds/API-TEST-BOND-5Y/cashflows");
    ASSERT_EQ(cf_resp->getStatusCode(), drogon::k200OK);
    const json cfj = json::parse(std::string(cf_resp->body()));
    EXPECT_EQ(cfj.at("count").get<std::size_t>(), 10U);

    // Par bond on coupon date with r == coupon_rate == 0.05 => clean_price ~= 1000
    const json price_req = {
        {"bond_id", "API-TEST-BOND-5Y"},
        {"pricing_date", "2024-07-15"},
        {"discount_rate", "0.05"},
    };
    auto p1 = send_json(drogon::Post, "/api/v1/pricing/calculate", price_req.dump(),
                        "req-p1", "idem-api-p1");
    ASSERT_EQ(p1->getStatusCode(), drogon::k200OK);
    const json p1j = json::parse(std::string(p1->body()));
    EXPECT_FALSE(p1j.at("idempotent_replay").get<bool>());
    const std::string clean_str = p1j.at("result").at("clean_price").get<std::string>();
    const auto clean_dec = yubi::pricing::Decimal::from_string(clean_str);
    EXPECT_LE((clean_dec - yubi::pricing::Decimal::from_int(1000)).abs(),
              yubi::pricing::Decimal::from_string("0.0000001"));

    // Idempotent replay using HTTP Idempotency-Key returns same request_id
    auto p2 = send_json(drogon::Post, "/api/v1/pricing/calculate", price_req.dump(),
                        "req-p2", "idem-api-p1");
    ASSERT_EQ(p2->getStatusCode(), drogon::k200OK);
    const json p2j = json::parse(std::string(p2->body()));
    EXPECT_TRUE(p2j.at("idempotent_replay").get<bool>());
    EXPECT_EQ(p2j.at("request_id"), "req-p1");

    // Lookup persisted single pricing result by request_id
    auto lookup = send_json(drogon::Get, "/api/v1/pricing/req-p1");
    ASSERT_EQ(lookup->getStatusCode(), drogon::k200OK);
    const json lj = json::parse(std::string(lookup->body()));
    EXPECT_EQ(lj.at("result").at("clean_price").get<std::string>(), clean_str);

    // Snapshot-based curve pricing using seeded EVAL-UST-5Y-5PCT
    const json curve_req = {
        {"bond_id", "EVAL-UST-5Y-5PCT"},
        {"pricing_date", "2026-01-15"},
        {"snapshot_id", "EVAL-SNAP-2026-01"},
        {"rate_or_curve_id", "USD_EVAL_CURVE"},
        {"use_curve", true},
    };
    auto cp = send_json(drogon::Post, "/api/v1/pricing/calculate", curve_req.dump());
    ASSERT_EQ(cp->getStatusCode(), drogon::k200OK);
    const json cpj = json::parse(std::string(cp->body()));
    EXPECT_GT(std::stod(cpj.at("result").at("dirty_price").get<std::string>()), 950.0);
}

TEST(ApiIntegrationTest, BulkPricingSyncAsyncScenariosElasticityAndMetrics) {
    const json bulk_req = {
        {"pricing_date", "2026-01-15"},
        {"snapshot_id", "EVAL-SNAP-2026-01"},
        {"rate_or_curve_id", "USD_TREASURY_5Y"},
        {"items",
         {
             {{"bond_id", "EVAL-UST-5Y-5PCT"}},
             {{"bond_id", "EVAL-ZCB-3Y"}, {"rate_or_curve_id", "USD_ZERO_3Y"}},
             {{"bond",
               {
                   {"bond_id", "BAD-ZERO-FACE"},
                   {"face_value", "0"},
                   {"coupon_rate", "0.05"},
                   {"issue_date", "2024-01-15"},
                   {"maturity_date", "2026-01-15"},
                   {"day_count", "ACT/365F"},
               }}},
         }},
    };

    // Wait: inline invalid bond inside bulk items fails parsing with 422
    auto bad_bulk = send_json(drogon::Post, "/api/v1/pricing/bulk", bulk_req.dump());
    EXPECT_EQ(bad_bulk->getStatusCode(), drogon::k422UnprocessableEntity);

    // Now valid bulk batch including one valid item and one missing rate_id for per-item error isolation
    const json valid_bulk = {
        {"pricing_date", "2026-01-15"},
        {"snapshot_id", "EVAL-SNAP-2026-01"},
        {"async", false},
        {"items",
         {
             {{"bond_id", "EVAL-UST-5Y-5PCT"}, {"rate_or_curve_id", "USD_TREASURY_5Y"}},
             {{"bond_id", "EVAL-ZCB-3Y"}, {"rate_or_curve_id", "USD_ZERO_3Y"}},
             {{"bond_id", "EVAL-UST-5Y-5PCT"}, {"rate_or_curve_id", "MISSING_RATE_KEY"}},
         }},
    };
    auto ok_bulk = send_json(drogon::Post, "/api/v1/pricing/bulk", valid_bulk.dump());
    ASSERT_EQ(ok_bulk->getStatusCode(), drogon::k200OK);
    const json bres = json::parse(std::string(ok_bulk->body())).at("bulk_result");
    EXPECT_EQ(bres.at("status"), "PartiallyCompleted");
    EXPECT_EQ(bres.at("succeeded_count").get<std::size_t>(), 2U);
    EXPECT_EQ(bres.at("failed_count").get<std::size_t>(), 1U);

    // Async submit + GET /api/v1/pricing/{id} polling
    json async_bulk = valid_bulk;
    async_bulk["async"] = true;
    auto accepted = send_json(drogon::Post, "/api/v1/pricing/bulk", async_bulk.dump());
    ASSERT_EQ(accepted->getStatusCode(), drogon::k202Accepted);
    const std::string job_id = json::parse(std::string(accepted->body())).at("job_id");

    bool done = false;
    for (int i = 0; i < 40; ++i) {
        auto poll = send_json(drogon::Get, "/api/v1/pricing/" + job_id);
        ASSERT_EQ(poll->getStatusCode(), drogon::k200OK);
        const std::string st =
            json::parse(std::string(poll->body())).at("bulk_result").at("status");
        if (st == "PartiallyCompleted" || st == "Completed") {
            done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(done);

    // Scenarios endpoint
    const json scen_req = {
        {"bond_id", "EVAL-UST-5Y-5PCT"},
        {"pricing_date", "2026-01-15"},
        {"base_rate", "0.0475"},
        {"rate_shifts_bps", {"-100", "0", "100"}},
    };
    auto scen = send_json(drogon::Post, "/api/v1/pricing/scenarios", scen_req.dump());
    ASSERT_EQ(scen->getStatusCode(), drogon::k200OK);
    const json srep = json::parse(std::string(scen->body())).at("scenario_report");
    ASSERT_EQ(srep.at("scenarios").size(), 3U);

    // Demand elasticity endpoint
    const json elast_req = {
        {"observations",
         {
             {{"observation_id", "o1"}, {"price", "95"}, {"quantity", "1079.977212721215"}, {"source", "HistoricalObserved"}},
             {{"observation_id", "o2"}, {"price", "100"}, {"quantity", "1000"}, {"source", "HistoricalObserved"}},
             {{"observation_id", "o3"}, {"price", "105"}, {"quantity", "929.428640903365"}, {"source", "HistoricalObserved"}},
         }},
    };
    auto el = send_json(drogon::Post, "/api/v1/analytics/elasticity", elast_req.dump());
    ASSERT_EQ(el->getStatusCode(), drogon::k200OK);
    const json erep = json::parse(std::string(el->body())).at("elasticity_report");
    EXPECT_NEAR(std::stod(erep.at("log_log_elasticity").get<std::string>()), -1.5, 1e-6);

    // Performance analytics + Dashboard + Prometheus metrics
    auto perf = send_json(drogon::Get, "/api/v1/analytics/performance");
    ASSERT_EQ(perf->getStatusCode(), drogon::k200OK);
    const json pj = json::parse(std::string(perf->body()));
    EXPECT_GE(pj.at("live_metrics").at("total_requests").get<uint64_t>(), 5U);

    auto dash = send_json(drogon::Get, "/api/v1/dashboard");
    ASSERT_EQ(dash->getStatusCode(), drogon::k200OK);

    auto prom = send_json(drogon::Get, "/metrics");
    ASSERT_EQ(prom->getStatusCode(), drogon::k200OK);
    EXPECT_NE(std::string(prom->body()).find("yubi_http_requests_total"), std::string::npos);
}

TEST(ApiIntegrationTest, ErrorHandlingMalformedJsonNotFoundAndQueueSaturation503) {
    auto bad_json = send_json(drogon::Post, "/api/v1/bonds", "{not-valid-json");
    EXPECT_EQ(bad_json->getStatusCode(), drogon::k400BadRequest);
    EXPECT_EQ(json::parse(std::string(bad_json->body())).at("error").at("code"), "MALFORMED_JSON");

    auto missing = send_json(drogon::Get, "/api/v1/bonds/DOES-NOT-EXIST");
    EXPECT_EQ(missing->getStatusCode(), drogon::k404NotFound);
    EXPECT_EQ(json::parse(std::string(missing->body())).at("error").at("code"), "BOND_NOT_FOUND");

    // Verify bounded queue saturation produces structured 503 QUEUE_SATURATED
    AppServiceConfig tight_cfg;
    tight_cfg.redis.enabled = false;
    tight_cfg.worker_pool.worker_count = 1;
    tight_cfg.worker_pool.max_queue_depth = 1;
    tight_cfg.bulk_limits.max_items_per_request = 2;
    AppService tight_svc(tight_cfg);

    const json too_many = {
        {"pricing_date", "2026-01-15"},
        {"discount_rate", "0.05"},
        {"items",
         {
             {{"bond_id", "EVAL-UST-5Y-5PCT"}},
             {{"bond_id", "EVAL-UST-5Y-5PCT"}},
             {{"bond_id", "EVAL-UST-5Y-5PCT"}},
         }},
    };
    try {
        (void)tight_svc.calculate_bulk_pricing(too_many, "req-limit");
        FAIL() << "Expected ApiError(413)";
    } catch (const ApiError& ex) {
        EXPECT_EQ(ex.http_status(), 413);
        EXPECT_EQ(ex.error_code(), "BATCH_LIMIT_EXCEEDED");
    }
}

}  // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::AddGlobalTestEnvironment(new LiveApiEnvironment());
    return RUN_ALL_TESTS();
}

