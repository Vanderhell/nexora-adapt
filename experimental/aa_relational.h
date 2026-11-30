#ifndef AA_RELATIONAL_H
#define AA_RELATIONAL_H

#include "adaptive_automata.h"

/* Experimental position-independent relational tuple model. */
typedef struct aa_rel_context {
    union { long double ld; void *ptr; uint64_t u64; } _align;
    unsigned char _opaque[96];
} aa_rel_context;

aa_status aa_rel_memory_requirements(uint32_t slots, size_t *bytes, size_t *alignment);
aa_status aa_rel_init(aa_rel_context *ctx, void *arena, size_t arena_bytes,
                      uint32_t slots, uint8_t max_sequence_length,
                      uint16_t min_support, uint8_t purity_percent);
aa_status aa_rel_train(aa_rel_context *ctx, const uint8_t *symbols, size_t length, aa_label label);
aa_status aa_rel_classify(const aa_rel_context *ctx, const uint8_t *symbols, size_t length, aa_result *result);
aa_status aa_rel_stats(const aa_rel_context *ctx, uint32_t *features, uint32_t *training_calls);

#endif
