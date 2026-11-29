#if defined _db_migration_included
    #endinput
#endif
#define _db_migration_included

#if !defined mysql_included
    #error You need to include a_mysql before including this library.
#endif

#if !defined DB_MIGRATION_LOCK_PREFIX
    #define DB_MIGRATION_LOCK_PREFIX "db-migration:"
#endif

#define DB_MIGRATION_DIRECTORY      "db-migrations"
#define DB_MIGRATION_MAX_FILES      (256)
#define DB_MIGRATION_NAME_SIZE      (96)
#define DB_MIGRATION_MAX_BYTES      (65536)

enum E_DB_MIGRATION_SQL
{
    DB_MIGRATION_SQL_INVALID = -1,
    DB_MIGRATION_SQL_END,
    DB_MIGRATION_SQL_STATEMENT
}

enum (<<= 1)
{
    DB_MIGRATION_ESCAPE = 1,
    DB_MIGRATION_ANSI_QUOTES
}

enum E_DB_MIGRATION_LOCK
{
    DB_MIGRATION_ACQUIRE,
    DB_MIGRATION_RELEASE
}

static const g_dbMigrationLockSql[E_DB_MIGRATION_LOCK][] =
{
    "SELECT GET_LOCK(CONCAT('%e', LEFT(SHA2(DATABASE(),224),48)), 0) AS lock_result",
    "SELECT RELEASE_LOCK(CONCAT('%e', LEFT(SHA2(DATABASE(),224),48))) AS lock_result"
};

static bool:g_dbMigrationBusy;
static g_dbMigrationNames[DB_MIGRATION_MAX_FILES][DB_MIGRATION_NAME_SIZE];
static g_dbMigrationSource[DB_MIGRATION_MAX_BYTES + 1];

static stock Cache:DbMigration_Query(MySQL:handle, const sql[], &errorid = 0)
{
    new Cache:cache = mysql_query(handle, sql);
    errorid = cache == MYSQL_INVALID_CACHE ? mysql_errno(handle) : 0;
    return cache;
}

static stock bool:DbMigration_Verify(MySQL:handle, version, const verifier[])
{
    if (!verifier[0])
    {
        return true;
    }

    return CallLocalFunction(verifier, "ii", _:handle, version) != 0;
}

static stock DbMigration_ParseVersion(const name[])
{
    new length = strlen(name);
    if (length < 10 || name[4] != '_' || strcmp(name[length - 4], ".sql", true) != 0)
    {
        return 0;
    }

    new version;
    for (new index = 0; index < 4; index++)
    {
        if (!('0' <= name[index] <= '9'))
        {
            return 0;
        }
        version = version * 10 + name[index] - '0';
    }

    for (new index = 5; index < length - 4; index++)
    {
        new character = name[index];
        if ('a' <= character <= 'z' || 'A' <= character <= 'Z' || '0' <= character <= '9')
        {
            continue;
        }
        if (character != '_' && character != '-')
        {
            return 0;
        }
    }
    return version;
}

static stock DbMigration_Discover()
{
    new pattern[32];
    format(pattern, sizeof pattern, "%s/*.sql", DB_MIGRATION_DIRECTORY);
    for (new index = 0; index < DB_MIGRATION_MAX_FILES; index++)
    {
        g_dbMigrationNames[index][0] = '\0';
    }

    new count, highest, packedName[256 char], name[256];
    while (fmatch(packedName, pattern, count))
    {
        strunpack(name, packedName);
        new version = DbMigration_ParseVersion(name);
        if (!(1 <= version <= DB_MIGRATION_MAX_FILES) || strlen(name) >= DB_MIGRATION_NAME_SIZE)
        {
            print("[DbMigration] SQL filenames must use consecutive versions starting at 0001.");
            return 0;
        }

        if (g_dbMigrationNames[version - 1][0])
        {
            printf("[DbMigration] Duplicate migration version %d.", version);
            return 0;
        }
        strcat(g_dbMigrationNames[version - 1], name, DB_MIGRATION_NAME_SIZE);
        if (version > highest)
        {
            highest = version;
        }
        count++;
    }

    if (!count || highest != count)
    {
        printf("[DbMigration] Expected consecutive SQL migrations in scriptfiles/%s.", DB_MIGRATION_DIRECTORY);
        return 0;
    }
    return count;
}

