import { useState } from "react";
import { ApiClientError, fetchPricingById, formatDecimal } from "../api/client";
import type { PricingResponseEnvelope } from "../types/api";
import type { PageKey } from "../components/NavSidebar";

interface Props {
  latest: PricingResponseEnvelope | null;
  onSelectEnvelope: (env: PricingResponseEnvelope) => void;
  onNavigate: (page: PageKey, bondId?: string) => void;
}

export function PricingResultsPage({
  latest,
  onSelectEnvelope,
  onNavigate,
}: Props) {
  const [lookupId, setLookupId] = useState("");
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const handleLookup = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!lookupId.trim()) return;
    setLoading(true);
    setError(null);
    try {
      const resp = await fetchPricingById(lookupId.trim());
      if (!resp.result) {
        setError(`Request ${lookupId} is a ${resp.request_type} job without single-bond result.`);
        return;
      }
      onSelectEnvelope({
        request_id: resp.request_id,
        idempotency_key: "",
        idempotent_replay: false,
        cache_hit: Boolean(resp.cache_hit),
        result: resp.result,
      });
    } catch (err) {
      if (err instanceof ApiClientError) {
        setError(`[${err.code}] ${err.message}`);
      } else {
        setError(err instanceof Error ? err.message : "Lookup failed");
      }
    } finally {
      setLoading(false);
    }
  };

  const r = latest?.result;

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div>
          <h2 className="text-xl font-bold text-slate-900">Valuation & Risk Results</h2>
          <p className="text-sm text-slate-500 mt-0.5">
            Exact 12-decimal valuation, yield-to-maturity, sensitivities, and audit assumptions
          </p>
        </div>

        <form onSubmit={(e) => void handleLookup(e)} className="flex gap-2">
          <input
            type="text"
            placeholder="Lookup by Request ID..."
            value={lookupId}
            onChange={(e) => setLookupId(e.target.value)}
            className="border border-slate-300 rounded-lg px-3 py-1.5 text-sm font-mono bg-white"
          />
          <button
            type="submit"
            disabled={loading}
            className="px-3 py-1.5 text-sm font-medium bg-slate-900 text-white rounded-lg hover:bg-slate-800 disabled:opacity-50"
          >
            {loading ? "Loading..." : "Fetch"}
          </button>
        </form>
      </div>

      {error && (
        <div className="p-4 rounded-lg bg-rose-50 border border-rose-200 text-rose-800 text-sm">
          {error}
        </div>
      )}

      {!r || !latest ? (
        <div className="bg-white rounded-xl border border-slate-200 p-8 text-center space-y-3">
          <p className="text-sm text-slate-600">
            No pricing calculation selected yet. Price a bond or lookup a stored Request ID.
          </p>
          <button
            type="button"
            onClick={() => onNavigate("bond-pricing")}
            className="px-4 py-2 bg-sky-600 text-white text-sm font-medium rounded-lg hover:bg-sky-700"
          >
            Go to Bond Pricing
          </button>
        </div>
      ) : (
        <>
          <div className="bg-white rounded-xl border border-slate-200 p-4 flex flex-wrap items-center justify-between gap-3 text-xs">
            <div className="flex flex-wrap items-center gap-3">
              <span className="font-mono font-semibold text-slate-900 text-sm">
                {r.bond_id}
              </span>
              <span className="px-2 py-0.5 rounded bg-slate-100 text-slate-700 font-mono">
                Req: {latest.request_id}
              </span>
              <span
                className={`px-2 py-0.5 rounded font-medium ${
                  latest.cache_hit
                    ? "bg-emerald-50 text-emerald-700"
                    : "bg-sky-50 text-sky-700"
                }`}
              >
                {latest.cache_hit ? "Redis Cache Hit" : "Fresh Computation"}
              </span>
              {latest.idempotent_replay && (
                <span className="px-2 py-0.5 rounded bg-amber-50 text-amber-700 font-medium">
                  Idempotent Replay
                </span>
              )}
            </div>
            <div className="flex gap-2">
              <button
                type="button"
                onClick={() => onNavigate("cash-flows", r.bond_id)}
                className="px-3 py-1.5 rounded-lg border border-slate-300 hover:bg-slate-50 font-medium"
              >
                Inspect Cash Flows
              </button>
              <button
                type="button"
                onClick={() => onNavigate("sensitivity", r.bond_id)}
                className="px-3 py-1.5 rounded-lg bg-slate-900 text-white hover:bg-slate-800 font-medium"
              >
                Run Rate Scenarios
              </button>
            </div>
          </div>

          <div className="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-5 gap-4">
            {[
              { label: "Clean Price", value: r.clean_price, dp: 6, highlight: true },
              { label: "Dirty Price", value: r.dirty_price, dp: 6, highlight: true },
              { label: "Accrued Interest", value: r.accrued_interest, dp: 6 },
              {
                label: "Yield to Maturity",
                value: `${(Number(r.ytm) * 100).toFixed(6)}%`,
                raw: r.ytm,
              },
              {
                label: "Total Future Cash Flows",
                value: r.total_future_cashflows,
                dp: 4,
              },
            ].map((card) => (
              <div
                key={card.label}
                className={`p-4 rounded-xl border shadow-sm ${
                  card.highlight
                    ? "bg-sky-950 text-white border-sky-900"
                    : "bg-white text-slate-900 border-slate-200"
                }`}
              >
                <div
                  className={`text-xs font-medium uppercase ${
                    card.highlight ? "text-sky-300" : "text-slate-500"
                  }`}
                >
                  {card.label}
                </div>
                <div className="text-xl font-bold mt-1 font-mono tabular-nums">
                  {card.dp ? formatDecimal(card.value, card.dp) : card.value}
                </div>
                <div
                  className={`text-[11px] font-mono mt-1 truncate ${
                    card.highlight ? "text-sky-200/80" : "text-slate-400"
                  }`}
                  title={card.raw ?? card.value}
                >
                  Exact: {card.raw ?? card.value}
                </div>
              </div>
            ))}
          </div>

          <div className="grid grid-cols-1 md:grid-cols-2 gap-6">
            <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-3">
              <h3 className="text-sm font-semibold text-slate-900 border-b border-slate-100 pb-2">
                Risk & Sensitivity Metrics
              </h3>
              <dl className="divide-y divide-slate-100 text-sm">
                {[
                  ["Macaulay Duration (yrs)", r.macaulay_duration],
                  ["Modified Duration (yrs)", r.modified_duration],
                  ["Convexity", r.convexity],
                  ["DV01 (+1bp impact)", r.dv01],
                ].map(([label, val]) => (
                  <div key={label} className="py-2.5 flex justify-between">
                    <dt className="text-slate-600">{label}</dt>
                    <dd className="font-mono font-semibold text-slate-900 tabular-nums">
                      {val}
                    </dd>
                  </div>
                ))}
              </dl>
            </div>

            <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-3">
              <h3 className="text-sm font-semibold text-slate-900 border-b border-slate-100 pb-2">
                Pricing Assumptions & Provenance
              </h3>
              <dl className="divide-y divide-slate-100 text-sm">
                {[
                  ["Pricing Date", r.pricing_date],
                  ["Market Snapshot", `${r.snapshot_id} (v${r.snapshot_version})`],
                  ["Conventions Summary", r.conventions_summary],
                  ["Engine Version", r.engine_version],
                ].map(([label, val]) => (
                  <div key={label} className="py-2.5 flex justify-between gap-4">
                    <dt className="text-slate-600 shrink-0">{label}</dt>
                    <dd className="font-mono text-slate-900 text-right break-all">
                      {val}
                    </dd>
                  </div>
                ))}
              </dl>
            </div>
          </div>
        </>
      )}
    </div>
  );
}

