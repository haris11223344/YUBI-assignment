#pragma once

#include <cstdint>
#include <string>

#include "api/app_service.hpp"

namespace yubi::api {

struct HttpServerConfig {
    std::string listen_host{"0.0.0.0"};
    uint16_t listen_port{8080};
    std::size_t io_threads{4};
    bool enable_access_log{false};
};

/// Registers all Yubi Bond Pricing Engine REST routes, CORS policies, error envelopes,
/// and request telemetry onto Drogon's HttpAppFramework.
void configure_drogon_server(AppService& service, const HttpServerConfig& config);

}  // namespace yubi::api

