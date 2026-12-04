## ISO 8583 - Transaction Persistence

WEEK 10 - DAY 4 | STUDENT WORKSHEET | C++17 / SQLITE

## The task

Extend the working Day 3 TCP gateway to record financial transaction attempts and their outcomes in a SQLite database. A transaction should have one business record: create it when the request is observed, then update that record when the corresponding response arrives. Correlate requests and responses using STAN (DE11) and RRN (DE37), not the TCP connection.

The gateway remains a transparent, bidirectional proxy. It must not authorize, reject, modify or generate ISO 8583 messages. Merchant validation and local replies are reserved for Day 5.

## Practical assignment - 75 points

| Task | Expected behavior | Points |
| --- | --- | --- |
| 1. Database foundation | Open/close SQLite safely; create the database and schema; use C++17 RAII. | 15 |
| 2. Safe SQL access | Use prepared statements and bound parameters; check errors, finalize statements | 15 |
|   | and manage transactions. |   |
| 3. Financial event | Identify financially relevant request/response messages; extract business data | 15 |
| mapping | without storing sensitive payment payloads. |   |
| 4. Request/response | Insert PENDING attempts; match responses with STAN + RRN; update the correct | 20 |
| correlation | record, including out-of-order responses. |   |
| 5. Gateway behavior | Preserve original TCP bytes, support independent clients and database contention, | 10 |
| and concurrency | and handle persistence failures. |   |

## Business schema

Use the supplied simplified transactions table (or an equivalent schema). It represents a business operation, not a copy of the ISO 8583 wire. Its minimum information is: internal ID, cardholder reference, merchant reference, transaction type, amount in minor currency units, currency, current outcome, creation/completion timestamps, and the STAN/RRN correlation values. Fields legitimately absent from a message may be NULL. Do not key correlation by socket, source port or arrival order.

STAN/RRN values can be reused on different dates. Correlate by STAN, RRN and transaction_date, not by STAN/RRN alone. Do not impose a permanent global UNIQUE constraint on the pair. Use transaction date and further context when necessary to avoid matching an unrelated historical row.

```
CREATE TABLE transactions (
id INTEGER PRIMARY KEY, stan TEXT NOT NULL,
rrn TEXT NOT NULL, transaction_date TEXT NOT NULL,
cardholder_ref TEXT, merchant_ref TEXT,
operation TEXT NOT NULL,
amount_minor INTEGER, currency TEXT,
status TEXT NOT NULL DEFAULT 'PENDING',
outcome_code TEXT, created_at TEXT NOT NULL,
completed_at TEXT
);
```

## Messages in scope

Process financial requests and corresponding responses from the supplied NIBSS/course flows, including authorization, financial requests/advices and reversals (for example 0100/0110, 0200/0210, 0220/0230 and 0420/0430). A reversal is a distinct business operation, not an overwrite of its original purchase. Administrative/network traffic such as 0800/0810 does not create a financial transaction.


A message that cannot be parsed reliably must not generate a fabricated transaction row. Log the diagnostic condition safely and continue forwarding the original TCP frame. Do not persist PAN, Track 2, PIN block, DE55 contents or complete raw wires.

## Required observable behavior

On a valid request: insert a PENDING operation with the extracted business data and correlation identifiers. On a matching response: update that same row with the returned outcome and completion time; do not insert a duplicate transaction. Without a response: retain the attempt as PENDING. On duplicate messages: avoid creating or completing the same attempt twice, while preserving legitimate distinct operations.

On database failure: emit a sanitized diagnostic and keep the proxy running and forwarding. Configure a bounded SQLite busy timeout; do not block the network indefinitely. No local ISO 8583 error response is permitted in Day 4.

## Testing and submission

## Acceptance scenarios

| Scenario | Expected persisted result |
| --- | --- |
| Successful authorization | One row, created PENDING, later updated with the actual authorizer response. |
| Declined authorization | One row with declined outcome, not a second row for the response. |
| Financial advice | A financial operation is recorded and updated if a response is received. |
| Reversal | A separate operation is recorded and correlated with its own response. |
| No response / timeout | The request remains identifiable as PENDING; a timeout is not treated as a decline. |
| Interleaved STAN/RRN | Replies update their respective rows even when several operations are outstanding. |
| Concurrent clients | Independent workers store records correctly in the same SQLite database file. |
| Malformed ISO / 0800 | No fabricated financial transaction; the original frame is still forwarded. |

