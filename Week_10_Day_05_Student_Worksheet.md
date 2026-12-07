## Giving the Gateway Teeth: Local Policy Enforcement

## The task

Extend the supplied, working gateway with local pre-authorization checks. Eligible requests must continue unchanged to the upstream authorizer. Requests failing a local rule must receive a gateway-generated decline and must never reach the upstream socket. Record either outcome in the existing SQLite transactions table.

Use the supplied parser, composer, TCP implementation and database wrapper. The composer is finished infrastructure; implementing an ISO 8583 encoder is not part of this assignment.

## Programming assignment - 75 points

| Area | Required behavior | Points |
| --- | --- | --- |
| Policy checks | Amount below 10,000.00; PAN passes Luhn; DE42 exists in the supplied merchant table. 25 |   |
| Routing and local | Forward eligible requests unmodified. Reject locally with the correct MTI/DE39 and avoid | 20 |
| replies | all upstream forwarding. |   |
| Invalid input | Handle framing faults, parse failures and missing required fields safely, without | 10 |
|   | inventing successful outcomes. |   |
| SQLite integration | Record rejected attempts as DECLINED and retain the existing request/response | 10 |
|   | workflow for forwarded attempts. |   |
| Timing and diagnostics | Measure processing latency, enforce bounded waits, and produce sanitized diagnostic | 10 |
|   | events. |   |

events.

## Decision contract

| Check (in order) | Pass condition | Failure DE39 |
| --- | --- | --- |
| Amount: DE4 | Integer minor units strictly below 1,000,000 (two-decimal currency | 61 |
|   | assumption). |   |
| PAN: DE2 | Valid length and digits; Luhn checksum passes. | 14 |
| Merchant: DE42 | Exact merchant identifier found in authorized_merchants. | 03 |
| All pass | Forward request; upstream makes the final decision. | Upstream |
|   |   | code |

Apply these business checks to incoming 0100 and 0200 requests. Preserve existing forwarding of 0220 advice, 0420 reversal, network messages and their corresponding responses. A request with multiple failures receives the result of the first failing check shown above.

Use DE42 as a fixed-width, 15-character merchant identifier. The supplied database includes MERCHANT0000001 through MERCHANT0000010. A missing database or SQL error is a technical failure, not evidence of an unregistered merchant.

## Invalid messages and connection behavior

- Invalid TCP length prefix, impossible frame size or truncated frame at end of connection: stop processing that frame, close the affected session safely, and log a sanitized reason. Never relay invalid frame bytes.


• Valid frame containing unparseable ISO 8583: do not forward it and do not create a fabricated transaction row. When a reliable response MTI and correlation context cannot be determined, close that session rather than fabricating an ISO response. • Parseable 0100/0200 missing one of the required policy fields: return DE39=30 (format error) if a valid response can be composed. Otherwise close the affected session. Never treat missing DE2 or DE42 as a legitimate business decline.

- Isolate client failures: bad input from one client must not terminate other workers or the gateway process.


## Timing requirements

- Use a monotonic clock to measure elapsed time from receipt of a complete framed request until a local reply is queued or an upstream response is sent back. Include a sanitized outcome and elapsed milliseconds in diagnostics.

- Keep upstream and database waits bounded; use explicit, configurable timeouts. A timeout must not be reported as an approval or as proof that the upstream did nothing.

- Measure local rejection latency separately from forwarded round-trip latency. Tests check that a local rejection returns promptly without waiting for an upstream reply; they do not impose a hard real-time guarantee.

## Persistence rules

- Locally rejected valid financial requests create or update the corresponding transaction record with status DECLINED, the selected DE39, and completed_at.

- Forwarded requests retain the Day 4 PENDING lifecycle; the matching upstream reply updates the same row. Correlate using DE11, DE37 and transaction_date (derived from DE13).

- Do not store full PAN, raw ISO wires, track data or PIN blocks. Database diagnostics must not disclose sensitive content.

## Acceptance scenarios

| Case | Expected observation |
| --- | --- |
| Allowed request | Upstream receives identical request bytes; its response is relayed; database reflects |
|   | upstream outcome. |
| Amount 10,000.00 | Local DE39=61; zero upstream bytes; DECLINED row. |
| Invalid Luhn PAN | Local DE39=14; zero upstream bytes; DECLINED row. |
| Unregistered merchant | Local DE39=03; zero upstream bytes; DECLINED row. |
| Multiple failed rules | First failing rule wins; a single local response. |
| Invalid frame / invalid ISO | No upstream forwarding; safe close or DE39=30 when a valid response can be formed. |
| Slow upstream / database fault | Bounded wait; sanitized diagnostic; no invented approval. |
| Multiple clients | A bad client does not interrupt valid clients. |

## Questions - 25 points (5 points each)

- 1. Why can a gateway reject a request locally while an upstream authorization remains necessary for allowed requests?

- 2. Explain how backpressure differs from a transaction policy check.

- 3. Why should policy evaluation return an explicit result and reason instead of mixing database writes into every rule?

- 4. What is the risk of treating an SQL lookup failure as “merchant not registered”?

- 5. Why is a monotonic clock preferable to wall-clock time when measuring gateway latency?

## Submission

Submit one Git repository clone URL with the C++17 project, schema, public tests and five written answers. The grader will build and run reserved tests. Keep the existing gateway CLI and ISO8583_DB_PATH configuration.
