cmake_minimum_required(VERSION 3.24)
project(yubi_bond_pricing VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BUILD_TESTING "Build automated test suite" ON)
option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(ENABLE_SANITIZERS AND ENABLE_TSAN)
    message(FATAL_ERROR "ENABLE_SANITIZERS (ASan/UBSan) and ENABLE_TSAN cannot both be ON")
endif()

add_library(yubi_compiler_flags INTERFACE)
target_compile_features(yubi_compiler_flags INTERFACE cxx_std_20)
target_compile_options(yubi_compiler_flags INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wsign-conversion
)

if(ENABLE_SANITIZERS)
    target_compile_options(yubi_compiler_flags INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(yubi_compiler_flags INTERFACE -fsanitize=address,undefined)
endif()

if(ENABLE_TSAN)
    target_compile_options(yubi_compiler_flags INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(yubi_compiler_flags INTERFACE -fsanitize=thread)
endif()

# Module 1: Core Financial Decimal Types (independent of HTTP, DB, and Boost)
add_library(yubi_pricing_core STATIC
    src/pricing/decimal.cpp
    src/pricing/decimal_math.cpp
)
target_include_directories(yubi_pricing_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_pricing_core PUBLIC yubi_compiler_flags)

# Module 1 & 2: Date, Calendar, and Day Count Engine
add_library(yubi_day_count STATIC
    src/day_count/date.cpp
    src/day_count/day_count.cpp
    src/day_count/calendar.cpp
)
target_include_directories(yubi_day_count PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_day_count
    PUBLIC
        yubi_pricing_core
        yubi_compiler_flags
)

# Module 2: Bond Instrument & Cash-Flow Generation Engine
add_library(yubi_cashflow STATIC
    src/pricing/bond_instrument.cpp
    src/cashflow/cashflow.cpp
)
target_include_directories(yubi_cashflow PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_cashflow
    PUBLIC
        yubi_day_count
        yubi_pricing_core
        yubi_compiler_flags
)

# Module 3: Market Data, Pricing Engine, Risk Analytics, and Reference Validator
add_library(yubi_market_data STATIC
    src/market_data/market_data.cpp
)
target_include_directories(yubi_market_data PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_market_data
    PUBLIC
        yubi_cashflow
        yubi_pricing_core
        yubi_compiler_flags
)

add_library(yubi_pricing_engine STATIC
    src/pricing/bond_pricer.cpp
)
target_include_directories(yubi_pricing_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_pricing_engine
    PUBLIC
        yubi_market_data
        yubi_cashflow
        yubi_day_count
        yubi_pricing_core
        yubi_compiler_flags
)

add_library(yubi_risk STATIC
    src/risk/risk_analytics.cpp
)
target_include_directories(yubi_risk PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_risk
    PUBLIC
        yubi_pricing_engine
        yubi_compiler_flags
)

add_library(yubi_reference_validator STATIC
    src/pricing/reference_validator.cpp
)
target_include_directories(yubi_reference_validator PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_reference_validator
    PUBLIC
        yubi_pricing_engine
        yubi_compiler_flags
    PRIVATE
        boost::boost
)

# Module 4: Bounded Concurrency, Backpressure & Bulk Coordinator
find_package(Threads REQUIRED)
add_library(yubi_concurrency STATIC
    src/concurrency/worker_pool.cpp
    src/concurrency/bulk_pricing.cpp
)
target_include_directories(yubi_concurrency PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_concurrency
    PUBLIC
        yubi_pricing_engine
        yubi_market_data
        yubi_cashflow
        yubi_day_count
        yubi_pricing_core
        Threads::Threads
        yubi_compiler_flags
)

# Module 5: PostgreSQL Persistence & Redis Look-Aside Cache
find_package(libpqxx REQUIRED)
find_package(hiredis REQUIRED)
find_package(nlohmann_json REQUIRED)

add_library(yubi_database STATIC
    src/database/pg_repository.cpp
    src/database/redis_cache.cpp
)
target_include_directories(yubi_database PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_database
    PUBLIC
        yubi_concurrency
        yubi_pricing_engine
        yubi_market_data
        yubi_cashflow
        yubi_day_count
        yubi_pricing_core
        libpqxx::pqxx
        hiredis::hiredis
        nlohmann_json::nlohmann_json
        yubi_compiler_flags
)

# Module 6: Drogon REST API Layer, Service Orchestration & Prometheus Metrics
find_package(Drogon REQUIRED)

add_library(yubi_api STATIC
    src/api/metrics_registry.cpp
    src/api/json_codecs.cpp
    src/api/app_service.cpp
    src/api/http_server.cpp
)
target_include_directories(yubi_api PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(yubi_api
    PUBLIC
        yubi_database
        yubi_concurrency
        yubi_risk
        yubi_pricing_engine
        yubi_market_data
        yubi_cashflow
        yubi_day_count
        yubi_pricing_core
        Drogon::Drogon
        nlohmann_json::nlohmann_json
        yubi_compiler_flags
)

add_executable(yubi_server
    src/main.cpp
)
target_link_libraries(yubi_server
    PRIVATE
        yubi_api
        Drogon::Drogon
        yubi_compiler_flags
)

if(BUILD_TESTING)
    enable_testing()
    find_package(GTest REQUIRED)
    find_package(Boost REQUIRED)

    add_executable(yubi_unit_tests
        tests/unit/test_decimal.cpp
        tests/unit/test_decimal_math.cpp
        tests/unit/test_date.cpp
        tests/unit/test_day_count.cpp
        tests/unit/test_calendar.cpp
        tests/unit/test_cashflow.cpp
        tests/unit/test_market_data.cpp
        tests/unit/test_bond_pricer.cpp
        tests/unit/test_risk_analytics.cpp
        tests/unit/test_concurrency.cpp
        tests/unit/test_database_and_cache.cpp
    )
    target_compile_definitions(yubi_unit_tests PRIVATE
        YUBI_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(yubi_unit_tests
        PRIVATE
            yubi_database
            yubi_concurrency
            yubi_reference_validator
            yubi_risk
            yubi_pricing_engine
            yubi_market_data
            yubi_cashflow
            yubi_day_count
            yubi_pricing_core
            GTest::gtest_main
            boost::boost
            yubi_compiler_flags
    )

    add_executable(yubi_integration_tests
        tests/integration/test_api.cpp
    )
    target_link_libraries(yubi_integration_tests
        PRIVATE
            yubi_api
            Drogon::Drogon
            GTest::gtest_main
            yubi_compiler_flags
    )

    add_executable(yubi_invariant_and_edge_tests
        tests/invariants/test_financial_invariants.cpp
        tests/edge_cases/test_edge_cases.cpp
    )
    target_link_libraries(yubi_invariant_and_edge_tests
        PRIVATE
            yubi_database
            yubi_concurrency
            yubi_reference_validator
            yubi_risk
            yubi_pricing_engine
            yubi_market_data
            yubi_cashflow
            yubi_day_count
            yubi_pricing_core
            GTest::gtest_main
            boost::boost
            yubi_compiler_flags
    )

    include(GoogleTest)
    gtest_discover_tests(yubi_unit_tests)
    gtest_discover_tests(yubi_integration_tests)
    gtest_discover_tests(yubi_invariant_and_edge_tests)
endif()

option(BUILD_BENCHMARKS "Build Google Benchmark performance suite" ON)
if(BUILD_BENCHMARKS)
    find_package(benchmark QUIET)
    if(benchmark_FOUND)
        add_executable(yubi_benchmarks
            benchmarks/pricing_benchmark.cpp
        )
        target_link_libraries(yubi_benchmarks
            PRIVATE
                yubi_database
                yubi_concurrency
                yubi_pricing_engine
                yubi_market_data
                yubi_cashflow
                yubi_day_count
                yubi_pricing_core
                benchmark::benchmark
                yubi_compiler_flags
        )
    endif()
endif()

