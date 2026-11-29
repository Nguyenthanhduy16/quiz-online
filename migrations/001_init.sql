CREATE TABLE users (
    id INTEGER PRIMARY KEY CHECK (id BETWEEN 1 AND 9007199254740991),
    username TEXT NOT NULL UNIQUE CHECK (
        length(username) BETWEEN 3 AND 32
        AND username NOT GLOB '*[^a-z0-9_]*'
        AND instr(username, char(0)) = 0
    ),
    password_algorithm TEXT NOT NULL CHECK (password_algorithm = 'pbkdf2_hmac_sha256'),
    password_iterations INTEGER NOT NULL CHECK (password_iterations > 0),
    password_salt BLOB NOT NULL CHECK (length(password_salt) = 16),
    password_hash BLOB NOT NULL CHECK (length(password_hash) = 32),
    created_at_ms INTEGER NOT NULL
) STRICT;

CREATE TABLE questions (
    id INTEGER PRIMARY KEY CHECK (id BETWEEN 1 AND 9007199254740991),
    text TEXT NOT NULL CHECK (length(CAST(text AS BLOB)) BETWEEN 1 AND 1024),
    option_a TEXT NOT NULL CHECK (length(CAST(option_a AS BLOB)) BETWEEN 1 AND 256),
    option_b TEXT NOT NULL CHECK (length(CAST(option_b AS BLOB)) BETWEEN 1 AND 256),
    option_c TEXT NOT NULL CHECK (length(CAST(option_c AS BLOB)) BETWEEN 1 AND 256),
    option_d TEXT NOT NULL CHECK (length(CAST(option_d AS BLOB)) BETWEEN 1 AND 256),
    correct_choice TEXT NOT NULL CHECK (correct_choice IN ('A', 'B', 'C', 'D')),
    active INTEGER NOT NULL CHECK (active IN (0, 1)),
    updated_at_ms INTEGER NOT NULL
) STRICT;

CREATE TABLE rooms (
    id INTEGER PRIMARY KEY CHECK (id BETWEEN 1 AND 9007199254740991),
    owner_id INTEGER NOT NULL REFERENCES users(id),
    state TEXT NOT NULL CHECK (state IN ('WAITING', 'RUNNING', 'FINISHED')),
    question_count INTEGER NOT NULL CHECK (question_count BETWEEN 1 AND 50),
    duration_sec INTEGER NOT NULL CHECK (duration_sec BETWEEN 30 AND 7200),
    capacity INTEGER NOT NULL CHECK (capacity = 32),
    created_at_ms INTEGER NOT NULL,
    started_at_ms INTEGER,
    ends_at_ms INTEGER,
    finished_at_ms INTEGER,
    finish_reason TEXT CHECK (finish_reason IN ('DEADLINE', 'SERVER_RESTART')),
    CHECK (
        (state = 'WAITING' AND started_at_ms IS NULL AND ends_at_ms IS NULL
            AND finished_at_ms IS NULL AND finish_reason IS NULL)
        OR (state = 'RUNNING' AND started_at_ms IS NOT NULL AND ends_at_ms IS NOT NULL
            AND finished_at_ms IS NULL AND finish_reason IS NULL)
        OR (state = 'FINISHED' AND started_at_ms IS NOT NULL AND ends_at_ms IS NOT NULL
            AND finished_at_ms IS NOT NULL AND finish_reason IS NOT NULL)
    )
) STRICT;

CREATE INDEX rooms_by_state ON rooms(state, id);
CREATE INDEX rooms_by_owner ON rooms(owner_id, state);

CREATE TABLE room_members (
    room_id INTEGER NOT NULL REFERENCES rooms(id),
    user_id INTEGER NOT NULL REFERENCES users(id),
    joined_at_ms INTEGER NOT NULL,
    PRIMARY KEY (room_id, user_id)
) STRICT;

CREATE INDEX room_members_by_user ON room_members(user_id);

