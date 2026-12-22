#pragma once
// Thin RAII wrapper over one SQLite connection (ADR-0022). Not thread-safe: each thread that
// touches the database opens its own Database. Errors are logged and reported as false / empty
// results; nothing here throws.
#include "bq/core/Types.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace bq::persist
{

class Database;

// A prepared statement. Bind indexes are 1-based (SQLite's convention), column indexes 0-based.
class Statement
{
public:
    Statement() = default;
    Statement(Database& db, std::string_view sql);
    ~Statement();
    Statement(Statement&& o) noexcept;
    Statement& operator=(Statement&& o) noexcept;
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    bool valid() const { return m_stmt != nullptr; }

    Statement& bind(int index, i64 v);
    Statement& bind(int index, double v);
    Statement& bind(int index, std::string_view v);
    Statement& bind(int index, std::span<const u8> blob);
    Statement& bindNull(int index);

    // Runs one step: true while a row is available. Errors log and return false (see failed()).
    bool step();
    // Runs to completion (for INSERT / UPDATE / DELETE). False on error.
    bool run();
    void reset(); // ready to bind and run again
    bool failed() const { return m_failed; }

    bool isNull(int col) const;
    i64 getInt(int col) const;
    double getDouble(int col) const;
    std::string getText(int col) const;
    std::vector<u8> getBlob(int col) const;
    // Stage 16: for copying whole rows (deleted characters).
    enum class ColumnType { Integer, Real, Text, Blob, Null };
    int columnCount() const;
    std::string columnName(int col) const;
    ColumnType columnType(int col) const;

private:
    Database* m_db = nullptr;
    sqlite3_stmt* m_stmt = nullptr;
    bool m_failed = false;
};

class Database
{
public:
    Database() = default;
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Opens (creating if needed) a database file, in WAL mode with foreign keys on. ":memory:"
    // opens a private in-memory database (tests).
    bool open(const std::filesystem::path& file, bool readOnly = false);
    void close();
    bool isOpen() const { return m_db != nullptr; }

    // Runs one or more statements with no results. False (and logged) on error.
    bool exec(std::string_view sql);
    Statement prepare(std::string_view sql) { return Statement(*this, sql); }
    i64 lastInsertId() const;
    int changes() const;

    // PRAGMA user_version: the schema version migrations bring the file up to.
    int userVersion();
    bool setUserVersion(int v);

    std::string lastError() const;
    sqlite3* handle() const { return m_db; }

private:
    sqlite3* m_db = nullptr;
    std::string m_path;
};

// BEGIN IMMEDIATE ... COMMIT; rolls back unless commit() was called.
class Transaction
{
public:
    explicit Transaction(Database& db);
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    bool active() const { return m_active; }
    bool commit();

private:
    Database& m_db;
    bool m_active = false;
};

} // namespace bq::persist
