import { useState } from "react";
import {
  ApiClientError,
  calculateBulkPricing,
  fetchPricingById,
  formatDecimal,
} from "../api/client";
import type { BulkJobResult } from "../types/api";

const SAMPLE_EVALUATION_CSV = `bond_id,bond_type,face_value,coupon_rate,issue_date,maturity_date,coupon_frequency,day_count,compounding,discount_rate,pricing_date
EVAL-CSV-UST-5Y,FixedRate,1000,0.05,2024-01-15,2029-01-15,Semiannual,ACT/ACT (ICMA),Semiannual,0.0475,2026-01-15
EVAL-CSV-CORP-10Y,FixedRate,1000,0.0625,2024-03-01,2034-03-01,Quarterly,30/360,Quarterly,0.0565,2026-01-15
EVAL-CSV-ZCB-3Y,ZeroCoupon,1000,0,2025-01-15,2028-01-15,Zero,ACT/365F,Continuous,0.045,2026-01-15`;

function parseCsvItems(csv: string): Record<string, unknown>[] {
  const lines = csv
    .split(/\r?\n/)
    .map((l) => l.trim())
    .filter((l) => l.length > 0);
  if (lines.length < 2) {
    throw new Error("CSV must contain a header row and at least one bond row");
  }
  const headers = lines[0].split(",").map((h) => h.trim());
  const items: Record<string, unknown>[] = [];

  for (let i = 1; i < lines.length; ++i) {
    const cols = lines[i].split(",").map((c) => c.trim());
    const row: Record<string, string> = {};
    headers.forEach((h, idx) => {
      row[h] = cols[idx] ?? "";
    });

    items.push({
      pricing_date: row.pricing_date || undefined,
      discount_rate: row.discount_rate || undefined,
      rate_or_curve_id: row.rate_or_curve_id || undefined,
      bond: {
        bond_id: row.bond_id || `CSV-BOND-${i}`,
        bond_type: row.bond_type || "FixedRate",
        face_value: row.face_value || "1000",
        coupon_rate: row.coupon_rate || "0",
        issue_date: row.issue_date,
        maturity_date: row.maturity_date,
        coupon_frequency: row.coupon_frequency || "Semiannual",
        day_count: row.day_count || "ACT/ACT (ICMA)",
        compounding: row.compounding || "Semiannual",
      },
    });
  }
  return items;
}

