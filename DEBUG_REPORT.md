# W11D1 Debug Report — Debugging Fundamentals

**Name:** Milan Alejandro De Alba Gómez  
**Branch:** `week11-day1-debugging`  
**Date:** 7 December 2026

## 1. Initial symptom and reproduction

The local-decline acceptance scenario returns the expected ISO 8583 decline response, but the corresponding SQLite rows remain `PENDING` with a NULL `outcome_code`, instead of becoming `DECLINED` with the relevant response code.

Commands used:

```bash
cmake -S gateway -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j2
ctest --test-dir build --output-on-failure
python3 week11/day01/test_acceptance.py build/gateway gateway/schema.sql --scenario normal
python3 week11/day01/test_acceptance.py build/gateway gateway/schema.sql --scenario local
```

**Reference baseline from checking the supplied ZIP (confirm against your own run):**

- CTest: `100% tests passed, 0 tests failed` (1 test).
- Normal acceptance: `PASS normal: ISO responses, routing and persistence`.
- Local acceptance: fails with a SQLite mismatch. Expected rows are `('005001', 'DECLINED', '61')`, `('005002', 'DECLINED', '14')`, and `('005003', 'DECLINED', '03')`; actual rows are the same STANs with `PENDING` and `NULL` outcome codes.

Rerun these commands in your own project and record your actual results in case your environment differs.

## 2. GDB investigation and evidence

The gateway was built in `Debug` mode and started under GDB. The local decline was sent from a second terminal while GDB was paused at the persistence function.

Gateway command:

```bash
ISO8583_DB_PATH=/tmp/w11d1-debug.sqlite gdb --args ./build/gateway 127.0.0.1:8500 127.0.0.1:8501
```

GDB commands used:

```gdb
set pagination off
break payment_gateway::Session::record_transaction
break session.cpp:68 if operation == 0
run
info args
print msg.mti
print direction
backtrace
continue
```

**Actual observations from my GDB session (paste your own output; do not copy expected values as if they were observed):**

```text
[Paste the first request-call values here]
[Paste the local response-call values here]
[Paste the conditional-breakpoint / early-return evidence here]
```

## 3. Root cause and correction

**Root cause (in my own words):**

[Explain what GDB showed about the response message and the direction passed to the persistence function, and why the function did not reach the database update path.]

**Correction:**

[Identify the single source line changed in `gateway/src/session.cpp` and explain why this makes the response follow the existing response/update path.]

No acceptance tests, database schema, ISO 8583 protocol fields, or unrelated source files were changed.

## 4. Final verification

After the correction, I rebuilt and reran the tests:

```bash
cmake --build build -j2
ctest --test-dir build --output-on-failure
python3 week11/day01/test_acceptance.py build/gateway gateway/schema.sql --scenario normal
python3 week11/day01/test_acceptance.py build/gateway gateway/schema.sql --scenario local
```

Results:

- CTest: [paste final result]
- Normal acceptance: [paste final result]
- Local acceptance: [paste final result]
- Regression check: [confirm the normal approval still persists as `APPROVED`/`00`, and local declines persist as `DECLINED` with their response codes]

## 5. Files changed

- `gateway/src/session.cpp` — [describe the minimal correction]
- `DEBUG_REPORT.md` — investigation and verification report

The supplied acceptance tests and `gateway/schema.sql` were left unchanged.
