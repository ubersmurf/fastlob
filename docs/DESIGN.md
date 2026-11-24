## 1. FIX 4.2 Protocol Parser Architecture

The FIX 4.2 parser (`include/fastlob/fix_parser.hpp`, `src/fix_parser.cpp`) is engineered as a **single-pass, $O(N)$, zero-allocation** framing and tokenization module designed for the hot path of a low-latency trading gateway.

### 1.1 Key Design Decisions & Trade-offs

* **Zero-Allocation Parsing (`std::string_view`) & Ownership Contract:**
  * **Decision:** All string fields in `Header` and message bodies (`cl_ord_id`, `symbol`, `sender_comp_id`, etc.) are stored as `std::string_view` pointing directly into the caller's network/ring buffer. Zero heap allocations (`new`, `malloc`, `std::string`) occur during parsing.
  * **Trade-off & Contract:** The caller (network/gateway layer) owns the underlying buffer and guarantees its lifetime exceeds that of `ParsedMessage`. If an order rests in the matching engine book beyond the network read cycle, the gateway or order pool copies/interns only the required fixed-size identifiers (`Symbol`, `ClOrdID`) into pre-allocated memory.
* **Framing-First Validation (`8 -> 9 -> 10` before body tokenization):**
  * **Decision:** The parser validates `BeginString` (`Tag 8`), `BodyLength` (`Tag 9`), buffer completeness, and modulo-256 `Checksum` (`Tag 10`) *before* scanning individual `tag=value` fields.
  * **Rationale:** Prevents wasted CPU cycles tokenizing corrupted or partial TCP packets and provides fast early-exit rejection.
* **TCP Stream Framing Support (`ParseResult::consumed`):**
  * **Decision:** `ParseResult` returns `size_t consumed` representing the exact byte length of the parsed message (`0` on error or `TruncatedBuffer`).
  * **Rationale:** TCP is a byte stream, not a message stream; a single `recv()` call may contain a partial message or multiple coalesced FIX messages. Returning `consumed` enables the gateway loop to advance its read cursor cleanly without extra framing layers.
* **Fixed-Point Arithmetic (`int64_t` scaled by $10^4$):**
  * **Decision:** Prices (`Tag 44`) are parsed directly from ASCII into `int64_t` scaled by `kPriceScale = 10'000` (e.g., `"150.25"` $\rightarrow$ `1'502'500`) without touching IEEE-754 floating-point (`double`/`float`) instructions.
  * **Rationale:** Eliminates floating-point rounding anomalies in price comparisons and hash/map lookups, avoids FPU/SSE state transitions, and guarantees deterministic price-level indexing.
  * **Precision & Positivity Rules:** Strictly requires positive prices (`> 0`, rejecting `"0"`, `"0.0000"`, and negatives) and enforces a maximum of 4 decimal places (rejecting `"101.12340"` even with trailing zeros to maintain strict fixed-point format compliance).
* **Strict Header Sequence (`8 -> 9 -> 35`) & Duplicate Tag Rejection:**
  * **Decision:** `MsgType` (`Tag 35`) must appear as the very first field inside the message body immediately following `Tag 9`. Duplicate tags within the same message (e.g., `11=A\x0111=B\x01`) are explicitly rejected with `ParseError::InvalidFieldValue`.
  * **Rationale:** Enforces strict FIX 4.2 framing compliance and eliminates parser-differential / FIX smuggling ambiguities.
* **Market Order Price Prohibition (`OrdType = '1'`):**
  * **Decision:** Sending `Tag 44` (`Price`) on a Market order (`40=1`) is rejected as `ParseError::InvalidFieldValue` (`error_tag = 44`). Valid Market orders deterministically set `price = 0` so downstream matching logic cannot accidentally read stale or uninitialized price values.
* **Context-Aware Error Model (`ParseError` + `error_tag`):**
  * **Decision:** Separates syntax errors (`MalformedField`), numeric overflow/format issues (`InvalidNumberFormat`), domain/enum violations (`InvalidFieldValue`), framing errors (`TruncatedBuffer`, `BodyLengthMismatch`, `ChecksumMismatch`), and missing mandatory fields (`MissingRequiredTag`), while recording the offending `uint32_t error_tag`.
  * **Rationale:** Allows the gateway layer to construct compliant FIX `Reject (35=3)` messages with `RefTagID (Tag 371)` directly from `ParseResult` without re-scanning the raw buffer.
* **Type-Safe Message Dispatch (`std::variant`):**
  * **Decision:** Supported message types (`NewOrderSingle (35=D)`, `OrderCancelRequest (35=F)`, `OrderCancelReplaceRequest (35=G)`) are represented as a closed `std::variant` rather than polymorphic heap-allocated base classes.
  * **Rationale:** Avoids vtable indirection, heap allocation, and cache misses, while enabling exhaustive compile-time dispatch via `std::visit` or `std::holds_alternative`.

### 1.2 Verification & Hardening

* **Sanitizer-Backed TDD:** Unit test suite covering price edge cases, framing/checksum failures, malformed fields, mandatory tag checks, and multi-message TCP stream consumption compiled and verified under GCC `-fsanitize=address,undefined` with `-Wall -Wextra -Wpedantic -Wconversion -Werror`.
* **Coverage-Guided Fuzzing:** Verified with Clang `libFuzzer` + `ASan` + `UBSan` across **35,000,000+ mutated inputs** (~1.13M exec/s) with zero crashes, out-of-bounds accesses, or undefined behavior.