static stock DbMigration_FirstByte()
{
    if (g_dbMigrationSource[0] == 0xEF && g_dbMigrationSource[1] == 0xBB && g_dbMigrationSource[2] == 0xBF)
    {
        return 3;
    }
    return 0;
}

static stock bool:DbMigration_Read(const name[])
{
    new path[DB_MIGRATION_NAME_SIZE + 32];
    format(path, sizeof path, "%s/%s", DB_MIGRATION_DIRECTORY, name);
    new File:file = fopen(path, io_read);
    if (!file)
    {
        return false;
    }

    new length, character;
    while ((character = fgetchar(file, false)) != -1)
    {
        if (character == 0 || length == DB_MIGRATION_MAX_BYTES)
        {
            fclose(file);
            return false;
        }
        g_dbMigrationSource[length++] = character;
    }
    fclose(file);
    g_dbMigrationSource[length] = '\0';
    return length > 0;
}

static stock bool:DbMigration_SkipQuote(&cursor, modes)
{
    new quote = g_dbMigrationSource[cursor++];
    new bool:escape = (modes & DB_MIGRATION_ESCAPE) != 0 && quote != '`';
    if (quote == '"' && (modes & DB_MIGRATION_ANSI_QUOTES))
    {
        escape = false;
    }

    while (g_dbMigrationSource[cursor])
    {
        new character = g_dbMigrationSource[cursor++];
        if (character == quote)
        {
            if (g_dbMigrationSource[cursor] != quote)
            {
                return true;
            }
            cursor++;
        }
        else if (escape && character == '\\' && g_dbMigrationSource[cursor])
        {
            cursor++;
        }
    }
    return false;
}

static stock E_DB_MIGRATION_SQL:DbMigration_NextStatement(&cursor, &start, &end, modes)
{
    start = cursor;
    new bool:hasSql;
    while (g_dbMigrationSource[cursor])
    {
        new character = g_dbMigrationSource[cursor];
        new next = g_dbMigrationSource[cursor + 1];
        if (character == ';')
        {
            end = cursor++;
            if (hasSql)
            {
                return DB_MIGRATION_SQL_STATEMENT;
            }
            start = cursor;
            continue;
        }

        if (character == '#' || (character == '-' && next == '-' && g_dbMigrationSource[cursor + 2] <= ' '))
        {
            while (g_dbMigrationSource[cursor] && g_dbMigrationSource[cursor] != '\n'
                && g_dbMigrationSource[cursor] != '\r')
            {
                cursor++;
            }
            continue;
        }

        if (character == '/' && next == '*')
        {
            cursor += 2;
            if (g_dbMigrationSource[cursor] == '!' || (g_dbMigrationSource[cursor] == 'M'
                && g_dbMigrationSource[cursor + 1] == '!'))
            {
                hasSql = true;
            }
            new close = strfind(g_dbMigrationSource, "*/", false, cursor);
            if (close == -1)
            {
                return DB_MIGRATION_SQL_INVALID;
            }
            cursor = close + 2;
            continue;
        }

        if (character == '\'' || character == '"' || character == '`')
        {
            if (!DbMigration_SkipQuote(cursor, modes))
            {
                return DB_MIGRATION_SQL_INVALID;
            }
            hasSql = true;
            continue;
        }

        if (character > ' ')
        {
            if (!hasSql && strcmp(g_dbMigrationSource[cursor], "DELIMITER", true, 9) == 0)
            {
                return DB_MIGRATION_SQL_INVALID;
            }
            hasSql = true;
        }
        cursor++;
    }

    end = cursor;
    return hasSql ? DB_MIGRATION_SQL_STATEMENT : DB_MIGRATION_SQL_END;
}

static stock bool:DbMigration_ValidSql(modes)
{
    new cursor = DbMigration_FirstByte(), start, end, statements;
    while (g_dbMigrationSource[cursor])
    {
        new E_DB_MIGRATION_SQL:result = DbMigration_NextStatement(cursor, start, end, modes);
        if (result == DB_MIGRATION_SQL_INVALID)
        {
            return false;
        }
        if (result == DB_MIGRATION_SQL_STATEMENT)
        {
            statements++;
        }
    }
    return statements != 0;
}

