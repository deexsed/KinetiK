-- Run with psql -X -v ON_ERROR_STOP=1 against a migrated disposable database.
BEGIN;
SET LOCAL search_path = pg_catalog;
SET LOCAL plpgsql.check_asserts = on;

DO $$
DECLARE
    player uuid := gen_random_uuid();
    other uuid := gen_random_uuid();
    request uuid := gen_random_uuid();
    selection uuid := gen_random_uuid();
    bought jsonb;
    skin jsonb;
    rules jsonb := '{"AllOf":[{"MinimumRank":2},{"OwnsItem":"paint.cobalt"},
        {"HasEntitlement":"pass"},{"TrainingCompleted":"tutorial"},
        {"MinimumMastery":{"vehicle":"rover","level":2}},
        {"AnyOf":[{"AchievementCompleted":"winner"},{"EventActive":"opening"}]}]}';
    invalid jsonb;
BEGIN
    INSERT INTO economy.accounts(id,nickname) VALUES (player,'Кобальт'),(other,'Второй');
    ASSERT economy.shop(player) @> '{"items":[{"id":"paint.cobalt","state":"locked"},
        {"id":"trail.spark","state":"available"}]}';
    ASSERT economy.buy(player,'paint.cobalt',request) @>
        '{"ok":false,"reason":"unavailable","reasons":[{"MinimumRank":2}]}';
    ASSERT economy.buy(player,'trail.spark',request)->>'reason' = 'insufficient_funds';
    ASSERT NOT EXISTS (SELECT FROM economy.wallet WHERE account_id = player);
    ASSERT NOT EXISTS (SELECT FROM economy.store_operations WHERE account_id = player);
    ASSERT economy.equip(player,'paint.cobalt','tracked',selection)->>'reason' = 'not_owned';
    ASSERT economy.buy(player,'bad''input',request)->>'reason' = 'invalid_request';
    ASSERT economy.buy(player,'missing',request)->>'reason' = 'unknown_offer';
    ASSERT economy.buy(player,'paint.cobalt',NULL)->>'reason' = 'invalid_request';
    ASSERT economy.buy(gen_random_uuid(),'paint.cobalt',request)->>'reason' = 'unknown_account';

    PERFORM economy.post(player,'credits',300,'test','fixture','test',gen_random_uuid());
    INSERT INTO economy.progression(account_id,xp,rank_no) VALUES (player,10,2);
    ASSERT economy.shop(player) @> '{"items":[{"id":"paint.cobalt","state":"available","quantity":0}]}';
    bought := economy.buy(player,'paint.cobalt',request);
    ASSERT bought @> '{"ok":true,"balance":200,"offer":{"items":{"paint.cobalt":1}}}';
    ASSERT economy.shop(player) @> '{"items":[{"id":"paint.cobalt","state":"owned","quantity":1}]}';
    UPDATE economy.offers SET price = 110 WHERE id = 'paint.cobalt';
    ASSERT economy.buy(player,'paint.cobalt',request) = bought;
    ASSERT economy.buy(player,'trail.spark',request)->>'reason' = 'key_conflict';
    ASSERT economy.buy(player,'bundle.cobalt',gen_random_uuid()) @>
        '{"ok":false,"reasons":[{"code":"capacity","item":"paint.cobalt"}]}';
    ASSERT (SELECT count(*) = 1 FROM economy.inventory_events WHERE account_id = player);
    ASSERT (SELECT count(*) = 1 FROM economy.ledger WHERE account_id = player AND reason = 'purchase'
            AND correlation_id = (bought->>'orderId')::uuid AND amount = -100);
    ASSERT (SELECT balance = 200 FROM economy.wallet WHERE account_id = player);
    ASSERT economy.consume(player,'paint.cobalt',gen_random_uuid())->>'reason' = 'not_consumable';
    ASSERT economy.equip(other,'paint.cobalt','wheeled',selection)->>'reason' = 'not_owned';
    ASSERT economy.equip(player,'paint.cobalt','unknown',selection)->>'reason' = 'invalid_request';
    ASSERT economy.equip(player,'paint.cobalt','wheeled',request)->>'reason' = 'key_conflict';
    skin := economy.equip(player,'paint.cobalt','tracked',selection);
    ASSERT skin = '{"ok":true,"skin":{"paint":"#2864D8"}}';
    ASSERT economy.shop(player) @> '{"items":[{"id":"paint.cobalt","state":"equipped"}]}';
    ASSERT economy.loadout(player,'wheeled') = '{}';
    ASSERT economy.loadout(player,'tracked') = '{"paint":"#2864D8"}';
    ASSERT economy.unequip(player,'paint','tracked',gen_random_uuid()) = '{"ok":true,"skin":{}}';
    ASSERT economy.equip(player,'paint.cobalt','tracked',selection) = skin;
    ASSERT economy.loadout(player,'tracked') = '{}', 'stale replay restored selection';
    ASSERT economy.shop(player) @> '{"items":[{"id":"paint.cobalt","state":"owned"}]}';

    PERFORM economy.post(other,'credits',125,'test','fixture','test',gen_random_uuid());
    INSERT INTO economy.progression(account_id,xp,rank_no) VALUES (other,10,2);
    ASSERT economy.buy(other,'bundle.cobalt',request) @> '{"ok":true,"balance":0}';
    ASSERT (SELECT count(*) = 2 FROM economy.owned WHERE account_id = other);
    ASSERT economy.equip(other,'paint.cobalt','wheeled',selection) @> '{"ok":true}';
    ASSERT economy.equip(other,'trail.spark','wheeled',gen_random_uuid()) @>
        '{"ok":true,"skin":{"paint":"#2864D8","trail":"spark"}}';

    INSERT INTO economy.items(id,kind,content,localization,rarity,policy) VALUES
        ('pass','entitlement','event.pass','pass','rare','entitlement'),
        ('supply','consumable','event.supply','supply','common','consumable'),
        ('bonus','unlock','event.bonus','bonus','common','unlock');
    ASSERT jsonb_array_length(economy.requirements(player,rules)) = 4;
    PERFORM economy.grant_item(player,'pass',1,request);
    PERFORM economy.grant_item(player,'pass',1,request);
    ASSERT economy.requirements(player,'{"HasEntitlement":"paint.cobalt"}') <> '[]';
    INSERT INTO economy.accomplishments VALUES
        (player,'TrainingCompleted','tutorial',1),(player,'MinimumMastery','rover',2);
    ASSERT economy.requirements(player,rules) = '[{"AnyOf":[{"AchievementCompleted":"winner"},{"EventActive":"opening"}]}]';
    INSERT INTO economy.events VALUES ('opening','(,)');
    ASSERT economy.requirements(player,rules) = '[]';
    DELETE FROM economy.events WHERE id = 'opening';
    INSERT INTO economy.accomplishments VALUES (player,'AchievementCompleted','winner',1);
    ASSERT economy.requirements(player,rules) = '[]';
    FOR invalid IN SELECT value FROM jsonb_array_elements('[{"Foo":2},{"MinimumRank":0},
        {"AnyOf":[{"MinimumRank":1},{"Unknown":true}]},{"AllOf":null},{"AnyOf":[]}]') LOOP
        BEGIN
            PERFORM economy.requirements(player,invalid);
            RAISE EXCEPTION 'accepted malformed rule';
        EXCEPTION WHEN SQLSTATE '22023' THEN NULL;
        END;
    END LOOP;

    INSERT INTO economy.offers(id,currency_id,price,purchase_limit,requirements)
        VALUES ('supplies','credits',25,2,rules);
    INSERT INTO economy.offer_items VALUES ('supplies','supply',2);
    UPDATE economy.offers SET available = '(,2001-01-01)' WHERE id = 'supplies';
    ASSERT economy.buy(player,'supplies',gen_random_uuid()) @> '{"ok":false,"reasons":[{"code":"outside_period"}]}';
    UPDATE economy.offers SET currency_id = 'cores', available = '(,)' WHERE id = 'supplies';
    ASSERT economy.buy(player,'supplies',gen_random_uuid()) @> '{"ok":false,"reasons":[{"code":"inactive_currency"}]}';
    UPDATE economy.offers SET currency_id = 'credits' WHERE id = 'supplies';
    ASSERT economy.buy(player,'supplies',gen_random_uuid()) @> '{"ok":true,"balance":175}';
    ASSERT economy.buy(player,'supplies',gen_random_uuid()) @> '{"ok":true,"balance":150}';
    ASSERT economy.buy(player,'supplies',gen_random_uuid()) @> '{"ok":false,"reasons":[{"code":"purchase_limit"}]}';
    request := gen_random_uuid();
    ASSERT economy.consume(player,'supply',request) @> '{"ok":true,"quantity":3}';
    ASSERT economy.consume(player,'supply',request) @> '{"ok":true,"quantity":3}';
    FOR i IN 1..3 LOOP
        ASSERT economy.consume(player,'supply',gen_random_uuid()) @> '{"ok":true}';
    END LOOP;
    ASSERT economy.consume(player,'supply',gen_random_uuid())->>'reason' = 'not_owned';
    ASSERT economy.requirements(player,'{"OwnsItem":"supply"}') <> '[]';

    INSERT INTO economy.items(id,kind,content,drives,localization,rarity,policy,lifetime_seconds)
        VALUES ('rental','paint','#AABBCC','{tracked}','rental','rare','timed',300);
    PERFORM economy.grant_item(player,'rental',1,request);
    ASSERT economy.equip(player,'rental','wheeled',gen_random_uuid())->>'reason' = 'incompatible';
    ASSERT economy.equip(player,'rental','tracked',gen_random_uuid()) @> '{"ok":true,"skin":{"paint":"#AABBCC"}}';
    UPDATE economy.inventory SET expires_at = statement_timestamp() WHERE account_id = player AND item_id = 'rental';
    ASSERT economy.loadout(player,'tracked') = '{}';
    ASSERT economy.equip(player,'rental','tracked',gen_random_uuid())->>'reason' = 'not_owned';
    PERFORM economy.grant_item(player,'rental',1,request);
    ASSERT economy.requirements(player,'{"OwnsItem":"rental"}') <> '[]', 'replay renewed expired lease';
    PERFORM economy.grant_item(player,'rental',1,gen_random_uuid());
    ASSERT economy.loadout(player,'tracked') = '{}';

    -- Force a late constraint failure after the debit. No successful operation
    -- may be visible without its grants, even if the caller catches the error.
    ALTER TABLE economy.inventory_events ADD CONSTRAINT fixture_fail CHECK (item_id <> 'trail.spark') NOT VALID;
    BEGIN
        PERFORM economy.buy(player,'trail.spark',gen_random_uuid());
        RAISE EXCEPTION 'expected failed inventory write';
    EXCEPTION WHEN check_violation THEN NULL;
    END;
    ASSERT (SELECT balance = 150 FROM economy.wallet WHERE account_id = player);
    ASSERT NOT EXISTS (SELECT FROM economy.inventory WHERE account_id = player AND item_id = 'trail.spark');
    ASSERT NOT EXISTS (SELECT FROM economy.store_operations WHERE account_id = player AND target = 'trail.spark');
END $$;
ROLLBACK;