## SQL and relational database questions - 25 points (5 points each)

- 1. What is SQL injection? Explain the difference between the SQL statement and its bound parameter values, and why parameterized queries protect against this vulnerability.

- 2. Explain the purpose of a primary key and a foreign key in a relational database. Give an example of how each could be used in a transaction-processing system.

- 3. A transaction requires two related database updates, but the second one fails. Explain atomicity and how COMMIT and ROLLBACK preserve a consistent result.

- 4. Two database clients read the same record and both attempt to update it. What is a lost update? Explain one database-level method of preventing it.

- 5. A database contains millions of transaction records. Explain how an index can speed up searches by a transaction reference and date, and identify one cost of maintaining indexes.

## Submission

Publish your completed Day 4 project in a Git repository and submit its clone URL. The instructor will clone it, build with CMake, run public and reserved automated tests, inspect SQLite records, and grade the five written answers separately. Keep the Day 3 parser and the TCP proxy operational. Include build instructions and a reproducible way to initialize an empty database.


## Database wrapper — implement the TODOs

The starter package includes the working Day 3 TCP gateway and parser, plus include/database.hpp and src/database.cpp. The header defines Database (connection), Statement (prepared query) and Transaction (automatic rollback guard). The .cpp contains method signatures and TODOs, not a finished implementation.

Implement constructor/destructor ownership, prepared SQL, binding, result extraction, movement without double-free, error handling, and commit/rollback. One worker owns one connection. Finish and destroy statements before closing the owning connection.

## Never use unexplained numeric literals at bind call sites

Prefer named SQL parameters. These avoid accidentally swapping STAN, RRN and transaction date:

```
auto st = db.prepare(
"SELECT id FROM transactions "
"WHERE stan=:stan AND rrn=:rrn "
"AND transaction_date=:day");
st.bind(":stan", stan);
st.bind(":rrn", rrn);
st.bind(":day", transaction_date);
```

If you choose positional placeholders instead, give each position a descriptive constant scoped to that statement:

```
static constexpr int kStan = 1;
static constexpr int kRrn = 2;
static constexpr int kDay = 3;
auto st = db.prepare(
"SELECT id FROM transactions "
"WHERE stan=? AND rrn=? AND transaction_date=?");
st.bind(kStan, stan);
st.bind(kRrn, rrn);
st.bind(kDay, transaction_date);
```

SQLite parameter indices begin at 1; result-column indices begin at 0. Constants such as kStan are SQL placeholder positions, not ISO 8583 DE numbers. Named parameters can be looked up through sqlite3_bind_parameter_index(). All values must use SQLite binding APIs; never concatenate ISO field values into SQL.

Scope is unchanged: persist financial operations, correlate attempts with responses using STAN + RRN + transaction date, preserve the proxy traffic, and do not generate replies. The five theory questions remain general SQL/database questions.


## Appendix A - SQLite C API reference

WEEK 10 - DAY 4 | FUNCTION SIGNATURES AND USAGE | C++17

The functions below are declared in <sqlite3.h>. Link with sqlite3 (e.g. target_link_libraries(gateway PRIVATE SQLite::SQLite3) after find_package(SQLite3 REQUIRED)). Signatures are the SQLite C API, not methods of the proposed C++ wrapper.

## A1. Connection lifecycle

```
int sqlite3_open_v2(const char* filename, sqlite3** ppDb,
int flags, const char* zVfs);
int sqlite3_close(sqlite3* db);
int sqlite3_busy_timeout(sqlite3* db, int ms);
sqlite3* db = nullptr;
int rc = sqlite3_open_v2(
"transactions.sqlite", &db,
SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
if (rc != SQLITE_OK) {
std::string error = db ? sqlite3_errmsg(db) : "open failed";
if (db) sqlite3_close(db);
throw std::runtime_error(error);
}
sqlite3_busy_timeout(db, 5000);
// Finish all statements before sqlite3_close(db).
```

Arguments: filename = path; ppDb = returned connection; flags = access mode; zVfs = optional VFS (normally nullptr). sqlite3_busy_timeout waits up to a bounded period on a locked database. A worker should own its own connection.

## A2. Preparing SQL and binding parameters

