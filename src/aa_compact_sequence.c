#include "aa_compact_sequence.h"

#include <string.h>

static int sequence_valid(aa_cs_sequence sequence)
{
    uint32_t allowed;
    if (sequence.length > 32u || (sequence.length != 0u && sequence.symbols == NULL)) return 0;
    allowed = sequence.length == 32u ? UINT32_MAX :
        (sequence.length == 0u ? 0u : (UINT32_C(1) << sequence.length) - 1u);
    return (sequence.boundaries & ~allowed) == 0u;
}

aa_cs_status aa_cs_exact_make(aa_cs_sequence sequence, aa_cs_exact *out)
{
    if (out == NULL || !sequence_valid(sequence)) return AA_CS_INVALID;
    out->bytes[0] = sequence.length;
    for (unsigned i = 0u; i < 4u; ++i)
        out->bytes[1u + i] = (uint8_t)(sequence.boundaries >> (8u * i));
    if (sequence.length != 0u) memcpy(out->bytes + 5u, sequence.symbols, sequence.length);
    out->length = (uint8_t)(5u + sequence.length);
    return AA_CS_OK;
}

int aa_cs_exact_equal(const aa_cs_exact *a, const aa_cs_exact *b)
{
    return a != NULL && b != NULL && a->length >= 5u && a->length <= sizeof(a->bytes) &&
           b->length >= 5u && b->length <= sizeof(b->bytes) &&
           a->bytes[0] == a->length - 5u && b->bytes[0] == b->length - 5u &&
           a->length == b->length && memcmp(a->bytes, b->bytes, a->length) == 0;
}

aa_cs_status aa_cs_canonical_make(aa_cs_sequence sequence, aa_cs_canonical *out)
{
    if (out == NULL || !sequence_valid(sequence)) return AA_CS_INVALID;
    memset(out, 0, sizeof(*out));
    out->length = sequence.length;
    out->boundaries = sequence.boundaries;
    for (size_t i = 0u; i < sequence.length; ++i) {
        size_t rank;
        for (rank = 0u; rank < out->alphabet_size; ++rank)
            if (out->alphabet[rank] == sequence.symbols[i]) break;
        if (rank == out->alphabet_size) {
            if (out->alphabet_size == 32u) return AA_CS_CAPACITY;
            out->alphabet[rank] = sequence.symbols[i];
            ++out->alphabet_size;
        }
        out->ranks[i] = (uint8_t)rank;
    }
    return AA_CS_OK;
}

static int canonical_valid(const aa_cs_canonical *canonical)
{
    uint32_t allowed;
    if (canonical == NULL || canonical->length > 32u || canonical->alphabet_size > 32u ||
        (canonical->length != 0u && canonical->alphabet_size == 0u)) return 0;
    allowed = canonical->length == 32u ? UINT32_MAX :
        (canonical->length == 0u ? 0u : (UINT32_C(1) << canonical->length) - 1u);
    if ((canonical->boundaries & ~allowed) != 0u) return 0;
    for (unsigned i = 0u; i < canonical->alphabet_size; ++i) {
        for (unsigned j = 0u; j < i; ++j)
            if (canonical->alphabet[i] == canonical->alphabet[j]) return 0;
    }
    for (unsigned i = 0u; i < canonical->length; ++i)
        if (canonical->ranks[i] >= canonical->alphabet_size) return 0;
    return 1;
}

int aa_cs_canonical_equal(const aa_cs_canonical *a, const aa_cs_canonical *b)
{
    return canonical_valid(a) && canonical_valid(b) && a->length == b->length &&
           a->alphabet_size == b->alphabet_size && a->boundaries == b->boundaries &&
           memcmp(a->alphabet, b->alphabet, a->alphabet_size) == 0 &&
           memcmp(a->ranks, b->ranks, a->length) == 0;
}

int aa_cs_canonical_pattern_equal(const aa_cs_canonical *a, const aa_cs_canonical *b)
{
    return canonical_valid(a) && canonical_valid(b) && a->length == b->length &&
           a->boundaries == b->boundaries && memcmp(a->ranks, b->ranks, a->length) == 0;
}

