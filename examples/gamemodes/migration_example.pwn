#include <open.mp>
#include <a_mysql>
#include <db_migration>

// Use a separate, empty database for this DbMigration.
#define MYSQL_HOST          "127.0.0.1"
#define MYSQL_USER          "root"
#define MYSQL_PASSWORD      ""
#define MYSQL_DATABASE      "samp_migration_DbMigration"

new MySQL:g_Database = MYSQL_INVALID_HANDLE;

main() { }

stock StopDbMigration(const reason[])
{
    printf("(stop) %s", reason);
    SendRconCommand("exit");
    return 1;
}

stock bool:PrintDbMigrationAccount()
{
    new Cache:result = mysql_query(g_Database,
        "SELECT a.username, a.email, COUNT(i.id) AS item_types, \
        COALESCE(SUM(i.quantity), 0) AS total_quantity \
        FROM account AS a LEFT JOIN inventory AS i ON i.account_id = a.id \
        WHERE a.username = 'migration_demo' GROUP BY a.id, a.username, a.email"
    );

    if (result == MYSQL_INVALID_CACHE)
    {
        return false;
    }

    new rows;
    if (!cache_get_row_count(rows) || rows != 1)
    {
        cache_delete(result);
        return false;
    }

    new username[25], email[129], itemTypes, totalQuantity;
    new bool:success = cache_get_value_name(0, "username", username) != 0;
    success = (cache_get_value_name(0, "email", email) != 0) && success;
    success = (cache_get_value_name_int(0, "item_types", itemTypes) != 0) && success;
    success = (cache_get_value_name_int(0, "total_quantity", totalQuantity) != 0) && success;
    cache_delete(result);

    if (success)
    {
        printf("Account: %s | email: %s", username, email);
        printf("Inventory: %d item types, %d total items (expected: 2, 5).", itemTypes, totalQuantity);
    }
    return success;
}

public OnGameModeInit()
{
    SetGameModeText("DB Migration DbMigration");

    g_Database = mysql_connect(MYSQL_HOST, MYSQL_USER, MYSQL_PASSWORD, MYSQL_DATABASE);
    if (g_Database == MYSQL_INVALID_HANDLE || mysql_errno(g_Database) != 0)
    {
        return StopDbMigration("Could not connect to MySQL. Check the connection settings.");
    }

    // Run synchronously before loading game data or creating an active cache.
    // The library creates and maintains schema_migrations automatically.
    new version;
    if (!DbMigration_Init(g_Database, version))
    {
        return StopDbMigration("Migration failed. Check the MySQL and migration logs.");
    }

    printf("[DbMigration] Database schema version: %d (expected: 5).", version);

    if (!PrintDbMigrationAccount())
    {
        return StopDbMigration("Could not read the migrated account and inventory.");
    }

    print("[DbMigration] Restart the server to check that applied migrations are skipped.");
    return 1;
}

public OnGameModeExit()
{
    if (g_Database != MYSQL_INVALID_HANDLE)
    {
        mysql_close(g_Database);
        g_Database = MYSQL_INVALID_HANDLE;
    }
    return 1;
}
