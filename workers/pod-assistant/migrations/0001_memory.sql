-- Pocket Assistant Phase 2a: memory and to-dos
CREATE TABLE IF NOT EXISTS profile (id INTEGER PRIMARY KEY CHECK (id = 1), text TEXT NOT NULL, updated INTEGER);
CREATE TABLE IF NOT EXISTS facts (
  id INTEGER PRIMARY KEY AUTOINCREMENT, topic TEXT, text TEXT NOT NULL,
  important INTEGER DEFAULT 0, sensitive INTEGER DEFAULT 0,
  valid_from INTEGER, valid_until INTEGER, source INTEGER,
  status TEXT DEFAULT 'active', created INTEGER, updated INTEGER);
CREATE INDEX IF NOT EXISTS facts_status ON facts(status);
CREATE TABLE IF NOT EXISTS todos (
  id INTEGER PRIMARY KEY AUTOINCREMENT, text TEXT NOT NULL, due TEXT,
  status TEXT DEFAULT 'open', source INTEGER, created INTEGER, done_at INTEGER);
CREATE TABLE IF NOT EXISTS talks (
  id INTEGER PRIMARY KEY AUTOINCREMENT, at INTEGER, heard TEXT, reply TEXT,
  lang TEXT, skip INTEGER DEFAULT 0, learned INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS pending (
  id INTEGER PRIMARY KEY AUTOINCREMENT, action TEXT, payload TEXT, reason TEXT,
  created INTEGER, status TEXT DEFAULT 'waiting');