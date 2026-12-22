#include "bq/persist/Database.h"

#include "bq/core/Log.h"

#include <sqlite3.h>

#include <utility>

namespace bq::persist
{

// ---- Statement --------------------------------------------------------------------------------

Statement::Statement(Database& db, std::string_view sql) : m_db(&db)
{
    if (!db.isOpen())
    {
        m_failed = true;
        return;
    }
    if (sqlite3_prepare_v2(db.handle(), sql.data(), static_cast<int>(sql.size()), &m_stmt, nullptr) != SQLITE_OK)
    {
        BQ_LOG_ERROR("db", "prepare failed: {} ({})", db.lastError(), sql.substr(0, 80));
        m_stmt = nullptr;
        m_failed = true;
    }
}

Statement::~Statement()
{
    if (m_stmt) sqlite3_finalize(m_stmt);
}

Statement::Statement(Statement&& o) noexcept
    : m_db(std::exchange(o.m_db, nullptr)), m_stmt(std::exchange(o.m_stmt, nullptr)), m_failed(o.m_failed) {}

Statement& Statement::operator=(Statement&& o) noexcept
{
    if (this != &o)
    {
        if (m_stmt) sqlite3_finalize(m_stmt);
        m_db = std::exchange(o.m_db, nullptr);
        m_stmt = std::exchange(o.m_stmt, nullptr);
        m_failed = o.m_failed;
    }
    return *this;
}

Statement& Statement::bind(int index, i64 v)
{
    if (m_stmt) sqlite3_bind_int64(m_stmt, index, v);
    return *this;
}

Statement& Statement::bind(int index, double v)
{
    if (m_stmt) sqlite3_bind_double(m_stmt, index, v);
    return *this;
}

Statement& Statement::bind(int index, std::string_view v)
{
    if (m_stmt) sqlite3_bind_text(m_stmt, index, v.data() ? v.data() : "", static_cast<int>(v.size()), SQLITE_TRANSIENT); // empty, never NULL
    return *this;
}

Statement& Statement::bind(int index, std::span<const u8> blob)
{
    // An empty span has no data pointer, and sqlite3_bind_blob(nullptr) binds NULL: bind a
    // zero-length blob instead, so NOT NULL blob columns accept "nothing yet".
    if (m_stmt && blob.empty()) sqlite3_bind_zeroblob(m_stmt, index, 0);
    else if (m_stmt) sqlite3_bind_blob(m_stmt, index, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT);
    return *this;
}

Statement& Statement::bindNull(int index)
{
    if (m_stmt) sqlite3_bind_null(m_stmt, index);
    return *this;
}

bool Statement::step()
{
    if (!m_stmt) return false;
    const int rc = sqlite3_step(m_stmt);
    if (rc == SQLITE_ROW) return true;
    if (rc != SQLITE_DONE)
    {
        m_failed = true;
        BQ_LOG_ERROR("db", "step failed: {}", m_db ? m_db->lastError() : std::string("?"));
    }
    return false;
}

bool Statement::run()
{
    if (!m_stmt) return false;
    while (step()) {}
    return !m_failed;
}

void Statement::reset()
{
    if (!m_stmt) return;
    sqlite3_reset(m_stmt);
    sqlite3_clear_bindings(m_stmt);
    m_failed = false;
}

bool Statement::isNull(int col) const { return !m_stmt || sqlite3_column_type(m_stmt, col) == SQLITE_NULL; }
i64 Statement::getInt(int col) const { return m_stmt ? sqlite3_column_int64(m_stmt, col) : 0; }
double Statement::getDouble(int col) const { return m_stmt ? sqlite3_column_double(m_stmt, col) : 0.0; }

std::string Statement::getText(int col) const
{
    if (!m_stmt) return {};
    const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(m_stmt, col));
    return t ? std::string(t, static_cast<size_t>(sqlite3_column_bytes(m_stmt, col))) : std::string();
}

int Statement::columnCount() const { return m_stmt ? sqlite3_column_count(m_stmt) : 0; }