static stock bool:DbMigration_Exec(MySQL:handle, const sql[], bool:singleRow = false, &errorid = 0)
{
    new Cache:cache = DbMigration_Query(handle, sql, errorid);
    if (cache == MYSQL_INVALID_CACHE)
    {
        return false;
    }

    new bool:success = !singleRow || cache_affected_rows() == 1;
    cache_delete(cache);
    return success;
}

static stock bool:DbMigration_GetModes(MySQL:handle, &modes)
{
    new Cache:cache = DbMigration_Query(handle, "SELECT DATABASE() IS NOT NULL AND @@autocommit = 1 AS ready, \
        FIND_IN_SET('NO_BACKSLASH_ESCAPES', @@sql_mode) AS no_escape, \
        FIND_IN_SET('ANSI_QUOTES', @@sql_mode) AS ansi_quotes"
    );

    if (cache == MYSQL_INVALID_CACHE)
    {
        return false;
    }

    new ready, noEscape, ansiQuotes;
    new bool:valid = cache_get_value_name_int(0, "ready", ready) && ready == 1;
    valid = cache_get_value_name_int(0, "no_escape", noEscape) && valid;
    valid = cache_get_value_name_int(0, "ansi_quotes", ansiQuotes) && valid;
    cache_delete(cache);

    modes = 0;
    if (noEscape == 0)
    {
        modes |= DB_MIGRATION_ESCAPE;
    }
    if (ansiQuotes != 0)
    {
        modes |= DB_MIGRATION_ANSI_QUOTES;
    }
    return valid;
}

static stock bool:DbMigration_CheckLock(MySQL:handle, E_DB_MIGRATION_LOCK:operation)
{
    new query[224];
    if (mysql_format(handle, query, sizeof query, g_dbMigrationLockSql[operation], DB_MIGRATION_LOCK_PREFIX) <= 0)
    {
        return false;
    }

    new Cache:cache = DbMigration_Query(handle, query);
    if (cache == MYSQL_INVALID_CACHE)
    {
        return false;
    }

    new locked;
    new bool:success = cache_get_value_name_int(0, "lock_result", locked) && locked == 1;
    cache_delete(cache);
    return success;
}

static stock bool:DbMigration_LedgerColumn(row, const name[], const type[], const key[])
{
    new value[64];
    if (!cache_get_value_name(row, "Field", value) || strcmp(name, value) != 0)
    {
        return false;
    }
    if (!cache_get_value_name(row, "Type", value))
    {
        return false;
    }
    if (!strcmp(value, "int(11)"))
    {
        format(value, sizeof value, "int");
    }
    if (strcmp(type, value) != 0)
    {
        return false;
    }
    if (!cache_get_value_name(row, "Null", value) || strcmp(value, "NO") != 0)
    {
        return false;
    }
    return cache_get_value_name(row, "Key", value) && strcmp(key, value) == 0;
}

static stock bool:DbMigration_CheckLedger(MySQL:handle)
{
    new Cache:cache = DbMigration_Query(handle, "SHOW FULL COLUMNS FROM schema_migrations");
    if (cache == MYSQL_INVALID_CACHE)
    {
        return false;
    }

    new rows;
    new bool:valid = cache_get_row_count(rows) && rows == 2;
    valid = valid && DbMigration_LedgerColumn(0, "version", "int", "PRI");
    valid = valid && DbMigration_LedgerColumn(1, "applied_at", "timestamp", "");
    cache_delete(cache);
    return valid;
}

static stock bool:DbMigration_History(MySQL:handle, count, &version)
{
    new query[] = "\
        CREATE TABLE IF NOT EXISTS schema_migrations ( \
        version INT NOT NULL PRIMARY KEY, applied_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP \
        ) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_bin"
    ;

    if (!DbMigration_Exec(handle, query))
    {
        return false;
    }

    if (!DbMigration_CheckLedger(handle))
    {
        return false;
    }

    new Cache:cache = DbMigration_Query(handle, "SELECT version FROM schema_migrations ORDER BY version");
    if (cache == MYSQL_INVALID_CACHE)
    {
        return false;
    }

    new rows;
    new bool:valid = cache_get_row_count(rows) != 0;
    for (new row = 0; valid && row < rows; row++)
    {
        new stored;
        valid = cache_get_value_name_int(row, "version", stored) != 0;
        if (valid && stored < 0)
        {
            printf("[DbMigration] Version %d was interrupted. Inspect its SQL and schema before recovery.", -stored);
        }
        valid = valid && stored == row + 1 && stored <= count;
    }
    cache_delete(cache);

    if (valid)
    {
        version = rows;
    }
    return valid;
}

