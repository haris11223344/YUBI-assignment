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
import { ApiClientError, fetchBondCashFlows, formatDecimal, listBonds } from "../api/client";
import type { BondRecord, CashFlowPeriod } from "../types/api";

interface Props {
  initialBondId?: string;
}

export function CashFlowsPage({ initialBondId }: Props) {
  const [bonds, setBonds] = useState<BondRecord[]>([]);
  const [selectedBondId, setSelectedBondId] = useState(initialBondId ?? "");
  const [schedule, setSchedule] = useState<CashFlowPeriod[]>([]);
  const [meta, setMeta] = useState<{
    currency: string;
    day_count: string;
    coupon_frequency: string;
    total_coupons: string;
    total_principal: string;
  } | null>(null);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    void (async () => {
      try {
        const res = await listBonds();
        setBonds(res.bonds);
        if (!selectedBondId && res.bonds.length > 0) {
          setSelectedBondId(res.bonds[0].bond_id);
        }
      } catch (e) {
        setError(e instanceof Error ? e.message : "Failed to load bond list");
      }
    })();
  }, []);

  useEffect(() => {
    if (!selectedBondId) return;
    void (async () => {
      setLoading(true);
      setError(null);
      try {
        const resp = await fetchBondCashFlows(selectedBondId);
        setSchedule(resp.cash_flows);
        setMeta({
          currency: resp.currency,
          day_count: resp.day_count,
          coupon_frequency: resp.coupon_frequency,
          total_coupons: resp.total_coupons,
          total_principal: resp.total_principal,
        });
      } catch (e) {
        if (e instanceof ApiClientError) {
          setError(`[${e.code}] ${e.message}`);
        } else {
          setError(e instanceof Error ? e.message : "Failed to load cash flows");
        }
      } finally {
        setLoading(false);
      }
    })();
  }, [selectedBondId]);

  const chartData = schedule.map((cf) => ({
    payment_date: cf.payment_date,
    Coupon: Number(cf.coupon_amount),
    Principal: Number(cf.principal_amount),
  }));

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div>
          <h2 className="text-xl font-bold text-slate-900">Cash-Flow Schedule & Timeline</h2>
          <p className="text-sm text-slate-500 mt-0.5">
            Coupon and principal repayment decomposition using deterministic day-count fractions
          </p>
        </div>

        <div className="flex items-center gap-2">
          <label className="text-xs font-medium text-slate-600">Instrument:</label>
          <select
            aria-label="Select bond for cash flows"
            value={selectedBondId}
            onChange={(e) => setSelectedBondId(e.target.value)}
            className="text-sm border border-slate-300 rounded-lg px-3 py-1.5 bg-white font-mono"
          >
            {bonds.map((b) => (
              <option key={b.bond_id} value={b.bond_id}>
                {b.bond_id}
              </option>
            ))}
          </select>
        </div>
      </div>

      {error && (
        <div className="p-4 rounded-lg bg-rose-50 border border-rose-200 text-rose-800 text-sm">
          {error}
        </div>
      )}

      {meta && (
        <div className="grid grid-cols-2 md:grid-cols-5 gap-4">
          <div className="bg-white p-4 rounded-xl border border-slate-200">
            <div className="text-xs text-slate-500 uppercase">Periods</div>
            <div className="text-xl font-bold mt-1 tabular-nums">{schedule.length}</div>
          </div>
          <div className="bg-white p-4 rounded-xl border border-slate-200">
            <div className="text-xs text-slate-500 uppercase">Frequency</div>
            <div className="text-xl font-bold mt-1">{meta.coupon_frequency}</div>
          </div>
          <div className="bg-white p-4 rounded-xl border border-slate-200">
            <div className="text-xs text-slate-500 uppercase">Day Count</div>
            <div className="text-base font-bold mt-1 font-mono">{meta.day_count}</div>
          </div>
          <div className="bg-white p-4 rounded-xl border border-slate-200">
            <div className="text-xs text-slate-500 uppercase">Total Coupons</div>
            <div className="text-xl font-bold mt-1 font-mono tabular-nums text-sky-700">
              {formatDecimal(meta.total_coupons, 2)} {meta.currency}
            </div>
          </div>
          <div className="bg-white p-4 rounded-xl border border-slate-200">
            <div className="text-xs text-slate-500 uppercase">Principal Redemption</div>
            <div className="text-xl font-bold mt-1 font-mono tabular-nums text-emerald-700">
              {formatDecimal(meta.total_principal, 2)} {meta.currency}
            </div>
          </div>
        </div>
      )}

      <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5">
        <h3 className="text-sm font-semibold text-slate-900 mb-4">
          Coupon & Principal Timeline
        </h3>
        {loading ? (
          <div className="h-72 flex items-center justify-center text-sm text-slate-400">
            Loading schedule...
          </div>
        ) : (
          <div className="h-72">
            <ResponsiveContainer width="100%" height="100%">
              <BarChart data={chartData}>
                <CartesianGrid strokeDasharray="3 3" stroke="#e2e8f0" />
                <XAxis dataKey="payment_date" tick={{ fontSize: 11 }} />
                <YAxis tick={{ fontSize: 11 }} />
                <Tooltip />
                <Legend />
                <Bar dataKey="Coupon" stackId="a" fill="#0284c7" />
                <Bar dataKey="Principal" stackId="a" fill="#10b981" />
              </BarChart>
            </ResponsiveContainer>
          </div>
        )}
      </div>

      <div className="bg-white rounded-xl border border-slate-200 shadow-sm overflow-hidden">
        <div className="px-5 py-3.5 border-b border-slate-200 flex items-center justify-between">
          <h3 className="text-sm font-semibold text-slate-900">
            Period Schedule ({schedule.length} periods)
          </h3>
        </div>
        <div className="overflow-x-auto">
          <table className="w-full text-xs text-left">
            <thead className="bg-slate-50 text-slate-500 uppercase">
              <tr>
                <th className="px-4 py-2.5">#</th>
                <th className="px-4 py-2.5">Accrual Start</th>
                <th className="px-4 py-2.5">Accrual End</th>
                <th className="px-4 py-2.5">Payment Date</th>
                <th className="px-4 py-2.5">Stub</th>
                <th className="px-4 py-2.5 text-right">Year Fraction</th>
                <th className="px-4 py-2.5 text-right">Coupon</th>
                <th className="px-4 py-2.5 text-right">Principal</th>
                <th className="px-4 py-2.5 text-right">Total</th>
              </tr>
            </thead>
            <tbody className="divide-y divide-slate-100 font-mono">
              {schedule.map((cf) => (
                <tr key={cf.period_index} className="hover:bg-slate-50">
                  <td className="px-4 py-2.5">{cf.period_index}</td>
                  <td className="px-4 py-2.5">{cf.accrual_start}</td>
                  <td className="px-4 py-2.5">{cf.accrual_end}</td>
                  <td className="px-4 py-2.5 font-semibold text-slate-800">{cf.payment_date}</td>
                  <td className="px-4 py-2.5 font-sans">
                    {cf.is_irregular ? (
                      <span className="px-2 py-0.5 rounded bg-amber-50 text-amber-700 font-medium">
                        {cf.is_back_stub ? "Back Stub" : "Front Stub"}
                      </span>
                    ) : (
                      <span className="text-slate-400">Regular</span>
                    )}
                  </td>
                  <td className="px-4 py-2.5 text-right tabular-nums">{cf.year_fraction}</td>
                  <td className="px-4 py-2.5 text-right tabular-nums">
                    {formatDecimal(cf.coupon_amount, 4)}
                  </td>
                  <td className="px-4 py-2.5 text-right tabular-nums">
                    {formatDecimal(cf.principal_amount, 4)}
                  </td>
                  <td className="px-4 py-2.5 text-right font-semibold tabular-nums text-slate-900">
                    {formatDecimal(cf.total_amount, 4)}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </div>
    </div>
  );
}

