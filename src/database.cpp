#include "database.hpp"

#include <utility>
#include <string>
#include <limits>

namespace payment_gateway {


// ======================================
// ---------- HELPER FUNCTIONS ----------
// ======================================

void Database::close() noexcept { sqlite3_close_v2(db_); db_ = nullptr; } // Close connection & clean DB


// Error builder (operation name & SQLite error description)
std::string sqlite_error(sqlite3* db, const std::string& operation) {
    return operation + ": " + (db != nullptr ? sqlite3_errmsg(db) : "SQLITE_ERROR");
}


// Validate index parameter
void check_bind_index(sqlite3_stmt* statement, int index) {

    // Validate statement
    if (statement == nullptr) { throw payment_gateway::DatabaseError("CHECK_BIND_INDEX: null statement"); }
    const int count = sqlite3_bind_parameter_count(statement); // Get total SQL parameter number

    // Ensure index parameter within valid range (1 to count)
    if (index < 1 || index > count) {
        throw payment_gateway::DatabaseError("CHECK_BIND_INDEX: Invalid index");
    }
}


// Validate column index
void check_column_index(sqlite3_stmt* statement, int column) {

    // Validate statement
    if (statement == nullptr) { throw payment_gateway::DatabaseError("CHECK_COLUMN_INDEX: null statement"); }
    const int count = sqlite3_column_count(statement); // Get total column number

    // Ensure column index within valid range (0 - count)
    if (column < 0 || column >= count) {
        throw payment_gateway::DatabaseError("CHECK_COLUMN_INDEX: Invalid column index");
    }
}


// ==============================
// ---------- DATABASE ----------
// ==============================

// Constructor
Database::Database(const std::string& filename) {

    // Validate database connection (otherwise retrieve error, close and notify connection failure)
    // rc=Return Code (SQLITE_OK), open (or create) DB, FULLMUTEX= serialized access
    int rc = sqlite3_open_v2(
        filename.c_str(),
        &db_,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr
    );
    if (rc != SQLITE_OK) {
        std::string error = db_ ? sqlite3_errmsg(db_) : sqlite3_errstr(rc); // Retrieve error
        if (db_ != nullptr) { close(); } // Close
        throw DatabaseError("DATABASE: Failed to open database: " + error); // Throw error
    }

    // Timeout configuration (otherwise retrieve error, close and notify timeout setup failure)
    rc = sqlite3_busy_timeout(db_, 5000); // Set to 5 sec (before throwing error)
    if (rc != SQLITE_OK) {
        std::string error = sqlite3_errmsg(db_); // Retrieve error
        if (db_ != nullptr){ close(); } // Close
        throw DatabaseError("DATABASE: Failed to set SQLite busy timeout: " + error); // Throw error
    }

    // Enable foreign key connection (otherwise close and throw error)
    rc = sqlite3_exec( db_, "PRAGMA foreign_keys = ON", nullptr, nullptr, nullptr );
    if (rc != SQLITE_OK) {
        std::string error = sqlite_error( db_, "DATABASE: Enabling foreign keys failed" ); // Foreign keys not enabled
        close(); throw DatabaseError(error); // Close and throw error
    }
}


// Destructor
Database::~Database() noexcept { if (db_ != nullptr) { close(); } }


Statement Database::prepare(const std::string& sql) {
    if (db_ == nullptr) { throw DatabaseError("PREPARE: Database is not open"); } // Check connection open
    sqlite3_stmt* statement = nullptr; const char* tail = nullptr; // Pointers for SQL statement and tail

    // Compile SQL query into statement (-1 means determine SQL string length automatically [null terminator])
    int rc = sqlite3_prepare_v2( db_, sql.c_str(), -1, &statement, &tail );

    // Check SQL statement preparation successfull
    if (rc != SQLITE_OK) {
        if (statement != nullptr) { sqlite3_finalize(statement); } // Release statement before error
        throw DatabaseError(sqlite_error(db_, "PREPARE: Failed")); // Notify SQLite prepare error
    }
    if (statement == nullptr) { throw DatabaseError("PREPARE: No executable SQL statement"); } // No empty/comments-only SQL

    // Check remaining SQL after first statement (multiple statements could be present)
    sqlite3_stmt* extra_statement = nullptr;
    rc = sqlite3_prepare_v2(db_, tail, -1, &extra_statement, nullptr );

    // Determine whether extra statement shall be released
    if (rc != SQLITE_OK) {
        if (extra_statement != nullptr) { sqlite3_finalize(extra_statement); } // Release if valid
        sqlite3_finalize(statement); // Release original
        throw DatabaseError(sqlite_error(db_, "PREPARE: Invalid trailing SQL")); // Trailing SQL is invalid
    }

    // Prevent resource leaks, release both prepared statements
    if (extra_statement != nullptr) {
        sqlite3_finalize(extra_statement); sqlite3_finalize(statement);
        throw DatabaseError("PREPARE: Only one SQL statement is allowed per prepare call");
    }
    return Statement(statement); // Transfer to Statement object
}


void Database::execute_trusted(const std::string& sql) {
    if (db_ == nullptr) { throw DatabaseError("EXECUTE_TRUSTED: Database is not open"); } // Check connection open
    char* error_message = nullptr; // Pointer for error message
    int rc = sqlite3_exec( db_, sql.c_str(), nullptr, nullptr, &error_message ); // Execute directly

    // Check SQL execution status
    if (rc != SQLITE_OK) {
        std::string error = error_message != nullptr ? error_message : sqlite3_errmsg(db_); // Retrieve error
        sqlite3_free(error_message); // Release error from SQLite memory
        throw DatabaseError("EXECUTE_TRUSTED: " + error); // Throw exception containing error
    }
    sqlite3_free(error_message); // Release error from pointer
}


Transaction Database::begin_transaction() {
    execute_trusted("BEGIN IMMEDIATE"); // Start a write transaction and reserve lock inmmediately
    return Transaction(*this);
}


std::int64_t Database::last_insert_id() const {
    if (db_ == nullptr) { throw DatabaseError("LAST_INSERT_ID: database is not open"); } // Check DB open
    return static_cast<std::int64_t>( sqlite3_last_insert_rowid(db_) ); // Return Transaction object to lifecycle
}


int Database::changes() const {
    if (db_ == nullptr) { throw DatabaseError("CHANGES: database is not open"); } // Check DB open
    return sqlite3_changes(db_); // Return modified row number (INSERT, UPDATE or DELETE)
}


// ===============================
// ---------- STATEMENT ----------
// ===============================
Statement::Statement(sqlite3_stmt* statement) noexcept : statement_(statement) {}


Statement::~Statement() noexcept {
    if (statement_ != nullptr) { sqlite3_finalize(statement_); statement_ = nullptr; }
}


Statement::Statement(Statement&& other) noexcept : statement_(other.statement_) {
    other.statement_ = nullptr;
}


Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (statement_ != nullptr) { sqlite3_finalize(statement_); } // Avoid self-assignment, release current SQL statement
        statement_ = other.statement_; other.statement_ = nullptr; // Transfer from other object & clear pointer
    }
    return *this;
}


