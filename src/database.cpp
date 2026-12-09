#include "database.h"

#include <sqlite3.h>

#include <utility>

namespace fs = std::filesystem;

// ---- Statement ----

Statement::~Statement() { finalize(); }

Statement::Statement(Statement&& other) noexcept
    : stmt_(std::exchange(other.stmt_, nullptr)), db_(std::exchange(other.db_, nullptr)), lastRc_(other.lastRc_) {}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        finalize();
        stmt_ = std::exchange(other.stmt_, nullptr);
        db_ = std::exchange(other.db_, nullptr);
        lastRc_ = other.lastRc_;
    }
    return *this;
}

void Statement::finalize() {
    if (stmt_) sqlite3_finalize(stmt_);
    stmt_ = nullptr;
}

bool Statement::bindNull(int index) {
    return stmt_ && sqlite3_bind_null(stmt_, index + 1) == SQLITE_OK;
}

bool Statement::bindInt(int index, std::int64_t value) {
    return stmt_ && sqlite3_bind_int64(stmt_, index + 1, value) == SQLITE_OK;
}

bool Statement::bindDouble(int index, double value) {
    return stmt_ && sqlite3_bind_double(stmt_, index + 1, value) == SQLITE_OK;
}

bool Statement::bindText(int index, std::string_view value) {
    return stmt_ && sqlite3_bind_text64(stmt_, index + 1, value.data(), value.size(),
                                        SQLITE_TRANSIENT, SQLITE_UTF8) == SQLITE_OK;
}

bool Statement::step() {
    if (!stmt_) return false;
    const int rc = sqlite3_step(stmt_);
    lastRc_ = rc;
    return rc == SQLITE_ROW;
}

bool Statement::run() {
    if (!stmt_) return false;
    lastRc_ = sqlite3_step(stmt_);
    return lastRc_ == SQLITE_DONE;
}

std::string Statement::error() const {
    if (lastRc_ == SQLITE_OK || lastRc_ == SQLITE_ROW || lastRc_ == SQLITE_DONE || !db_) return {};
    return sqlite3_errmsg(db_);
}

void Statement::reset() {
    if (!stmt_) return;
    sqlite3_reset(stmt_);
    lastRc_ = SQLITE_OK;
    sqlite3_clear_bindings(stmt_);
}

int Statement::columnCount() const { return stmt_ ? sqlite3_column_count(stmt_) : 0; }

bool Statement::columnIsNull(int index) const {
    return !stmt_ || sqlite3_column_type(stmt_, index) == SQLITE_NULL;
}

std::int64_t Statement::columnInt(int index) const {
    return stmt_ ? sqlite3_column_int64(stmt_, index) : 0;
}

double Statement::columnDouble(int index) const {
    return stmt_ ? sqlite3_column_double(stmt_, index) : 0.0;
}

std::string Statement::columnText(int index) const {
    if (!stmt_) return {};
    const auto* text = sqlite3_column_text(stmt_, index);
    if (!text) return {};
    return std::string(reinterpret_cast<const char*>(text),
                       static_cast<std::size_t>(sqlite3_column_bytes(stmt_, index)));
}

// ---- Database ----

Database::~Database() { close(); }

Database::Database(Database&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), error_(std::move(other.error_)) {}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        close();
        db_ = std::exchange(other.db_, nullptr);
        error_ = std::move(other.error_);
    }
    return *this;
}

bool Database::open(const fs::path& path) {
    close();
    error_.clear();

    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);

    const auto u8 = path.u8string();
    const std::string name(u8.begin(), u8.end());
    const int rc = sqlite3_open_v2(name.c_str(), &db_,
                                   SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        error_ = db_ ? sqlite3_errmsg(db_) : "out of memory";
        close();
        return false;
    }
    return true;
}

bool Database::openMemory() {
    close();
    error_.clear();
    if (sqlite3_open_v2(":memory:", &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                        nullptr) != SQLITE_OK) {
        error_ = db_ ? sqlite3_errmsg(db_) : "out of memory";
        close();
        return false;
    }
    return true;
}

void Database::close() {
    // Statements must be finalized first; with sqlite3_close_v2 a leftover one
    // only delays the actual close instead of failing.
    if (db_) sqlite3_close_v2(db_);
    db_ = nullptr;
}

bool Database::exec(const std::string& sql) {
    if (!db_) { error_ = "database is not open"; return false; }
    char* msg = nullptr;
    const int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &msg);
    if (rc != SQLITE_OK) {
        error_ = msg ? msg : sqlite3_errmsg(db_);
        sqlite3_free(msg);
        return false;
    }
    error_.clear();
    return true;
}

Statement Database::prepare(const std::string& sql) {
    if (!db_) { error_ = "database is not open"; return {}; }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), static_cast<int>(sql.size()), &stmt, nullptr) !=
        SQLITE_OK) {
        error_ = sqlite3_errmsg(db_);
        return {};
    }
    error_.clear();
    return Statement(stmt, db_);
}

std::int64_t Database::lastInsertRowId() const {
    return db_ ? sqlite3_last_insert_rowid(db_) : 0;
}

int Database::changes() const { return db_ ? sqlite3_changes(db_) : 0; }

std::string Database::error() const {
    if (!error_.empty() || !db_) return error_;
    return {};
}
