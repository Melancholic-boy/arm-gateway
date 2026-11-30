#include "gateway/receiver_store.hpp"
#include "gateway/mqtt_wire.hpp"

#include <sqlite3.h>

#include <stdexcept>
#include <string>

namespace gateway {
namespace {

void check(sqlite3* database, int result, const char* operation)
{
    if (result != SQLITE_OK) {
        throw std::runtime_error(std::string(operation) + ": " + sqlite3_errmsg(database));
    }
}

void execute(sqlite3* database, const char* sql)
{
    check(database, sqlite3_exec(database, sql, nullptr, nullptr, nullptr), sql);
}

class Statement {
public:
    Statement(sqlite3* database, const char* sql) : database_(database)
    {
        check(database_, sqlite3_prepare_v2(database_, sql, -1, &statement_, nullptr), "prepare SQL");
    }
    ~Statement() { sqlite3_finalize(statement_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bindText(int index, const std::string& value)
    {
        check(database_, sqlite3_bind_text64(statement_, index, value.data(), value.size(),
                                             SQLITE_TRANSIENT, SQLITE_UTF8), "bind text");
    }
    void bindInteger(int index, std::int64_t value)
    {
        check(database_, sqlite3_bind_int64(statement_, index, value), "bind integer");
    }
    bool next()
    {
        const int result = sqlite3_step(statement_);
        if (result == SQLITE_ROW) return true;
        if (result == SQLITE_DONE) return false;
        throw std::runtime_error(std::string("execute SQL: ") + sqlite3_errmsg(database_));
    }
    std::string text(int column) const
    {
        const auto* value = sqlite3_column_text(statement_, column);
        if (!value) throw std::runtime_error("expected non-null SQLite text");
        return {reinterpret_cast<const char*>(value),
                static_cast<std::size_t>(sqlite3_column_bytes(statement_, column))};
    }
    std::int64_t integer(int column) const { return sqlite3_column_int64(statement_, column); }

private:
    sqlite3* database_;
    sqlite3_stmt* statement_{};
};

class Transaction {
public:
    explicit Transaction(sqlite3* database) : database_(database) { execute(database_, "BEGIN IMMEDIATE"); }
    ~Transaction()
    {
        if (!committed_) sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void commit()
    {
        execute(database_, "COMMIT");
        committed_ = true;
    }
private:
    sqlite3* database_;
    bool committed_{};
};

} // namespace

ReceiverStore::ReceiverStore(const std::string& path)
{
    if (path.empty() || path.find('\0') != std::string::npos) {
        throw std::invalid_argument("receiver database path must be non-empty and contain no NUL bytes");
    }
    try {
        check(database_, sqlite3_open_v2(path.c_str(), &database_,
                                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr),
              "open receiver database");
        check(database_, sqlite3_busy_timeout(database_, 250), "set busy timeout");
        {
            Statement mode(database_, "PRAGMA journal_mode=WAL");
            if (!mode.next() || mode.text(0) != "wal") {
                throw std::runtime_error("receiver SQLite WAL mode could not be enabled");
            }
        }
        execute(database_, "PRAGMA synchronous=FULL");
        {
            Statement sync(database_, "PRAGMA synchronous");
            if (!sync.next() || sync.integer(0) != 2) {
                throw std::runtime_error("receiver SQLite synchronous=FULL could not be enabled");
            }
        }
        execute(database_,
                "CREATE TABLE IF NOT EXISTS received("
                "gateway_id TEXT NOT NULL,record_id INTEGER NOT NULL,payload TEXT NOT NULL,"
                "PRIMARY KEY(gateway_id,record_id))");
    } catch (...) {
        sqlite3_close(database_);
        database_ = nullptr;
        throw;
    }
}

ReceiverStore::~ReceiverStore() { sqlite3_close(database_); }

bool ReceiverStore::save(const StoredRecord& record)
{
    // 统一编码后比较内容，不受输入 JSON 的字段顺序/空白影响。
    const std::string payload = encodeRecord(record);
    Transaction transaction(database_);
    bool duplicate = false;
    {
        Statement existing(database_, "SELECT payload FROM received WHERE gateway_id=? AND record_id=?");
        existing.bindText(1, record.gateway_id);
        existing.bindInteger(2, record.record_id);
        if (existing.next()) {
            if (existing.text(0) != payload) {
                throw std::runtime_error("record identity conflicts with previously received payload");
            }
            duplicate = true;
        }
    }
    if (!duplicate) {
        Statement insert(database_, "INSERT INTO received(gateway_id,record_id,payload) VALUES(?,?,?)");
        insert.bindText(1, record.gateway_id);
        insert.bindInteger(2, record.record_id);
        insert.bindText(3, payload);
        if (insert.next()) throw std::runtime_error("unexpected receiver INSERT result row");
    }
    // 包括重复记录在内，只有提交成功，调用者才可以发业务 ACK。
    transaction.commit();
    return !duplicate;
}

} // namespace gateway