void Statement::bind(int index, std::int64_t value) {
    check_bind_index(statement_, index); // Check index parameter valid
    int rc = sqlite3_bind_int64( statement_, index, static_cast<sqlite3_int64>(value) ); // Bind INT to SQL parameter

    // Throw exception if binding fails
    if (rc != SQLITE_OK) {
        throw DatabaseError( sqlite_error(sqlite3_db_handle(statement_), "BIND(INT): Failed to bind integer") );
    }
}


void Statement::bind(int index, std::string_view value) {
    check_bind_index(statement_, index); // Check index parameter valid

    // Check text size within SQLite max int length
    if (value.size() > static_cast<std::size_t>(
            std::numeric_limits<int>::max())) {
        throw DatabaseError("BIND(STRING): Text value is too large for SQLite");
    }

    // SQLite treats a null pointer as SQL NULL, even when the length is zero.
    // Use a valid pointer so an empty string is stored as empty text.
    static constexpr char empty_text[] = "";
    const char* text = value.empty() ? empty_text : value.data();
    int rc = sqlite3_bind_text(
        statement_,
        index,
        text,
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT
    );

    // Throw exception if binding fails
    if (rc != SQLITE_OK) {
        throw DatabaseError( sqlite_error(sqlite3_db_handle(statement_), "BIND(STRING): Failed to bind text") );
    }
}


void Statement::bind_null(int index) {
    check_bind_index(statement_, index); // Check index parameter is valid
    int rc = sqlite3_bind_null(statement_, index); // Bind SQL NULL to parameter

    // Throw exception if binding fails
    if (rc != SQLITE_OK) {
        throw DatabaseError( sqlite_error(sqlite3_db_handle(statement_), "BIND_NULL: Failed to bind NULL") );
    }
}


void Statement::bind(std::string_view name, std::int64_t value) {
    if (statement_ == nullptr) { throw DatabaseError("BIND(STR_INT64): statement is null"); } // Check statement valid
    std::string parameter_name(name); // Convert parameter name to null-terminated string
    int index = sqlite3_bind_parameter_index( statement_, parameter_name.c_str() ); // Retrieve SQL parameter index

    // Throw exception if parameter name not found (or not existent)
    if (index == 0) { throw DatabaseError("BIND(STR_INT64): Unknown SQLite parameter name: " + parameter_name); }
    bind(index, value); // Bind value to index
}


