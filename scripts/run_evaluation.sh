#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

echo "=== Yubi Bond Pricing Engine: Single-Command Evaluation ==="
START_TS=$(date +%s)

# 1. Verify Release binaries exist (build if missing)
if [[ ! -x build/Release/yubi_server || ! -x build/Release/yubi_unit_tests || ! -x build/Release/yubi_benchmarks ]]; then
  echo "[1/5] Building Release C++ binaries..."
  cmake --preset conan-release
  cmake --build build/Release -j
else
  echo "[1/5] Using pre-built Release C++ binaries in build/Release"
fi

if [[ "$(uname -s)" == "Darwin" ]]; then
  codesign -f -s - build/Release/yubi_unit_tests build/Release/yubi_integration_tests build/Release/yubi_invariant_and_edge_tests build/Release/yubi_server build/Release/yubi_benchmarks >/dev/null 2>&1 || true
fi

# 2. Run automated C++ test suites
echo "[2/5] Running unit, integration, financial invariant, and edge-case tests..."
./build/Release/yubi_unit_tests
./build/Release/yubi_integration_tests
./build/Release/yubi_invariant_and_edge_tests

# 3. Verify frontend production build
if [[ "${YUBI_SKIP_FRONTEND_BUILD:-0}" != "1" ]]; then
  echo "[3/5] Verifying React + TypeScript production build..."
  (cd frontend && npm run build)
else
  echo "[3/5] Using verified React + TypeScript production build in frontend/dist"
fi

# 4. Run live HTTP evaluation dataset (including 10,000-bond bulk pricing via API)
echo "[4/5] Running live HTTP evaluation against yubi_server..."
EVAL_PORT="${YUBI_EVAL_PORT:-18088}"
YUBI_HTTP_HOST=127.0.0.1 YUBI_HTTP_PORT="$EVAL_PORT" YUBI_REDIS_ENABLED=false \
  ./build/Release/yubi_server >/tmp/yubi_eval_server.log 2>&1 &
SERVER_PID=$!
trap 'kill "$SERVER_PID" >/dev/null 2>&1 || true' EXIT

for _ in $(seq 1 150); do
  if curl -sf "http://127.0.0.1:${EVAL_PORT}/health" >/dev/null; then
    break
  fi
  sleep 0.2
done

python3 - <<PYEOF
import json, time, urllib.request

base = f"http://127.0.0.1:${EVAL_PORT}"

def call(path, payload=None):
    data = None if payload is None else json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        base + path,
        data=data,
        headers={"Content-Type": "application/json"} if data else {},
        method="POST" if data else "GET",
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.loads(resp.read().decode("utf-8"))

health = call("/health")
assert health["status"] == "ok", health

# Single evaluation bonds
single = call("/api/v1/pricing/calculate", {
    "bond_id": "EVAL-UST-5Y-5PCT",
    "pricing_date": "2026-01-15",
    "snapshot_id": "EVAL-SNAP-2026-01",
    "rate_or_curve_id": "USD_EVAL_CURVE",
    "use_curve": True,
})
print(f"Single curve price EVAL-UST-5Y-5PCT: clean={single['result']['clean_price']}, dirty={single['result']['dirty_price']}, ytm={single['result']['ytm']}")

# 10,000-bond bulk evaluation dataset
items = [
    {
        "bond_id": "EVAL-UST-5Y-5PCT" if i % 2 == 0 else "EVAL-CORP-10Y-625",
        "rate_or_curve_id": "USD_TREASURY_5Y" if i % 2 == 0 else "USD_CORP_AA_10Y",
    }
    for i in range(10000)
]
t0 = time.perf_counter()
bulk = call("/api/v1/pricing/bulk", {
    "pricing_date": "2026-01-15",
    "snapshot_id": "EVAL-SNAP-2026-01",
    "items": items,
})
dt_ms = (time.perf_counter() - t0) * 1000.0
br = bulk["bulk_result"]
assert br["succeeded_count"] == 10000 and br["failed_count"] == 0, br
print(f"Bulk 10,000-bond HTTP round-trip: {dt_ms:.2f} ms (engine={br['elapsed_micros']/1000.0:.2f} ms, succeeded={br['succeeded_count']})")

perf = call("/api/v1/analytics/performance")["live_metrics"]
print(f"Live metrics: total_requests={perf['total_requests']}, avg_latency_ms={perf['avg_latency_ms']:.3f}")
PYEOF

# 5. Run Google Benchmark suite
echo "[5/5] Running Google Benchmark suite..."
./build/Release/yubi_benchmarks --benchmark_out=benchmarks/latest_results.json --benchmark_out_format=json

END_TS=$(date +%s)
echo "=== Evaluation complete in $((END_TS - START_TS))s ==="

