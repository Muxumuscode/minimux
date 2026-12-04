CREATE TABLE IF NOT EXISTS dashboard_alerts (
  id TEXT PRIMARY KEY,
  category TEXT NOT NULL,
  severity TEXT NOT NULL,
  title TEXT NOT NULL,
  text TEXT NOT NULL,
  detail TEXT NOT NULL,
  expiresAt INTEGER NOT NULL,
  receivedAt INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS dashboard_alert_expiry ON dashboard_alerts(expiresAt);