static stock bool:DbMigration_Apply(MySQL:handle, version, modes, const verifier[])
{
    new name[DB_MIGRATION_NAME_SIZE];
    strcat(name, g_dbMigrationNames[version - 1]);
    if (!DbMigration_Read(name) || !DbMigration_ValidSql(modes))
    {
        printf("[DbMigration] Migration %d could not be read or parsed.", version);
        return false;
    }

    new query[128];
    format(query, sizeof query, "INSERT INTO schema_migrations (version) VALUES (-%d)", version);
    if (!DbMigration_Exec(handle, query, true))
    {
        printf("[DbMigration] Could not reserve version %d.", version);
        return false;
    }

    new cursor = DbMigration_FirstByte(), start, end, statement;
    while (DbMigration_NextStatement(cursor, start, end, modes) == DB_MIGRATION_SQL_STATEMENT)
    {
        new separator = g_dbMigrationSource[end];
        g_dbMigrationSource[end] = '\0';
        new errorid;
        new bool:success = DbMigration_Exec(handle, g_dbMigrationSource[start], .errorid = errorid);
        g_dbMigrationSource[end] = separator;
        statement++;
        if (!success)
        {
            printf("[DbMigration] Version %d statement %d failed with MySQL code %d.", version, statement, errorid);
            return false;
        }
    }

    if (!DbMigration_Verify(handle, version, verifier))
    {
        printf("[DbMigration] Verification failed for version %d.", version);
        return false;
    }

    format(query, sizeof query,
        "UPDATE schema_migrations SET version=%d, applied_at=CURRENT_TIMESTAMP WHERE version=-%d", version, version);
    if (!DbMigration_Exec(handle, query, true))
    {
        printf("[DbMigration] Could not record applied version %d.", version);
        return false;
    }
    printf("[DbMigration] Applied %s.", name);
    return true;
}

static stock bool:DbMigration_Run(MySQL:handle, count, &version, modes, const verifier[])
{
    if (!DbMigration_History(handle, count, version))
    {
        print("[DbMigration] Migration history is unavailable or incompatible with the SQL files.");
        return false;
    }

    if (version == count)
    {
        return DbMigration_Verify(handle, version, verifier);
    }

    while (version < count)
    {
        if (!DbMigration_Apply(handle, version + 1, modes, verifier))
        {
            return false;
        }
        version++;
    }
    return true;
}

static stock bool:DbMigration_Start(MySQL:handle, &version, const verifier[])
{
    new count = DbMigration_Discover(), modes;
    if (count == 0)
    {
        return false;
    }
    if (!DbMigration_GetModes(handle, modes))
    {
        print("[DbMigration] Initialization requires a selected schema and autocommit.");
        return false;
    }
    if (!DbMigration_CheckLock(handle, DB_MIGRATION_ACQUIRE))
    {
        print("[DbMigration] Could not acquire the schema migration lock.");
        return false;
    }

    new bool:success = DbMigration_Run(handle, count, version, modes, verifier);
    if (!DbMigration_CheckLock(handle, DB_MIGRATION_RELEASE))
    {
        print("[DbMigration] Could not confirm schema migration lock release.");
        return false;
    }
    return success;
}

stock bool:DbMigration_Init(MySQL:handle, &version = 0, const verifier[] = "")
{
    version = 0;
    if (g_dbMigrationBusy || handle == MYSQL_INVALID_HANDLE || cache_is_any_active())
    {
        print("[DbMigration] Synchronous initialization requires an idle connection and no active cache.");
        return false;
    }
    if (verifier[0] && funcidx(verifier) == -1)
    {
        print("[DbMigration] The schema verifier is not registered.");
        return false;
    }

    g_dbMigrationBusy = true;
    new bool:success = DbMigration_Start(handle, version, verifier);
    g_dbMigrationBusy = false;
    return success;
}