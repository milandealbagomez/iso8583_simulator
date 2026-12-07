# GDB investigation
#### Milan De Alba

I compiled the project with the Debug configuration and started the gateway under GDB using a fresh SQLite database.

I placed a breakpoint at `Session::record_transaction()` and inspected the original request and the local decline response.

For the original request, GDB showed:

- `msg.mti = "0100"`
- `direction = "request"`

For the local decline response, GDB showed:

- `msg.mti = "0110"`
- `msg.fields[39] = "61"`
- `direction = "request"`

Using `backtrace`, I confirmed that the second call came from `Session::start()` at line 303. Using `frame 1` and `info locals`, I also confirmed that `local = true`, `reason = "61"` and `response.mti = "0110"`.

I then used a conditional breakpoint at line 68:

```gdb
break session.cpp:68 if operation == 0
```

GDB stopped at:

```cpp
if(!operation)return;
```

The inspected values were:

```text
msg.mti = "0110"
direction = "request"
is_request = true
operation = 0x0
```

This evidence showed that the response was being interpreted as a request and that the operation lookup returned null.

## 3. Root cause and correction

The root cause was an incorrect direction argument in the local-decline persistence call.

In `Session::start()`, the original request was correctly passed to `record_transaction()` as a request, but the local decline response was also passed as a request.

Because the response had MTI `0110`, the function could not find a matching operation when interpreting it as a request. The operation remained null, and the function returned before executing the database update.

I corrected the second call by changing its direction argument from `"request"` to `"response"`.

This was a minimal correction because it preserved the existing database logic, schema, validation rules and ISO 8583 response. It allowed the response to be recognized correctly and the existing database update to execute.
