export type BondType = "FixedRate" | "ZeroCoupon";
export type CouponFrequency = "Zero" | "Annual" | "Semiannual" | "Quarterly" | "Monthly";
export type DayCountConvention =
  | "ACT/ACT (ICMA)"
  | "ACT/ACT (ISDA)"
  | "ACT/360"
  | "ACT/365F"
  | "30/360";
export type BusinessDayConvention =
  | "Unadjusted"
  | "Following"
  | "ModifiedFollowing"
  | "Preceding"
  | "ModifiedPreceding";
export type CompoundingConvention =
  | "Annual"
  | "Semiannual"
  | "Quarterly"
  | "Monthly"
  | "Continuous"
  | "Simple";
export type StubConvention = "ShortFront" | "LongFront" | "ShortBack" | "LongBack";

export interface BondRecord {
  bond_id: string;
  bond_type: BondType;
  face_value: string;
  coupon_rate: string;
  redemption_value: string;
  issue_date: string;
  maturity_date: string;
  coupon_frequency: CouponFrequency;
  day_count: DayCountConvention;
  business_day_convention: BusinessDayConvention;
  compounding: CompoundingConvention;
  end_of_month: boolean;
  stub_convention: StubConvention;
  first_coupon_date?: string | null;
  penultimate_coupon_date?: string | null;
  currency: string;
  calendar_name: string;
  canonical_terms?: string;
}

export interface CashFlowPeriod {
  period_index: number;
  accrual_start: string;
  accrual_end: string;
  payment_date: string;
  is_irregular: boolean;
  is_back_stub: boolean;
  year_fraction: string;
  coupon_amount: string;
  principal_amount: string;
  total_amount: string;
  time_years?: string;
  discount_factor?: string;
  present_value?: string;
}

export interface BondPricingResult {
  bond_id: string;
  pricing_date: string;
  snapshot_id: string;
  snapshot_version: number;
  engine_version: string;
  clean_price: string;
  dirty_price: string;
  accrued_interest: string;
  ytm: string;
  total_future_cashflows: string;
  macaulay_duration: string;
  modified_duration: string;
  convexity: string;
  dv01: string;
  conventions_summary: string;
  cash_flows?: CashFlowPeriod[];
}

export interface PricingResponseEnvelope {
  request_id: string;
  idempotency_key: string;
  idempotent_replay: boolean;
  cache_hit: boolean;
  cache_key?: string;
  result: BondPricingResult;
}

export interface BulkItemError {
  index: number;
  bond_id: string;
  error_code: string;
  message: string;
}

export interface BulkJobResult {
  job_id: string;
  idempotency_key: string;
  status: string;
  total_items: number;
  succeeded_count: number;
  failed_count: number;
  elapsed_micros: number;
  succeeded: BondPricingResult[];
  failed: BulkItemError[];
}

export interface MarketRateQuote {
  rate_id: string;
  rate: string;
  source: string;
  as_of_timestamp: string;
}

export interface YieldCurve {
  curve_id: string;
  version: number;
  currency: string;
  compounding: CompoundingConvention;
  interpolation: string;
  extrapolation: string;
  points: { tenor_years: string; rate: string }[];
}

export interface MarketDataSnapshot {
  snapshot_id: string;
  version: number;
  source: string;
  as_of_timestamp: string;
  as_of_epoch_seconds: number;
  max_staleness_seconds: number;
  rates: MarketRateQuote[];
  yield_curves: YieldCurve[];
}

export interface ScenarioPoint {
  rate_shift_bps: string;
  applied_rate: string;
  clean_price: string;
  dirty_price: string;
  clean_price_delta: string;
  dirty_price_delta: string;
  macaulay_duration: string;
  modified_duration: string;
  convexity: string;
  dv01: string;
}

export interface ScenarioReport {
  bond_id: string;
  pricing_date: string;
  base_rate: string;
  base_clean_price: string;
  base_dirty_price: string;
  scenarios: ScenarioPoint[];
}

export interface ElasticityReport {
  source_type: "HistoricalObserved" | "Simulated";
  observation_count: number;
  log_log_elasticity: string;
  log_intercept: string;
  r_squared: string;
  arc_segments: {
    price_1: string;
    quantity_1: string;
    price_2: string;
    quantity_2: string;
    arc_elasticity: string;
  }[];
  methodology_note: string;
}

export interface PerformanceAnalyticsResponse {
  live_metrics: {
    uptime_seconds: number;
    total_requests: number;
    total_errors_4xx: number;
    total_errors_5xx: number;
    queue_rejections: number;
    throughput_rps: number;
    error_rate: number;
    avg_latency_ms: number;
    p50_latency_ms: number;
    p95_latency_ms: number;
    p99_latency_ms: number;
    cache_hits: number;
    cache_misses: number;
    cache_errors: number;
    cache_hit_ratio: number;
    redis_circuit_open: boolean;
    worker_queued_tasks: number;
    worker_active_workers: number;
    worker_completed: number;
    worker_failed: number;
  };
  benchmark_runs: {
    run_id: string;
    suite_name: string;
    mode: string;
    dataset_size: number;
    concurrency_level: number;
    throughput_rps: number;
    avg_latency_ms: number;
    p50_latency_ms: number;
    p95_latency_ms: number;
    p99_latency_ms: number;
    error_rate: number;
    cache_hit_ratio: number;
    recorded_at: string;
  }[];
}

export interface DashboardSummaryResponse {
  kpis: {
    total_bonds: number;
    total_pricing_requests: number;
    succeeded_pricing_items: number;
    failed_pricing_items: number;
    avg_latency_ms: number;
    throughput_rps: number;
    cache_hit_ratio: number;
  };
  recent_activity: {
    request_id: string;
    request_type: string;
    status: string;
    pricing_date?: string;
    bond_id?: string;
    clean_price?: string;
    dirty_price?: string;
    ytm?: string;
    total_items: number;
    succeeded_items: number;
    failed_items: number;
  }[];
  snapshots: MarketDataSnapshot[];
}

export interface HealthResponse {
  status: "ok" | "degraded";
  engine_version: string;
  postgres: { configured: boolean; reachable: boolean; mode: string };
  redis: { enabled: boolean; reachable: boolean; circuit_open: boolean; hit_ratio: number };
  worker_pool: {
    worker_count: number;
    max_queue_depth: number;
    queued_tasks: number;
    active_workers: number;
  };
}

