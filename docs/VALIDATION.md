<!-- SPDX-License-Identifier: Apache-2.0 -->

# Validation — nexora-adapt

## Local validation results (2026-11-30)

**GCC 16.2.0 / CMake 4.4 / Ninja on Windows:** production-only build PASS; tests/examples build PASS. GCC CTest 1/1 PASS; examples 2/2 PASS.

**Clang 22.1.8:** strict C11 test/examples build and link PASS for Windows GNU target x86_64-w64-windows-gnu using MSYS2 UCRT sysroot and LLD. Examples 2/2 PASS. This is not an MSVC result.

**MSVC:** NOT TESTED; cl.exe unavailable. **ASan/UBSan:** NOT TESTED; the local MinGW compiler lacks `libasan` and `libubsan` link runtimes. **Hardware:** NOT RUN; no hardware accessed.

## Historical evidence



Retained validation evidence: CTest 15/15, 3,603,831 checks, zero failures; strict GCC, Clang, Xtensa GCC and MSVC, ASan/UBSan.

Historical device evidence is distinct from current host results and does not establish universal MCU compatibility. Hardware evidence is project-specific and does not establish universal MCU compatibility.

## Platform classification

| Platform | Status | Scope |
|---|---|---|
| Windows host, GCC UCRT | VERIFIED | Fresh production/test/example build; project regression scope above |
| Windows host, Clang Windows GNU | VERIFIED | Fresh build/link and example execution |
| MSVC | NOT TESTED | Compiler unavailable |
| Xtensa GCC | CROSS-COMPILED / historical only | Check original retained records; no new device execution |
| Other MCUs | NOT TESTED | No universal compatibility claim |

