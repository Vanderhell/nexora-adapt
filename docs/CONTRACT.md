<!-- SPDX-License-Identifier: Apache-2.0 -->

# Predictability contract — nexora-adapt

Public headers in `include/` are normative for signatures, constants, and parameter ranges.

## Input validity and outputs

Initialize using the public API and provide buffers with the sizes and alignment it requires. Nullability, lengths, identifiers, integer ranges, and configuration must follow header validation rules. Check every return status. Output and state mutation on failure are unspecified unless function documentation or retained tests establish otherwise.

## Implemented configuration bounds

- `max_states` ≥ 2; `max_sequence_length` 1–32; `evidence_increment` > 0. If decay is enabled (`decay_interval` > 0), `decay_amount` must be > 0. The sizing API returns arena size and alignment; checked arithmetic can return overflow.

The public header remains authoritative for return values and any additional input validity constraints.

## Memory and capacity

The caller owns context, work, input, and output memory. Use sizing APIs and alignment rules where provided; do not infer smaller requirements. Production code has no intended internal heap fallback. Total application RAM also includes caller buffers, stack, and application state. Missing measurements are NOT MEASURED.

## Resource exhaustion

At configured capacity, behavior is only what the implementation documents: it may reject, evict, prune, or fall back. No behavior beyond documented status and retained tests is guaranteed.

## Determinism and complexity

Where supported by source/API, outputs are deterministic for identical inputs, initial state, configuration, and call order. Asymptotic costs depend on capacities and are described by implementation structure; no fixed-time bound or formal WCET is claimed.

## State, concurrency, and reentrancy

Reset and persistence semantics are those of the public API. No internal synchronization is provided; serialize concurrent mutation of a context. Separate caller-owned contexts may be reentrant in implementation but this is not a blanket thread-safety guarantee.

## Persistence

Only an explicitly exposed snapshot format has persistence guarantees. In-memory struct layout is not a storage format. No undocumented cross-version compatibility is promised.

## Environments and evidence categories

No mandatory OS API does not imply qualification for every target. Bare-metal/RTOS use requires target review. **Guaranteed** means API contract; **implementation characteristic** is visible in source but not an ABI promise; **measured** means retained named configuration/workload; **unsupported assumption** includes universal MCU support and hard real-time WCET.
