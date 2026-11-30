<!-- SPDX-License-Identifier: Apache-2.0 -->

# Memory profile — nexora-adapt

Historical ESP32-S3 validation at 240 MHz: train p50/p95/p99 881/881/881 cycles, observed max 6502; classify 445/445/445, max 4915; full-capacity decay training 32391/32429/32647, max 112602. Test image 227536 B; observed stack about 2736 B in 12288 B task stack. Production-only code size and RAM NOT MEASURED.

Unreported caller context, work buffers, stack, and production-only code size are NOT MEASURED. Firmware image size is not library size. Consult public sizing functions and named historical records.
