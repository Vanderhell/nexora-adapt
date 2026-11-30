#ifndef AA_HIERARCHICAL_H
#define AA_HIERARCHICAL_H

#include "adaptive_automata.h"

/* Experimental bounded learners. None are part of the production API. */
typedef enum {
    AA_HIER_MOTIFS = 1,       /* Reusable subsequences of relative transitions. */
    AA_HIER_DFA = 2,          /* Evidence-labelled suffix DFA with online quotient refinement. */
    AA_HIER_COMPOSED = 3      /* Learned pair abstractions over relational primitives. */
} aa_hier_kind;

typedef struct aa_hier_context {
    union { long double ld; void *ptr; uint64_t u64; } _align;
    unsigned char _opaque[24];
} aa_hier_context;

typedef struct {
    uint32_t learned, active, reuse_events, refinements, removals;
    uint32_t merges, splits, incomplete;
    uint32_t max_depth;
} aa_hier_stats_data;

aa_status aa_hier_memory_requirements(aa_hier_kind kind, size_t *bytes, size_t *alignment);
aa_status aa_hier_init(aa_hier_context *ctx, void *arena, size_t arena_bytes,
                       aa_hier_kind kind, uint16_t min_support,
                       uint8_t purity_percent, uint16_t abstraction_capacity);
aa_status aa_hier_train(aa_hier_context *ctx, const uint8_t *symbols, size_t length, aa_label label);
aa_status aa_hier_classify(const aa_hier_context *ctx, const uint8_t *symbols, size_t length,
                           aa_result *result);
aa_status aa_hier_stats(const aa_hier_context *ctx, aa_hier_stats_data *stats);
aa_status aa_hier_reset(aa_hier_context *ctx);

#endif
