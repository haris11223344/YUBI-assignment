-- High-Precision Bond Pricing Engine: Initial PostgreSQL Schema
-- Covers all 9 authoritative domain, market-data, pricing, benchmark, and audit tables.

CREATE TABLE IF NOT EXISTS schema_migrations (
    version TEXT PRIMARY KEY,
    applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- 1. bonds
CREATE TABLE IF NOT EXISTS bonds (
    bond_id TEXT PRIMARY KEY,
    bond_type TEXT NOT NULL CHECK (bond_type IN ('FixedRate', 'ZeroCoupon')),
    face_value NUMERIC(28, 12) NOT NULL CHECK (face_value > 0),
    coupon_rate NUMERIC(28, 12) NOT NULL CHECK (coupon_rate >= 0),
    redemption_value NUMERIC(28, 12) NOT NULL CHECK (redemption_value > 0),
    issue_date DATE NOT NULL,
    maturity_date DATE NOT NULL,
    coupon_frequency TEXT NOT NULL CHECK (
        coupon_frequency IN ('Zero', 'Annual', 'Semiannual', 'Quarterly', 'Monthly')
    ),
    day_count TEXT NOT NULL CHECK (
        day_count IN ('ACT/ACT (ICMA)', 'ACT/ACT (ISDA)', 'ACT/360', 'ACT/365F', '30/360')
    ),
    business_day_convention TEXT NOT NULL CHECK (
        business_day_convention IN (
            'Unadjusted', 'Following', 'ModifiedFollowing', 'Preceding', 'ModifiedPreceding'
        )
    ),
    compounding TEXT NOT NULL CHECK (
        compounding IN ('Annual', 'Semiannual', 'Quarterly', 'Monthly', 'Continuous', 'Simple')
    ),
    end_of_month BOOLEAN NOT NULL DEFAULT FALSE,
    stub_convention TEXT NOT NULL DEFAULT 'ShortFront' CHECK (
        stub_convention IN ('ShortFront', 'LongFront', 'ShortBack', 'LongBack')
    ),
    first_coupon_date DATE NULL,
    penultimate_coupon_date DATE NULL,
    currency CHAR(3) NOT NULL CHECK (currency ~ '^[A-Z]{3}$'),
    calendar_name TEXT NOT NULL DEFAULT 'WEEKENDS_ONLY',
    canonical_terms_hash TEXT NOT NULL,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    CONSTRAINT chk_bond_dates CHECK (maturity_date > issue_date),
    CONSTRAINT chk_zero_coupon_terms CHECK (
        (bond_type = 'ZeroCoupon' AND coupon_frequency = 'Zero' AND coupon_rate = 0)
        OR (bond_type = 'FixedRate' AND coupon_frequency <> 'Zero')
    )
);

CREATE INDEX IF NOT EXISTS idx_bonds_currency_maturity ON bonds (currency, maturity_date);

-- 2. market_data_snapshots (immutable versioned snapshot headers)
CREATE TABLE IF NOT EXISTS market_data_snapshots (
    snapshot_id TEXT PRIMARY KEY,
    version BIGINT NOT NULL CHECK (version >= 1),
    source TEXT NOT NULL,
    as_of_timestamp TIMESTAMPTZ NOT NULL,
    max_staleness_seconds BIGINT NOT NULL CHECK (max_staleness_seconds >= 0),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    UNIQUE (snapshot_id, version)
);

-- 3. market_data (individual market-rate quotes scoped to an immutable snapshot)
CREATE TABLE IF NOT EXISTS market_data (
    quote_id BIGSERIAL PRIMARY KEY,
    snapshot_id TEXT NOT NULL REFERENCES market_data_snapshots(snapshot_id) ON DELETE RESTRICT,
    rate_id TEXT NOT NULL,
    rate_value NUMERIC(28, 12) NOT NULL,
    source TEXT NOT NULL,
    as_of_timestamp TIMESTAMPTZ NOT NULL,
    UNIQUE (snapshot_id, rate_id)
);

CREATE INDEX IF NOT EXISTS idx_market_data_snapshot ON market_data (snapshot_id, rate_id);

-- 4. yield_curves (versioned term-structure curves scoped to an immutable snapshot)
CREATE TABLE IF NOT EXISTS yield_curves (
    snapshot_id TEXT NOT NULL REFERENCES market_data_snapshots(snapshot_id) ON DELETE RESTRICT,
    curve_id TEXT NOT NULL,
    version BIGINT NOT NULL CHECK (version >= 1),
    currency CHAR(3) NOT NULL CHECK (currency ~ '^[A-Z]{3}$'),
    compounding TEXT NOT NULL CHECK (
        compounding IN ('Annual', 'Semiannual', 'Quarterly', 'Monthly', 'Continuous', 'Simple')
    ),
    interpolation TEXT NOT NULL CHECK (interpolation IN ('Linear', 'LogLinearDiscount')),
    extrapolation TEXT NOT NULL CHECK (extrapolation IN ('Reject', 'Flat')),
    points_json JSONB NOT NULL,
    PRIMARY KEY (snapshot_id, curve_id)
);

-- 5. pricing_requests (single, bulk, and scenario request ledger with durable idempotency)
CREATE TABLE IF NOT EXISTS pricing_requests (
    request_id TEXT PRIMARY KEY,
    idempotency_key TEXT UNIQUE NULL,
    request_type TEXT NOT NULL CHECK (request_type IN ('Single', 'Bulk', 'Scenario')),
    bond_id TEXT NULL REFERENCES bonds(bond_id) ON DELETE RESTRICT,
    snapshot_id TEXT NULL REFERENCES market_data_snapshots(snapshot_id) ON DELETE RESTRICT,
    pricing_date DATE NOT NULL,
    status TEXT NOT NULL CHECK (
        status IN ('Queued', 'Running', 'Completed', 'PartiallyCompleted', 'TimedOut', 'Failed')
    ),
    total_items INTEGER NOT NULL DEFAULT 1 CHECK (total_items >= 1),
    succeeded_items INTEGER NOT NULL DEFAULT 0 CHECK (succeeded_items >= 0),
    failed_items INTEGER NOT NULL DEFAULT 0 CHECK (failed_items >= 0),
    payload_json JSONB NOT NULL,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    completed_at TIMESTAMPTZ NULL
);

CREATE INDEX IF NOT EXISTS idx_pricing_requests_created ON pricing_requests (created_at DESC);
CREATE INDEX IF NOT EXISTS idx_pricing_requests_status ON pricing_requests (status);

-- 6. pricing_results (authoritative persisted valuations)
CREATE TABLE IF NOT EXISTS pricing_results (
    result_id BIGSERIAL PRIMARY KEY,
    request_id TEXT NOT NULL REFERENCES pricing_requests(request_id) ON DELETE CASCADE,
    bond_id TEXT NOT NULL REFERENCES bonds(bond_id) ON DELETE RESTRICT,
    snapshot_id TEXT NOT NULL,
    snapshot_version BIGINT NOT NULL CHECK (snapshot_version >= 1),
    engine_version TEXT NOT NULL,
    pricing_date DATE NOT NULL,
    clean_price NUMERIC(28, 12) NOT NULL,
    dirty_price NUMERIC(28, 12) NOT NULL,
    accrued_interest NUMERIC(28, 12) NOT NULL,
    ytm NUMERIC(28, 12) NOT NULL,
    total_future_cashflows NUMERIC(28, 12) NOT NULL,
    macaulay_duration NUMERIC(28, 12) NOT NULL,
    modified_duration NUMERIC(28, 12) NOT NULL,
    convexity NUMERIC(28, 12) NOT NULL,
    dv01 NUMERIC(28, 12) NOT NULL,
    conventions_summary TEXT NOT NULL,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_pricing_results_request ON pricing_results (request_id);
CREATE INDEX IF NOT EXISTS idx_pricing_results_bond_date
    ON pricing_results (bond_id, pricing_date DESC);

-- 7. cash_flows (persisted deterministic cash-flow schedules per bond)
CREATE TABLE IF NOT EXISTS cash_flows (
    cash_flow_id BIGSERIAL PRIMARY KEY,
    bond_id TEXT NOT NULL REFERENCES bonds(bond_id) ON DELETE CASCADE,
    period_index INTEGER NOT NULL CHECK (period_index >= 1),
    accrual_start DATE NOT NULL,
    accrual_end DATE NOT NULL,
    payment_date DATE NOT NULL,
    is_irregular BOOLEAN NOT NULL DEFAULT FALSE,
    year_fraction NUMERIC(28, 12) NOT NULL,
    coupon_amount NUMERIC(28, 12) NOT NULL,
    principal_amount NUMERIC(28, 12) NOT NULL,
    total_amount NUMERIC(28, 12) NOT NULL,
    UNIQUE (bond_id, period_index),
    CONSTRAINT chk_cf_dates CHECK (accrual_end > accrual_start)
);

CREATE INDEX IF NOT EXISTS idx_cash_flows_bond ON cash_flows (bond_id, period_index);

-- 8. benchmark_runs (empirical performance & load-test records)
CREATE TABLE IF NOT EXISTS benchmark_runs (
    run_id TEXT PRIMARY KEY,
    suite_name TEXT NOT NULL,
    mode TEXT NOT NULL,
    dataset_size INTEGER NOT NULL CHECK (dataset_size >= 1),
    concurrency_level INTEGER NOT NULL CHECK (concurrency_level >= 1),
    throughput_rps DOUBLE PRECISION NOT NULL CHECK (throughput_rps >= 0),
    avg_latency_ms DOUBLE PRECISION NOT NULL CHECK (avg_latency_ms >= 0),
    p50_latency_ms DOUBLE PRECISION NOT NULL CHECK (p50_latency_ms >= 0),
    p95_latency_ms DOUBLE PRECISION NOT NULL CHECK (p95_latency_ms >= 0),
    p99_latency_ms DOUBLE PRECISION NOT NULL CHECK (p99_latency_ms >= 0),
    error_rate DOUBLE PRECISION NOT NULL CHECK (error_rate >= 0 AND error_rate <= 1),
    cache_hit_ratio DOUBLE PRECISION NOT NULL DEFAULT 0.0 CHECK (
        cache_hit_ratio >= 0 AND cache_hit_ratio <= 1
    ),
    metadata_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    recorded_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_benchmark_runs_recorded ON benchmark_runs (recorded_at DESC);

-- 9. system_audit_logs (structured operational and pricing audit trail)
CREATE TABLE IF NOT EXISTS system_audit_logs (
    audit_id BIGSERIAL PRIMARY KEY,
    request_id TEXT NULL,
    event_type TEXT NOT NULL,
    severity TEXT NOT NULL CHECK (severity IN ('INFO', 'WARN', 'ERROR')),
    message TEXT NOT NULL,
    details_json JSONB NULL,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_audit_logs_created ON system_audit_logs (created_at DESC);
CREATE INDEX IF NOT EXISTS idx_audit_logs_request ON system_audit_logs (request_id);

