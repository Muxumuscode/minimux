-- MiniMux Phase 4a (the design notes): each to-do's twin in the
-- Google Tasks list "MiniMux", so done on either side is done on both.
ALTER TABLE todos ADD COLUMN google_id TEXT;