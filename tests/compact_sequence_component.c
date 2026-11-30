#include "aa_compact_sequence.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { SEEDS = 10, RECORDS = 128 };

static uint32_t next_random(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13u; x ^= x >> 17u; x ^= x << 5u;
    *state = x;
    return x;
}

static uint32_t valid_mask(unsigned length)
{
    return length == 32u ? UINT32_MAX : (length == 0u ? 0u : (UINT32_C(1) << length) - 1u);
}

static void randomized_identity_campaign(void)
{
    uint32_t cases = 0u;
    for (uint32_t seed = 1u; seed <= SEEDS; ++seed) {
        uint32_t rng = UINT32_C(0x9e3779b9) * seed;
        for (unsigned record = 0u; record < RECORDS; ++record) {
            uint8_t symbols[32], decoded[32], packed[64], reference[37], count;
            uint8_t length = (uint8_t)(next_random(&rng) % 33u);
            uint32_t boundaries = next_random(&rng) & valid_mask(length), decoded_boundaries;
            aa_cs_exact exact;
            aa_cs_canonical canonical;
            size_t written = 0u;
            for (unsigned i = 0u; i < length; ++i) symbols[i] = (uint8_t)next_random(&rng);
            assert(aa_cs_exact_make((aa_cs_sequence){ symbols, length, boundaries }, &exact) == AA_CS_OK);
            assert(exact.length == 5u + length && exact.bytes[0] == length);
            reference[0] = length;
            for (unsigned i = 0u; i < 4u; ++i) reference[1u+i] = (uint8_t)(boundaries >> (8u*i));
            memcpy(reference+5u,symbols,length);
            assert(memcmp(exact.bytes,reference,exact.length)==0);
            assert(aa_cs_canonical_make((aa_cs_sequence){ symbols, length, boundaries }, &canonical) == AA_CS_OK);
            assert(aa_cs_canonical_pack(&canonical, packed, sizeof(packed), &written) == AA_CS_OK);
            assert(written == aa_cs_canonical_packed_size(&canonical));
            assert(aa_cs_canonical_unpack(packed, written, decoded, &count, &decoded_boundaries) == AA_CS_OK);
            assert(count == length && decoded_boundaries == boundaries && memcmp(decoded, symbols, length) == 0);
            ++cases;
        }
    }
    assert(cases == SEEDS * RECORDS);
    printf("compact_random_identity PASS seeds=%u records_per_seed=%u total=%u\n", SEEDS, RECORDS, cases);
}

static void memory_and_invalid_campaign(void)
{
    uint8_t pattern[32], alphabet[4], distinct[32], packed[64], decoded[32];
    uint64_t raw_total = 0u, packed_total = 0u;
    for (unsigned record = 0u; record < RECORDS; ++record) {
        uint32_t rng = UINT32_C(0x31415927) ^ (UINT32_C(0x85ebca6b) * (record + 1u)) ^
                       (UINT32_C(0x9e3779b9) * record);
        aa_cs_canonical c;
        size_t written = 0u;
        uint8_t decoded_length = 0u;
        uint32_t decoded_boundaries = 0u;
        for (unsigned j = 0u; j < 4u; ++j) alphabet[j] = (uint8_t)(next_random(&rng) >> 24u);
        for (unsigned i = 0u; i < 32u; ++i) {
            unsigned token = i % 8u < 4u ? i % 4u : (3u - (i % 4u)) & 3u;
            pattern[i] = alphabet[token];
            distinct[i] = (uint8_t)i;
        }
        assert(aa_cs_canonical_make((aa_cs_sequence){pattern,32u,UINT32_C(0x01010101)},&c)==AA_CS_OK);
        assert(aa_cs_canonical_pack(&c,packed,sizeof(packed),&written)==AA_CS_OK);
        assert(aa_cs_canonical_unpack(packed,written,decoded,&decoded_length,&decoded_boundaries)==AA_CS_OK);
        assert(decoded_length==32u&&decoded_boundaries==UINT32_C(0x01010101)&&memcmp(decoded,pattern,32u)==0);
        raw_total += 37u;
        packed_total += written;
    }
    assert(packed_total < raw_total);
    printf("compact_repeated_small_alphabet raw_bytes=%" PRIu64 " packed_bytes=%" PRIu64
           " saving_basis_points=%" PRIu64 "\n", raw_total, packed_total,
           (raw_total-packed_total)*10000u/raw_total);

    {
        aa_cs_canonical c;
        size_t written = 99u, need;
        assert(aa_cs_canonical_make((aa_cs_sequence){distinct,32u,UINT32_C(0x80000001)},&c)==AA_CS_OK);
        need = aa_cs_canonical_packed_size(&c);
        assert(need > 37u); /* High-cardinality alphabet deliberately expands. */
        memset(packed,0xa5,sizeof(packed));
        assert(aa_cs_canonical_pack(&c,packed,need-1u,&written)==AA_CS_CAPACITY);
        assert(written==99u&&packed[0]==0xa5u);
        assert(aa_cs_canonical_pack(&c,packed,sizeof(packed),&written)==AA_CS_OK);
        packed[7] = packed[6]; /* Duplicate literal identity is malformed. */
        memset(decoded,0x5a,sizeof(decoded));
        uint8_t count=0xa5u;uint32_t bounds=UINT32_C(0xa5a5a5a5);
        assert(aa_cs_canonical_unpack(packed,written,decoded,&count,&bounds)==AA_CS_INVALID);
        assert(decoded[0]==0x5au&&count==0xa5u&&bounds==UINT32_C(0xa5a5a5a5));
    }
    {
        aa_cs_exact a,b;
        assert(aa_cs_exact_make((aa_cs_sequence){NULL,0u,0u},&a)==AA_CS_OK);
        assert(aa_cs_exact_equal(&a,&a));
        assert(aa_cs_exact_make((aa_cs_sequence){NULL,1u,0u},&b)==AA_CS_INVALID);
        assert(aa_cs_exact_make((aa_cs_sequence){distinct,32u,1u},&a)==AA_CS_OK);
        assert(a.length==37u&&a.bytes[36]==distinct[31]);
        memset(&b,0,sizeof(b));b.length=UINT8_MAX;
        assert(!aa_cs_exact_equal(&a,&b));
    }
    puts("compact_capacity=PASS expansion_case=PASS boundaries=PASS invalid_inputs=PASS");
}

int main(void)
{
    randomized_identity_campaign();
    memory_and_invalid_campaign();
    return 0;
}
