import { useEffect, useState } from "react";
import {
  CartesianGrid,
  Legend,
  Line,
  LineChart,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis,
} from "recharts";
import {
  ApiClientError,
  computeScenarios,
  estimateElasticity,
  formatDecimal,
  listBonds,
} from "../api/client";
import type { BondRecord, ElasticityReport, ScenarioReport } from "../types/api";

interface Props {
  initialBondId?: string;
}

export function SensitivityPage({ initialBondId }: Props) {
  const [bonds, setBonds] = useState<BondRecord[]>([]);
  const [bondId, setBondId] = useState(initialBondId ?? "EVAL-UST-5Y-5PCT");
  const [pricingDate, setPricingDate] = useState("2026-01-15");
  const [baseRate, setBaseRate] = useState("0.0475");
  const [shiftsText, setShiftsText] = useState("-200,-150,-100,-50,0,50,100,150,200");
  const [report, setReport] = useState<ScenarioReport | null>(null);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const [sourceType, setSourceType] = useState<"HistoricalObserved" | "Simulated">(
    "HistoricalObserved"
  );
  const [obsCsv, setObsCsv] = useState(
    "95,1079.977212721215\n100,1000\n105,929.428640903365\n110,866.784405"
  );
  const [elasticity, setElasticity] = useState<ElasticityReport | null>(null);
  const [elastError, setElastError] = useState<string | null>(null);

  useEffect(() => {
    void (async () => {
      try {
        const res = await listBonds();
        setBonds(res.bonds);
        if (!initialBondId && res.bonds.length > 0) {
          setBondId(res.bonds[0].bond_id);
        }
      } catch {
        // Handled on submit if backend offline
      }
    })();
  }, []);

  const runScenarios = async () => {
    setLoading(true);
    setError(null);
    try {
      const shifts = shiftsText
        .split(",")
        .map((s) => s.trim())
        .filter((s) => s.length > 0);
      const resp = await computeScenarios({
        bond_id: bondId,
        pricing_date: pricingDate,
        base_rate: baseRate.trim(),
        rate_shifts_bps: shifts,
      });
      setReport(resp.scenario_report);
    } catch (e) {
      if (e instanceof ApiClientError) {
        setError(`[${e.code}] ${e.message}`);
      } else {
        setError(e instanceof Error ? e.message : "Failed to compute scenarios");
      }
    } finally {
      setLoading(false);
    }
  };

  useEffect(() => {
    if (bondId) {
      void runScenarios();
    }
  }, [bondId]);

  const runElasticity = async () => {
    setElastError(null);
    try {
      const lines = obsCsv
        .split(/\r?\n/)
        .map((l) => l.trim())
        .filter((l) => l.length > 0);
      const observations = lines.map((line, i) => {
        const [price, quantity] = line.split(",").map((x) => x.trim());
        return {
          observation_id: `obs-${i + 1}`,
          price,
          quantity,
          source: sourceType,
        };
      });
      const resp = await estimateElasticity({ observations });
      setElasticity(resp.elasticity_report);
    } catch (e) {
      if (e instanceof ApiClientError) {
        setElastError(`[${e.code}] ${e.message}`);
      } else {
        setElastError(e instanceof Error ? e.message : "Failed to estimate elasticity");
      }
    }
  };

  const chartData =
    report?.scenarios.map((s) => ({
      shift_bps: Number(s.rate_shift_bps),
      rate_pct: `${(Number(s.applied_rate) * 100).toFixed(2)}%`,
      "Clean Price": Number(s.clean_price),
      "Dirty Price": Number(s.dirty_price),
    })) ?? [];

  return (
    <div className="space-y-6">
      <div>
        <h2 className="text-xl font-bold text-slate-900">
          Market Sensitivity & Convexity Analysis
        </h2>
        <p className="text-sm text-slate-500 mt-0.5">
          Parallel rate shock price-yield curve, DV01 / duration / convexity shifts, and demand elasticity estimator
        </p>
      </div>

      <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-4">
        <div className="grid grid-cols-1 md:grid-cols-5 gap-3 text-sm items-end">
          <div>
            <label className="block text-xs font-medium text-slate-600 mb-1">Bond ID</label>
            <select
              value={bondId}
              onChange={(e) => setBondId(e.target.value)}
              className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white font-mono"
            >
              {bonds.map((b) => (
                <option key={b.bond_id} value={b.bond_id}>
                  {b.bond_id}
                </option>
              ))}
            </select>
          </div>
          <div>
            <label className="block text-xs font-medium text-slate-600 mb-1">Pricing Date</label>
            <input
              type="date"
              value={pricingDate}
              onChange={(e) => setPricingDate(e.target.value)}
              className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs font-mono"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-slate-600 mb-1">Base Rate</label>
            <input
              type="text"
              value={baseRate}
              onChange={(e) => setBaseRate(e.target.value)}
              className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs font-mono"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-slate-600 mb-1">
              Shifts (bps, CSV)
            </label>
            <input
              type="text"
              value={shiftsText}
              onChange={(e) => setShiftsText(e.target.value)}
              className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs font-mono"
            />
          </div>
          <button
            type="button"
            disabled={loading}
            onClick={() => void runScenarios()}
            className="py-2 px-4 rounded-lg bg-sky-600 text-white text-sm font-semibold hover:bg-sky-700 disabled:opacity-50"
          >
            {loading ? "Computing..." : "Run Scenarios"}
          </button>
        </div>

        {error && (
          <div className="p-3 rounded-lg bg-rose-50 border border-rose-200 text-rose-800 text-sm">
            {error}
          </div>
        )}

        {report && (
          <>
            <div className="h-72 pt-2">
              <ResponsiveContainer width="100%" height="100%">
                <LineChart data={chartData}>
                  <CartesianGrid strokeDasharray="3 3" stroke="#e2e8f0" />
                  <XAxis dataKey="shift_bps" unit=" bps" tick={{ fontSize: 11 }} />
                  <YAxis domain={["auto", "auto"]} tick={{ fontSize: 11 }} />
                  <Tooltip />
                  <Legend />
                  <Line
                    type="monotone"
                    dataKey="Clean Price"
                    stroke="#0284c7"
                    strokeWidth={2.5}
                    dot={{ r: 3 }}
                  />
                  <Line
                    type="monotone"
                    dataKey="Dirty Price"
                    stroke="#0f766e"
                    strokeWidth={2}
                    strokeDasharray="4 2"
                    dot={{ r: 3 }}
                  />
                </LineChart>
              </ResponsiveContainer>
            </div>

            <div className="overflow-x-auto">
              <table className="w-full text-xs text-left">
                <thead className="bg-slate-50 text-slate-500 uppercase">
                  <tr>
                    <th className="px-3 py-2">Shift (bps)</th>
                    <th className="px-3 py-2 text-right">Applied Rate</th>
                    <th className="px-3 py-2 text-right">Clean Price</th>
                    <th className="px-3 py-2 text-right">Price Delta</th>
                    <th className="px-3 py-2 text-right">Mod Duration</th>
                    <th className="px-3 py-2 text-right">Convexity</th>
                    <th className="px-3 py-2 text-right">DV01</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-slate-100 font-mono">
                  {report.scenarios.map((s) => (
                    <tr key={s.rate_shift_bps} className="hover:bg-slate-50">
                      <td className="px-3 py-2 font-semibold">{s.rate_shift_bps}</td>
                      <td className="px-3 py-2 text-right tabular-nums">
                        {(Number(s.applied_rate) * 100).toFixed(3)}%
                      </td>
                      <td className="px-3 py-2 text-right tabular-nums font-semibold">
                        {formatDecimal(s.clean_price, 4)}
                      </td>
                      <td
                        className={`px-3 py-2 text-right tabular-nums ${
                          Number(s.clean_price_delta) >= 0 ? "text-emerald-700" : "text-rose-700"
                        }`}
                      >
                        {Number(s.clean_price_delta) >= 0 ? "+" : ""}
                        {formatDecimal(s.clean_price_delta, 4)}
                      </td>
                      <td className="px-3 py-2 text-right tabular-nums">
                        {formatDecimal(s.modified_duration, 4)}
                      </td>
                      <td className="px-3 py-2 text-right tabular-nums">
                        {formatDecimal(s.convexity, 4)}
                      </td>
                      <td className="px-3 py-2 text-right tabular-nums">
                        {formatDecimal(s.dv01, 6)}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </>
        )}
      </div>

      <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-4">
        <div className="flex flex-wrap items-center justify-between gap-2 border-b border-slate-100 pb-2">
          <div>
            <h3 className="text-sm font-semibold text-slate-900">
              Demand Elasticity Estimator (Log-Log OLS &amp; Midpoint Arc)
            </h3>
            <p className="text-xs text-slate-500">
              Strictly separates HistoricalObserved vs Simulated observation cohorts
            </p>
          </div>
          <div className="flex items-center gap-2">
            <select
              value={sourceType}
              onChange={(e) =>
                setSourceType(e.target.value as "HistoricalObserved" | "Simulated")
              }
              className="border border-slate-300 rounded-lg px-2.5 py-1.5 text-xs bg-white"
            >
              <option value="HistoricalObserved">HistoricalObserved</option>
              <option value="Simulated">Simulated</option>
            </select>
            <button
              type="button"
              onClick={() => void runElasticity()}
              className="px-3 py-1.5 rounded-lg bg-slate-900 text-white text-xs font-medium hover:bg-slate-800"
            >
              Estimate Elasticity
            </button>
          </div>
        </div>

        <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
          <div>
            <label className="block text-xs font-medium text-slate-600 mb-1">
              Observations (`price,quantity` per line)
            </label>
            <textarea
              rows={5}
              value={obsCsv}
              onChange={(e) => setObsCsv(e.target.value)}
              className="w-full border border-slate-300 rounded-lg p-2.5 font-mono text-xs"
            />
            {elastError && (
              <div className="mt-2 p-2.5 rounded bg-rose-50 border border-rose-200 text-rose-800 text-xs">
                {elastError}
              </div>
            )}
          </div>

          <div className="bg-slate-50 rounded-lg p-4 border border-slate-200 text-xs space-y-2">
            {elasticity ? (
              <>
                <div className="flex justify-between">
                  <span className="text-slate-500">Source Type</span>
                  <span className="font-semibold">{elasticity.source_type}</span>
                </div>
                <div className="flex justify-between">
                  <span className="text-slate-500">Log-Log Elasticity</span>
                  <span className="font-mono font-bold text-sky-700 text-sm">
                    {elasticity.log_log_elasticity}
                  </span>
                </div>
                <div className="flex justify-between">
                  <span className="text-slate-500">Log Intercept</span>
                  <span className="font-mono">{elasticity.log_intercept}</span>
                </div>
                <div className="flex justify-between">
                  <span className="text-slate-500">R-Squared</span>
                  <span className="font-mono font-semibold">{elasticity.r_squared}</span>
                </div>
                <div className="pt-2 border-t border-slate-200 text-slate-600">
                  {elasticity.methodology_note}
                </div>
              </>
            ) : (
              <div className="text-slate-400">
                Click &quot;Estimate Elasticity&quot; to compute exact fixed-point log-log OLS and midpoint arc segments.
              </div>
            )}
          </div>
        </div>
      </div>
    </div>
  );
}

