<!-- SPDX-License-Identifier: Apache-2.0 -->

# API reference — nexora-adapt

Exact declarations below are reproduced from public headers; headers are canonical. Existing C symbols are retained.

## aa_compact_sequence.h

`include/aa_compact_sequence.h` is canonical.

```c
#ifndef AA_COMPACT_SEQUENCE_H
#define AA_COMPACT_SEQUENCE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AA_CS_OK = 0,
    AA_CS_INVALID = 1,
    AA_CS_CAPACITY = 2
} aa_cs_status;

typedef struct {
    const uint8_t *symbols;
    uint8_t length;
    /* Bit i marks a component boundary immediately before symbols[i]. */
    uint32_t boundaries;
} aa_cs_sequence;

typedef struct {
    uint8_t bytes[37];
    uint8_t length;
} aa_cs_exact;

typedef struct {
    uint8_t alphabet[32];
    uint8_t ranks[32];
    uint32_t boundaries;
    uint8_t length;
    uint8_t alphabet_size;
} aa_cs_canonical;

aa_cs_status aa_cs_exact_make(aa_cs_sequence sequence, aa_cs_exact *out);
int aa_cs_exact_equal(const aa_cs_exact *a, const aa_cs_exact *b);
aa_cs_status aa_cs_canonical_make(aa_cs_sequence sequence, aa_cs_canonical *out);
int aa_cs_canonical_equal(const aa_cs_canonical *a, const aa_cs_canonical *b);
int aa_cs_canonical_pattern_equal(const aa_cs_canonical *a, const aa_cs_canonical *b);
size_t aa_cs_canonical_packed_size(const aa_cs_canonical *canonical);
aa_cs_status aa_cs_canonical_pack(const aa_cs_canonical *canonical, uint8_t *out,
                                  size_t capacity, size_t *written);
aa_cs_status aa_cs_canonical_unpack(const uint8_t *bytes, size_t length,
                                    uint8_t symbols[32], uint8_t *symbol_count,
                                    uint32_t *boundaries);

#ifdef __cplusplus
}
#endif

#endif

```

## adaptive_automata.h

`include/adaptive_automata.h` is canonical.

```c
#ifndef ADAPTIVE_AUTOMATA_H
#define ADAPTIVE_AUTOMATA_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct aa_context { union { long double ld; void *ptr; uint64_t u64; } _align; unsigned char _opaque[256]; } aa_context;
typedef enum { AA_ACCEPT=1, AA_REJECT=2 } aa_label;
typedef enum { AA_UNKNOWN=0, AA_PREDICT_ACCEPT=1, AA_PREDICT_REJECT=2 } aa_outcome;
typedef enum { AA_OK=0, AA_INVALID_ARGUMENT, AA_INVALID_CONFIG, AA_ALIGNMENT, AA_ARENA_TOO_SMALL, AA_CAPACITY, AA_MALFORMED, AA_INCOMPATIBLE, AA_OVERFLOW, AA_INVALID_CONTEXT } aa_status;
typedef struct { uint32_t max_states; uint8_t max_sequence_length; uint16_t evidence_increment; uint32_t decay_interval; uint16_t decay_amount; } aa_config;
typedef struct { aa_outcome outcome; uint16_t accept_count, reject_count; } aa_result;
typedef struct { uint32_t live_states, live_transitions; uint64_t training_calls, accept_updates, reject_updates, pruned_leaves, decay_sweeps, capacity_failures; } aa_stats_data;
aa_status aa_memory_requirements(const aa_config *, size_t *, size_t *);
aa_status aa_init(aa_context *, void *, size_t, const aa_config *);
aa_status aa_train(aa_context *, const uint8_t *, size_t, aa_label);
aa_status aa_classify(const aa_context *, const uint8_t *, size_t, aa_result *);
aa_status aa_reset(aa_context *);
aa_status aa_stats(const aa_context *, aa_stats_data *);
aa_status aa_export_size(const aa_context *, size_t *);
aa_status aa_export(const aa_context *, void *, size_t, size_t *);
aa_status aa_import(aa_context *, const void *, size_t);
#ifdef __cplusplus
}
#endif
#endif

```
