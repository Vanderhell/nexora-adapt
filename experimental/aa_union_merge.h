#ifndef AA_UNION_MERGE_H
#define AA_UNION_MERGE_H
#include "adaptive_automata.h"
typedef struct aa_union_context { union { long double ld; void *ptr; uint64_t u64; } _align; unsigned char opaque[128]; } aa_union_context;
aa_status aa_union_memory_requirements(const aa_config *, size_t *, size_t *);
aa_status aa_union_init(aa_union_context *, void *, size_t, const aa_config *);
aa_status aa_union_train(aa_union_context *, const uint8_t *, size_t, aa_label);
aa_status aa_union_classify(aa_union_context *, const uint8_t *, size_t, aa_result *);
aa_status aa_union_effective_states(aa_union_context *, uint32_t *);
aa_status aa_minimized_classify(aa_union_context *, const uint8_t *, size_t, aa_result *);
aa_status aa_minimized_effective_states(aa_union_context *, uint32_t *);
#endif
