#include "reference_trie.h"
#include <limits.h>
#include <string.h>

int aa_reference_init(aa_reference *trie, aa_reference_node *storage, uint32_t capacity, uint8_t max_length) {
    uint32_t i;
    unsigned symbol;
    if (!trie || !storage || capacity == 0 || max_length > 32) return 0;
    trie->nodes = storage;
    trie->count = 1;
    trie->capacity = capacity;
    trie->max_length = max_length;
    for (i = 0; i < capacity; ++i) {
        for (symbol = 0; symbol < 256; ++symbol) storage[i].child[symbol] = -1;
        storage[i].accept = 0;
        storage[i].reject = 0;
    }
    return 1;
}

int aa_reference_train(aa_reference *trie, const uint8_t *symbols, size_t length, uint8_t label) {
    uint32_t state = 0, missing = 0;
    size_t i;
    if (!trie || !trie->nodes || (!symbols && length) || length > trie->max_length || label > 1) return 0;
    for (i = 0; i < length; ++i) {
        int32_t next = trie->nodes[state].child[symbols[i]];
        if (next < 0) { missing = (uint32_t)(length - i); break; }
        state = (uint32_t)next;
    }
    if (missing > trie->capacity - trie->count) return 0;
    state = 0;
    for (i = 0; i < length; ++i) {
        int32_t next = trie->nodes[state].child[symbols[i]];
        if (next < 0) {
            next = (int32_t)trie->count++;
            trie->nodes[state].child[symbols[i]] = next;
        }
        state = (uint32_t)next;
    }
    if (label == 0) {
        if (trie->nodes[state].accept != UINT16_MAX) ++trie->nodes[state].accept;
    } else if (trie->nodes[state].reject != UINT16_MAX) ++trie->nodes[state].reject;
    return 1;
}

int aa_reference_classify(const aa_reference *trie, const uint8_t *symbols, size_t length, uint8_t *outcome, uint16_t *accept, uint16_t *reject) {
    uint32_t state = 0;
    size_t i;
    if (!trie || !trie->nodes || !outcome || !accept || !reject || (!symbols && length) || length > trie->max_length) return 0;
    for (i = 0; i < length; ++i) {
        int32_t next = trie->nodes[state].child[symbols[i]];
        if (next < 0) { *outcome = 0; *accept = 0; *reject = 0; return 1; }
        state = (uint32_t)next;
    }
    *accept = trie->nodes[state].accept;
    *reject = trie->nodes[state].reject;
    *outcome = *accept > *reject ? 1 : *reject > *accept ? 2 : 0;
    return 1;
}
