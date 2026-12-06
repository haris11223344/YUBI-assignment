-- Sample Evaluation Dataset (explicitly labeled as evaluation/reference fixtures)

INSERT INTO market_data_snapshots (
    snapshot_id, version, source, as_of_timestamp, max_staleness_seconds
) VALUES (
    'EVAL-SNAP-2026-01', 1, 'YUBI_EVALUATION_DATASET', '2026-01-15T10:00:00Z', 315360000
)
ON CONFLICT (snapshot_id) DO NOTHING;

INSERT INTO market_data (
    snapshot_id, rate_id, rate_value, source, as_of_timestamp
) VALUES
    ('EVAL-SNAP-2026-01', 'USD_TREASURY_5Y', 0.047500000000, 'YUBI_EVALUATION_DATASET', '2026-01-15T10:00:00Z'),
    ('EVAL-SNAP-2026-01', 'USD_CORP_AA_10Y', 0.056500000000, 'YUBI_EVALUATION_DATASET', '2026-01-15T10:00:00Z'),
    ('EVAL-SNAP-2026-01', 'USD_ZERO_3Y', 0.045000000000, 'YUBI_EVALUATION_DATASET', '2026-01-15T10:00:00Z')
ON CONFLICT (snapshot_id, rate_id) DO NOTHING;

INSERT INTO yield_curves (
    snapshot_id, curve_id, version, currency, compounding, interpolation, extrapolation, points_json
) VALUES (
    'EVAL-SNAP-2026-01',
    'USD_EVAL_CURVE',
    1,
    'USD',
    'Semiannual',
    'LogLinearDiscount',
    'Flat',
    '[
        {"tenor_years": "0.25", "rate": "0.0435"},
        {"tenor_years": "1.0",  "rate": "0.0445"},
        {"tenor_years": "2.0",  "rate": "0.0455"},
        {"tenor_years": "5.0",  "rate": "0.0475"},
        {"tenor_years": "10.0", "rate": "0.0510"},
        {"tenor_years": "30.0", "rate": "0.0535"}
    ]'::jsonb
)
ON CONFLICT (snapshot_id, curve_id) DO NOTHING;

INSERT INTO bonds (
    bond_id, bond_type, face_value, coupon_rate, redemption_value,
    issue_date, maturity_date, coupon_frequency, day_count,
    business_day_convention, compounding, end_of_month, stub_convention,
    currency, calendar_name, canonical_terms_hash
) VALUES
    (
        'EVAL-UST-5Y-5PCT', 'FixedRate', 1000.000000000000, 0.050000000000, 1000.000000000000,
        '2024-01-15', '2029-01-15', 'Semiannual', 'ACT/ACT (ICMA)',
        'Following', 'Semiannual', FALSE, 'ShortFront',
        'USD', 'WEEKENDS_ONLY', 'eval-seed-ust-5y'
    ),
    (
        'EVAL-CORP-10Y-625', 'FixedRate', 1000.000000000000, 0.062500000000, 1000.000000000000,
        '2024-03-01', '2034-03-01', 'Quarterly', '30/360',
        'ModifiedFollowing', 'Quarterly', TRUE, 'ShortFront',
        'USD', 'US_SAMPLE', 'eval-seed-corp-10y'
    ),
    (
        'EVAL-ZCB-3Y', 'ZeroCoupon', 1000.000000000000, 0.000000000000, 1000.000000000000,
        '2025-01-15', '2028-01-15', 'Zero', 'ACT/365F',
        'Unadjusted', 'Continuous', FALSE, 'ShortFront',
        'USD', 'WEEKENDS_ONLY', 'eval-seed-zcb-3y'
    )
ON CONFLICT (bond_id) DO NOTHING;

INSERT INTO system_audit_logs (request_id, event_type, severity, message, details_json)
VALUES (
    NULL,
    'SEED_LOADED',
    'INFO',
    'Sample evaluation bond instruments and market-data snapshot initialized',
    '{"snapshot_id": "EVAL-SNAP-2026-01", "bond_count": 3}'::jsonb
);

