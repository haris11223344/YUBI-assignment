import { useEffect, useState } from "react";
import { fetchDashboard, formatDecimal } from "../api/client";
import type { DashboardSummaryResponse } from "../types/api";
import type { PageKey } from "../components/NavSidebar";

interface Props {
  onNavigate: (page: PageKey, bondId?: string) => void;
}

export function DashboardPage({ onNavigate }: Props) {
  const [data, setData] = useState<DashboardSummaryResponse | null>(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<string | null>(null);

  const load = async () => {
    setLoading(true);
    setError(null);
    try {
      const resp = await fetchDashboard();
      setData(resp);
    } catch (e) {
      setError(e instanceof Error ? e.message : "Failed to load dashboard summary");
    } finally {
      setLoading(false);
    }
  };

  useEffect(() => {
    void load();
  }, []);

  if (loading && !data) {
    return (
      <div className="p-8 text-sm text-slate-500">Loading engine summary...</div>
    );
  }

  return (
    <div className="space-y-6">
      <div className="flex items-center justify-between">
        <div>
          <h2 className="text-xl font-bold text-slate-900">Portfolio & Engine Overview</h2>
          <p className="text-sm text-slate-500 mt-0.5">
            Live backend metrics, market-data snapshots, and recent valuation ledger activity
          </p>
        </div>
        <div className="flex gap-2">
          <button
            type="button"
            onClick={() => void load()}
            className="px-3 py-1.5 text-sm font-medium bg-white border border-slate-300 rounded-lg hover:bg-slate-50"
          >
            Refresh
          </button>
          <button
            type="button"
            onClick={() => onNavigate("bond-pricing")}
            className="px-3 py-1.5 text-sm font-medium bg-sky-600 text-white rounded-lg hover:bg-sky-700"
          >
            New Valuation
          </button>
        </div>
      </div>

      {error && (
        <div className="p-4 rounded-lg bg-rose-50 border border-rose-200 text-rose-800 text-sm">
          {error}
        </div>
      )}

      {data && (
        <>
          <div className="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-4 gap-4">
            <div className="bg-white p-4 rounded-xl border border-slate-200 shadow-sm">
              <div className="text-xs font-medium text-slate-500 uppercase">
                Registered Bonds
              </div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {data.kpis.total_bonds}
              </div>
              <div className="text-xs text-slate-400 mt-1">
                Active instruments in registry
              </div>
            </div>

            <div className="bg-white p-4 rounded-xl border border-slate-200 shadow-sm">
              <div className="text-xs font-medium text-slate-500 uppercase">
                Pricing Executions
              </div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {data.kpis.total_pricing_requests}
              </div>
              <div className="text-xs text-emerald-600 mt-1 tabular-nums">
                {data.kpis.succeeded_pricing_items} ok ·{" "}
                <span className="text-rose-600">
                  {data.kpis.failed_pricing_items} failed
                </span>
              </div>
            </div>

            <div className="bg-white p-4 rounded-xl border border-slate-200 shadow-sm">
              <div className="text-xs font-medium text-slate-500 uppercase">
                Avg Request Latency
              </div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {data.kpis.avg_latency_ms.toFixed(3)} ms
              </div>
              <div className="text-xs text-slate-400 mt-1 tabular-nums">
                Throughput: {data.kpis.throughput_rps.toFixed(2)} req/s
              </div>
            </div>

            <div className="bg-white p-4 rounded-xl border border-slate-200 shadow-sm">
              <div className="text-xs font-medium text-slate-500 uppercase">
                Cache Hit Ratio
              </div>
              <div className="text-2xl font-bold text-slate-900 mt-1 tabular-nums">
                {(data.kpis.cache_hit_ratio * 100).toFixed(1)}%
              </div>
              <div className="text-xs text-slate-400 mt-1">
                Redis look-aside pricing cache
              </div>
            </div>
          </div>

          <div className="grid grid-cols-1 lg:grid-cols-2 gap-6">
            <div className="bg-white rounded-xl border border-slate-200 shadow-sm overflow-hidden">
              <div className="px-5 py-3.5 border-b border-slate-200 flex items-center justify-between">
                <h3 className="text-sm font-semibold text-slate-900">
                  Market Data Snapshots & Rates
                </h3>
                <span className="text-xs text-slate-400">
                  {data.snapshots.length} loaded
                </span>
              </div>
              <div className="p-5 space-y-4">
                {data.snapshots.length === 0 ? (
                  <p className="text-sm text-slate-500">
                    No market data snapshots loaded.
                  </p>
                ) : (
                  data.snapshots.map((snap) => (
                    <div
                      key={snap.snapshot_id}
                      className="border border-slate-200 rounded-lg p-3.5 space-y-3"
                    >
                      <div className="flex items-center justify-between text-xs">
                        <div>
                          <span className="font-mono font-semibold text-slate-900">
                            {snap.snapshot_id}
                          </span>
                          <span className="ml-2 px-2 py-0.5 rounded bg-slate-100 text-slate-600">
                            v{snap.version}
                          </span>
                        </div>
                        <span className="text-slate-500">{snap.source}</span>
                      </div>

                      <div className="grid grid-cols-3 gap-2 text-xs">
                        {snap.rates.map((r) => (
                          <div
                            key={r.rate_id}
                            className="bg-slate-50 rounded p-2 border border-slate-100"
                          >
                            <div className="text-slate-500 truncate font-mono text-[11px]">
                              {r.rate_id}
                            </div>
                            <div className="font-mono font-semibold text-slate-900 mt-0.5 tabular-nums">
                              {(Number(r.rate) * 100).toFixed(3)}%
                            </div>
                          </div>
                        ))}
                      </div>

                      {snap.yield_curves.map((c) => (
                        <div key={c.curve_id} className="text-xs text-slate-600">
                          <span className="font-mono font-medium text-slate-800">
                            Curve {c.curve_id}
                          </span>{" "}
                          ({c.interpolation}, {c.compounding}) — {c.points.length} tenors
                        </div>
                      ))}
                    </div>
                  ))
                )}
              </div>
            </div>

            <div className="bg-white rounded-xl border border-slate-200 shadow-sm overflow-hidden">
              <div className="px-5 py-3.5 border-b border-slate-200 flex items-center justify-between">
                <h3 className="text-sm font-semibold text-slate-900">
                  Recent Pricing Activity
                </h3>
                <span className="text-xs text-slate-400">Latest 15 requests</span>
              </div>
              <div className="overflow-x-auto">
                <table className="w-full text-xs text-left">
                  <thead className="bg-slate-50 text-slate-500 uppercase">
                    <tr>
                      <th className="px-4 py-2.5">Request ID</th>
                      <th className="px-4 py-2.5">Type</th>
                      <th className="px-4 py-2.5">Status</th>
                      <th className="px-4 py-2.5 text-right">Clean Price</th>
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-slate-100">
                    {data.recent_activity.length === 0 ? (
                      <tr>
                        <td colSpan={4} className="px-4 py-6 text-center text-slate-400">
                          Run single or bulk bond pricing to populate ledger activity.
                        </td>
                      </tr>
                    ) : (
                      data.recent_activity.map((item) => (
                        <tr key={item.request_id} className="hover:bg-slate-50">
                          <td className="px-4 py-2.5 font-mono text-slate-700">
                            {item.request_id}
                          </td>
                          <td className="px-4 py-2.5">{item.request_type}</td>
                          <td className="px-4 py-2.5">
                            <span className="px-2 py-0.5 rounded-full bg-emerald-50 text-emerald-700 font-medium">
                              {item.status}
                            </span>
                          </td>
                          <td className="px-4 py-2.5 text-right font-mono tabular-nums">
                            {item.clean_price
                              ? formatDecimal(item.clean_price, 4)
                              : `${item.succeeded_items}/${item.total_items} items`}
                          </td>
                        </tr>
                      ))
                    )}
                  </tbody>
                </table>
              </div>
            </div>
          </div>
        </>
      )}
    </div>
  );
}

