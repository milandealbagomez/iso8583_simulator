# Week 11, Day 2 — Network Troubleshooting
## Incident Report: Gateway Communication Failure
#### Milan Alejandro De Alba Gómez

### 1. Failure reproduction
The direct authorizer request succeeded, while the same request through the gateway failed. The client reported an incomplete response frame.

### 2. Diagnostic evidence
The investigation used:
- ps to inspect running processes.
- ss to inspect listening ports and active connections.
- tcpdump to capture network traffic.
- strace to attempt system-call tracing.

Both gateway connections were observed in ESTABLISHED state during the request. Their Recv-Q and Send-Q values were zero in the recorded snapshots.
If applicable, document that attaching strace was denied by the development container with `Operation not permitted`. State whether starting the gateway under strace worked or was also denied.

### 3. Evidence interpretation
Successful TCP connection establishment did not prove successful application processing. The client-to-gateway and gateway-to-authorizer connections were established, but the expected application response was not returned.

### 4. Root cause
The defect was in prepare_upstream_frame() in gateway/src/session.cpp.
The gateway removed the original two-byte header but incorrectly declared the original complete frame size in the new header. The authorizer therefore waited for two additional bytes.

### 5. Correction
Changed the length argument from message.size() to body.size().
Neither the client nor authorizer was modified.

### 6. Validation
Record the actual results of:
- C++ compilation.
- Parser tests.
- Official public acceptance test.
- Direct communication.
- Gateway-mediated communication.
- Local rejection test.
- Final testing using the normal timeout.

### 7. Conclusion
The failure was caused by incorrect message framing in the gateway. Correcting the body-length calculation restored forwarding while preserving local transaction rejection.