void Statement::bind(std::string_view name, std::string_view value) {
    if (statement_ == nullptr) { throw DatabaseError("BIND(STR_STR): statement is null"); } // Check statement valid
    std::string parameter_name(name); // Convert parameter name to null-terminated string
    int index = sqlite3_bind_parameter_index( statement_, parameter_name.c_str() ); // Retrieve SQL parameter index
    if (index == 0) { throw DatabaseError("BIND(STR_STR): Invalid parameter name: " + parameter_name); } // Name not found / non-existent
    bind(index, value); // Bind value to index
}


bool Statement::step() {
    if (statement_ == nullptr) { throw DatabaseError("STEP: statement is null"); } // Check statement valid
    int rc = sqlite3_step(statement_); // Execute statement, advance next result row
    if (rc == SQLITE_ROW) { return true; } // Read row
    if (rc == SQLITE_DONE) { return false; } // Statement finished executing (no more rows)
    throw DatabaseError( sqlite_error(sqlite3_db_handle(statement_), "STEP: Failed statement") ); // Execution failed
}


std::int64_t Statement::column_int64(int column) const {
    check_column_index(statement_, column); // Validate column index
    return static_cast<std::int64_t>( sqlite3_column_int64(statement_, column) ); // Retrieve column value (int64)
}


std::string Statement::column_text(int column) const {
    check_column_index(statement_, column); // Validate column index
    const unsigned char* value = sqlite3_column_text(statement_, column); // Column value as UTF-8 text
    if (value == nullptr) { return ""; } // Return empty string if column contains NULL
    int bytes = sqlite3_column_bytes(statement_, column); // Retrieve length in bytes

    // Convert text into C++ string
    return std::string(
        reinterpret_cast<const char*>(value),
        static_cast<std::size_t>(bytes)
    );
}


bool Statement::column_is_null(int column) const {
    check_column_index(statement_, column); // Validate column index
    return sqlite3_column_type(statement_, column) == SQLITE_NULL; // Bool on whether value is NULL
}


void Statement::reset() {
    if (statement_ == nullptr) { throw DatabaseError("RESET: statement is null"); } // Validate prepared statement
    int reset_rc = sqlite3_reset(statement_); // Reset statement to execute again
    int clear_rc = sqlite3_clear_bindings(statement_); // Clear parameters

    // Resetting fail handling
    if (reset_rc != SQLITE_OK) {
        throw DatabaseError(
            sqlite_error(sqlite3_db_handle(statement_), "RESET: Failed to reset statement")
        );
    }

    // Binding clearing fail handling
    if (clear_rc != SQLITE_OK) {
        throw DatabaseError(
            sqlite_error(sqlite3_db_handle(statement_), "RESET: Failed to clear bindings")
        );
    }
}


// =================================
// ---------- TRANSACTION ----------
// =================================
Transaction::Transaction(Database& database) : database_(&database), active_(true) {}


Transaction::~Transaction() noexcept {

    // Rollback (transaction=active, DB=open) (database_->db_ means (*database_).db_, pointer to class member)
    if (active_ && database_ != nullptr && database_->db_ != nullptr) {
        sqlite3_exec( database_->db_, "ROLLBACK", nullptr, nullptr, nullptr ); // Discard uncommited changes
        active_ = false; // Mark transaction as inactive
    }
}


Transaction::Transaction(Transaction&& other) noexcept
    : database_(other.database_), active_(other.active_) {
    other.database_ = nullptr; other.active_ = false;
}


Transaction& Transaction::operator=(Transaction&& other) noexcept {

    // Prevent self-assignment
    if (this != &other) {

        // Roll back current transaction (if still active)
        if (active_ && database_ != nullptr && database_->db_ != nullptr) {
            sqlite3_exec( database_->db_, "ROLLBACK", nullptr, nullptr, nullptr );
        }
        database_ = other.database_; active_ = other.active_; // Transfer ownership from other object
        other.database_ = nullptr; other.active_ = false; // Clear source object (prevent transaction management)
    }
    return *this; // Return current object
}


void Transaction::commit() {
    if (!active_ || database_ == nullptr) { throw DatabaseError("COMMIT: inactive"); } // Check transaction=active & DB!=nullptr
    database_->execute_trusted("COMMIT"); // Commit and apply changes
    active_ = false; // Mark transaction as inactive
}


void Transaction::rollback() {
    if (!active_ || database_ == nullptr) { throw DatabaseError("ROLLBACK: INACTIVE"); } // Check transaction=active & DB!=nullptr
    database_->execute_trusted("ROLLBACK"); // Rollback & discard uncommited changes
    active_ = false; // Mark as inactive
}


} // namespace payment_gateway
