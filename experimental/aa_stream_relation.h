#ifndef AA_STREAM_RELATION_H
#define AA_STREAM_RELATION_H

#include "adaptive_automata.h"

/* Experimental bounded model of adjacent order transitions and recurrence. */
typedef struct aa_stream_context {
    union { long double ld; void *ptr; uint64_t u64; } _align;
    unsigned char _opaque[24];
} aa_stream_context;

aa_status aa_stream_memory_requirements(uint32_t feature_capacity, size_t *bytes, size_t *alignment);
aa_status aa_stream_init(aa_stream_context *ctx, void *arena, size_t arena_bytes,
                         uint32_t feature_capacity, uint8_t max_sequence_length,
                         uint8_t max_relation_order,
                         uint16_t min_support, uint8_t purity_percent);
aa_status aa_stream_train(aa_stream_context *ctx, const uint8_t *symbols, size_t length, aa_label label);
aa_status aa_stream_classify(const aa_stream_context *ctx, const uint8_t *symbols, size_t length, aa_result *result);
aa_status aa_stream_stats(const aa_stream_context *ctx, uint32_t *features, uint32_t *training_calls,
                          int *incomplete);

#endif
