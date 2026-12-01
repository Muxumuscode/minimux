-- Pocket Assistant Phase 3 (the design notes): where each write
-- came from. pod = learned from a conversation with the pod; claude = the
-- Claude connector (workers/pod-mcp); app = Pocket Link.
ALTER TABLE facts ADD COLUMN origin TEXT DEFAULT 'pod';
ALTER TABLE todos ADD COLUMN origin TEXT DEFAULT 'pod';
ALTER TABLE pending ADD COLUMN origin TEXT DEFAULT 'pod';