export function BulkPricingPage() {
  const [csvText, setCsvText] = useState(SAMPLE_EVALUATION_CSV);
  const [asyncMode, setAsyncMode] = useState(false);
  const [running, setRunning] = useState(false);
  const [result, setResult] = useState<BulkJobResult | null>(null);
  const [error, setError] = useState<string | null>(null);

  const handleFileUpload = async (file: File | null) => {
    if (!file) return;
    const text = await file.text();
    setCsvText(text);
  };

  const runBatch = async () => {
    setRunning(true);
    setError(null);
    try {
      const items = parseCsvItems(csvText);
      const resp = await calculateBulkPricing({
        async: asyncMode,
        items,
      });
      let jobRes = resp.bulk_result;
      if (asyncMode && (jobRes.status === "Queued" || jobRes.status === "Running")) {
        for (let attempt = 0; attempt < 40; ++attempt) {
          await new Promise((r) => setTimeout(r, 150));
          const poll = await fetchPricingById(resp.job_id);
          if (poll.bulk_result) {
            jobRes = poll.bulk_result;
            setResult(jobRes);
            if (
              jobRes.status !== "Queued" &&
              jobRes.status !== "Running"
            ) {
              break;
            }
          }
        }
      }
      setResult(jobRes);
    } catch (e) {
      if (e instanceof ApiClientError) {
        setError(`[${e.code}] ${e.message}`);
      } else {
        setError(e instanceof Error ? e.message : "Bulk pricing failed");
      }
    } finally {
      setRunning(false);
    }
  };

  const downloadFile = (content: string, filename: string, mime: string) => {
    const blob = new Blob([content], { type: mime });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = filename;
    a.click();
    URL.revokeObjectURL(url);
  };

  const exportCsv = () => {
    if (!result) return;
    const header =
      "bond_id,pricing_date,clean_price,dirty_price,accrued_interest,ytm,modified_duration,convexity,dv01\n";
    const rows = result.succeeded
      .map((r) =>
        [
          r.bond_id,
          r.pricing_date,
          r.clean_price,
          r.dirty_price,
          r.accrued_interest,
          r.ytm,
          r.modified_duration,
          r.convexity,
          r.dv01,
        ].join(",")
      )
      .join("\n");
    downloadFile(header + rows, `bulk-pricing-${result.job_id}.csv`, "text/csv");
  };

  const exportJson = () => {
    if (!result) return;
    downloadFile(
      JSON.stringify(result, null, 2),
      `bulk-pricing-${result.job_id}.json`,
      "application/json"
    );
  };

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div>
          <h2 className="text-xl font-bold text-slate-900">Bulk Portfolio Pricing</h2>
          <p className="text-sm text-slate-500 mt-0.5">
            Bounded parallel execution with per-item error isolation and CSV/JSON export
          </p>
        </div>

        <div className="flex items-center gap-2">
          <label className="px-3 py-1.5 text-xs font-medium bg-white border border-slate-300 rounded-lg cursor-pointer hover:bg-slate-50">
            Upload CSV
            <input
              type="file"
              accept=".csv,text/csv"
              className="hidden"
              onChange={(e) => void handleFileUpload(e.target.files?.[0] ?? null)}
            />
          </label>
          <button
            type="button"
            onClick={() => setCsvText(SAMPLE_EVALUATION_CSV)}
            className="px-3 py-1.5 text-xs font-medium bg-white border border-slate-300 rounded-lg hover:bg-slate-50"
          >
            Load Sample Evaluation CSV
          </button>
        </div>
      </div>

      {error && (
        <div className="p-4 rounded-lg bg-rose-50 border border-rose-200 text-rose-800 text-sm">
          {error}
        </div>
      )}

      <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-4">
        <div className="flex items-center justify-between">
          <span className="text-xs font-medium text-slate-600">
            Portfolio CSV Input (authoritative decimal strings supported)
          </span>
          <label className="inline-flex items-center gap-2 text-xs font-medium text-slate-700 cursor-pointer">
            <input
              type="checkbox"
              checked={asyncMode}
              onChange={(e) => setAsyncMode(e.target.checked)}
            />
            Async Job + Status Polling
          </label>
        </div>

        <textarea
          rows={7}
          value={csvText}
          onChange={(e) => setCsvText(e.target.value)}
          className="w-full border border-slate-300 rounded-lg p-3 font-mono text-xs"
        />

        <div className="flex justify-end">
          <button
            type="button"
            disabled={running}
            onClick={() => void runBatch()}
            className="px-4 py-2 rounded-lg bg-sky-600 text-white text-sm font-semibold hover:bg-sky-700 disabled:opacity-50"
          >
            {running ? "Processing Batch..." : "Run Bulk Pricing"}
          </button>
        </div>
      </div>

      {result && (
        <div className="space-y-4">
          <div className="bg-white rounded-xl border border-slate-200 p-4 flex flex-wrap items-center justify-between gap-4">
            <div className="flex flex-wrap gap-6 text-xs">
              <div>
                <div className="text-slate-500 uppercase">Job ID</div>
                <div className="font-mono font-semibold text-slate-900 mt-0.5">
                  {result.job_id}
                </div>
              </div>
              <div>
                <div className="text-slate-500 uppercase">Status</div>
                <div className="font-semibold text-sky-700 mt-0.5">{result.status}</div>
              </div>
              <div>
                <div className="text-slate-500 uppercase">Succeeded / Total</div>
                <div className="font-mono font-semibold text-emerald-700 mt-0.5">
                  {result.succeeded_count} / {result.total_items}
                </div>
              </div>
              <div>
                <div className="text-slate-500 uppercase">Failed</div>
                <div className="font-mono font-semibold text-rose-700 mt-0.5">
                  {result.failed_count}
                </div>
              </div>
              <div>
                <div className="text-slate-500 uppercase">Engine Time</div>
                <div className="font-mono font-semibold text-slate-900 mt-0.5">
                  {(result.elapsed_micros / 1000).toFixed(3)} ms
                </div>
              </div>
            </div>

            <div className="flex gap-2">
              <button
                type="button"
                onClick={exportCsv}
                className="px-3 py-1.5 text-xs font-medium bg-white border border-slate-300 rounded-lg hover:bg-slate-50"
              >
                Export CSV
              </button>
              <button
                type="button"
                onClick={exportJson}
                className="px-3 py-1.5 text-xs font-medium bg-slate-900 text-white rounded-lg hover:bg-slate-800"
              >
                Export JSON
              </button>
            </div>
          </div>

          {result.succeeded.length > 0 && (
            <div className="bg-white rounded-xl border border-slate-200 shadow-sm overflow-x-auto">
              <table className="w-full text-xs text-left">
                <thead className="bg-slate-50 text-slate-500 uppercase">
                  <tr>
                    <th className="px-4 py-2.5">Bond ID</th>
                    <th className="px-4 py-2.5">Pricing Date</th>
                    <th className="px-4 py-2.5 text-right">Clean Price</th>
                    <th className="px-4 py-2.5 text-right">Dirty Price</th>
                    <th className="px-4 py-2.5 text-right">Accrued</th>
                    <th className="px-4 py-2.5 text-right">YTM (%)</th>
                    <th className="px-4 py-2.5 text-right">Mod Dur</th>
                    <th className="px-4 py-2.5 text-right">DV01</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-slate-100 font-mono">
                  {result.succeeded.map((r, idx) => (
                    <tr key={`${r.bond_id}-${idx}`} className="hover:bg-slate-50">
                      <td className="px-4 py-2 font-semibold">{r.bond_id}</td>
                      <td className="px-4 py-2">{r.pricing_date}</td>
                      <td className="px-4 py-2 text-right tabular-nums">
                        {formatDecimal(r.clean_price, 4)}
                      </td>
                      <td className="px-4 py-2 text-right tabular-nums">
                        {formatDecimal(r.dirty_price, 4)}
                      </td>
                      <td className="px-4 py-2 text-right tabular-nums">
                        {formatDecimal(r.accrued_interest, 4)}
                      </td>
                      <td className="px-4 py-2 text-right tabular-nums">
                        {(Number(r.ytm) * 100).toFixed(4)}%
                      </td>
                      <td className="px-4 py-2 text-right tabular-nums">
                        {formatDecimal(r.modified_duration, 4)}
                      </td>
                      <td className="px-4 py-2 text-right tabular-nums">
                        {formatDecimal(r.dv01, 6)}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}

          {result.failed.length > 0 && (
            <div className="bg-rose-50 rounded-xl border border-rose-200 p-4 space-y-2">
              <h4 className="text-xs font-semibold text-rose-900 uppercase">
                Isolated Item Errors ({result.failed.length})
              </h4>
              <ul className="text-xs text-rose-800 space-y-1 font-mono">
                {result.failed.map((f) => (
                  <li key={f.index}>
                    #{f.index} ({f.bond_id}): [{f.error_code}] {f.message}
                  </li>
                ))}
              </ul>
            </div>
          )}
        </div>
      )}
    </div>
  );
}

