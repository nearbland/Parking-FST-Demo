CREATE TABLE events (id INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER NOT NULL, topic TEXT NOT NULL, payload TEXT NOT NULL);
CREATE TABLE sqlite_sequence(name,seq);
CREATE INDEX idx_events_topic_ts ON events(topic, ts);
CREATE TABLE ts_queue (id INTEGER PRIMARY KEY AUTOINCREMENT, created_at TEXT NOT NULL, libres INTEGER, lux INTEGER, eclairage INTEGER, barriere INTEGER);
