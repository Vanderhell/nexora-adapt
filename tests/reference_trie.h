#ifndef AA_REFERENCE_TRIE_H
#define AA_REFERENCE_TRIE_H
#include <stddef.h>
#include <stdint.h>
typedef struct { int32_t child[256]; uint16_t accept, reject; } aa_reference_node;
typedef struct { aa_reference_node *nodes; uint32_t count, capacity; uint8_t max_length; } aa_reference;
int aa_reference_init(aa_reference *, aa_reference_node *, uint32_t, uint8_t);
int aa_reference_train(aa_reference *, const uint8_t *, size_t, uint8_t);
int aa_reference_classify(const aa_reference *, const uint8_t *, size_t, uint8_t *, uint16_t *, uint16_t *);
#endif
