#ifndef AA_SUBSEQUENCE_H
#define AA_SUBSEQUENCE_H

#include "adaptive_automata.h"

/* Experimental position-independent contiguous-subsequence evidence model. */
typedef struct aa_subseq_context {
    union { long double ld; void *ptr; uint64_t u64; } _align;
    unsigned char _opaque[96];
} aa_subseq_context;

aa_status aa_subseq_memory_requirements(uint32_t slots, size_t *bytes, size_t *alignment);
aa_status aa_subseq_init(aa_subseq_context *ctx, void *arena, size_t arena_bytes, uint32_t slots,
                         uint8_t max_sequence_length, uint16_t min_support, uint8_t purity_percent);
aa_status aa_subseq_train(aa_subseq_context *ctx, const uint8_t *symbols, size_t length, aa_label label);
aa_status aa_subseq_classify(const aa_subseq_context *ctx, const uint8_t *symbols, size_t length, aa_result *result);
aa_status aa_subseq_stats(const aa_subseq_context *ctx, uint32_t *features, uint32_t *training_calls);

#endif
