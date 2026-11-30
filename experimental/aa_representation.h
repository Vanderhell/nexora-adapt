#ifndef AA_REPRESENTATION_H
#define AA_REPRESENTATION_H

#include "adaptive_automata.h"

/* Phase 7 experimental representation learners. Production API is unchanged. */
typedef enum {
    AA_REP_GRAMMAR = 1,       /* Online digram grammar induction and composition. */
    AA_REP_PHRASES = 2,       /* Bounded LZ phrase dictionary and relational learner. */
    AA_REP_PREDICTIVE_DFA = 3 /* Evidence-preserving suffix-state DFA inference. */
} aa_rep_kind;
enum { AA_REP_ABLATE_ABSTRACTION = 1u, AA_REP_ABLATE_COMPONENT_REUSE = 2u,
       AA_REP_ABLATE_STATE_REFINEMENT = 4u };

typedef struct {
    union { long double ld; void *ptr; uint64_t u64; } _align;
    unsigned char _opaque[24];
} aa_rep_context;

typedef struct {
    uint32_t learned_symbols, learned_rules, active_rules, reuse_events;
    uint32_t state_merges, state_splits, refinements, removals;
    uint32_t raw_states, active_states, incomplete;
} aa_rep_stats_data;

aa_status aa_rep_memory_requirements(aa_rep_kind kind, size_t *bytes, size_t *alignment);
aa_status aa_rep_init(aa_rep_context *ctx, void *arena, size_t arena_bytes,
                      aa_rep_kind kind, uint16_t support, uint8_t purity_percent,
                      uint16_t capacity);
aa_status aa_rep_train(aa_rep_context *ctx, const uint8_t *symbols, size_t length,
                       aa_label label);
aa_status aa_rep_classify(const aa_rep_context *ctx, const uint8_t *symbols,
                          size_t length, aa_result *result);
/* Hashes the exact internal representation used by the classifier for collision audits. */
aa_status aa_rep_signature(const aa_rep_context *ctx, const uint8_t *symbols,
                           size_t length, uint64_t *signature);
aa_status aa_rep_stats(const aa_rep_context *ctx, aa_rep_stats_data *stats);
aa_status aa_rep_reset(aa_rep_context *ctx);
aa_status aa_rep_set_ablation(aa_rep_context *ctx, uint32_t ablations);

#endif
