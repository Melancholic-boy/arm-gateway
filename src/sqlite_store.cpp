#include "gateway/sqlite_store.hpp"

#include <sqlite3.h>

#include <chrono>
#include <limits>
#include <utility>

namespace gateway {
namespace {

[[noreturn]] void fail(sqlite3* database, const char* operation)
{
    throw std::runtime_error(std::string(operation) + ": " + sqlite3_errmsg(database));
}

void check(sqlite3* database, int result, const char* operation)
{
    if (result != SQLITE_OK) fail(database, operation);
}

void execute(sqlite3* database, const char* sql)
{
    check(database, sqlite3_exec(database, sql, nullptr, nullptr, nullptr), sql);
}

// Prepared statement 生命周期只覆盖一次操作；析构时释放 SQLite 资源。
//sql预处理语句
class Statement {
public:
    Statement(sqlite3* database, const char* sql) : database_(database)
    {
        //准备sql
        check(database_, sqlite3_prepare_v2(database_, sql, -1, &statement_, nullptr),
              "prepare SQL");
    }
    ~Statement() { sqlite3_finalize(statement_); }//释放预处理资源
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bindInteger(int index, std::int64_t value)
    {   //sqlite3_bind_int64(statement_, index, value)，表示将第index？替换为value
        check(database_, sqlite3_bind_int64(statement_, index, value), "bind integer");
    }
    void bindReal(int index, double value)
    {
        check(database_, sqlite3_bind_double(statement_, index, value), "bind real");
    }
    void bindText(int index, const std::string& value)
    {
        check(database_, sqlite3_bind_text64(statement_, index, value.data(), value.size(),
                                            SQLITE_TRANSIENT, SQLITE_UTF8), "bind text");
    }
    bool next()
    {
        const int result = sqlite3_step(statement_);
        if (result == SQLITE_ROW) return true;
        if (result == SQLITE_DONE) return false;
        fail(database_, "execute prepared SQL");
    }
    void run()
    {
        if (next()) throw std::runtime_error("unexpected SQL result row");
    }
    std::int64_t integer(int column) const { return sqlite3_column_int64(statement_, column); }
    double real(int column) const { return sqlite3_column_double(statement_, column); }
    std::string text(int column) const
    {
        const auto* value = sqlite3_column_text(statement_, column);
        const int size = sqlite3_column_bytes(statement_, column);
        return value ? std::string(reinterpret_cast<const char*>(value), size) : std::string{};
    }

private:
    sqlite3* database_;
    sqlite3_stmt* statement_{};
};

std::int64_t queryInteger(sqlite3* database, const char* sql)
{
    Statement statement(database, sql);
    if (!statement.next()) throw std::runtime_error("SQL query returned no value");
    return statement.integer(0);
}

std::string queryText(sqlite3* database, const char* sql)
{
    Statement statement(database, sql);
    if (!statement.next()) throw std::runtime_error("SQL query returned no value");
    return statement.text(0);
}   

class Transaction {
public:
    explicit Transaction(sqlite3* database) : database_(database)
    {
        execute(database_, "BEGIN IMMEDIATE");
    }
    ~Transaction()
    {
        // 异常路径保留原始异常；析构回滚不再向外抛出。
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

SqliteStore::SqliteStore(const std::string& path, std::size_t max_records)
    : max_records_(max_records)
{
    if (max_records_ == 0 ||
        max_records_ > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw std::invalid_argument("max_records must fit a positive SQLite integer");
    }
    try {
        //打开数据库
        const int opened = sqlite3_open_v2(path.c_str(), &database_,
                                          SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        check(database_, opened, "open database");
        check(database_, sqlite3_busy_timeout(database_, 250), "set busy timeout");
        const auto version = queryInteger(database_, "PRAGMA user_version");
        if (version != 0 && version != 1) {
            throw std::runtime_error("unsupported database schema version");
        }

        execute(database_, "PRAGMA foreign_keys=ON");
        if (queryInteger(database_, "PRAGMA foreign_keys") != 1) {
            throw std::runtime_error("SQLite foreign keys could not be enabled");
        }
        if (queryText(database_, "PRAGMA journal_mode=WAL") != "wal") {
            throw std::runtime_error("SQLite WAL mode could not be enabled");
        }
        execute(database_, "PRAGMA synchronous=FULL");
        if (queryInteger(database_, "PRAGMA synchronous") != 2) {
            throw std::runtime_error("SQLite synchronous=FULL could not be enabled");
        }

        Transaction transaction(database_);
        execute(database_,
                "CREATE TABLE IF NOT EXISTS metadata("
                "key TEXT PRIMARY KEY, value TEXT NOT NULL);"
                "CREATE TABLE IF NOT EXISTS samples("
                "record_id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "device_id TEXT NOT NULL, collected_at_ms INTEGER NOT NULL,"
                "raw_temperature INTEGER NOT NULL, raw_humidity INTEGER NOT NULL,"
                "temperature_c REAL NOT NULL, humidity_percent REAL NOT NULL);"
                "CREATE TABLE IF NOT EXISTS outbox("
                "record_id INTEGER PRIMARY KEY REFERENCES samples(record_id) ON DELETE CASCADE);"
                "INSERT OR IGNORE INTO metadata(key,value)"
                " VALUES('gateway_id',lower(hex(randomblob(16))));"
                "PRAGMA user_version=1;");
        gateway_id_ = queryText(database_, "SELECT value FROM metadata WHERE key='gateway_id'");
        transaction.commit();
    } catch (...) {
        // 构造失败时本类析构函数不会执行。
        sqlite3_close(database_);
        database_ = nullptr;
        throw;
    }
}

SqliteStore::~SqliteStore()
{
    sqlite3_close(database_);
}

std::int64_t SqliteStore::append(const Sample& sample)
{
    // 先占写事务，再检查容量；两个连接不能同时越过同一个容量空位。
    Transaction transaction(database_);
    if (sampleCount() >= static_cast<std::int64_t>(max_records_)) throw StoreFull();

    Statement insert(database_,
                     "INSERT INTO samples(device_id,collected_at_ms,raw_temperature,"
                     "raw_humidity,temperature_c,humidity_percent) VALUES(?,?,?,?,?,?)");//占位
                
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        sample.collected_at.time_since_epoch()).count();
    insert.bindText(1, sample.device_id);
    insert.bindInteger(2, milliseconds);
    insert.bindInteger(3, sample.raw[0]);
    insert.bindInteger(4, sample.raw[1]);
    insert.bindReal(5, sample.temperature_c);
    insert.bindReal(6, sample.humidity_percent);
    insert.run();
    const std::int64_t id = sqlite3_last_insert_rowid(database_);

    Statement enqueue(database_, "INSERT INTO outbox(record_id) VALUES(?)");
    enqueue.bindInteger(1, id);
    enqueue.run();
    transaction.commit(); // 只有两个 INSERT 一起提交成功，才向调用者返回编号。
    return id;
}

std::vector<StoredRecord> SqliteStore::pending(std::size_t limit)
{
    if (limit > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw std::invalid_argument("pending limit exceeds SQLite integer range");
    }
    Statement query(database_,
                    "SELECT s.record_id,s.device_id,s.collected_at_ms,s.raw_temperature,"
                    "s.raw_humidity,s.temperature_c,s.humidity_percent "
                    "FROM outbox o JOIN samples s ON s.record_id=o.record_id "
                    "ORDER BY s.record_id ASC LIMIT ?");
    query.bindInteger(1, static_cast<std::int64_t>(limit));
    std::vector<StoredRecord> records;
    while (query.next()) {
        Sample sample;
        sample.device_id = query.text(1);
        sample.collected_at = std::chrono::system_clock::time_point(
            std::chrono::milliseconds(query.integer(2)));
        sample.raw = {static_cast<std::uint16_t>(query.integer(3)),
                      static_cast<std::uint16_t>(query.integer(4))};
        sample.temperature_c = query.real(5);
        sample.humidity_percent = query.real(6);
        records.push_back(StoredRecord{gateway_id_, query.integer(0), std::move(sample)});
    }
    return records;
}

bool SqliteStore::acknowledge(std::int64_t id)
{
    Statement remove(database_, "DELETE FROM outbox WHERE record_id=?");
    remove.bindInteger(1, id);
    remove.run();
    return sqlite3_changes(database_) != 0; // 如果删除或者影响了一行，返回非零。
}

std::int64_t SqliteStore::sampleCount() const
{
    return queryInteger(database_, "SELECT COUNT(*) FROM samples");
}

std::int64_t SqliteStore::pendingCount() const
{
    return queryInteger(database_, "SELECT COUNT(*) FROM outbox");
}

} // namespace gateway
