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
