BEGIN;

CREATE TABLE economy.credentials (
    account_id uuid PRIMARY KEY REFERENCES economy.accounts(id),
    salt bytea NOT NULL CHECK (octet_length(salt) = 16),
    scrypt_hash bytea NOT NULL CHECK (octet_length(scrypt_hash) = 32)
);
COMMENT ON COLUMN economy.credentials.scrypt_hash IS
    'scrypt N=131072 r=8 p=1 dkLen=32, random 16-byte salt, UTF-8 password';

-- A new login replaces the only session. Expired tokens never accumulate.
CREATE TABLE economy.sessions (
    account_id uuid PRIMARY KEY REFERENCES economy.credentials(account_id),
    token_hash bytea UNIQUE NOT NULL CHECK (octet_length(token_hash) = 32),
    expires_at timestamptz NOT NULL
);

COMMIT;
