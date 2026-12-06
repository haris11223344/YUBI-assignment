import type {
  BondRecord,
  BulkJobResult,
  CashFlowPeriod,
  DashboardSummaryResponse,
  ElasticityReport,
  HealthResponse,
  MarketDataSnapshot,
  PerformanceAnalyticsResponse,
  PricingResponseEnvelope,
  ScenarioReport,
} from "../types/api";

const API_BASE = (import.meta.env.VITE_API_BASE_URL ?? "").replace(/\/$/, "");

export class ApiClientError extends Error {
  readonly status: number;
  readonly code: string;
  readonly requestId?: string;

  constructor(status: number, code: string, message: string, requestId?: string) {
    super(message);
    this.status = status;
    this.code = code;
    this.requestId = requestId;
  }
}

async function requestJson<T>(path: string, init?: RequestInit): Promise<T> {
  const resp = await fetch(`${API_BASE}${path}`, {
    ...init,
    headers: {
      "Content-Type": "application/json",
      ...(init?.headers ?? {}),
    },
  });

  const text = await resp.text();
  let data: unknown = {};
  if (text.length > 0) {
    try {
      data = JSON.parse(text);
    } catch {
      if (!resp.ok) {
        throw new ApiClientError(resp.status, "HTTP_ERROR", text);
      }
    }
  }

  if (!resp.ok) {
    const errObj = data as {
      request_id?: string;
      error?: { code?: string; message?: string };
    };
    throw new ApiClientError(
      resp.status,
      errObj?.error?.code ?? "HTTP_ERROR",
      errObj?.error?.message ?? `Request failed with HTTP ${resp.status}`,
      errObj?.request_id
    );
  }

  return data as T;
}

export async function fetchHealth(): Promise<HealthResponse> {
  return requestJson<HealthResponse>("/health");
}

export async function fetchDashboard(): Promise<DashboardSummaryResponse> {
  return requestJson<DashboardSummaryResponse>("/api/v1/dashboard");
}

export async function listBonds(): Promise<{ count: number; bonds: BondRecord[] }> {
  return requestJson<{ count: number; bonds: BondRecord[] }>("/api/v1/bonds");
}

export async function createBond(payload: Partial<BondRecord>): Promise<{
  bond: BondRecord;
  cash_flow_count: number;
  cash_flows: CashFlowPeriod[];
}> {
  return requestJson("/api/v1/bonds", {
    method: "POST",
    body: JSON.stringify(payload),
  });
}

export async function fetchBondCashFlows(bondId: string): Promise<{
  bond_id: string;
  currency: string;
  day_count: string;
  coupon_frequency: string;
  count: number;
  total_coupons: string;
  total_principal: string;
  cash_flows: CashFlowPeriod[];
}> {
  return requestJson(`/api/v1/bonds/${encodeURIComponent(bondId)}/cashflows`);
}

export async function listSnapshots(): Promise<{
  count: number;
  snapshots: MarketDataSnapshot[];
}> {
  return requestJson("/api/v1/market-data/snapshots");
}

export async function calculatePricing(
  payload: Record<string, unknown>
): Promise<PricingResponseEnvelope> {
  return requestJson<PricingResponseEnvelope>("/api/v1/pricing/calculate", {
    method: "POST",
    body: JSON.stringify(payload),
  });
}

export async function fetchPricingById(id: string): Promise<{
  request_id: string;
  request_type: string;
  cache_hit?: boolean;
  result?: PricingResponseEnvelope["result"];
  bulk_result?: BulkJobResult;
}> {
  return requestJson(`/api/v1/pricing/${encodeURIComponent(id)}`);
}

export async function calculateBulkPricing(payload: Record<string, unknown>): Promise<{
  request_id: string;
  job_id: string;
  status_url?: string;
  bulk_result: BulkJobResult;
}> {
  return requestJson("/api/v1/pricing/bulk", {
    method: "POST",
    body: JSON.stringify(payload),
  });
}

export async function computeScenarios(payload: Record<string, unknown>): Promise<{
  scenario_report: ScenarioReport;
}> {
  return requestJson("/api/v1/pricing/scenarios", {
    method: "POST",
    body: JSON.stringify(payload),
  });
}

export async function estimateElasticity(payload: Record<string, unknown>): Promise<{
  elasticity_report: ElasticityReport;
}> {
  return requestJson("/api/v1/analytics/elasticity", {
    method: "POST",
    body: JSON.stringify(payload),
  });
}

export async function fetchPerformance(): Promise<PerformanceAnalyticsResponse> {
  return requestJson<PerformanceAnalyticsResponse>("/api/v1/analytics/performance");
}

export async function fetchPrometheusText(): Promise<string> {
  const resp = await fetch(`${API_BASE}/metrics`);
  return resp.text();
}

export function formatDecimal(val: string | undefined | null, dp = 6): string {
  if (!val) return "-";
  const num = Number(val);
  if (!Number.isFinite(num)) return val;
  return num.toLocaleString("en-US", {
    minimumFractionDigits: Math.min(dp, 2),
    maximumFractionDigits: dp,
  });
}

