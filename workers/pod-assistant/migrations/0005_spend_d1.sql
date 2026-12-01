-- Cloudflare free-plan check (the design notes, 2026-11-27): the
-- spending totals move from KV (5 writes per question, KV allows 1,000 a day
-- for the whole account) to D1 (one row update per question).
-- One row per local day and model; periods are summed from the days.
CREATE TABLE IF NOT EXISTS ask_spend (
  day TEXT NOT NULL, model TEXT NOT NULL,
  asks INTEGER DEFAULT 0, free INTEGER DEFAULT 0, paid INTEGER DEFAULT 0,
  failed INTEGER DEFAULT 0, searches INTEGER DEFAULT 0, usd REAL DEFAULT 0,
  PRIMARY KEY (day, model));

-- Characters spoken by the Aura voice per UTC day (Workers AI counts in UTC),
-- so it hands over to Kokoro before the free neuron allowance is used up.
CREATE TABLE IF NOT EXISTS voice_use (
  day TEXT PRIMARY KEY, chars INTEGER DEFAULT 0);