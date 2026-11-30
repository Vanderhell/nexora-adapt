#ifndef AA_STRUCTURAL_REPR_H
#define AA_STRUCTURAL_REPR_H

#include <stddef.h>
#include <stdint.h>

/* Experimental representation utilities. No production API dependencies. */
typedef enum {
    AA_SR_OK = 0,
    AA_SR_INVALID = 1,
    AA_SR_CAPACITY = 2,
    AA_SR_AMBIGUOUS = 3
} aa_sr_status;

typedef struct {
    const uint8_t *symbols;
    uint8_t length;
    /* Bit i marks a component boundary immediately before symbols[i]. */
    uint32_t boundaries;
} aa_sr_sequence;

typedef struct {
    /* Length byte + boundary mask + at most 32 symbols. */
    uint8_t bytes[5u + 32u];
    uint8_t length;
} aa_sr_exact;

typedef struct {
    uint8_t alphabet[32];       /* Original byte values, in first-use order. */
    uint8_t ranks[32];          /* Canonical token at each position. */
    uint32_t boundaries;
    uint8_t length;
    uint8_t alphabet_size;
} aa_sr_canonical;

typedef struct {
    uint8_t symbol[32];
    uint8_t run_length[32];
    uint32_t boundaries;
    uint8_t length;
    uint8_t run_count;
} aa_sr_runs;

typedef struct {
    uint16_t root;              /* UINT16_MAX for the empty sequence. */
    uint8_t length;
    uint8_t reserved;
} aa_sr_dag_key;

typedef struct {
    uint16_t left, right;
} aa_sr_dag_node;

typedef struct {
    aa_sr_dag_node *nodes;
    uint16_t *slots;
    uint16_t capacity;
    uint16_t count;
    size_t slot_count;
} aa_sr_dag;

typedef struct {
    uint8_t histogram[256];
    uint16_t edges[31]; /* sorted (boundary-before-destination, from, to) */
    uint32_t boundaries;
    uint8_t edge_count;
    uint8_t length;
} aa_sr_transition_bag;

typedef struct {
    uint64_t signature;
    uint8_t length;
    uint32_t boundaries;
    uint8_t symbols[32];
    uint8_t used;
    uint8_t ambiguous;
} aa_sr_audit_entry;

typedef struct {
    aa_sr_audit_entry *entries;
    size_t capacity;
    size_t count;
    uint8_t exhausted;
} aa_sr_audit;

aa_sr_status aa_sr_exact_make(aa_sr_sequence s, aa_sr_exact *out);
int aa_sr_exact_equal(const aa_sr_exact *a, const aa_sr_exact *b);
aa_sr_status aa_sr_canonical_make(aa_sr_sequence s, aa_sr_canonical *out);
int aa_sr_canonical_equal(const aa_sr_canonical *a, const aa_sr_canonical *b);
int aa_sr_canonical_pattern_equal(const aa_sr_canonical *a, const aa_sr_canonical *b);
size_t aa_sr_canonical_packed_size(const aa_sr_canonical *canonical);
aa_sr_status aa_sr_canonical_pack(const aa_sr_canonical *canonical, uint8_t *out,
                                  size_t capacity, size_t *written);
aa_sr_status aa_sr_canonical_unpack(const uint8_t *bytes, size_t length, uint8_t symbols[32],
                                    uint8_t *symbol_count, uint32_t *boundaries);
aa_sr_status aa_sr_runs_make(aa_sr_sequence s, aa_sr_runs *out);
int aa_sr_runs_equal(const aa_sr_runs *a, const aa_sr_runs *b);
aa_sr_status aa_sr_transition_bag_make(aa_sr_sequence s, aa_sr_transition_bag *out);
int aa_sr_transition_bag_equal(const aa_sr_transition_bag *a, const aa_sr_transition_bag *b);

aa_sr_status aa_sr_dag_requirements(uint16_t capacity, size_t *bytes, size_t *alignment);
aa_sr_status aa_sr_dag_init(aa_sr_dag *dag, void *arena, size_t arena_bytes, uint16_t capacity);
aa_sr_status aa_sr_dag_intern(aa_sr_dag *dag, aa_sr_sequence s, aa_sr_dag_key *key);
aa_sr_status aa_sr_dag_expand(const aa_sr_dag *dag, aa_sr_dag_key key, uint8_t *symbols,
                              size_t capacity, uint32_t *boundaries);

void aa_sr_audit_init(aa_sr_audit *audit, aa_sr_audit_entry *storage, size_t capacity);
aa_sr_status aa_sr_audit_observe(aa_sr_audit *audit, aa_sr_sequence s, uint64_t signature);

#endif
