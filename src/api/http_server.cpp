#include "api/http_server.hpp"

#include <drogon/drogon.h>

#include <atomic>
#include <chrono>
#include <nlohmann/json.hpp>

#include "api/json_codecs.hpp"

namespace yubi::api {

namespace {

using json = nlohmann::json;

std::atomic<uint64_t> g_req_seq{0};

std::string resolve_request_id(const drogon::HttpRequestPtr& req) {
    const std::string incoming = req->getHeader("x-request-id");
    if (!incoming.empty()) {
        return incoming;
    }
    const uint64_t seq = g_req_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    const auto ts = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count();
    return "req-" + std::to_string(ts) + "-" + std::to_string(seq);
}

void attach_cors_and_headers(const drogon::HttpResponsePtr& resp,
                             const std::string& request_id) {
    resp->addHeader("Access-Control-Allow-Origin", "*");
    resp->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    resp->addHeader("Access-Control-Allow-Headers",
                    "Content-Type, X-Request-Id, Idempotency-Key, Authorization");
    if (!request_id.empty()) {
        resp->addHeader("X-Request-Id", request_id);
    }
}

drogon::HttpResponsePtr make_json_response(int status_code,
                                           const json& payload,
                                           const std::string& request_id,
                                           bool retry_after = false) {
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(static_cast<drogon::HttpStatusCode>(status_code));
    resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
    resp->setBody(payload.dump());
    attach_cors_and_headers(resp, request_id);
    if (retry_after) {
        resp->addHeader("Retry-After", "1");
    }
    return resp;
}

drogon::HttpResponsePtr make_text_response(int status_code,
                                           const std::string& body,
                                           const std::string& content_type,
                                           const std::string& request_id) {
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(static_cast<drogon::HttpStatusCode>(status_code));
    resp->setContentTypeString(content_type);
    resp->setBody(body);
    attach_cors_and_headers(resp, request_id);
    return resp;
}

json parse_json_body_or_throw(const drogon::HttpRequestPtr& req, std::size_t max_bytes) {
    const std::string_view raw = req->body();
    if (raw.size() > max_bytes) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE",
                       "Request body exceeds maximum allowed size of " +
                           std::to_string(max_bytes) + " bytes");
    }
    if (raw.empty()) {
        throw ApiError(400, "EMPTY_BODY", "Request body cannot be empty");
    }
    try {
        json parsed = json::parse(raw);
        if (parsed.is_object() &&
            (!parsed.contains("idempotency_key") || parsed["idempotency_key"].is_null())) {
            const std::string hdr_idem = req->getHeader("idempotency-key");
            if (!hdr_idem.empty()) {
                parsed["idempotency_key"] = hdr_idem;
            }
        }
        return parsed;
    } catch (const json::parse_error& ex) {
        throw ApiError(400, "MALFORMED_JSON", std::string("Invalid JSON syntax: ") + ex.what());
    }
}

template <typename Fn>
void handle_json_endpoint(AppService& service,
                          const std::string& route_label,
                          const drogon::HttpRequestPtr& req,
                          std::function<void(const drogon::HttpResponsePtr&)>& callback,
                          Fn&& fn) {
    const auto start = std::chrono::steady_clock::now();
    const std::string req_id = resolve_request_id(req);
    int status_code = 200;

    try {
        auto [code, payload] = fn(req_id);
        status_code = code;
        const auto elapsed_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start)
                .count());
        service.metrics().record_request(req->methodString(), route_label, status_code, elapsed_us);
        callback(make_json_response(status_code, payload, req_id, status_code == 503));
    } catch (const ApiError& ex) {
        status_code = ex.http_status();
        const auto elapsed_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start)
                .count());
        service.metrics().record_request(req->methodString(), route_label, status_code, elapsed_us);
        callback(make_json_response(
            status_code,
            make_error_envelope(req_id, ex.error_code(), ex.what(), ex.details()),
            req_id,
            status_code == 503));
    } catch (const std::exception& ex) {
        status_code = 500;
        const auto elapsed_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start)
                .count());
        service.metrics().record_request(req->methodString(), route_label, status_code, elapsed_us);
        callback(make_json_response(
            500,
            make_error_envelope(req_id, "INTERNAL_ERROR", ex.what()),
            req_id));
    }
}

}  // namespace

