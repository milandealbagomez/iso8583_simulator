## Week 10 Day 5 — Local policy enforcement

Build the Day 5 gateway and run the included tests from the repository root:

```bash
cmake -S day05_codec_only -B day05_codec_only/build -DBUILD_TESTING=ON
cmake --build day05_codec_only/build -j2
ctest --test-dir day05_codec_only/build --output-on-failure -E proxy_tcp_integration
python3 public_tests/test_day05_gateway.py --gateway ./day05_codec_only/build/gateway
```

Initialize a database:

```bash
python3 day05_codec_only/tools/init_database.py --db /tmp/day05.sqlite --reset
```

Configure the bounded waits (milliseconds) and run the gateway:

```bash
export ISO8583_DB_PATH=/tmp/day05.sqlite
export ISO8583_CONNECT_TIMEOUT_MS=2000
export ISO8583_UPSTREAM_TIMEOUT_MS=5000
export ISO8583_DB_BUSY_TIMEOUT_MS=400
./day05_codec_only/build/gateway 127.0.0.1:8500 127.0.0.1:8501
```

The policy checks incoming 0100 and 0200 requests in this order: amount below 1,000,000 minor units (DE39=61 when the limit is reached), valid 12–19 digit Luhn PAN (DE39=14 on failure), then exact DE42 membership in `authorized_merchants` (DE39=03 when absent). Missing or malformed policy fields produce DE39=30 when a response can be composed. Eligible requests are forwarded byte-for-byte. Local declines are persisted as DECLINED; forwarded requests retain the PENDING-to-upstream-response lifecycle.

Timeout environment variables:

- `ISO8583_CONNECT_TIMEOUT_MS`: upstream connection timeout; default 2000, allowed 50–30000.
- `ISO8583_UPSTREAM_TIMEOUT_MS`: wait for upstream responses; default 5000, allowed 50–120000.
- `ISO8583_DB_BUSY_TIMEOUT_MS`: SQLite busy wait; default 400, allowed 0–30000.
