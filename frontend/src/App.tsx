import { useEffect, useState } from "react";
import { fetchHealth } from "./api/client";
import { NavSidebar, type PageKey } from "./components/NavSidebar";
import { BondPricingPage } from "./pages/BondPricingPage";
import { BulkPricingPage } from "./pages/BulkPricingPage";
import { CashFlowsPage } from "./pages/CashFlowsPage";
import { DashboardPage } from "./pages/DashboardPage";
import { PerformancePage } from "./pages/PerformancePage";
import { PricingResultsPage } from "./pages/PricingResultsPage";
import { SensitivityPage } from "./pages/SensitivityPage";
import type { HealthResponse, PricingResponseEnvelope } from "./types/api";

export function App() {
  const [activePage, setActivePage] = useState<PageKey>("dashboard");
  const [selectedBondId, setSelectedBondId] = useState<string | undefined>(undefined);
  const [latestPricing, setLatestPricing] = useState<PricingResponseEnvelope | null>(null);
  const [health, setHealth] = useState<HealthResponse | null>(null);
  const [healthError, setHealthError] = useState<string | null>(null);

  useEffect(() => {
    let mounted = true;
    const pollHealth = async () => {
      try {
        const h = await fetchHealth();
        if (mounted) {
          setHealth(h);
          setHealthError(null);
        }
      } catch (e) {
        if (mounted) {
          setHealth(null);
          setHealthError(e instanceof Error ? e.message : "Backend unreachable");
        }
      }
    };
    void pollHealth();
    const id = setInterval(() => void pollHealth(), 15000);
    return () => {
      mounted = false;
      clearInterval(id);
    };
  }, []);

  const navigate = (page: PageKey, bondId?: string) => {
    if (bondId) setSelectedBondId(bondId);
    setActivePage(page);
  };

  return (
    <div className="min-h-screen flex bg-slate-50 text-slate-900">
      <NavSidebar
        active={activePage}
        onSelect={(p) => setActivePage(p)}
        health={health}
        healthError={healthError}
      />
      <main className="flex-1 p-6 lg:p-8 max-w-7xl mx-auto w-full">
        {activePage === "dashboard" && <DashboardPage onNavigate={navigate} />}
        {activePage === "bond-pricing" && (
          <BondPricingPage
            onPricingComplete={(env) => {
              setLatestPricing(env);
              setSelectedBondId(env.result.bond_id);
              setActivePage("pricing-results");
            }}
          />
        )}
        {activePage === "pricing-results" && (
          <PricingResultsPage
            latest={latestPricing}
            onSelectEnvelope={(env) => setLatestPricing(env)}
            onNavigate={navigate}
          />
        )}
        {activePage === "cash-flows" && <CashFlowsPage initialBondId={selectedBondId} />}
        {activePage === "sensitivity" && <SensitivityPage initialBondId={selectedBondId} />}
        {activePage === "bulk-pricing" && <BulkPricingPage />}
        {activePage === "performance" && <PerformancePage />}
      </main>
    </div>
  );
}

export default App;

