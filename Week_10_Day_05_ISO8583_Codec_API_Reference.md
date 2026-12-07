## ISO 8583 Codec API Reference

Public interface: include/iso8583_parser.hpp. Implementation: src/iso8583_parser.cpp. This document describes the supplied codec as implemented; students use it and do not rewrite it.

## 1. Scope and guarantees

The codec converts between an ISO 8583 payload and a ParsedMessage. It handles the four-digit MTI, ASCII-hex bitmaps, fields selected by the presence map, fixed-length fields and LLVAR/LLLVAR/LLLLVAR length prefixes. It supports the 57 DE definitions configured in the project’s NIBSS union table.

It does not own TCP sockets, process the two-byte network length header, check Luhn, validate merchant registration, enforce amount limits, assess field presence for individual MTIs, or decide whether a payment is approved.

## 2. Public types

```
namespace payment_gateway {
enum class FieldFormat { unused, fixed, llvar, lllvar, llllvar };
struct FieldSpec {
FieldFormat format = FieldFormat::unused;
std::size_t maximum = 0;
};
struct ParsedMessage {
std::string mti;
std::array<bool, 129> present{};
std::array<std::string, 129> fields{};
};
class ParseError : public std::runtime_error { /* inherited ctor */ };
class ComposeError : public std::runtime_error { /* inherited ctor */ };
}
```

Indexing: arrays use the DE number directly. present[39] controls whether DE39 appears in the wire; fields[39] supplies the bytes. A nonempty fields slot with present=false is ignored. A present variable field may be empty and emits a zero-length prefix. Indices 0 and 1 are reserved; DE1 is a bitmap indicator, not an ordinary data field.

## 3. Public class API

```
class Iso8583Parser {
public:
using FieldTable = std::array<FieldSpec, 129>;
using PresenceMap = std::array<bool, 129>;
static FieldTable nibss_fields();
explicit Iso8583Parser(FieldTable fields = nibss_fields());
static std::string parse_fixed(const std::string& wire,
std::size_t& offset, std::size_t length);
static std::string parse_llvar(const std::string& wire,
std::size_t& offset, std::size_t maximum);
static std::string parse_lllvar(const std::string& wire,
std::size_t& offset, std::size_t maximum);
static std::string parse_llllvar(const std::string& wire,
std::size_t& offset, std::size_t maximum);
static PresenceMap parse_bitmaps(const std::string& wire,
std::size_t& offset);
ParsedMessage parse(const std::string& payload) const;
std::string compose(const ParsedMessage& message) const;
};
```

## Constructor and field specification

nibss_fields() returns the default 57-field mapping. Iso8583Parser(fields) stores a copy of a custom mapping; the default constructor uses nibss_fields(). The table defines each DE’s format and fixed length or maximum variable length. An entry marked unused is unsupported.


## parse(payload)

Input: complete ISO payload starting at the 4-byte MTI, without TCP length header. Return: fully populated ParsedMessage. Throws ParseError for malformed MTI, invalid or missing bitmap characters, truncated fields, invalid variable-length prefix, field larger than the configured maximum, unsupported DE or trailing bytes. A failure does not return a partially parsed message.

## compose(message)

Input: ParsedMessage with four decimal MTI characters and present[] flags. Return: complete ISO payload without a TCP length header. The function derives one or two bitmaps, serializes present fields in ascending DE order, and prefixes variable fields with 2/3/4 decimal digits. Throws ComposeError for invalid MTI, reserved indices, unsupported DE, incorrect FIXED size, or variable field exceeding its maximum or prefix capacity.

## parse_fixed(wire, offset, length)

Reads exactly length bytes from offset and advances offset on success. Throws ParseError if the requested range lies outside the available bytes. Zero-length reads are allowed.

## parse_llvar / parse_lllvar / parse_llllvar

Reads an ASCII decimal length prefix of 2, 3 or 4 bytes, then that many field bytes. The declared size must not exceed maximum or remaining input. On success the caller offset advances past the prefix and value. On failure, a ParseError is thrown; the helper does not commit an incomplete cursor advance.

## parse_bitmaps(wire, offset)

Reads a 16-character ASCII-hex primary bitmap; if bit 1 is set, reads 16 more characters for the secondary bitmap. Returned PresenceMap has indices 2..128 set according to the bitmap. present[1] is cleared because it is an indicator. The offset advances past the bitmap(s). Invalid hex and missing bytes raise ParseError.

## 4. Wire encoding details

| Component | Encoding |
| --- | --- |
| MTI | Exactly 4 ASCII decimal digits. |
| Primary bitmap | 16 ASCII hexadecimal characters, uppercase on compose. |
| Secondary bitmap | Another 16 ASCII hex characters when a present DE is above 64. |
| FIXED | Exactly FieldSpec.maximum bytes, with no length prefix. |
| LLVAR | 2 decimal length digits followed by the value, up to configured maximum. |
| LLLVAR | 3 decimal length digits followed by the value, up to configured maximum. |
| LLLLVAR | 4 decimal length digits followed by the value, up to configured maximum. |

The bitmap is ASCII hexadecimal in this implementation, not eight raw bitmap bytes. The codec does not automatically pad fixed fields; callers must provide the exact number of bytes.

## 5. Typical use: parse and read fields

