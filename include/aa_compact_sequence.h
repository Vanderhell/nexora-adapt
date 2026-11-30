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
