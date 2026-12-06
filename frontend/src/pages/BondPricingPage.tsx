import { useEffect, useState } from "react";
import {
  ApiClientError,
  calculatePricing,
  createBond,
  listBonds,
  listSnapshots,
} from "../api/client";
import type {
  BondRecord,
  BondType,
  BusinessDayConvention,
  CompoundingConvention,
  CouponFrequency,
  DayCountConvention,
  MarketDataSnapshot,
  PricingResponseEnvelope,
  StubConvention,
} from "../types/api";

interface Props {
  onPricingComplete: (envelope: PricingResponseEnvelope) => void;
}

export function BondPricingPage({ onPricingComplete }: Props) {
  const [bonds, setBonds] = useState<BondRecord[]>([]);
  const [snapshots, setSnapshots] = useState<MarketDataSnapshot[]>([]);

  const [bondId, setBondId] = useState("UST-CUSTOM-5Y");
  const [bondType, setBondType] = useState<BondType>("FixedRate");
  const [faceValue, setFaceValue] = useState("1000");
  const [couponRate, setCouponRate] = useState("0.05");
  const [redemptionValue, setRedemptionValue] = useState("1000");
  const [issueDate, setIssueDate] = useState("2024-01-15");
  const [maturityDate, setMaturityDate] = useState("2029-01-15");
  const [couponFrequency, setCouponFrequency] = useState<CouponFrequency>("Semiannual");
  const [dayCount, setDayCount] = useState<DayCountConvention>("ACT/ACT (ICMA)");
  const [bdc, setBdc] = useState<BusinessDayConvention>("Following");
  const [compounding, setCompounding] = useState<CompoundingConvention>("Semiannual");
  const [stubConvention, setStubConvention] = useState<StubConvention>("ShortFront");
  const [endOfMonth, setEndOfMonth] = useState(false);
  const [currency, setCurrency] = useState("USD");
  const [calendarName, setCalendarName] = useState("WEEKENDS_ONLY");

  const [pricingDate, setPricingDate] = useState("2026-01-15");
  const [marketMode, setMarketMode] = useState<"direct" | "snapshot">("snapshot");
  const [discountRate, setDiscountRate] = useState("0.0475");
  const [snapshotId, setSnapshotId] = useState("EVAL-SNAP-2026-01");
  const [rateOrCurveId, setRateOrCurveId] = useState("USD_EVAL_CURVE");
  const [useCurve, setUseCurve] = useState(true);
  const [roundingMode, setRoundingMode] = useState("HalfEven");

  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [notice, setNotice] = useState<string | null>(null);

  const loadRefs = async () => {
    try {
      const [bResp, sResp] = await Promise.all([listBonds(), listSnapshots()]);
      setBonds(bResp.bonds);
      setSnapshots(sResp.snapshots);
      if (sResp.snapshots.length > 0 && !snapshotId) {
        setSnapshotId(sResp.snapshots[0].snapshot_id);
      }
    } catch (e) {
      setError(e instanceof Error ? e.message : "Failed to load registered bonds/snapshots");
    }
  };

  useEffect(() => {
    void loadRefs();
  }, []);

  const loadSelectedBond = (b: BondRecord) => {
    setBondId(b.bond_id);
    setBondType(b.bond_type);
    setFaceValue(b.face_value);
    setCouponRate(b.coupon_rate);
    setRedemptionValue(b.redemption_value);
    setIssueDate(b.issue_date);
    setMaturityDate(b.maturity_date);
    setCouponFrequency(b.coupon_frequency);
    setDayCount(b.day_count);
    setBdc(b.business_day_convention);
    setCompounding(b.compounding);
    setStubConvention(b.stub_convention);
    setEndOfMonth(b.end_of_month);
    setCurrency(b.currency);
    setCalendarName(b.calendar_name);
    setNotice(`Loaded registered bond ${b.bond_id}`);
    setError(null);
  };

  const buildBondPayload = (): Partial<BondRecord> => ({
    bond_id: bondId.trim(),
    bond_type: bondType,
    face_value: faceValue.trim(),
    coupon_rate: bondType === "ZeroCoupon" ? "0" : couponRate.trim(),
    redemption_value: redemptionValue.trim() || faceValue.trim(),
    issue_date: issueDate,
    maturity_date: maturityDate,
    coupon_frequency: bondType === "ZeroCoupon" ? "Zero" : couponFrequency,
    day_count: dayCount,
    business_day_convention: bdc,
    compounding,
    stub_convention: stubConvention,
    end_of_month: endOfMonth,
    currency: currency.trim().toUpperCase(),
    calendar_name: calendarName,
  });

  const handleRegisterAndPrice = async (persistBondFirst: boolean) => {
    setSubmitting(true);
    setError(null);
    setNotice(null);
    try {
      const bondPayload = buildBondPayload();
      if (persistBondFirst) {
        await createBond(bondPayload);
        await loadRefs();
      }
      const pricingPayload: Record<string, unknown> = {
        bond: bondPayload,
        pricing_date: pricingDate,
        calendar_name: calendarName,
        rounding_mode: roundingMode,
      };
      if (marketMode === "direct") {
        pricingPayload.discount_rate = discountRate.trim();
      } else {
        pricingPayload.snapshot_id = snapshotId;
        pricingPayload.rate_or_curve_id = rateOrCurveId;
        pricingPayload.use_curve = useCurve;
      }
      const res = await calculatePricing(pricingPayload);
      onPricingComplete(res);
    } catch (e) {
      if (e instanceof ApiClientError) {
        setError(`[${e.code}] ${e.message}`);
      } else {
        setError(e instanceof Error ? e.message : "Pricing request failed");
      }
    } finally {
      setSubmitting(false);
    }
  };

  const activeSnap = snapshots.find((s) => s.snapshot_id === snapshotId);

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div>
          <h2 className="text-xl font-bold text-slate-900">Bond Valuation Terminal</h2>
          <p className="text-sm text-slate-500 mt-0.5">
            Define an instrument or load a registered bond to execute exact fixed-point pricing
          </p>
        </div>

        <div className="flex items-center gap-2">
          <label className="text-xs font-medium text-slate-600">Load Registered Bond:</label>
          <select
            aria-label="Load Registered Bond"
            className="text-sm border border-slate-300 rounded-lg px-3 py-1.5 bg-white"
            value=""
            onChange={(e) => {
              const found = bonds.find((b) => b.bond_id === e.target.value);
              if (found) loadSelectedBond(found);
            }}
          >
            <option value="" disabled>
              Select instrument ({bonds.length})
            </option>
            {bonds.map((b) => (
              <option key={b.bond_id} value={b.bond_id}>
                {b.bond_id} ({b.bond_type}, {b.coupon_frequency})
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
      {notice && (
        <div className="p-3 rounded-lg bg-sky-50 border border-sky-200 text-sky-800 text-sm">
          {notice}
        </div>
      )}

      <div className="grid grid-cols-1 lg:grid-cols-3 gap-6">
        <div className="lg:col-span-2 bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-4">
          <h3 className="text-sm font-semibold text-slate-900 border-b border-slate-100 pb-2">
            1. Bond Term Sheet & Conventions
          </h3>

          <div className="grid grid-cols-1 sm:grid-cols-3 gap-4 text-sm">
            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Bond ID</label>
              <input
                type="text"
                value={bondId}
                onChange={(e) => setBondId(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Bond Type</label>
              <select
                value={bondType}
                onChange={(e) => {
                  const next = e.target.value as BondType;
                  setBondType(next);
                  if (next === "ZeroCoupon") {
                    setCouponFrequency("Zero");
                    setCouponRate("0");
                  } else if (couponFrequency === "Zero") {
                    setCouponFrequency("Semiannual");
                  }
                }}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="FixedRate">FixedRate</option>
                <option value="ZeroCoupon">ZeroCoupon</option>
              </select>
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Currency</label>
              <input
                type="text"
                maxLength={3}
                value={currency}
                onChange={(e) => setCurrency(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs uppercase"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Face Value</label>
              <input
                type="text"
                value={faceValue}
                onChange={(e) => setFaceValue(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Annual Coupon Rate (decimal)
              </label>
              <input
                type="text"
                disabled={bondType === "ZeroCoupon"}
                value={bondType === "ZeroCoupon" ? "0" : couponRate}
                onChange={(e) => setCouponRate(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs disabled:bg-slate-100"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Redemption Value
              </label>
              <input
                type="text"
                value={redemptionValue}
                onChange={(e) => setRedemptionValue(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Issue Date</label>
              <input
                type="date"
                value={issueDate}
                onChange={(e) => setIssueDate(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Maturity Date
              </label>
              <input
                type="date"
                value={maturityDate}
                onChange={(e) => setMaturityDate(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Coupon Frequency
              </label>
              <select
                disabled={bondType === "ZeroCoupon"}
                value={couponFrequency}
                onChange={(e) => setCouponFrequency(e.target.value as CouponFrequency)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white disabled:bg-slate-100"
              >
                <option value="Annual">Annual</option>
                <option value="Semiannual">Semiannual</option>
                <option value="Quarterly">Quarterly</option>
                <option value="Monthly">Monthly</option>
                <option value="Zero">Zero</option>
              </select>
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Day Count</label>
              <select
                value={dayCount}
                onChange={(e) => setDayCount(e.target.value as DayCountConvention)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="ACT/ACT (ICMA)">ACT/ACT (ICMA)</option>
                <option value="ACT/ACT (ISDA)">ACT/ACT (ISDA)</option>
                <option value="ACT/360">ACT/360</option>
                <option value="ACT/365F">ACT/365F</option>
                <option value="30/360">30/360</option>
              </select>
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Compounding</label>
              <select
                value={compounding}
                onChange={(e) => setCompounding(e.target.value as CompoundingConvention)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="Annual">Annual</option>
                <option value="Semiannual">Semiannual</option>
                <option value="Quarterly">Quarterly</option>
                <option value="Monthly">Monthly</option>
                <option value="Continuous">Continuous</option>
                <option value="Simple">Simple</option>
              </select>
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Business Day Convention
              </label>
              <select
                value={bdc}
                onChange={(e) => setBdc(e.target.value as BusinessDayConvention)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="Unadjusted">Unadjusted</option>
                <option value="Following">Following</option>
                <option value="ModifiedFollowing">ModifiedFollowing</option>
                <option value="Preceding">Preceding</option>
                <option value="ModifiedPreceding">ModifiedPreceding</option>
              </select>
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Stub Convention
              </label>
              <select
                value={stubConvention}
                onChange={(e) => setStubConvention(e.target.value as StubConvention)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="ShortFront">ShortFront</option>
                <option value="LongFront">LongFront</option>
                <option value="ShortBack">ShortBack</option>
                <option value="LongBack">LongBack</option>
              </select>
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">Calendar</label>
              <select
                value={calendarName}
                onChange={(e) => setCalendarName(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="WEEKENDS_ONLY">WEEKENDS_ONLY</option>
                <option value="US_SAMPLE">US_SAMPLE</option>
              </select>
            </div>

            <div className="flex items-end pb-2">
              <label className="inline-flex items-center gap-2 text-xs font-medium text-slate-700 cursor-pointer">
                <input
                  type="checkbox"
                  checked={endOfMonth}
                  onChange={(e) => setEndOfMonth(e.target.checked)}
                  className="rounded border-slate-300 text-sky-600"
                />
                Preserve End-of-Month (EOM)
              </label>
            </div>
          </div>
        </div>

        <div className="bg-white rounded-xl border border-slate-200 shadow-sm p-5 space-y-4">
          <h3 className="text-sm font-semibold text-slate-900 border-b border-slate-100 pb-2">
            2. Valuation Market Parameters
          </h3>

          <div className="space-y-3 text-sm">
            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Pricing Date
              </label>
              <input
                type="date"
                value={pricingDate}
                onChange={(e) => setPricingDate(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
              />
            </div>

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Market Data Source
              </label>
              <div className="grid grid-cols-2 gap-2">
                <button
                  type="button"
                  onClick={() => setMarketMode("snapshot")}
                  className={`py-2 px-3 rounded-lg text-xs font-medium border ${
                    marketMode === "snapshot"
                      ? "bg-sky-50 border-sky-500 text-sky-700"
                      : "bg-white border-slate-300 text-slate-600"
                  }`}
                >
                  Snapshot / Curve
                </button>
                <button
                  type="button"
                  onClick={() => setMarketMode("direct")}
                  className={`py-2 px-3 rounded-lg text-xs font-medium border ${
                    marketMode === "direct"
                      ? "bg-sky-50 border-sky-500 text-sky-700"
                      : "bg-white border-slate-300 text-slate-600"
                  }`}
                >
                  Direct Flat Rate
                </button>
              </div>
            </div>

            {marketMode === "direct" ? (
              <div>
                <label className="block text-xs font-medium text-slate-600 mb-1">
                  Discount Rate (decimal, e.g. 0.05)
                </label>
                <input
                  type="text"
                  value={discountRate}
                  onChange={(e) => setDiscountRate(e.target.value)}
                  className="w-full border border-slate-300 rounded-lg px-3 py-2 font-mono text-xs"
                />
              </div>
            ) : (
              <>
                <div>
                  <label className="block text-xs font-medium text-slate-600 mb-1">
                    Market Snapshot ID
                  </label>
                  <select
                    value={snapshotId}
                    onChange={(e) => setSnapshotId(e.target.value)}
                    className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white font-mono"
                  >
                    {snapshots.map((s) => (
                      <option key={s.snapshot_id} value={s.snapshot_id}>
                        {s.snapshot_id} (v{s.version})
                      </option>
                    ))}
                  </select>
                </div>

                <div>
                  <label className="flex items-center gap-2 text-xs font-medium text-slate-700 mb-1 cursor-pointer">
                    <input
                      type="checkbox"
                      checked={useCurve}
                      onChange={(e) => {
                        const checked = e.target.checked;
                        setUseCurve(checked);
                        if (activeSnap) {
                          if (checked && activeSnap.yield_curves.length > 0) {
                            setRateOrCurveId(activeSnap.yield_curves[0].curve_id);
                          } else if (!checked && activeSnap.rates.length > 0) {
                            setRateOrCurveId(activeSnap.rates[0].rate_id);
                          }
                        }
                      }}
                    />
                    Discount with Yield Curve (unchecked = named rate quote)
                  </label>
                  <select
                    value={rateOrCurveId}
                    onChange={(e) => setRateOrCurveId(e.target.value)}
                    className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white font-mono"
                  >
                    {useCurve
                      ? activeSnap?.yield_curves.map((c) => (
                          <option key={c.curve_id} value={c.curve_id}>
                            {c.curve_id} ({c.interpolation})
                          </option>
                        ))
                      : activeSnap?.rates.map((r) => (
                          <option key={r.rate_id} value={r.rate_id}>
                            {r.rate_id} ({(Number(r.rate) * 100).toFixed(3)}%)
                          </option>
                        ))}
                  </select>
                </div>
              </>
            )}

            <div>
              <label className="block text-xs font-medium text-slate-600 mb-1">
                Rounding Mode
              </label>
              <select
                value={roundingMode}
                onChange={(e) => setRoundingMode(e.target.value)}
                className="w-full border border-slate-300 rounded-lg px-3 py-2 text-xs bg-white"
              >
                <option value="HalfEven">HalfEven (Banker&apos;s)</option>
                <option value="HalfUp">HalfUp</option>
                <option value="HalfDown">HalfDown</option>
                <option value="Up">Up</option>
                <option value="Down">Down</option>
                <option value="Ceiling">Ceiling</option>
                <option value="Floor">Floor</option>
              </select>
            </div>
          </div>

          <div className="pt-3 space-y-2">
            <button
              type="button"
              disabled={submitting}
              onClick={() => void handleRegisterAndPrice(true)}
              className="w-full py-2.5 px-4 rounded-lg bg-sky-600 text-white text-sm font-semibold hover:bg-sky-700 disabled:opacity-50"
            >
              {submitting ? "Calculating..." : "Register Bond & Calculate Price"}
            </button>
            <button
              type="button"
              disabled={submitting}
              onClick={() => void handleRegisterAndPrice(false)}
              className="w-full py-2 px-4 rounded-lg bg-white border border-slate-300 text-slate-700 text-xs font-medium hover:bg-slate-50 disabled:opacity-50"
            >
              Calculate Only (Inline)
            </button>
          </div>
        </div>
      </div>
    </div>
  );
}

