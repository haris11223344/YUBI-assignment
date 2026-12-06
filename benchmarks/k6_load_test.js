import http from "k6/http";
import { check, sleep } from "k6";
import { Rate, Trend } from "k6/metrics";

const BASE_URL = __ENV.YUBI_BASE_URL || "http://127.0.0.1:8080";
const pricingLatency = new Trend("yubi_pricing_latency_ms");
const errorRate = new Rate("yubi_unexpected_errors");

export const options = {
  scenarios: {
    ramping_load: {
      executor: "ramping-vus",
      startVUs: 0,
      stages: [
        { duration: "15s", target: 100 },
        { duration: "20s", target: 500 },
        { duration: "20s", target: 1000 },
        { duration: "25s", target: 5000 },
        { duration: "20s", target: 10000 },
        { duration: "15s", target: 0 },
      ],
      gracefulRampDown: "10s",
    },
    validation_and_backpressure_probe: {
      executor: "constant-vus",
      vus: 10,
      duration: "30s",
      exec: "failureScenario",
    },
  },
  thresholds: {
    http_req_duration: ["p(95)<250"],
    yubi_unexpected_errors: ["rate<0.01"],
  },
};

const singlePayload = JSON.stringify({
  bond_id: "EVAL-UST-5Y-5PCT",
  pricing_date: "2026-01-15",
  snapshot_id: "EVAL-SNAP-2026-01",
  rate_or_curve_id: "USD_EVAL_CURVE",
  use_curve: true,
});

const scenarioPayload = JSON.stringify({
  bond_id: "EVAL-UST-5Y-5PCT",
  pricing_date: "2026-01-15",
  base_rate: "0.0475",
  rate_shifts_bps: ["-100", "0", "100"],
});

export default function () {
  const headers = { "Content-Type": "application/json" };

  const res = http.post(`${BASE_URL}/api/v1/pricing/calculate`, singlePayload, { headers });
  pricingLatency.add(res.timings.duration);

  // Under 5k-10k VU saturation, bounded 503 with Retry-After is valid backpressure
  const expected = res.status === 200 || res.status === 503;
  errorRate.add(!expected);
  check(res, {
    "status is 200 or bounded 503": (r) => r.status === 200 || r.status === 503,
    "503 returns Retry-After": (r) => r.status !== 503 || Boolean(r.headers["Retry-After"]),
  });

  if (__ITER % 5 === 0) {
    const sRes = http.post(`${BASE_URL}/api/v1/pricing/scenarios`, scenarioPayload, { headers });
    check(sRes, { "scenarios 200 or 503": (r) => r.status === 200 || r.status === 503 });
  }

  sleep(0.05);
}

export function failureScenario() {
  const headers = { "Content-Type": "application/json" };

  // Malformed JSON -> 400
  const malformed = http.post(`${BASE_URL}/api/v1/bonds`, "{bad-json", { headers });
  check(malformed, { "malformed JSON returns 400": (r) => r.status === 400 });

  // Non-existent bond -> 404
  const notFound = http.get(`${BASE_URL}/api/v1/bonds/NON_EXISTENT_BOND_XYZ`);
  check(notFound, { "missing bond returns 404": (r) => r.status === 404 });

  // Missing market key -> 422
  const missingKey = http.post(
    `${BASE_URL}/api/v1/pricing/calculate`,
    JSON.stringify({
      bond_id: "EVAL-UST-5Y-5PCT",
      pricing_date: "2026-01-15",
      snapshot_id: "EVAL-SNAP-2026-01",
      rate_or_curve_id: "DOES_NOT_EXIST",
    }),
    { headers }
  );
  check(missingKey, { "missing rate returns 422": (r) => r.status === 422 });

  sleep(0.2);
}

