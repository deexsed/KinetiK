-- The catalog belongs to the backend. No client-provided prices, grants or
-- attributes are accepted. Apply as migration owner after 003.
BEGIN;
SET LOCAL search_path = pg_catalog;

CREATE TABLE economy.items (
    id text PRIMARY KEY CHECK (id ~ '^[a-z][a-z0-9._-]{0,63}$'),
    kind text NOT NULL CHECK (kind IN ('paint', 'trail', 'consumable', 'unlock', 'entitlement')),
    content text NOT NULL CHECK (octet_length(content) BETWEEN 1 AND 128),
    drives text[] NOT NULL DEFAULT ARRAY['tracked','wheeled']
        CHECK (cardinality(drives) > 0 AND drives <@ ARRAY['tracked','wheeled']),
    localization text NOT NULL,
    rarity text NOT NULL,
    policy text NOT NULL CHECK (policy IN ('permanent', 'timed', 'consumable', 'unlock', 'entitlement')),
    lifetime_seconds integer CHECK (lifetime_seconds > 0),
    CHECK ((policy = 'timed') = (lifetime_seconds IS NOT NULL)),
    CHECK (CASE WHEN kind IN ('paint','trail') THEN policy IN ('permanent','timed') ELSE kind = policy END),
    CHECK (kind <> 'paint' OR content ~ '^#[a-fA-F0-9]{6}$'),
    CHECK (kind <> 'trail' OR content IN ('none','spark','dust')),
    UNIQUE (id, kind)
);

CREATE TABLE economy.offers (
    id text PRIMARY KEY CHECK (id ~ '^[a-z][a-z0-9._-]{0,63}$'),
    currency_id text NOT NULL REFERENCES economy.currency(id),
    price bigint NOT NULL CHECK (price > 0),
    available tstzrange NOT NULL DEFAULT '(,)' CHECK (NOT isempty(available)),
    purchase_limit integer CHECK (purchase_limit > 0),
    requirements jsonb NOT NULL DEFAULT '{"AllOf":[]}'
        CHECK (jsonb_typeof(requirements) = 'object' AND octet_length(requirements::text) <= 4096)
);

CREATE TABLE economy.offer_items (
    offer_id text REFERENCES economy.offers(id),
    item_id text REFERENCES economy.items(id),
    quantity integer NOT NULL DEFAULT 1 CHECK (quantity BETWEEN 1 AND 1000000),
    PRIMARY KEY (offer_id, item_id)
);

CREATE TABLE economy.inventory (
    account_id uuid REFERENCES economy.accounts(id),
    item_id text REFERENCES economy.items(id),
    quantity integer NOT NULL CHECK (quantity BETWEEN 0 AND 1000000),
    expires_at timestamptz,
    PRIMARY KEY (account_id, item_id)
);

CREATE VIEW economy.owned AS
    SELECT * FROM economy.inventory
    WHERE quantity > 0 AND (expires_at IS NULL OR expires_at > statement_timestamp());

CREATE TABLE economy.inventory_events (
    account_id uuid REFERENCES economy.accounts(id),
    source_id uuid NOT NULL,
    item_id text REFERENCES economy.items(id),
    delta integer NOT NULL CHECK (delta <> 0),
    expires_at timestamptz,
    recorded_at timestamptz NOT NULL DEFAULT statement_timestamp(),
    PRIMARY KEY (account_id, source_id, item_id)
);

CREATE TABLE economy.loadouts (
    account_id uuid,
    drive text CHECK (drive IN ('tracked', 'wheeled')),
    slot text CHECK (slot IN ('paint','trail')),
    item_id text NOT NULL,
    PRIMARY KEY (account_id, drive, slot),
    FOREIGN KEY (item_id, slot) REFERENCES economy.items(id, kind),
    FOREIGN KEY (account_id, item_id) REFERENCES economy.inventory(account_id, item_id)
);

-- Preserve receipts independently of subsequent offer edits, usage and expiry.
CREATE TABLE economy.store_operations (
    account_id uuid REFERENCES economy.accounts(id),
    request_id uuid,
    operation text NOT NULL CHECK (operation IN ('buy','equip','unequip','consume')),
    target text NOT NULL,
    drive text NOT NULL,
    receipt jsonb NOT NULL,
    recorded_at timestamptz NOT NULL DEFAULT statement_timestamp(),
    PRIMARY KEY (account_id, request_id)
);
CREATE INDEX store_purchase_limits ON economy.store_operations (account_id, target) WHERE operation = 'buy';