```
using namespace payment_gateway;
Iso8583Parser codec;
try {
ParsedMessage request = codec.parse(iso_payload);
if (request.present[4]) {
const std::string& amount_minor = request.fields[4];
}
if (request.present[42]) {
const std::string& merchant_id = request.fields[42];
}
} catch (const ParseError& e) {
// Reject or close according to the gateway protocol policy.
// Do not forward malformed input or log the full wire.
}
```


## 6. Typical use: build a local response

```
using namespace payment_gateway;
ParsedMessage response{};
response.mti = "0110"; // reply to 0100
response.present[11] = true;
response.fields[11] = request.fields[11]; // STAN, 6 bytes
response.present[37] = true;
response.fields[37] = request.fields[37]; // RRN, 12 bytes
response.present[39] = true;
response.fields[39] = "03"; // local merchant decline
try {
const std::string iso_payload = codec.compose(response);
// Add the TCP length prefix before sending.
} catch (const ComposeError& e) {
// Cannot send an invalid response. Handle as gateway error.
}
```

The example illustrates the codec API; message-level mandatory fields must still follow the relevant host profile. Do not clone an entire request blindly into a rejection, as it may echo sensitive DEs that do not belong in a response.

## 7. TCP framing is the caller’s responsibility

```
std::string payload = codec.compose(response);
if (payload.empty() || payload.size() > 65535)
throw std::runtime_error("invalid TCP payload size");
const auto size = static_cast<unsigned>(payload.size());
std::string frame;
frame.push_back(static_cast<char>((size >> 8) & 0xff));
frame.push_back(static_cast<char>(size & 0xff));
frame += payload;
// Send all frame bytes, handling partial writes appropriately.
```

The two-byte header is an unsigned network-byte-order (big-endian) payload length. Remove and validate it before calling parse(). TCP read() boundaries are unrelated to frame boundaries: one read may contain a partial frame or multiple complete frames. compose() does not add this header.

## 8. Errors and what they mean

| Failure | Exception / response |
| --- | --- |
| Truncated bitmap, invalid hex, malformed prefix, unexpected | ParseError during parse(). |
| trailing bytes |   |
| Field has an unsupported DE in a bitmap | ParseError during parse(). |
| Invalid composed MTI, reserved DE0/DE1, wrong fixed length | ComposeError during compose(). |
| Variable field exceeds configured maximum | ComposeError during compose(); ParseError if received. |
| Luhn failure, amount limit, unknown merchant | Not codec exceptions. Gateway business decision. |
| Invalid TCP header / socket timeout | Not codec exceptions. Gateway transport handling. |

Both exception classes inherit std::runtime_error and expose what(). The strings describe codec defects, not host-defined ISO 8583 response codes. There is no automatic mapping from exception text to DE39.

## 9. Field definitions used by the default codec

The list below is generated from the actual nibss_fields() mapping in the source. FIXED numbers are exact lengths; variable numbers are maximum value lengths. Unlisted fields are unsupported. DE70 is deliberately absent.

DE / Format / Length

2 LLVAR 19

DE / Format / Length

DE / Format / Length

30 FIXED 9

54 LLLVAR 120


| DE / Format / Length | DE / Format / Length | DE / Format / Length |
| --- | --- | --- |
| 3 FIXED 6 | 31 FIXED 9 | 55 LLLVAR 510 |
| 4 FIXED 12 | 32 LLVAR 11 | 56 LLLVAR 4 |
| 5 FIXED 12 | 33 LLVAR 11 | 58 LLLVAR 11 |
| 7 FIXED 10 | 35 LLVAR 37 | 59 LLLVAR 255 |
| 9 FIXED 8 | 37 FIXED 12 | 60 LLLVAR 999 |
| 11 FIXED 6 | 38 FIXED 6 | 62 LLLVAR 999 |
| 12 FIXED 6 | 39 FIXED 2 | 63 LLLLVAR 9999 |
| 13 FIXED 4 | 40 FIXED 3 | 64 FIXED 64 |
| 14 FIXED 4 | 41 FIXED 8 | 67 FIXED 2 |
| 15 FIXED 4 | 42 FIXED 15 | 90 FIXED 42 |
| 16 FIXED 4 | 43 FIXED 40 | 95 FIXED 42 |
| 18 FIXED 4 | 44 LLVAR 25 | 98 FIXED 25 |
| 22 FIXED 3 | 45 LLVAR 76 | 100 LLVAR 11 |
| 23 FIXED 3 | 48 LLLVAR 999 | 102 LLVAR 28 |
| 25 FIXED 2 | 49 FIXED 3 | 103 LLVAR 28 |
| 26 FIXED 2 | 50 FIXED 3 | 123 LLLVAR 15 |
| 28 FIXED 9 | 52 FIXED 16 | 124 LLLLVAR 9999 |
| 29 FIXED 9 | 53 FIXED 96 | 128 FIXED 64 |

## 10. Limits and non-guarantees

The parser guarantees structural interpretation against its field table, not scheme-specific semantic correctness. It does not verify a PAN checksum, whether DE42 is registered, whether DE4 is below a limit, or whether a given MTI is permitted to contain each DE. The composer can produce a structurally valid payload that a real authorizer rejects for business or message-profile reasons.

For Day 5, keep the codec unchanged. Implement gateway policy before forwarding, compose only local rejection replies, and continue forwarding accepted complete frames byte-for-byte. Store no PAN or raw ISO wire in transaction records or diagnostic logs.
