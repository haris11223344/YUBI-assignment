import type { HealthResponse } from "../types/api";

export type PageKey =
  | "dashboard"
  | "bond-pricing"
  | "pricing-results"
  | "cash-flows"
  | "sensitivity"
  | "bulk-pricing"
  | "performance";

interface Props {
  active: PageKey;
  onSelect: (page: PageKey) => void;
  health: HealthResponse | null;
  healthError: string | null;
}

const NAV_ITEMS: { key: PageKey; label: string; badge?: string }[] = [
  { key: "dashboard", label: "Dashboard" },
  { key: "bond-pricing", label: "Bond Pricing" },
  { key: "pricing-results", label: "Pricing Results" },
  { key: "cash-flows", label: "Cash Flows" },
  { key: "sensitivity", label: "Market Sensitivity" },
  { key: "bulk-pricing", label: "Bulk Pricing" },
  { key: "performance", label: "Performance Analytics" },
];

export function NavSidebar({ active, onSelect, health, healthError }: Props) {
  return (
    <aside className="w-64 shrink-0 bg-slate-900 text-slate-100 flex flex-col justify-between min-h-screen border-r border-slate-800">
      <div>
        <div className="px-5 py-5 border-b border-slate-800">
          <div className="text-xs font-semibold uppercase tracking-wider text-sky-400">
            Yubi Fixed Income
          </div>
          <h1 className="text-base font-bold text-white mt-1">
            Bond Pricing Engine
          </h1>
          <div className="text-xs text-slate-400 mt-1 font-mono">
            Fixed-Point Decimal (10^12)
          </div>
        </div>

        <nav className="p-3 space-y-1">
          {NAV_ITEMS.map((item) => {
            const isActive = active === item.key;
            return (
              <button
                key={item.key}
                type="button"
                onClick={() => onSelect(item.key)}
                className={`w-full text-left px-3 py-2.5 rounded-lg text-sm font-medium transition-colors flex items-center justify-between ${
                  isActive
                    ? "bg-sky-600 text-white shadow-sm"
                    : "text-slate-300 hover:bg-slate-800 hover:text-white"
                }`}
              >
                <span>{item.label}</span>
              </button>
            );
          })}
        </nav>
      </div>

      <div className="p-4 border-t border-slate-800 text-xs space-y-2">
        <div className="flex items-center justify-between">
          <span className="text-slate-400">Backend Engine</span>
          {health ? (
            <span
              className={`px-2 py-0.5 rounded-full font-medium ${
                health.status === "ok"
                  ? "bg-emerald-950 text-emerald-300 border border-emerald-700"
                  : "bg-amber-950 text-amber-300 border border-amber-700"
              }`}
            >
              {health.status.toUpperCase()} v{health.engine_version}
            </span>
          ) : (
            <span className="px-2 py-0.5 rounded-full bg-rose-950 text-rose-300 border border-rose-700">
              OFFLINE
            </span>
          )}
        </div>
        {health && (
          <div className="text-slate-400 space-y-1 font-mono text-[11px]">
            <div>Store: {health.postgres.mode}</div>
            <div>
              Redis: {health.redis.enabled ? (health.redis.reachable ? "connected" : "circuit-open") : "disabled"}
            </div>
            <div>
              Pool: {health.worker_pool.active_workers}/{health.worker_pool.worker_count} active
            </div>
          </div>
        )}
        {healthError && (
          <div className="text-rose-400 text-[11px] leading-tight">
            {healthError}
          </div>
        )}
      </div>
    </aside>
  );
}