void configure_drogon_server(AppService& service, const HttpServerConfig& config) {
    auto& app = drogon::app();

    app.addListener(config.listen_host, config.listen_port);
    app.setThreadNum(config.io_threads);
    app.setClientMaxBodySize(service.max_body_bytes() + 1024U);
    app.setIdleConnectionTimeout(60);

    app.registerPreSendingAdvice(
        [](const drogon::HttpRequestPtr& req, const drogon::HttpResponsePtr& resp) {
            const std::string existing = resp->getHeader("x-request-id");
            attach_cors_and_headers(resp, existing.empty() ? req->getHeader("x-request-id")
                                                           : std::string{});
        });

    app.setCustomErrorHandler(
        [](drogon::HttpStatusCode code, const drogon::HttpRequestPtr& req) {
            const std::string req_id = resolve_request_id(req);
            const int c = static_cast<int>(code);
            return make_json_response(
                c,
                make_error_envelope(req_id,
                                    c == 404 ? "NOT_FOUND"
                                             : (c == 405 ? "METHOD_NOT_ALLOWED" : "HTTP_ERROR"),
                                    "Request could not be routed cleanly",
                                    json{{"path", req->path()}, {"status", c}}),
                req_id);
        });

    app.registerHandler(
        "/health",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/health", req, callback,
                [&service](const std::string&) -> std::pair<int, json> {
                    const json h = service.health_status();
                    const int code = (h.at("status") == "ok") ? 200 : 503;
                    return {code, h};
                });
        },
        {drogon::Get});

    app.registerHandler(
        "/metrics",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            const auto start = std::chrono::steady_clock::now();
            const std::string req_id = resolve_request_id(req);
            const std::string body = service.prometheus_metrics();
            const auto elapsed_us = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count());
            service.metrics().record_request("GET", "/metrics", 200, elapsed_us);
            callback(make_text_response(200, body, "text/plain; version=0.0.4; charset=utf-8",
                                        req_id));
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/dashboard",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/api/v1/dashboard", req, callback,
                [&service](const std::string&) -> std::pair<int, json> {
                    return {200, service.get_dashboard_summary()};
                });
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/bonds",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            if (req->method() == drogon::Post) {
                handle_json_endpoint(
                    service, "/api/v1/bonds", req, callback,
                    [&service, &req](const std::string&) -> std::pair<int, json> {
                        const json body = parse_json_body_or_throw(req, service.max_body_bytes());
                        return {201, service.create_bond(body)};
                    });
                return;
            }
            handle_json_endpoint(
                service, "/api/v1/bonds", req, callback,
                [&service, &req](const std::string&) -> std::pair<int, json> {
                    std::size_t limit = 100;
                    const std::string lim_str = req->getParameter("limit");
                    if (!lim_str.empty()) {
                        try {
                            const long parsed = std::stol(lim_str);
                            if (parsed > 0 && parsed <= 1000) {
                                limit = static_cast<std::size_t>(parsed);
                            }
                        } catch (...) {
                            throw ApiError(400, "INVALID_QUERY_PARAM", "Invalid limit parameter");
                        }
                    }
                    return {200, service.list_bonds(limit)};
                });
        },
        {drogon::Get, drogon::Post});

    app.registerHandler(
        "/api/v1/bonds/{1}",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                   const std::string& bond_id) {
            handle_json_endpoint(
                service, "/api/v1/bonds/{id}", req, callback,
                [&service, &bond_id](const std::string&) -> std::pair<int, json> {
                    return {200, service.get_bond(bond_id)};
                });
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/bonds/{1}/cashflows",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                   const std::string& bond_id) {
            handle_json_endpoint(
                service, "/api/v1/bonds/{id}/cashflows", req, callback,
                [&service, &bond_id](const std::string&) -> std::pair<int, json> {
                    return {200, service.get_bond_cashflows(bond_id)};
                });
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/market-data/snapshots",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            if (req->method() == drogon::Post) {
                handle_json_endpoint(
                    service, "/api/v1/market-data/snapshots", req, callback,
                    [&service, &req](const std::string&) -> std::pair<int, json> {
                        const json body = parse_json_body_or_throw(req, service.max_body_bytes());
                        return {201, service.create_snapshot(body)};
                    });
                return;
            }
            handle_json_endpoint(
                service, "/api/v1/market-data/snapshots", req, callback,
                [&service](const std::string&) -> std::pair<int, json> {
                    return {200, service.list_snapshots()};
                });
        },
        {drogon::Get, drogon::Post});

    app.registerHandler(
        "/api/v1/pricing/calculate",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/api/v1/pricing/calculate", req, callback,
                [&service, &req](const std::string& req_id) -> std::pair<int, json> {
                    const json body = parse_json_body_or_throw(req, service.max_body_bytes());
                    return {200, service.calculate_pricing(body, req_id)};
                });
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/pricing/bulk",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/api/v1/pricing/bulk", req, callback,
                [&service, &req](const std::string& req_id) -> std::pair<int, json> {
                    const json body = parse_json_body_or_throw(req, service.max_body_bytes());
                    return service.calculate_bulk_pricing(body, req_id);
                });
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/pricing/scenarios",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/api/v1/pricing/scenarios", req, callback,
                [&service, &req](const std::string&) -> std::pair<int, json> {
                    const json body = parse_json_body_or_throw(req, service.max_body_bytes());
                    return {200, service.compute_scenarios(body)};
                });
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/pricing/{1}",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                   const std::string& pricing_id) {
            handle_json_endpoint(
                service, "/api/v1/pricing/{id}", req, callback,
                [&service, &pricing_id](const std::string&) -> std::pair<int, json> {
                    return {200, service.get_pricing_by_id(pricing_id)};
                });
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/analytics/elasticity",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/api/v1/analytics/elasticity", req, callback,
                [&service, &req](const std::string&) -> std::pair<int, json> {
                    const json body = parse_json_body_or_throw(req, service.max_body_bytes());
                    return {200, service.estimate_elasticity(body)};
                });
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/analytics/performance",
        [&service](const drogon::HttpRequestPtr& req,
                   std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
            handle_json_endpoint(
                service, "/api/v1/analytics/performance", req, callback,
                [&service](const std::string&) -> std::pair<int, json> {
                    return {200, service.get_performance_analytics()};
                });
        },
        {drogon::Get});
}

}  // namespace yubi::api