CREATE TABLE room_questions (
    room_id INTEGER NOT NULL REFERENCES rooms(id),
    question_id INTEGER NOT NULL CHECK (question_id BETWEEN 1 AND 9007199254740991),
    ordinal INTEGER NOT NULL CHECK (ordinal BETWEEN 1 AND 50),
    source_question_id INTEGER NOT NULL CHECK (source_question_id BETWEEN 1 AND 9007199254740991),
    text TEXT NOT NULL CHECK (length(CAST(text AS BLOB)) BETWEEN 1 AND 1024),
    option_a TEXT NOT NULL CHECK (length(CAST(option_a AS BLOB)) BETWEEN 1 AND 256),
    option_b TEXT NOT NULL CHECK (length(CAST(option_b AS BLOB)) BETWEEN 1 AND 256),
    option_c TEXT NOT NULL CHECK (length(CAST(option_c AS BLOB)) BETWEEN 1 AND 256),
    option_d TEXT NOT NULL CHECK (length(CAST(option_d AS BLOB)) BETWEEN 1 AND 256),
    correct_choice TEXT NOT NULL CHECK (correct_choice IN ('A', 'B', 'C', 'D')),
    PRIMARY KEY (room_id, question_id),
    UNIQUE (room_id, ordinal)
) STRICT;

CREATE TABLE attempts (
    id INTEGER PRIMARY KEY CHECK (id BETWEEN 1 AND 9007199254740991),
    user_id INTEGER NOT NULL REFERENCES users(id),
    mode TEXT NOT NULL CHECK (mode IN ('PRACTICE', 'ROOM')),
    room_id INTEGER REFERENCES rooms(id),
    status TEXT NOT NULL CHECK (status IN ('ACTIVE', 'SUBMITTED', 'EXPIRED', 'ABORTED')),
    question_count INTEGER NOT NULL CHECK (question_count BETWEEN 1 AND 50),
    started_at_ms INTEGER NOT NULL,
    ends_at_ms INTEGER NOT NULL,
    finalized_at_ms INTEGER,
    correct_count INTEGER,
    abort_reason TEXT CHECK (abort_reason = 'SERVER_RESTART'),
    CHECK ((mode = 'PRACTICE' AND room_id IS NULL) OR (mode = 'ROOM' AND room_id IS NOT NULL)),
    CHECK (
        (status = 'ACTIVE' AND finalized_at_ms IS NULL AND correct_count IS NULL AND abort_reason IS NULL)
        OR (status IN ('SUBMITTED', 'EXPIRED') AND finalized_at_ms IS NOT NULL
            AND correct_count IS NOT NULL AND correct_count BETWEEN 0 AND question_count
            AND abort_reason IS NULL)
        OR (status = 'ABORTED' AND finalized_at_ms IS NOT NULL AND correct_count IS NULL
            AND abort_reason IS NOT NULL)
    ),
    UNIQUE (room_id, user_id)
) STRICT;

CREATE INDEX attempts_by_user ON attempts(user_id, id);
CREATE INDEX attempts_by_room ON attempts(room_id, status);
CREATE UNIQUE INDEX one_active_practice ON attempts(user_id)
    WHERE mode = 'PRACTICE' AND status = 'ACTIVE';

CREATE TABLE attempt_questions (
    attempt_id INTEGER NOT NULL REFERENCES attempts(id),
    question_id INTEGER NOT NULL CHECK (question_id BETWEEN 1 AND 9007199254740991),
    ordinal INTEGER NOT NULL CHECK (ordinal BETWEEN 1 AND 50),
    source_question_id INTEGER NOT NULL CHECK (source_question_id BETWEEN 1 AND 9007199254740991),
    text TEXT NOT NULL CHECK (length(CAST(text AS BLOB)) BETWEEN 1 AND 1024),
    option_a TEXT NOT NULL CHECK (length(CAST(option_a AS BLOB)) BETWEEN 1 AND 256),
    option_b TEXT NOT NULL CHECK (length(CAST(option_b AS BLOB)) BETWEEN 1 AND 256),
    option_c TEXT NOT NULL CHECK (length(CAST(option_c AS BLOB)) BETWEEN 1 AND 256),
    option_d TEXT NOT NULL CHECK (length(CAST(option_d AS BLOB)) BETWEEN 1 AND 256),
    correct_choice TEXT NOT NULL CHECK (correct_choice IN ('A', 'B', 'C', 'D')),
    PRIMARY KEY (attempt_id, question_id),
    UNIQUE (attempt_id, ordinal)
) STRICT;

CREATE TABLE answers (
    attempt_id INTEGER NOT NULL,
    question_id INTEGER NOT NULL,
    choice TEXT NOT NULL CHECK (choice IN ('A', 'B', 'C', 'D')),
    saved_at_ms INTEGER NOT NULL,
    PRIMARY KEY (attempt_id, question_id),
    FOREIGN KEY (attempt_id, question_id) REFERENCES attempt_questions(attempt_id, question_id)
) STRICT;
