BEGIN;
SET LOCAL search_path = pg_catalog;

-- Rank identities and their order survive balance changes. Publish a complete
-- new set of thresholds in one migration, keeping prior revisions for audit.
CREATE TABLE economy.rank_definitions (
    rank_no integer PRIMARY KEY CHECK (rank_no > 0),
    rank_id text UNIQUE NOT NULL CHECK (rank_id ~ '^[a-z_]{1,32}$'),
    name_ru text NOT NULL,
    name_en text NOT NULL,
    icon text GENERATED ALWAYS AS ('assets/ranks/badges.svg#' || rank_id) STORED
);
CREATE TABLE economy.rank_rules (
    revision integer NOT NULL CHECK (revision > 0),
    rank_no integer NOT NULL REFERENCES economy.rank_definitions,
    required_xp bigint NOT NULL CHECK (required_xp >= 0),
    credits bigint NOT NULL CHECK (credits >= 0),
    PRIMARY KEY (revision, rank_no),
    UNIQUE (revision, required_xp),
    CHECK ((rank_no = 1) = (required_xp = 0))
);

-- Publish each revision with one INSERT. Reject gaps and inverted thresholds
-- before they can skip a promotion or unlock an unintended store offer.
CREATE FUNCTION economy.check_rank_revision() RETURNS trigger
LANGUAGE plpgsql SET search_path = pg_catalog AS $$
BEGIN
    IF (SELECT count(*) FROM batch) <> (SELECT count(*) FROM economy.rank_definitions)
       OR (SELECT count(DISTINCT revision) FROM batch) <> 1
       OR EXISTS (
           SELECT 1 FROM (
               SELECT rank_no, row_number() OVER w AS position,
                      required_xp, lag(required_xp) OVER w AS prior
               FROM batch WINDOW w AS (ORDER BY rank_no)
           ) r WHERE r.rank_no <> r.position OR r.required_xp <= r.prior
       ) THEN
        RAISE EXCEPTION 'Invalid progression revision' USING ERRCODE = '23514';
    END IF;
    RETURN NULL;
END;
$$;
CREATE TRIGGER validate_rank_rules AFTER INSERT ON economy.rank_rules
    REFERENCING NEW TABLE AS batch FOR EACH STATEMENT EXECUTE FUNCTION economy.check_rank_revision();

INSERT INTO economy.rank_definitions (rank_no, rank_id, name_ru, name_en) VALUES
    (1,  'recruit',          'Новобранец',              'Recruit'),
    (2,  'private',          'Рядовой',                 'Private'),
    (3,  'corporal',         'Ефрейтор',                'Corporal'),
    (4,  'junior_sergeant',  'Младший сержант',         'Junior Sergeant'),
    (5,  'sergeant',         'Сержант',                 'Sergeant'),
    (6,  'senior_sergeant',  'Старший сержант',         'Senior Sergeant'),
    (7,  'master_sergeant',  'Старшина',                'Master Sergeant'),
    (8,  'warrant_officer',  'Прапорщик',               'Warrant Officer'),
    (9,  'chief_warrant',    'Старший прапорщик',       'Chief Warrant Officer'),
    (10, 'junior_lieutenant','Младший лейтенант',       'Junior Lieutenant'),
    (11, 'lieutenant',       'Лейтенант',               'Lieutenant'),
    (12, 'senior_lieutenant','Старший лейтенант',       'Senior Lieutenant'),
    (13, 'captain',          'Капитан',                 'Captain'),
    (14, 'major',            'Майор',                   'Major'),
    (15, 'lieutenant_colonel','Подполковник',           'Lieutenant Colonel'),
    (16, 'colonel',          'Полковник',               'Colonel'),
    (17, 'brigadier',        'Бригадир',                'Brigadier'),
    (18, 'major_general',    'Генерал-майор',           'Major General'),
    (19, 'lieutenant_general','Генерал-лейтенант',      'Lieutenant General'),
    (20, 'general',          'Генерал',                 'General'),
    (21, 'field_marshal',    'Фельдмаршал',             'Field Marshal'),
    (22, 'marshal',          'Маршал',                  'Marshal'),
    (23, 'commander',        'Командующий',             'Commander'),
    (24, 'high_commander',   'Главнокомандующий',       'High Commander'),
    (25, 'strategist',       'Стратег',                 'Strategist'),
    (26, 'grand_strategist', 'Великий стратег',         'Grand Strategist'),
    (27, 'vanguard',         'Авангард',                'Vanguard'),
    (28, 'champion',         'Чемпион',                 'Champion'),
    (29, 'hero',             'Герой',                   'Hero'),
    (30, 'legend',           'Легенда',                 'Legend');

