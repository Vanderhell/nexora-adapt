<!-- SPDX-License-Identifier: Apache-2.0 -->

# Validation — nexora-adapt

## Host builds and tests

- **Windows x64, GCC/UCRT:** production build, regression suite (CTest 1/1), and examples (2/2).
- **Windows GNU target, Clang:** strict C11 build and link for tests and examples; both examples executed successfully.

## Retained regression results

- CTest: 15/15 tests, 3,603,831 checks, zero failures.
- Strict builds and validation with GCC, Clang, Xtensa GCC, and MSVC; ASan and UBSan runs.
- ESP32-S3 tests covered sequence training, classification, and full-capacity decay training.