```
int sqlite3_prepare_v2(sqlite3* db, const char* zSql,
int nByte, sqlite3_stmt** ppStmt, const char** pzTail);
int sqlite3_bind_text(sqlite3_stmt*, int idx,
const char* value, int n, void(*destructor)(void*));
int sqlite3_bind_int64(sqlite3_stmt*, int idx, sqlite3_int64 value);
int sqlite3_bind_null(sqlite3_stmt*, int idx);
```

The index idx starts at 1 for each ? placeholder. Set n = -1 for a null-terminated string; use SQLITE_TRANSIENT to let SQLite copy the data. Supply integer money amounts in minor units, not floating-point values. Check every bind return code.

```
sqlite3_stmt* st = nullptr;
const char* sql = "SELECT id FROM transactions "
"WHERE stan = ? AND rrn = ? AND transaction_date = ?";
int rc = sqlite3_prepare_v2(db, sql, -1, &st, nullptr);
if (rc != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
sqlite3_bind_text(st, 1, stan.c_str(), -1, SQLITE_TRANSIENT);
sqlite3_bind_text(st, 2, rrn.c_str(), -1, SQLITE_TRANSIENT);
sqlite3_bind_text(st, 3, day.c_str(), -1, SQLITE_TRANSIENT);
```


## Appendix A - Executing and reading queries

WEEK 10 - DAY 4 | SQLITE C API CONTINUED

## A3. Executing, iterating, and reading typed values

```
int sqlite3_step(sqlite3_stmt* stmt);
sqlite3_int64 sqlite3_column_int64(sqlite3_stmt*, int column);
const unsigned char* sqlite3_column_text(sqlite3_stmt*, int column);
int sqlite3_column_type(sqlite3_stmt*, int column);
int sqlite3_column_count(sqlite3_stmt* stmt);
```

sqlite3_step returns SQLITE_ROW when a SELECT row is available, SQLITE_DONE when execution ends (including successful INSERT/UPDATE/DELETE), or an error code. Column indices start at 0. Inspect SQLITE_NULL before interpreting nullable columns.

```
for (;;) {
int rc = sqlite3_step(st);
if (rc == SQLITE_DONE) break;
if (rc != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(db));
sqlite3_int64 id = sqlite3_column_int64(st, 0);
// Copy text results before resetting/finalizing the statement.
(void)id;
}
```

## A4. Finalizing and reusing prepared statements

```
int sqlite3_finalize(sqlite3_stmt* stmt);
int sqlite3_reset(sqlite3_stmt* stmt);
int sqlite3_clear_bindings(sqlite3_stmt* stmt);
int sqlite3_changes(sqlite3* db);
sqlite3_int64 sqlite3_last_insert_rowid(sqlite3* db);
```

Always finalize a prepared statement, including on errors. reset restarts it but does not clear bound parameters; call clear_bindings if reusing it for another request. changes reports rows affected by the last INSERT/UPDATE/DELETE on

that connection.

```
int rc = sqlite3_step(st);
if (rc != SQLITE_DONE) {
std::string message = sqlite3_errmsg(db);
sqlite3_finalize(st);
throw std::runtime_error(message);
}
int affected = sqlite3_changes(db);
sqlite3_finalize(st);
if (affected != 1) { /* no matching transaction row */ }
```

## A5. Executing trusted SQL without bound inputs

```
int sqlite3_exec(sqlite3* db, const char* sql,
int (*callback)(void*,int,char**,char**),
void* context, char** errmsg);
void sqlite3_free(void* pointer);
char* error = nullptr;
int rc = sqlite3_exec(db, "BEGIN IMMEDIATE",
nullptr, nullptr, &error);
if (rc != SQLITE_OK) {
std::string msg = error ? error : sqlite3_errmsg(db);
sqlite3_free(error);
throw std::runtime_error(msg);
}
```

Use sqlite3_exec only with application-controlled statements such as BEGIN/COMMIT/ROLLBACK or a fixed schema. Never concatenate ISO 8583 field values into SQL.


## Appendix A - Transactions and safety

WEEK 10 - DAY 4 | CONCURRENCY, ERROR CODES, AND CONSULTATION

## A6. Transaction commands and expected behavior

BEGIN IMMEDIATE; -- acquire write intent early

COMMIT;

ROLLBACK;

Use sqlite3_exec(db, "BEGIN IMMEDIATE", ...) to begin a write transaction. The C++ transaction guard should issue ROLLBACK in a noexcept destructor if commit did not succeed. Make statement/connection ownership unambiguous: finalize statements before closing the database.

-- make changes permanent

-- undo changes after failure

