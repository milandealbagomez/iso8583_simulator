# Week 10 Day 5 — Written Answers

## 1. Why can a gateway reject a request locally while an upstream authorization remains necessary for allowed requests?

Because with simple checks policies can be enforced, for example, Luhn check, amount limit, unregistered merchant, etc.
Those checks happen before the issuer decision, different to sufficient funds, open account, etc.
In simple words, requests first need to pass local checks, if they do, they continue upstream to the authorizer (issuer).

## 2. Explain how backpressure differs from a transaction policy check.

Backpressure is focused on resources and traffic rate management, while policy enforcement is focused on transaction eligibility.

## 3. Why should policy evaluation return an explicit result and reason instead of mixing database writes into every rule?

An explicit decision keeps each rule focused on evaluating its input and makes rule order, decline codes, and reasons easy to test.
Persistence can be handled after the decision, avoiding partial writes or duplicated database logic when multiple rules are evaluated.
Also distinguishing policy declines from database failures.

## 4. What is the risk of treating an SQL lookup failure as “merchant not registered”?

An SQL failure could mean the database is unavailable, misconfigured, etc, which is very different to an absent merchant.
Treating both the same (RC 3) leads to false declines and confusing records and diagnostics, while hiding an infrastructure problem.
The gateway must treat SQL failures as technical failures, fail safely, and log a sanitized diagnostic.

## 5. Why is a monotonic clock preferable to wall-clock time when measuring gateway latency?

Because a monotonic clock is unaffected by external time changes like system clock, timezone change, etc.
This makes a monotonic clock consistent and reliable for measuring durations like processing and latency.
For timestamps and non elapsed-time measurements a wall-clock remains appropiate.
