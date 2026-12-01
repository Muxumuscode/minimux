-- Pocket Assistant Phase 2b (the design notes)

-- Reminders: when to remind (ms, UTC); reminded = when the pod/phone last
-- took it (so the Wi-Fi pickup does not repeat one already shown).
ALTER TABLE todos ADD COLUMN remind_at INTEGER;
ALTER TABLE todos ADD COLUMN reminded INTEGER;
CREATE INDEX IF NOT EXISTS todos_remind ON todos (status, remind_at);

-- Search by meaning: 1 once the fact's embedding is in Vectorize (pod-facts).
ALTER TABLE facts ADD COLUMN embedded INTEGER DEFAULT 0;

-- The memory model's cost per local day (added to the spending totals).
CREATE TABLE IF NOT EXISTS spend (
  day TEXT PRIMARY KEY, calls INTEGER DEFAULT 0, usd REAL DEFAULT 0);