# SQL and Relational Database Questions

## 1. What is SQL injection? Explain the difference between the SQL statement and its bound parameter values, and why parameterized queries protect against this vulnerability.

SQL injection happens when malicious command leaks into an app because user input is directly joined in a command without verification.
Parameterized queries avoid SQL using binding, as user input is treated as data rather than SQL instructions.
In this project, this should apply to fields like STAN, RRN, dates among others.

## 2. Explain the purpose of a primary key and a foreign key in a relational database. Give an example of how each could be used in a transaction-processing system.

A primary key uniquely identifies each record in a table, basically a unique ID.
In this project, transactions.id gives every transaction attempt its own unique ID.
A foreign key connects tables, for example, a merchant_id in a transaction can point to an existing merchant in the merchants table.

## 3. A transaction requires two related database updates, but the second one fails. Explain atomicity and how COMMIT and ROLLBACK preserve a consistent result.

Atomicity means all related database operations must succeed together, or none of them should be saved.
If both updates succeed, use COMMIT to save the changes, otherwise ROLLBACK to undo them.
This avoids being left with a partial operation.

## 4. Two database clients read the same record and both attempt to update it. What is a lost update? Explain one database-level method of preventing it.

A lost update happens when two clients read the same record and try to update it, so a client's changes overwrite the other's.
One way to prevent this in SQLite is by using BEGIN IMMEDIATE, which obtains write access early and prevents another writer from making changes at the same time.
Busy or timeout errors shall also be handled in case another process is already writing.

## 5. A database contains millions of transaction records. Explain how an index can speed up searches by a transaction reference and date, and identify one cost of maintaining indexes.

An index helps the database find records faster without having to check every row one by one.
In this project, an index using fields like stan, rrn, and transaction_date can make it easier and faster to find the correct transaction when an authorizer response arrives.
The downside is that indexes take up extra storage and require additional work whenever records are added, deleted, or changed.
