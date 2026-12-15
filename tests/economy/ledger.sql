BEGIN;
SET LOCAL search_path=pg_catalog;
DO $$
DECLARE
    who uuid := gen_random_uuid();
    source uuid := gen_random_uuid();
    balance bigint;
BEGIN
    INSERT INTO economy.accounts(id,nickname) VALUES(who,'Контроль счёта');
    PERFORM economy.post(who,'credits',100,'match','first','one',source);
    PERFORM economy.post(who,'credits',-90,'buy','item','two',source);
    IF economy.post(who,'credits',100,'match','first','one',source)<>100 THEN
        RAISE EXCEPTION 'Retry lost original result';
    END IF;
    BEGIN
        PERFORM economy.post(who,'credits',101,'match','first','one',source);
        RAISE EXCEPTION 'Conflicting retry accepted';
    EXCEPTION WHEN invalid_parameter_value THEN NULL;
    END;
    BEGIN
        PERFORM economy.post(who,'cores',1,'match','first','three',source);
        RAISE EXCEPTION 'Inactive currency accepted';
    EXCEPTION WHEN invalid_parameter_value THEN NULL;
    END;
    BEGIN
        PERFORM economy.post(who,'credits',-11,'buy','item','four',source);
        RAISE EXCEPTION 'Overdraft accepted' USING ERRCODE='22023';
    EXCEPTION WHEN SQLSTATE 'P0001' THEN NULL;
    END;
    SELECT w.balance INTO STRICT balance FROM economy.wallet w WHERE account_id=who;
    IF balance<>10 OR (SELECT count(*) FROM economy.ledger WHERE account_id=who)<>2 THEN
        RAISE EXCEPTION 'Ledger diverged';
    END IF;
END $$;
ROLLBACK;
