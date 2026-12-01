# Week 10, Day 2: TCP Gateway Skeleton

## Project description

This project implements a TCP proxy for an ISO 8583 payment gateway using C++17.

The gateway accepts incoming IPv4 TCP connections and forwards the byte stream transparently between each client and a dedicated ISO 8583 authorizer connection.

The gateway does not parse, interpret, or modify ISO 8583 messages.

## Project structure

iso8583_simulator/
│
├── resources/
│   └── Day_02_TCP_Gateway_Student_Worksheet.pdf
│
├── tests/
│   └── test_gateway.py
│
├── tests_results/
│   ├── environment-verification.log
│   ├── public-tests.log
│   └── gateway (generated executable)
│
├── .gitignore
├── gateway.cpp
├── logger.hpp
├── Makefile
└── README.md

The compiled executable is generated inside `tests_results/` and is not committed to Git.

## Dependencies

- Linux or Ubuntu (WSL2 supported).
- G++ with C++17 support.
- GNU Make.
- Python 3.9 or newer.

The public Python tests use the Python standard library. No external Python packages are required.

## Build instructions

Open a terminal in the repository root and execute:

```bash
make clean
make
```

The resulting executable is:

```text
tests_results/gateway
```

## Running the gateway

The executable accepts exactly two IPv4 endpoints:

```bash
./tests_results/gateway <listen IPv4:port> <authorizer IPv4:port>
```

Example:

```bash
./tests_results/gateway 0.0.0.0:8500 127.0.0.1:8600
```

The first argument specifies the listening IPv4 address and port.

The second argument specifies the authorizer IPv4 address and port.

Both arguments must use the IPv4:port format.

Invalid addresses, invalid ports, and missing arguments are rejected with a useful error message.

## Connection ownership and concurrency

The main thread owns the listening socket and continuously accepts incoming client connections.

Each accepted client receives a dedicated worker thread.

Each worker establishes and owns a separate TCP connection to the authorizer.

The worker manages two forwarding directions concurrently: client to authorizer, and authorizer to client.

Each direction forwards received bytes without interpreting or modifying them.

The forwarding code handles partial reads and partial writes. It does not assume that TCP read boundaries correspond to ISO 8583 message boundaries.

When one direction reaches EOF, the gateway propagates the half-close while allowing the reverse direction to finish.

When a fatal socket error occurs, both sockets belonging to that session are shut down.

Socket resources are released when the session ends.

An error in one client session does not intentionally terminate the gateway or unrelated sessions.

## Public tests

Run the supplied public tests from the repository root:

```bash
python3 tests/test_gateway.py --gateway-cmd './tests_results/gateway {listen} {authorizer}'
```

The tests cover:

- P1: A request and response through the gateway.
- P2: Multiple messages on one persistent connection.
- P3: Two concurrent clients.
- P4: Disconnect and reconnect.
- P5: Binary byte preservation.

## Test results

The public test output is saved to:

```text
tests_results/public-tests.log
```

The test results must reflect the actual execution of the public test suite.

## Written questions

The five written questions will be added in the final documentation pass.