INSERT INTO economy.rank_rules (revision, rank_no, required_xp, credits)
SELECT 1, n, threshold, CASE WHEN n = 1 THEN 0 ELSE n * 25 END
FROM unnest(ARRAY[
        0,   10,    60,   160,   300,    500,    750,   1100,   1500,   2000,
     2600, 3300,  4100,  5000,  6000,   7200,   8600,  10200,  12000,  14000,
    16200,18600, 21200, 24000, 27000,  30500,  34500,  39000,  44000,  50000
]) WITH ORDINALITY AS t(threshold, n);

CREATE TABLE economy.progression (
    account_id uuid PRIMARY KEY REFERENCES economy.accounts,
    xp bigint NOT NULL DEFAULT 0 CHECK (xp >= 0),
    rank_no integer NOT NULL DEFAULT 1 REFERENCES economy.rank_definitions
);
CREATE TABLE economy.match_rewards (
    match_id uuid NOT NULL REFERENCES kinetik_results.match_results,
    account_id uuid NOT NULL REFERENCES economy.accounts,
    recorded_at timestamptz NOT NULL DEFAULT transaction_timestamp(),
    kills integer NOT NULL CHECK (kills BETWEEN 0 AND 1000),
    deaths integer NOT NULL CHECK (deaths BETWEEN 0 AND 1000),
    -- 1,000 eliminations plus remaining health lost by up to 15 opponents.
    damage integer NOT NULL CHECK (damage BETWEEN kills AND 101500),
    won boolean NOT NULL,
    reason text NOT NULL CHECK (reason IN ('played', 'inactive', 'daily_limit')),
    xp bigint NOT NULL CHECK (xp >= 0),
    credits bigint NOT NULL CHECK (credits >= 0),
    revision integer NOT NULL,
    rank_no integer NOT NULL,
    PRIMARY KEY (match_id, account_id),
    FOREIGN KEY (revision, rank_no) REFERENCES economy.rank_rules
);
CREATE INDEX reward_history ON economy.match_rewards (account_id, recorded_at DESC, match_id);
CREATE INDEX rewarded_matches ON economy.match_rewards (account_id, recorded_at) WHERE reason = 'played';

-- The key intentionally excludes the revision. Changing thresholds does not
-- entitle an account to a second promotion to a rank it has already reached.
CREATE TABLE economy.promotions (
    account_id uuid NOT NULL,
    match_id uuid NOT NULL,
    rank_no integer NOT NULL REFERENCES economy.rank_definitions,
    credits bigint NOT NULL CHECK (credits >= 0),
    PRIMARY KEY (account_id, rank_no),
    FOREIGN KEY (match_id, account_id) REFERENCES economy.match_rewards
);

CREATE FUNCTION economy.rank_order(p_account uuid) RETURNS integer
LANGUAGE sql STABLE STRICT SET search_path = pg_catalog AS $$
    SELECT coalesce(p.rank_no, 1)
    FROM economy.accounts a LEFT JOIN economy.progression p ON p.account_id = a.id
    WHERE a.id = p_account
$$;

-- Internal only. The backend resolves accounts from authorized seats and
-- passes validated per-player totals while inserting the immutable result.
CREATE FUNCTION economy.reward(p_match uuid, p_account uuid, p_kills integer,
                              p_deaths integer, p_damage integer, p_won boolean)
RETURNS void LANGUAGE plpgsql SET search_path = pg_catalog AS $$
DECLARE
    current_state economy.progression%ROWTYPE;
    previous economy.match_rewards%ROWTYPE;
    active_revision integer;
    rule record;
    earned_xp bigint := 0;
    earned_credits bigint := 0;
    reward_reason text;
    day_start timestamptz := date_trunc('day', transaction_timestamp(), 'UTC');
    final_rank integer;
