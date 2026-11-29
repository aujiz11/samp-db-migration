INSERT INTO inventory (account_id, item_code, quantity)
SELECT id, 'water', 3 FROM account WHERE username = 'migration_demo';

INSERT INTO inventory (account_id, item_code, quantity)
SELECT id, 'bread', 2 FROM account WHERE username = 'migration_demo';
