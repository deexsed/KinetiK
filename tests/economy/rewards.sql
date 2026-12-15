-- Run in a disposable database with migrations 001 through 003 installed.
-- The SQL layer receives validated totals. Wire validation belongs to the
-- result contract tests and to the end-to-end HTTPS delivery test.
BEGIN;
SET LOCAL search_path = pg_catalog;
SET LOCAL plpgsql.check_asserts = on;
DO $$
DECLARE
    player uuid;
    opponent uuid;
    first_match uuid := gen_random_uuid();
    second_match uuid := gen_random_uuid();
    later_match uuid;
    profile jsonb;
BEGIN
    INSERT INTO economy.accounts(nickname) VALUES ('Вихрь') RETURNING id INTO player;
    INSERT INTO economy.accounts(nickname) VALUES ('Маяк') RETURNING id INTO opponent;
    INSERT INTO kinetik_results.match_results VALUES (first_match, 'a'), (second_match, 'b');
    ASSERT economy.rank_order(player) = 1 AND economy.rank_order(gen_random_uuid()) IS NULL;
    ASSERT economy.progress(player) @> '{"xp":0,"rankId":"recruit","nextXp":10,"history":[]}';
    ASSERT economy.progress(gen_random_uuid()) IS NULL;

    PERFORM economy.reward(first_match, player, 0, 1, 1, false);
    profile := economy.progress(player);
    ASSERT profile @> '{"xp":10,"rankOrder":2,"rankId":"private","nextXp":60,"name":{"ru":"Рядовой"},
        "history":[{"revision":1,"xp":10,"credits":100,"promotions":[{"rankId":"private","credits":50}]}]}';
    ASSERT economy.rank_order(player) = 2;
    ASSERT (SELECT balance = 150 FROM economy.wallet WHERE account_id = player);
    ASSERT (SELECT count(*) = 2 AND sum(amount) = 150 AND bool_and(correlation_id = first_match)
            FROM economy.ledger WHERE account_id = player);
    PERFORM economy.reward(first_match, player, 0, 1, 1, false);
    BEGIN
        PERFORM economy.reward(first_match, player, 0, 1, 99, false);
        RAISE EXCEPTION 'Conflicting input accepted' USING ERRCODE = '22023';
    EXCEPTION WHEN raise_exception THEN
        ASSERT SQLERRM = 'Conflicting reward input';
    END;
    ASSERT economy.progress(player) = profile;
    ASSERT (SELECT count(*) = 2 FROM economy.ledger WHERE account_id = player);

    -- Failure of the promotion payment must also undo the preceding match
    -- payment, XP, history and rank. Force a bigint overflow on the last step.
    PERFORM economy.post(opponent, 'credits', 9223372036854775707, 'test', 'limit', 'test:limit', first_match);
    BEGIN
        PERFORM economy.reward(first_match, opponent, 5, 0, 500, true);
        RAISE EXCEPTION 'Partial promotion committed';
    EXCEPTION WHEN numeric_value_out_of_range THEN NULL;
    END;
    ASSERT economy.rank_order(opponent) = 1;
    ASSERT NOT EXISTS (SELECT FROM economy.match_rewards WHERE account_id = opponent);
    ASSERT (SELECT count(*) = 1 FROM economy.ledger WHERE account_id = opponent);
    ASSERT (SELECT balance = 9223372036854775707 FROM economy.wallet WHERE account_id = opponent);
    PERFORM economy.post(opponent, 'credits', -9223372036854775707, 'test', 'reset', 'test:reset', first_match);
    PERFORM economy.reward(first_match, opponent, 1000, 0, 100000, true);
    ASSERT economy.progress(opponent) @> '{"xp":65,"rankOrder":3,"nextXp":160}';
    ASSERT (SELECT balance = 225 FROM economy.wallet WHERE account_id = opponent);
    ASSERT (SELECT count(*) = 2 FROM economy.promotions WHERE account_id = opponent);

    BEGIN
        INSERT INTO economy.rank_rules VALUES (2, 1, 0, 0);
        RAISE EXCEPTION 'Incomplete revision accepted';
    EXCEPTION WHEN check_violation THEN NULL;
    END;
    BEGIN
        INSERT INTO economy.rank_rules
            SELECT 2, rank_no, CASE WHEN rank_no = 2 THEN 100 ELSE required_xp END, credits
            FROM economy.rank_rules WHERE revision = 1;
        RAISE EXCEPTION 'Inverted thresholds accepted';
    EXCEPTION WHEN check_violation THEN NULL;
    END;
    INSERT INTO economy.rank_rules SELECT 2, rank_no, required_xp * 100, credits * 2
        FROM economy.rank_rules WHERE revision = 1;
    PERFORM economy.reward(second_match, player, 0, 0, 0, false);
    PERFORM economy.reward(second_match, opponent, 0, 0, 1, false);
    ASSERT economy.progress(player) @> '{"xp":10,"rankOrder":2,"history":[{"reason":"inactive","xp":0}]}';
    ASSERT economy.progress(opponent) @> '{"xp":75,"rankOrder":3,"nextXp":16000,
        "history":[{"revision":1},{"revision":2,"promotions":[]}]}';
    ASSERT (SELECT balance = 325 FROM economy.wallet WHERE account_id = opponent);
    ASSERT (SELECT count(*) = 2 FROM economy.promotions WHERE account_id = opponent);

    FOR number IN 2..21 LOOP
        later_match := gen_random_uuid();
        INSERT INTO kinetik_results.match_results VALUES (later_match, 'c');
        PERFORM economy.reward(later_match, player, 0, 0, 1, false);
    END LOOP;
    ASSERT (SELECT reason = 'daily_limit' AND xp = 0 AND credits = 0 FROM economy.match_rewards
            WHERE account_id = player AND match_id = later_match);
    ASSERT (SELECT count(*) = 22 FROM economy.match_rewards WHERE account_id = player);
    ASSERT jsonb_array_length(economy.progress(player)->'history') = 20;
    ASSERT economy.progress(player) @> '{"xp":200,"rankOrder":2}';
    ASSERT (SELECT balance = 2050 FROM economy.wallet WHERE account_id = player);

    UPDATE economy.progression SET xp = 2147483647 WHERE account_id = opponent;
    later_match := gen_random_uuid();
    INSERT INTO kinetik_results.match_results VALUES (later_match, 'd');
    PERFORM economy.reward(later_match, opponent, 0, 0, 1, false);
    ASSERT economy.progress(opponent) @> '{"xp":2147483657,"rankOrder":30,"rankId":"legend","nextXp":null}';
    ASSERT (SELECT count(*) = 29 FROM economy.promotions WHERE account_id = opponent);
END;
$$;
ROLLBACK;