CREATE TABLE economy.accomplishments (
    account_id uuid REFERENCES economy.accounts(id),
    kind text CHECK (kind IN ('TrainingCompleted', 'AchievementCompleted', 'MinimumMastery')),
    content_id text,
    level integer NOT NULL DEFAULT 1 CHECK (level > 0),
    PRIMARY KEY (account_id, kind, content_id)
);
CREATE TABLE economy.events (
    id text PRIMARY KEY,
    active_period tstzrange NOT NULL CHECK (NOT isempty(active_period))
);

-- Empty array means success. Failed leaves retain their structured arguments.
-- Reject malformed or unknown rules even in an otherwise successful AnyOf.
CREATE FUNCTION economy.requirements(p_account uuid, rule jsonb, depth integer DEFAULT 0)
RETURNS jsonb LANGUAGE plpgsql STABLE SET search_path = pg_catalog AS $$
DECLARE
    rule_kind text;
    arg jsonb;
    child jsonb;
    failures jsonb := '[]';
    passed boolean := false;
BEGIN
    IF depth NOT BETWEEN 0 AND 8 OR jsonb_typeof(rule) IS DISTINCT FROM 'object' THEN
        RAISE EXCEPTION 'Invalid requirement structure' USING ERRCODE = '22023';
    END IF;
    SELECT key, value INTO STRICT rule_kind, arg FROM jsonb_each(rule);
    IF rule_kind IN ('AllOf', 'AnyOf') AND jsonb_typeof(arg) = 'array' THEN
        IF jsonb_array_length(arg) > 32 OR (rule_kind = 'AnyOf' AND jsonb_array_length(arg) = 0) THEN
            RAISE EXCEPTION 'Invalid condition count' USING ERRCODE = '22023';
        END IF;
        FOR child IN SELECT value FROM jsonb_array_elements(arg) LOOP
            child := economy.requirements(p_account, child, depth + 1);
            passed := passed OR child = '[]'::jsonb;
            failures := failures || child;
        END LOOP;
        IF rule_kind = 'AllOf' THEN RETURN failures; END IF;
        IF passed THEN RETURN '[]'; END IF;
        RETURN jsonb_build_array(jsonb_build_object('AnyOf', failures));
    ELSIF rule_kind = 'MinimumRank' AND jsonb_typeof(arg) = 'number' AND arg::text ~ '^[1-9][0-9]*$' THEN
        passed := economy.rank_order(p_account) >= arg::int;
    ELSIF rule_kind IN ('OwnsItem', 'HasEntitlement') AND jsonb_typeof(arg) = 'string' THEN
        passed := EXISTS (SELECT FROM economy.owned o JOIN economy.items i ON o.item_id = i.id
            WHERE o.account_id = p_account AND i.id = arg #>> '{}' AND
                  (rule_kind = 'OwnsItem' OR i.policy = 'entitlement'));
    ELSIF rule_kind IN ('TrainingCompleted','AchievementCompleted') AND jsonb_typeof(arg) = 'string' THEN
        passed := EXISTS (SELECT FROM economy.accomplishments a WHERE a.account_id = p_account
            AND a.kind = rule_kind AND a.content_id = arg #>> '{}');
    ELSIF rule_kind = 'MinimumMastery' AND jsonb_typeof(arg->'vehicle') = 'string' AND
          jsonb_typeof(arg->'level') = 'number' AND arg->>'level' ~ '^[1-9][0-9]*$' AND
          arg - 'vehicle' - 'level' = '{}'::jsonb THEN
        passed := EXISTS (SELECT FROM economy.accomplishments a WHERE a.account_id = p_account
            AND a.kind = 'MinimumMastery' AND a.content_id = arg->>'vehicle' AND a.level >= (arg->>'level')::int);
    ELSIF rule_kind = 'EventActive' AND jsonb_typeof(arg) = 'string' THEN
        passed := EXISTS (SELECT FROM economy.events WHERE id = arg #>> '{}' AND active_period @> statement_timestamp());
    ELSE
        RAISE EXCEPTION 'Invalid requirement' USING ERRCODE = '22023';
    END IF;
    RETURN CASE WHEN passed THEN '[]'::jsonb ELSE jsonb_build_array(rule) END;
END $$;

CREATE FUNCTION economy.loadout(p_account uuid, p_drive text)
RETURNS jsonb LANGUAGE sql STABLE SET search_path = pg_catalog AS $$
    SELECT coalesce(jsonb_object_agg(l.slot, i.content), '{}')
    FROM economy.loadouts l JOIN economy.owned o USING (account_id, item_id)
    JOIN economy.items i ON i.id = o.item_id
    WHERE l.account_id = p_account AND l.drive = p_drive AND p_drive = ANY(i.drives)
$$;

-- Used both to quote and to purchase. Never infer access from presentation state.
CREATE FUNCTION economy.quote(p_account uuid, offer economy.offers)
RETURNS jsonb LANGUAGE plpgsql STABLE SET search_path = pg_catalog AS $$
DECLARE
    reasons jsonb := economy.requirements(p_account, offer.requirements);
    bundle jsonb;
    unavailable jsonb;
BEGIN
    IF NOT offer.available @> statement_timestamp() THEN
        reasons := reasons || '{"code":"outside_period"}'::jsonb;
    END IF;
    IF NOT EXISTS (SELECT FROM economy.currency WHERE id = offer.currency_id AND active) THEN
        reasons := reasons || '{"code":"inactive_currency"}'::jsonb;
    END IF;
    IF offer.purchase_limit IS NOT NULL AND offer.purchase_limit <= (
        SELECT count(*) FROM economy.store_operations
        WHERE account_id = p_account AND operation = 'buy' AND target = offer.id
    ) THEN
        reasons := reasons || '{"code":"purchase_limit"}'::jsonb;
    END IF;
    SELECT jsonb_object_agg(b.item_id, b.quantity),
           jsonb_agg(jsonb_build_object('code','capacity','item',b.item_id))
               FILTER (WHERE coalesce(o.quantity, 0) + b.quantity >
                       CASE WHEN i.policy = 'consumable' THEN 1000000 ELSE 1 END)
    INTO bundle, unavailable
    FROM economy.offer_items b JOIN economy.items i ON i.id = b.item_id
    LEFT JOIN economy.owned o ON o.account_id = p_account AND o.item_id = b.item_id
    WHERE b.offer_id = offer.id;
    IF bundle IS NULL THEN reasons := reasons || '{"code":"empty_offer"}'::jsonb; END IF;
    RETURN jsonb_build_object('id',offer.id,'price',offer.price,'currency',offer.currency_id,
        'items',coalesce(bundle,'{}'),'reasons',reasons || coalesce(unavailable,'[]'),
        'startsAt',lower(offer.available),'endsAt',upper(offer.available),'limit',offer.purchase_limit);
END $$;

CREATE FUNCTION economy.shop(p_account uuid)
RETURNS jsonb LANGUAGE sql STABLE SET search_path = pg_catalog AS $$
    WITH quotes AS MATERIALIZED (
        SELECT id, economy.quote(p_account, o) AS detail FROM economy.offers o
    ), catalog AS (
        SELECT i.id, jsonb_build_object('id',i.id,'kind',i.kind,'content',i.content,
            'drives',i.drives,'localization',i.localization,'rarity',i.rarity,'policy',i.policy,
            'lifetime',i.lifetime_seconds,'quantity',coalesce(o.quantity,0),'expiresAt',o.expires_at,
            'state', CASE
                WHEN o.item_id IS NOT NULL AND EXISTS (
                    SELECT FROM economy.loadouts l WHERE l.account_id = p_account
                        AND l.item_id = i.id AND l.drive = ANY(i.drives)) THEN 'equipped'
                WHEN o.item_id IS NOT NULL THEN 'owned'
                WHEN EXISTS (SELECT FROM quotes WHERE detail->'items' ? i.id AND detail->'reasons' = '[]') THEN 'available'
                ELSE 'locked' END) AS detail
        FROM economy.items i LEFT JOIN economy.owned o ON o.account_id = p_account AND o.item_id = i.id
    )
    SELECT jsonb_build_object('ok',true,
        'offers', coalesce((SELECT jsonb_agg(detail ORDER BY id) FROM quotes),'[]'),
        'items', coalesce((SELECT jsonb_agg(detail ORDER BY id) FROM catalog),'[]'),
        'loadouts', jsonb_build_object('tracked',economy.loadout(p_account,'tracked'),
                                       'wheeled',economy.loadout(p_account,'wheeled')))
$$;

-- Serialized with purchases and match rewards on the account row. A source
-- identifies one immutable item grant, even after consumption or expiration.
CREATE FUNCTION economy.grant_item(p_account uuid, p_item text, p_quantity integer, p_source uuid)
RETURNS void LANGUAGE plpgsql SET search_path = pg_catalog AS $$
DECLARE
    item economy.items;
    previous integer;
    expiration timestamptz;
BEGIN
    PERFORM FROM economy.accounts WHERE id = p_account FOR UPDATE;
    SELECT delta INTO previous FROM economy.inventory_events
        WHERE account_id = p_account AND source_id = p_source AND item_id = p_item;
    IF FOUND THEN
        IF previous = p_quantity AND previous > 0 THEN RETURN; END IF;
        RAISE EXCEPTION 'Conflicting grant' USING ERRCODE = '22023';
    END IF;
    SELECT * INTO STRICT item FROM economy.items WHERE id = p_item;
    IF p_quantity NOT BETWEEN 1 AND 1000000 OR (item.policy <> 'consumable' AND
       (p_quantity <> 1 OR EXISTS (SELECT FROM economy.owned WHERE account_id = p_account AND item_id = p_item))) THEN
        RAISE EXCEPTION 'Inventory capacity exceeded' USING ERRCODE = '22023';
    END IF;
    IF item.policy = 'timed' THEN
        expiration := statement_timestamp() + make_interval(secs => item.lifetime_seconds);
        -- Reacquisition never restores a previously expired selection.
        DELETE FROM economy.loadouts WHERE account_id = p_account AND item_id = p_item;
    END IF;
    INSERT INTO economy.inventory AS inv (account_id,item_id,quantity,expires_at)
        VALUES (p_account,p_item,p_quantity,expiration)
    ON CONFLICT (account_id,item_id) DO UPDATE SET expires_at = excluded.expires_at,
        quantity = CASE WHEN item.policy = 'consumable' THEN inv.quantity + excluded.quantity ELSE 1 END;
    INSERT INTO economy.inventory_events(account_id,source_id,item_id,delta,expires_at)
        VALUES (p_account,p_source,p_item,p_quantity,expiration);
END $$;

-- Serialize every player mutation, including the replay check, on one row.
CREATE FUNCTION economy.store_request(p_account uuid, action text, subject text, chassis text, p_key uuid)
RETURNS jsonb LANGUAGE plpgsql SET search_path = pg_catalog AS $$
DECLARE
    prior economy.store_operations;
    quote jsonb;
    item economy.items;
    line record;
    result jsonb;
    remaining bigint;
    order_id uuid := gen_random_uuid();
BEGIN
    IF action IS NULL OR action NOT IN ('buy','equip','unequip','consume') OR p_key IS NULL OR
       subject IS NULL OR subject !~ '^[a-z][a-z0-9._-]{0,63}$' OR chassis IS NULL OR
       (CASE WHEN action IN ('equip','unequip') THEN chassis NOT IN ('tracked','wheeled') ELSE chassis <> '' END) THEN
        RETURN '{"ok":false,"reason":"invalid_request"}';
    END IF;
    PERFORM FROM economy.accounts WHERE id = p_account FOR UPDATE;
    IF NOT FOUND THEN RETURN '{"ok":false,"reason":"unknown_account"}'; END IF;
    SELECT * INTO prior FROM economy.store_operations WHERE account_id = p_account AND request_id = p_key;
    IF FOUND THEN
        IF (prior.operation,prior.target,prior.drive) = (action,subject,chassis) THEN RETURN prior.receipt; END IF;
        RETURN '{"ok":false,"reason":"key_conflict"}';
    END IF;
    IF action = 'buy' THEN
        SELECT economy.quote(p_account,o) INTO quote FROM economy.offers o WHERE o.id = subject;
        IF NOT FOUND THEN RETURN '{"ok":false,"reason":"unknown_offer"}'; END IF;
        IF quote->'reasons' <> '[]' THEN
            RETURN jsonb_build_object('ok',false,'reason','unavailable','reasons',quote->'reasons');
        END IF;
        BEGIN
            remaining := economy.post(p_account, quote->>'currency', -(quote->>'price')::bigint,
                'purchase',subject,'buy:' || p_key,order_id);
        EXCEPTION WHEN SQLSTATE 'P0001' THEN
            RETURN '{"ok":false,"reason":"insufficient_funds"}';
        END;
        FOR line IN SELECT * FROM jsonb_each_text(quote->'items') LOOP
            PERFORM economy.grant_item(p_account,line.key,line.value::int,order_id);
        END LOOP;
        result := jsonb_build_object('ok',true,'orderId',order_id,'balance',remaining,'offer',quote);
    ELSIF action = 'unequip' THEN
        IF subject NOT IN ('paint','trail') THEN RETURN '{"ok":false,"reason":"invalid_slot"}'; END IF;
        DELETE FROM economy.loadouts WHERE account_id = p_account AND drive = chassis AND slot = subject;
        result := jsonb_build_object('ok',true,'skin',economy.loadout(p_account,chassis));
    ELSE
        SELECT i.* INTO item FROM economy.items i JOIN economy.owned o ON i.id = o.item_id
            WHERE o.account_id = p_account AND i.id = subject;
        IF NOT FOUND THEN RETURN '{"ok":false,"reason":"not_owned"}'; END IF;
        IF action = 'equip' THEN
            IF item.kind NOT IN ('paint','trail') OR NOT chassis = ANY(item.drives) THEN
                RETURN '{"ok":false,"reason":"incompatible"}';
            END IF;
            INSERT INTO economy.loadouts(account_id,drive,slot,item_id) VALUES (p_account,chassis,item.kind,subject)
            ON CONFLICT (account_id,drive,slot) DO UPDATE SET item_id = excluded.item_id;
            result := jsonb_build_object('ok',true,'skin',economy.loadout(p_account,chassis));
        ELSE
            IF item.policy <> 'consumable' THEN RETURN '{"ok":false,"reason":"not_consumable"}'; END IF;
            UPDATE economy.inventory SET quantity = quantity - 1
                WHERE account_id = p_account AND item_id = subject RETURNING quantity INTO remaining;
            INSERT INTO economy.inventory_events(account_id,source_id,item_id,delta)
                VALUES (p_account,order_id,subject,-1);
            result := jsonb_build_object('ok',true,'quantity',remaining,'operationId',order_id);
        END IF;
    END IF;
    INSERT INTO economy.store_operations(account_id,request_id,operation,target,drive,receipt)
        VALUES (p_account,p_key,action,subject,chassis,result);
    RETURN result;
END $$;

CREATE FUNCTION economy.buy(uuid,text,uuid) RETURNS jsonb LANGUAGE sql AS $$
    SELECT economy.store_request($1,'buy',$2,'',$3)
$$;
CREATE FUNCTION economy.equip(uuid,text,text,uuid) RETURNS jsonb LANGUAGE sql AS $$
    SELECT economy.store_request($1,'equip',$2,$3,$4)
$$;
CREATE FUNCTION economy.unequip(uuid,text,text,uuid) RETURNS jsonb LANGUAGE sql AS $$
    SELECT economy.store_request($1,'unequip',$2,$3,$4)
$$;
CREATE FUNCTION economy.consume(uuid,text,uuid) RETURNS jsonb LANGUAGE sql AS $$
    SELECT economy.store_request($1,'consume',$2,'',$3)
$$;

INSERT INTO economy.items(id,kind,content,localization,rarity,policy) VALUES
    ('paint.cobalt','paint','#2864D8','item.paint.cobalt','rare','permanent'),
    ('trail.spark','trail','spark','item.trail.spark','common','permanent');
INSERT INTO economy.offers(id,currency_id,price,requirements) VALUES
    ('paint.cobalt','credits',100,'{"MinimumRank":2}'),
    ('trail.spark','credits',40,'{"AllOf":[]}'),
    ('bundle.cobalt','credits',125,'{"MinimumRank":2}');
INSERT INTO economy.offer_items(offer_id,item_id) VALUES
    ('paint.cobalt','paint.cobalt'), ('trail.spark','trail.spark'),
    ('bundle.cobalt','paint.cobalt'), ('bundle.cobalt','trail.spark');

COMMIT;