BEGIN
    PERFORM 1 FROM economy.accounts WHERE id = p_account FOR UPDATE;
    IF NOT FOUND THEN RAISE EXCEPTION 'Unknown account'; END IF;
    INSERT INTO economy.progression(account_id) VALUES (p_account) ON CONFLICT DO NOTHING;
    SELECT * INTO STRICT current_state FROM economy.progression WHERE account_id = p_account;
    SELECT * INTO previous FROM economy.match_rewards WHERE account_id = p_account AND match_id = p_match;
    IF FOUND THEN
        IF (previous.kills, previous.deaths, previous.damage, previous.won)
            IS DISTINCT FROM (p_kills, p_deaths, p_damage, p_won) THEN
            RAISE EXCEPTION 'Conflicting reward input';
        END IF;
        RETURN;
    END IF;

    IF p_damage = 0 AND NOT p_won THEN
        reward_reason := 'inactive';
    ELSIF (SELECT count(*) FROM economy.match_rewards
           WHERE account_id = p_account AND reason = 'played'
             AND recorded_at >= day_start AND recorded_at < day_start + interval '24 hours') >= 20 THEN
        reward_reason := 'daily_limit';
    ELSE
        reward_reason := 'played';
        earned_xp := 10 + least(p_kills, 5) * 5 + least(p_damage / 25, 20)
                     + CASE WHEN p_won THEN 10 ELSE 0 END;
        earned_credits := 100;
    END IF;

    SELECT max(revision) INTO active_revision FROM economy.rank_rules;
    SELECT greatest(current_state.rank_no, max(rank_no)) INTO final_rank
    FROM economy.rank_rules WHERE revision = active_revision AND required_xp <= current_state.xp + earned_xp;
    IF earned_xp = 0 THEN final_rank := current_state.rank_no; END IF;
    INSERT INTO economy.match_rewards
        (match_id, account_id, kills, deaths, damage, won, reason, xp, credits, revision, rank_no)
    VALUES (p_match, p_account, p_kills, p_deaths, p_damage, p_won, reward_reason,
            earned_xp, earned_credits, active_revision, final_rank);
    IF earned_xp = 0 THEN RETURN; END IF;
    PERFORM economy.post(p_account, 'credits', earned_credits, 'match', p_match::text,
                         'match:' || p_match, p_match);
    FOR rule IN
        SELECT r.rank_no, d.rank_id, r.credits
        FROM economy.rank_rules r JOIN economy.rank_definitions d USING (rank_no)
        WHERE r.revision = active_revision AND r.rank_no > current_state.rank_no AND r.rank_no <= final_rank
        ORDER BY r.rank_no
    LOOP
        INSERT INTO economy.promotions(account_id, match_id, rank_no, credits)
            VALUES (p_account, p_match, rule.rank_no, rule.credits);
        IF rule.credits > 0 THEN
            PERFORM economy.post(p_account, 'credits', rule.credits, 'promotion', rule.rank_id,
                                 'rank:' || rule.rank_id, p_match);
        END IF;
    END LOOP;
    UPDATE economy.progression SET xp = xp + earned_xp, rank_no = final_rank WHERE account_id = p_account;
END;
$$;

CREATE FUNCTION economy.progress(p_account uuid) RETURNS jsonb
LANGUAGE sql STABLE STRICT SET search_path = pg_catalog AS $$
    SELECT jsonb_build_object(
        'xp', coalesce(p.xp, 0), 'rankOrder', d.rank_no, 'rankId', d.rank_id,
        'name', jsonb_build_object('ru', d.name_ru, 'en', d.name_en), 'icon', d.icon,
        'nextXp', (SELECT required_xp FROM economy.rank_rules
                   WHERE revision = (SELECT max(revision) FROM economy.rank_rules) AND rank_no = d.rank_no + 1),
        'history', coalesce((
            SELECT jsonb_agg(jsonb_build_object(
                'matchId', h.match_id, 'reason', h.reason, 'xp', h.xp, 'credits', h.credits,
                'revision', h.revision, 'recordedAt', h.recorded_at,
                'promotions', coalesce((
                    SELECT jsonb_agg(jsonb_build_object('rankId', r.rank_id, 'credits', b.credits) ORDER BY b.rank_no)
                    FROM economy.promotions b JOIN economy.rank_definitions r USING (rank_no)
                    WHERE b.account_id = p_account AND b.match_id = h.match_id
                ), '[]'::jsonb)
            ) ORDER BY h.recorded_at DESC, h.match_id)
            FROM (SELECT * FROM economy.match_rewards WHERE account_id = p_account
                  ORDER BY recorded_at DESC, match_id LIMIT 20) h
        ), '[]'::jsonb)
    )
    FROM economy.accounts a LEFT JOIN economy.progression p ON p.account_id = a.id
    JOIN economy.rank_definitions d ON d.rank_no = coalesce(p.rank_no, 1)
    WHERE a.id = p_account
$$;
COMMIT;
