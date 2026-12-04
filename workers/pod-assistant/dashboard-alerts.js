export async function handleDashboardAlerts(req, db, canRead, canWrite) {
  const reply = (body, status = 200) => Response.json(body, {
    status, headers: { "Cache-Control": "private, no-store" },
  });
  const now = Math.floor(Date.now() / 1000);
  if (req.method === "GET") {
    if (!canRead) return reply({ error: "unauthorized" }, 401);
    if (!db) return reply({ error: "alert store unavailable" }, 503);
    const { results } = await db.prepare(`
      SELECT id, category, severity, title, text, detail, expiresAt
      FROM dashboard_alerts WHERE expiresAt > ?
      ORDER BY (severity = 'alert') DESC, receivedAt DESC, id LIMIT 24
    `).bind(now).all();
    return reply({ now, alerts: results });
  }
  if (req.method !== "POST") return reply({ error: "method not allowed" }, 405);
  if (!canWrite) return reply({ error: "unauthorized" }, 401);
  if (!db) return reply({ error: "alert store unavailable" }, 503);
  const reader = req.body?.getReader();
  if (!reader) return reply({ error: "missing batch" }, 400);
  const decoder = new TextDecoder();
  let raw = "", size = 0;
  while (true) {
    const { value, done } = await reader.read();
    if (done) break;
    size += value.byteLength;
    if (size > 16384) {
      await reader.cancel();
      return reply({ error: "batch too large" }, 413);
    }
    raw += decoder.decode(value, { stream: true });
  }
  let events;
  try { events = JSON.parse(raw + decoder.decode())?.alerts; }
  catch { return reply({ error: "invalid JSON" }, 400); }
  if (!Array.isArray(events) || events.length < 1 || events.length > 16) return reply({ error: "invalid batch" }, 400);
  const bounded = (value, max) => typeof value === "string" && value.length <= max;
  for (const event of events) {
    if (!event || typeof event.id !== "string" || !/^[\w.:-]{1,47}$/.test(event.id) ||
        !bounded(event.category, 32) || !event.category || !["notice", "alert"].includes(event.severity) ||
        !bounded(event.title, 64) || !bounded(event.text, 128) || !event.text || !bounded(event.detail, 128) ||
        !Number.isSafeInteger(event.expiresAt) || event.expiresAt > now + 7 * 86400) {
      return reply({ error: "invalid event" }, 400);
    }
  }
  const insert = db.prepare(`INSERT OR IGNORE INTO dashboard_alerts
    (id, category, severity, title, text, detail, expiresAt, receivedAt) VALUES (?, ?, ?, ?, ?, ?, ?, ?)`);
  const active = events.filter(event => event.expiresAt > now);
  await db.batch([
    db.prepare("DELETE FROM dashboard_alerts WHERE expiresAt <= ?").bind(now),
    ...active.map(e => insert.bind(e.id, e.category, e.severity, e.title, e.text, e.detail, e.expiresAt, now)),
  ]);
  return reply({ ok: true });
}