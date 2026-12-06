import { useEffect, useState } from "react";
import {
  Bar,
  BarChart,
  CartesianGrid,
  Legend,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis,
} from "recharts";
import { fetchPerformance, fetchPrometheusText } from "../api/client";
import type { PerformanceAnalyticsResponse } from "../types/api";

export function PerformancePage() {
  const [perf, setPerf] = useState<PerformanceAnalyticsResponse | null>(null);
  const [promText, setPromText] = useState<string>("");
  const [showProm, setShowProm] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const load = async () => {
    setError(null);
    try {
      const [p, rawProm] = await Promise.all([fetchPerformance(), fetchPrometheusText()]);
      setPerf(p);
      setPromText(rawProm);
    } catch (e) {
      setError(e instanceof Error ? e.message : "Failed to load performance analytics");
    }
  };

  useEffect(() => {
    void load();
  }, []);

  const lm = perf?.live_metrics;
  const percentileData = lm
    ? [
        { metric: "Avg", ms: Number(lm.avg_latency_ms.toFixed(4)) },
        { metric: "P50", ms: Number(lm.p50_latency_ms.toFixed(4)) },
        { metric: "P95", ms: Number(lm.p95_latency_ms.toFixed(4)) },
        { metric: "P99", ms: Number(lm.p99_latency_ms.toFixed(4)) },
      ]
    : [];

  return (
    <div className="space-y-6">
      <div className="flex items-center justify-between">
        <div>
          <h2 className="text-xl font-bold text-slate-900">
            Performance &amp; Telemetry Analytics
          </h2>
          <p className="text-sm text-slate-500 mt-0.5">
            Empirical throughput (RPS), latency quantiles, error rate, Redis cache hit ratio, and recorded benchmark runs
          </p>
        </div>

        <button
          type="button"
          onClick={() => void load()}
          className="px-3 py-1.5 text-sm font-medium bg-white border border-slate-300 rounded-lg hover:bg-slate-50"
        >
          Refresh Telemetry
        </button>
      </div>

      {error && (
        <div className="p-4 rounded-lg bg-rose-50 border border-rose-200 text-rose-800 text-sm">
          {error}
        </div>
      )}

      {lm && (
        <>
          <div className="grid grid-cols-2 lg:grid-cols-4 gap-4">
            <div className="bg-white p-4 rounded-xl border border-slate-200">
              <div className="text-xs text-slate-500 uppercase">Throughput</div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {lm.throughput_rps.toFixed(2)} RPS
              </div>
              <div className="text-xs text-slate-400 mt-1">
                {lm.total_requests} total requests
              </div>
            </div>
            <div className="bg-white p-4 rounded-xl border border-slate-200">
              <div className="text-xs text-slate-500 uppercase">P95 / P99 Latency</div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums font-mono">
                {lm.p95_latency_ms.toFixed(2)} / {lm.p99_latency_ms.toFixed(2)} ms
              </div>
              <div className="text-xs text-slate-400 mt-1">
                P50: {lm.p50_latency_ms.toFixed(2)} ms
              </div>
            </div>
            <div className="bg-white p-4 rounded-xl border border-slate-200">
              <div className="text-xs text-slate-500 uppercase">Error Rate / 503</div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {(lm.error_rate * 100).toFixed(2)}%
              </div>
              <div className="text-xs text-slate-400 mt-1">
                4xx: {lm.total_errors_4xx} · 5xx: {lm.total_errors_5xx} · Rejects:{" "}
                {lm.queue_rejections}
              </div>
            </div>
            <div className="bg-white p-4 rounded-xl border border-slate-200">
              <div className="text-xs text-slate-500 uppercase">Cache &amp; Pool</div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {(lm.cache_hit_ratio * 100).toFixed(1)}% hit
              </div>
              <div className="text-xs text-slate-400 mt-1">
                Workers: {lm.worker_completed} done · {lm.worker_queued_tasks} queued
              </div>
            </div>
          </div>

          <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5">
            <h3 className="text-sm font-semibold text-slate-900 mb-4">
              Live Request Latency Distribution (ms)
            </h3>
            <div className="h-64">
              <ResponsiveContainer width="100%" height="100%">
                <BarChart data={percentileData}>
                  <CartesianGrid strokeDasharray="3 3" stroke="#e2e8f0" />
                  <XAxis dataKey="metric" />
                  <YAxis />
                  <Tooltip />
                  <Legend />
                  <Bar dataKey="ms" name="Latency (ms)" fill="#0284c7" radius={[4, 4, 0, 0]} />
                </BarChart>
              </ResponsiveContainer>
            </div>
          </div>
        </>
      )}

      <div className="bg-white rounded-xl border border-slate-200 shadow-sm overflow-hidden">
        <div className="px-5 py-3.5 border-b border-slate-200 flex items-center justify-between">
          <h3 className="text-sm font-semibold text-slate-900">
            Historical Benchmark Runs ({perf?.benchmark_runs.length ?? 0})
          </h3>
          <button
            type="button"
            onClick={() => setShowProm((s) => !s)}
            className="text-xs font-medium text-sky-700 hover:underline"
          >
            {showProm ? "Hide Prometheus /metrics" : "Inspect Raw Prometheus /metrics"}
          </button>
        </div>

        {showProm && (
          <pre className="p-4 bg-slate-950 text-emerald-300 text-[11px] font-mono overflow-x-auto border-b border-slate-800">
            {promText}
          </pre>
        )}

        <div className="overflow-x-auto">
          <table className="w-full text-xs text-left">
            <thead className="bg-slate-50 text-slate-500 uppercase">
              <tr>
                <th className="px-4 py-2.5">Run ID</th>
                <th className="px-4 py-2.5">Suite / Mode</th>
                <th className="px-4 py-2.5 text-right">Dataset</th>
                <th className="px-4 py-2.5 text-right">Concurrency</th>
                <th className="px-4 py-2.5 text-right">RPS</th>
                <th className="px-4 py-2.5 text-right">P95 (ms)</th>
                <th className="px-4 py-2.5 text-right">Cache Hit</th>
              </tr>
            </thead>
            <tbody className="divide-y divide-slate-100 font-mono">
              {!perf || perf.benchmark_runs.length === 0 ? (
                <tr>
                  <td colSpan={7} className="px-4 py-6 text-center font-sans text-slate-400">
                    No persisted benchmark runs yet. Run the benchmark harness to record comparison telemetry in PostgreSQL.
                  </td>
                </tr>
              ) : (
                perf.benchmark_runs.map((b) => (
                  <tr key={b.run_id} className="hover:bg-slate-50">
                    <td className="px-4 py-2.5">{b.run_id}</td>
                    <td className="px-4 py-2.5 font-sans">
                      {b.suite_name} ({b.mode})
                    </td>
                    <td className="px-4 py-2.5 text-right">{b.dataset_size}</td>
                    <td className="px-4 py-2.5 text-right">{b.concurrency_level}</td>
                    <td className="px-4 py-2.5 text-right font-semibold text-sky-700">
                      {b.throughput_rps.toFixed(1)}
                    </td>
                    <td className="px-4 py-2.5 text-right">{b.p95_latency_ms.toFixed(2)}</td>
                    <td className="px-4 py-2.5 text-right">
                      {(b.cache_hit_ratio * 100).toFixed(1)}%
                    </td>
                  </tr>
                ))
              )}
            </tbody>
          </table>
        </div>
      </div>
    </div>
  );
}

