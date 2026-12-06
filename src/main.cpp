#include <drogon/drogon.h>

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include "api/app_service.hpp"
#include "api/http_server.hpp"

namespace {

std::string env_or(const char* name, const std::string& fallback) {
    const char* val = std::getenv(name);
    return (val != nullptr && *val != '\0') ? std::string(val) : fallback;
}

int env_int_or(const char* name, int fallback) {
    const char* val = std::getenv(name);
    if (val == nullptr || *val == '\0') {
        return fallback;
    }
    try {
        return std::stoi(val);
    } catch (...) {
        return fallback;
    }
}

bool env_bool_or(const char* name, bool fallback) {
    const char* val = std::getenv(name);
    if (val == nullptr || *val == '\0') {
        return fallback;
    }
    const std::string s(val);
    return (s == "1" || s == "true" || s == "TRUE" || s == "yes");
}

void signal_handler(int) {
    drogon::app().quit();
}

}  // namespace

int main() {
    yubi::api::AppServiceConfig app_cfg;
    app_cfg.pg_dsn = env_or("YUBI_PG_DSN", "");
    app_cfg.migrations_dir = env_or("YUBI_MIGRATIONS_DIR", "scripts/migrations");

    app_cfg.redis.host = env_or("YUBI_REDIS_HOST", "127.0.0.1");
    app_cfg.redis.port = env_int_or("YUBI_REDIS_PORT", 6379);
    app_cfg.redis.enabled = env_bool_or("YUBI_REDIS_ENABLED", false);

    const std::size_t hw_threads =
        std::max<std::size_t>(2, std::thread::hardware_concurrency());
    app_cfg.worker_pool.worker_count =
        static_cast<std::size_t>(env_int_or("YUBI_WORKER_THREADS", static_cast<int>(hw_threads)));
    app_cfg.worker_pool.max_queue_depth =
        static_cast<std::size_t>(env_int_or("YUBI_QUEUE_CAPACITY", 1024));
    app_cfg.bulk_limits.max_items_per_request =
        static_cast<std::size_t>(env_int_or("YUBI_MAX_BULK_ITEMS", 10000));

    yubi::api::HttpServerConfig http_cfg;
    http_cfg.listen_host = env_or("YUBI_HTTP_HOST", "0.0.0.0");
    http_cfg.listen_port = static_cast<uint16_t>(env_int_or("YUBI_HTTP_PORT", 8080));
    http_cfg.io_threads =
        static_cast<std::size_t>(env_int_or("YUBI_HTTP_THREADS", static_cast<int>(hw_threads)));

    yubi::api::AppService service(app_cfg);
    yubi::api::configure_drogon_server(service, http_cfg);

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    std::cout << "Yubi Bond Pricing Engine listening on http://" << http_cfg.listen_host << ":"
              << http_cfg.listen_port << " (mode="
              << (app_cfg.pg_dsn.empty() ? "standalone" : "postgresql")
              << ", redis=" << (app_cfg.redis.enabled ? "enabled" : "disabled") << ")\n"
              << std::flush;

    drogon::app().run();
    return 0;
}

