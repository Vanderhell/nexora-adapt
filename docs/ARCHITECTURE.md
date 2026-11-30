<!-- SPDX-License-Identifier: Apache-2.0 -->

# Architecture — nexora-adapt

Production target includes only core sources declared in CMake and public headers in `include/`. Tests, benchmarks, and experiments are separate optional targets. Context is caller-owned; private structures remain implementation details unless explicitly public.

Learns byte-sequence labels and classifies only sequences represented by an exact path in a bounded prefix trie. A separate production utility canonicalizes compact sequence patterns.

See [API reference](API_REFERENCE.md), [contract](CONTRACT.md), and source for state representation and complexity drivers.