static unsigned rank_bits(unsigned alphabet_size)
{
    unsigned bits = 0u, n;
    if (alphabet_size <= 1u) return 0u;
    n = alphabet_size - 1u;
    while (n != 0u) { ++bits; n >>= 1u; }
    return bits;
}

size_t aa_cs_canonical_packed_size(const aa_cs_canonical *canonical)
{
    if (!canonical_valid(canonical)) return 0u;
    return 6u + canonical->alphabet_size +
           ((size_t)canonical->length * rank_bits(canonical->alphabet_size) + 7u) / 8u;
}

aa_cs_status aa_cs_canonical_pack(const aa_cs_canonical *canonical, uint8_t *out,
                                  size_t capacity, size_t *written)
{
    size_t need, bit = 0u;
    if (out == NULL || written == NULL || !canonical_valid(canonical)) return AA_CS_INVALID;
    need = aa_cs_canonical_packed_size(canonical);
    if (capacity < need) return AA_CS_CAPACITY;
    memset(out, 0, need);
    out[0] = canonical->length;
    for (unsigned i = 0u; i < 4u; ++i)
        out[1u + i] = (uint8_t)(canonical->boundaries >> (8u * i));
    out[5] = canonical->alphabet_size;
    memcpy(out + 6u, canonical->alphabet, canonical->alphabet_size);
    unsigned bits = rank_bits(canonical->alphabet_size);
    for (unsigned i = 0u; i < canonical->length; ++i) {
        for (unsigned b = 0u; b < bits; ++b, ++bit) {
            if (((unsigned)canonical->ranks[i] >> b) & 1u)
                out[6u + canonical->alphabet_size + (bit >> 3u)] |=
                    (uint8_t)(1u << (bit & 7u));
        }
    }
    *written = need;
    return AA_CS_OK;
}

aa_cs_status aa_cs_canonical_unpack(const uint8_t *bytes, size_t length,
                                    uint8_t symbols[32], uint8_t *symbol_count,
                                    uint32_t *boundaries)
{
    uint8_t decoded[32];
    unsigned n, alphabet, bits;
    size_t need, bit = 0u;
    uint32_t mask, allowed;
    if (bytes == NULL || symbol_count == NULL || boundaries == NULL || length < 6u)
        return AA_CS_INVALID;
    n = bytes[0]; alphabet = bytes[5];
    if (n > 32u || alphabet > 32u ||
        (n != 0u && (alphabet == 0u || symbols == NULL)) || length < 6u + alphabet)
        return AA_CS_INVALID;
    bits = rank_bits(alphabet);
    need = 6u + alphabet + ((size_t)n * bits + 7u) / 8u;
    if (length != need) return AA_CS_INVALID;
    for (unsigned i = 0u; i < alphabet; ++i)
        for (unsigned j = 0u; j < i; ++j)
            if (bytes[6u + i] == bytes[6u + j]) return AA_CS_INVALID;
    mask = (uint32_t)bytes[1] | ((uint32_t)bytes[2] << 8u) |
           ((uint32_t)bytes[3] << 16u) | ((uint32_t)bytes[4] << 24u);
    allowed = n == 32u ? UINT32_MAX : (n == 0u ? 0u : (UINT32_C(1) << n) - 1u);
    if ((mask & ~allowed) != 0u) return AA_CS_INVALID;
    for (unsigned i = 0u; i < n; ++i) {
        unsigned rank = 0u;
        for (unsigned j = 0u; j < bits; ++j, ++bit)
            rank |= ((bytes[6u + alphabet + (bit >> 3u)] >> (bit & 7u)) & 1u) << j;
        if (rank >= alphabet) return AA_CS_INVALID;
        decoded[i] = bytes[6u + rank];
    }
    if (n != 0u) memcpy(symbols, decoded, n);
    *symbol_count = (uint8_t)n;
    *boundaries = mask;
    return AA_CS_OK;
}