## A7. Error inspection

```
const char* sqlite3_errmsg(sqlite3* db);
int sqlite3_extended_errcode(sqlite3* db);
int rc = sqlite3_step(st);
if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
const int code = sqlite3_extended_errcode(db);
std::string detail = sqlite3_errmsg(db);
// Log safely: never include PAN, PIN, raw ISO wire, or SQL secrets.
(void)code; (void)detail;
}
```

Key return codes: SQLITE_OK (success for many API calls), SQLITE_ROW, SQLITE_DONE, SQLITE_BUSY (temporarily locked), SQLITE_LOCKED, and SQLITE_CONSTRAINT. Do not treat a technical database error as a payment decline.

## A8. WAL and worker connections

```
PRAGMA journal_mode = WAL;
PRAGMA foreign_keys = ON;
-- Prefer sqlite3_busy_timeout(db, 5000) per connection.
```

WAL permits readers while a writer is active, but there is still only one writer at a time. Initialize journal mode once; enable foreign keys and a busy timeout on each worker connection. The lab uses best-effort persistence: log sanitized failures and continue forwarding the original TCP frame.

## A9. SQL queries to inspect the exercise database

```
SELECT id, stan, rrn, transaction_date, status
FROM transactions ORDER BY id DESC LIMIT 20;
SELECT id, status, outcome_code, created_at, completed_at
FROM transactions
WHERE stan = ? AND rrn = ? AND transaction_date = ?;
```

Typical workflow: request arrives - INSERT PENDING; response arrives - SELECT or UPDATE using STAN + RRN + transaction_date; verify exactly one intended record was updated; otherwise handle missing or ambiguous matches explicitly. No response means the original record remains PENDING.

## A10. Reference links

Official SQLite C API: https://sqlite.org/c3ref/intro.html Preparing SQL: https://sqlite.org/c3ref/prepare.html Binding: https://sqlite.org/c3ref/bind_blob.html Stepping: https://sqlite.org/c3ref/step.html Transactions: https://sqlite.org/lang_transaction.html WAL: https://sqlite.org/wal.html


## WEEK 10 / DAY 4 - DELIVERY AND TEST CONTRACT

This page supplements the main worksheet. It defines the automated test setup; the SQL/database questionnaire and SQLite API appendix are unchanged.

## Database creation (supplied)

```
python3 tools/init_database.py --db /tmp/day04.sqlite --reset
# Remove --reset to preserve existing rows.
```

The script reads the supplied schema.sql, configures WAL and verifies the transactions columns. It is written with Python standard-library sqlite3 for database provisioning only. The assignment remains to implement the C++ SQLite API wrapper and connect it to the gateway.

## Gateway command and database file

```
ISO8583_DB_PATH=/tmp/day04.sqlite \
./build/gateway 127.0.0.1:8500 127.0.0.1:8501
```

Preserve the existing two-argument gateway CLI. The environment variable ISO8583_DB_PATH identifies the one shared database file. Different worker threads use independent connections to that file. Do not add a mandatory third command-line argument.

## Testable business mapping

Financial request/response pairs: 0100/0110 = AUTHORIZATION, 0200/0210 = FINANCIAL, 0220/0230 = ADVICE, 0420/0430 = REVERSAL. Insert status PENDING on request; update to APPROVED when DE39=00, or DECLINED for other DE39 values. Without a response, keep PENDING. A reversal gets its own row.

Correlate by STAN (DE11), RRN (DE37), and transaction_date (derived from DE13 MMDD with UTC year context). Store transaction_date as YYYY-MM-DD, timestamps as UTC ISO-8601, DE4 as integer amount_minor, DE49 as currency, and DE42 as right-trimmed merchant_ref. A cardholder reference may be NULL; never persist the complete PAN or raw wire.

## Public tests (supplied)

```
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j2
ctest --test-dir build --output-on-failure
python3 tests/test_gateway_integration.py --gateway ./build/gateway
python3 tests/public/test_persistence.py --gateway ./build/gateway
```

The public persistence test suite uses framed TCP messages and reads the actual SQLite file after each scenario. The supplied starter must compile and pass the Day 3 regressions, but Day 4 persistence tests are expected to fail until students complete the TODOs and gateway integration.

## Submission

Submit a Git repository clone URL containing the completed source, schema, initialization script, public tests and five general SQL/database answers. Instructor-only tests are not distributed; the grader executes them separately.
