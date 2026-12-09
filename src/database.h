#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

// Thin RAII wrapper over SQLite for basic data storage. No exceptions: failures
// return false / an invalid Statement, and error() has the message.

// One prepared statement. Parameter and column indexes are 0-based.
class Statement {
public:
    Statement() = default;
    ~Statement();
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    bool valid() const { return stmt_ != nullptr; }

    // Bind a parameter (?). Binding resets nothing; call reset() before reusing.
    bool bindNull(int index);
    bool bindInt(int index, std::int64_t value);
    bool bindDouble(int index, double value);
    bool bindText(int index, std::string_view value);  // UTF-8, copied

    // Advance. Returns true while a row is available; false when done or on error
    // (tell them apart with error(), which is empty after a normal finish).
    bool step();

    // Run a statement that returns no rows (INSERT/UPDATE/DELETE). False on failure.
    bool run();

    // Message of the latest failure of this statement (empty if none).
    std::string error() const;

    // Rewind for another run and clear all bound values.
    void reset();

    int columnCount() const;
    bool columnIsNull(int index) const;
    std::int64_t columnInt(int index) const;
    double columnDouble(int index) const;
    std::string columnText(int index) const;

private:
    friend class Database;
    Statement(sqlite3_stmt* stmt, sqlite3* db) : stmt_(stmt), db_(db) {}
    void finalize();

    sqlite3_stmt* stmt_ = nullptr;
    sqlite3* db_ = nullptr;
    int lastRc_ = 0;  // result of the latest step
};

class Database {
public:
    Database() = default;
    ~Database();
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Open (and create if missing, including parent folders) a database file.
    bool open(const std::filesystem::path& path);
    bool openMemory();  // temporary in-memory database
    void close();
    bool isOpen() const { return db_ != nullptr; }

    // Run one or more statements that return no rows.
    bool exec(const std::string& sql);

    // Compile one statement; an invalid Statement on error.
    Statement prepare(const std::string& sql);

    bool begin() { return exec("BEGIN"); }
    bool commit() { return exec("COMMIT"); }
    bool rollback() { return exec("ROLLBACK"); }

    std::int64_t lastInsertRowId() const;
    int changes() const;  // rows changed by the latest INSERT/UPDATE/DELETE

    // Message of the latest failure (empty if none).
    std::string error() const;

private:
    sqlite3* db_ = nullptr;
    std::string error_;
};

// Begin on construction; rolls back on destruction unless commit() succeeded.
class Transaction {
public:
    explicit Transaction(Database& db) : db_(db), active_(db.begin()) {}
    ~Transaction() { if (active_) db_.rollback(); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    bool active() const { return active_; }
    bool commit() {
        if (!active_) return false;
        active_ = !db_.commit();
        return !active_;
    }

private:
    Database& db_;
    bool active_;
};
