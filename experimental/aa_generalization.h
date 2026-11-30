#ifndef AA_GENERALIZATION_H
#define AA_GENERALIZATION_H

#include "adaptive_automata.h"

typedef enum {
    AA_GEN_PREFIX2 = 1,
    AA_GEN_SUFFIX2,
    AA_GEN_CONTEXT2,
    AA_GEN_CONFIDENT_PREFIX,
    AA_GEN_MERGE_DFA,
    AA_GEN_CONFIDENT_MERGE,
    AA_GEN_BIDIRECTIONAL_CONFIDENCE,
    AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE
} aa_gen_kind;

typedef struct aa_gen_context {
    union { long double ld; void *ptr; uint64_t u64; } _align;
    unsigned char _opaque[192];
} aa_gen_context;

aa_status aa_gen_memory_requirements(aa_gen_kind, uint32_t, size_t *, size_t *);
aa_status aa_gen_init(aa_gen_context *, void *, size_t, aa_gen_kind, uint32_t, uint8_t);
aa_status aa_gen_train(aa_gen_context *, const uint8_t *, size_t, aa_label);
aa_status aa_gen_classify(const aa_gen_context *, const uint8_t *, size_t, aa_result *);
aa_status aa_gen_stats(const aa_gen_context *, uint32_t *, uint32_t *);

#endif
