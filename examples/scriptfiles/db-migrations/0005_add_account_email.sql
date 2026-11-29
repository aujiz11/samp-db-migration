ALTER TABLE account
    ADD COLUMN email VARCHAR(128) NOT NULL DEFAULT '' AFTER username;

UPDATE account
SET email = 'migration_demo@example.com'
WHERE username = 'migration_demo';