std::string Statement::columnName(int col) const
{
    const char* n = m_stmt ? sqlite3_column_name(m_stmt, col) : nullptr;
    return n ? std::string(n) : std::string();
}

Statement::ColumnType Statement::columnType(int col) const
{
    switch (m_stmt ? sqlite3_column_type(m_stmt, col) : SQLITE_NULL)
    {
        case SQLITE_INTEGER: return ColumnType::Integer;
        case SQLITE_FLOAT: return ColumnType::Real;
        case SQLITE_TEXT: return ColumnType::Text;
        case SQLITE_BLOB: return ColumnType::Blob;
        default: return ColumnType::Null;
    }
}

std::vector<u8> Statement::getBlob(int col) const
{
    if (!m_stmt) return {};
    const auto* b = static_cast<const u8*>(sqlite3_column_blob(m_stmt, col));
    const int n = sqlite3_column_bytes(m_stmt, col);
    return b ? std::vector<u8>(b, b + n) : std::vector<u8>();
}

// ---- Database ---------------------------------------------------------------------------------

Database::~Database() { close(); }

bool Database::open(const std::filesystem::path& file, bool readOnly)
{
    close();
    m_path = file.generic_string();
    const int flags = (readOnly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE)) | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(m_path.c_str(), &m_db, flags, nullptr) != SQLITE_OK)
    {
        BQ_LOG_ERROR("db", "cannot open {}: {}", m_path, m_db ? sqlite3_errmsg(m_db) : "out of memory");
        close();
        return false;
    }
    sqlite3_busy_timeout(m_db, 2000); // another connection mid-commit: wait rather than fail
    sqlite3_extended_result_codes(m_db, 1);
    if (m_path != ":memory:" && !readOnly && !exec("PRAGMA journal_mode=WAL;"))
    {
        close();
        return false;
    }
    if (!exec("PRAGMA foreign_keys=ON; PRAGMA synchronous=NORMAL;"))
    {
        close();
        return false;
    }
    // A corrupt or foreign file opens fine and fails on first read: check now.
    Statement check(*this, "PRAGMA quick_check;");
    if (!check.step() || check.getText(0) != "ok")
    {
        BQ_LOG_ERROR("db", "{} failed its integrity check", m_path);
        check = Statement();
        close();
        return false;
    }
    return true;
}

void Database::close()
{
    if (m_db) sqlite3_close_v2(m_db);
    m_db = nullptr;
}

bool Database::exec(std::string_view sql)
{
    if (!m_db) return false;
    char* err = nullptr;
    const std::string s(sql);
    if (sqlite3_exec(m_db, s.c_str(), nullptr, nullptr, &err) != SQLITE_OK)
    {
        BQ_LOG_ERROR("db", "exec failed: {} ({})", err ? err : "?", sql.substr(0, 80));
        sqlite3_free(err);
        return false;
    }
    return true;
}

i64 Database::lastInsertId() const { return m_db ? sqlite3_last_insert_rowid(m_db) : 0; }
int Database::changes() const { return m_db ? sqlite3_changes(m_db) : 0; }

int Database::userVersion()
{
    Statement s(*this, "PRAGMA user_version;");
    return s.step() ? static_cast<int>(s.getInt(0)) : -1;
}

bool Database::setUserVersion(int v) { return exec("PRAGMA user_version=" + std::to_string(v) + ";"); }

std::string Database::lastError() const { return m_db ? sqlite3_errmsg(m_db) : "not open"; }

// ---- Transaction ------------------------------------------------------------------------------

Transaction::Transaction(Database& db) : m_db(db) { m_active = m_db.exec("BEGIN IMMEDIATE;"); }

Transaction::~Transaction()
{
    if (m_active) m_db.exec("ROLLBACK;");
}

bool Transaction::commit()
{
    if (!m_active) return false;
    m_active = false;
    if (m_db.exec("COMMIT;")) return true;
    m_db.exec("ROLLBACK;");
    return false;
}

} // namespace bq::persist
