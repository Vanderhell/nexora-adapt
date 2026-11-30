#include "aa_structural_repr.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ALPHABET = 3, MAX_EXHAUSTIVE = 6, RANDOM_SEEDS = 10, RANDOM_CASES = 100 };

typedef struct { uint8_t x[MAX_EXHAUSTIVE], n; } item;
typedef struct { uint8_t prefix[2], suffix[2], plen, slen; } boundary_key;
typedef struct { uint8_t bytes[4], length; } motif_key;
typedef struct { motif_key keys[122]; uint8_t count; } subsequence_key;
typedef struct { uint8_t bits[432]; } relational_key;
static item all[1100];
static aa_sr_exact exacts[1100];
static aa_sr_canonical canonicals[1100];
static aa_sr_canonical patterns[1100];
static aa_sr_runs runs[1100];
static aa_sr_transition_bag bags[1100];
static aa_sr_dag_key keys[1100];
static boundary_key boundary_keys[1100];
static subsequence_key subsequence_keys[1100];
static relational_key relational_keys[1100];

static uint32_t random_next(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13u; x ^= x >> 17u; x ^= x << 5u;
    *s = x;
    return x;
}

static int first_order(const item *a, unsigned symbol)
{
    unsigned i;
    for (i = 0u; i < a->n; ++i) if (a->x[i] == symbol) return (int)i;
    return -1;
}

static int order_label(const item *a, int *valid)
{
    int x = first_order(a, 0u), y = first_order(a, 1u);
    *valid = x >= 0 && y >= 0;
    return x < y;
}

static int pattern_label(const aa_sr_canonical *p)
{
    int x = -1, y = -1;
    for (unsigned i = 0u; i < p->length; ++i) {
        if (p->ranks[i] == 0u && x < 0) x = (int)i;
        if (p->ranks[i] == 1u && y < 0) y = (int)i;
    }
    return x >= 0 && y >= 0 && x < y;
}

static void make_boundary_key(const item *s, boundary_key *k)
{
    memset(k, 0, sizeof(*k));
    k->plen = s->n < 2u ? s->n : 2u;
    k->slen = k->plen;
    for (unsigned i = 0u; i < k->plen; ++i) {
        k->prefix[i] = s->x[i];
        k->suffix[i] = s->x[s->n - k->slen + i];
    }
}

static int boundary_equal(const boundary_key *a, const boundary_key *b)
{
    return a->plen == b->plen && a->slen == b->slen &&
           memcmp(a->prefix, b->prefix, a->plen) == 0 &&
           memcmp(a->suffix, b->suffix, a->slen) == 0;
}

static int motif_compare(const motif_key *a, const motif_key *b)
{
    if (a->length != b->length) return a->length < b->length ? -1 : 1;
    return memcmp(a->bytes, b->bytes, a->length);
}

static void make_subsequence_key(const item *s, subsequence_key *k)
{
    memset(k, 0, sizeof(*k));
    for (unsigned len = 1u; len <= 4u && len <= s->n; ++len) for (unsigned pos = 0u; pos + len <= s->n; ++pos) {
        motif_key m = {{0u}, (uint8_t)len};
        unsigned i, j;
        memcpy(m.bytes, s->x + pos, len);
        for (i = 0u; i < k->count; ++i) if (motif_compare(&k->keys[i], &m) == 0) break;
        if (i != k->count) continue;
        for (j = 0u; j < k->count && motif_compare(&k->keys[j], &m) < 0; ++j) { }
        memmove(&k->keys[j + 1u], &k->keys[j], ((size_t)k->count - j) * sizeof(k->keys[0]));
        k->keys[j] = m;
        ++k->count;
    }
}

static int subsequence_equal(const subsequence_key *a, const subsequence_key *b)
{
    return a->count == b->count && memcmp(a->keys, b->keys, (size_t)a->count * sizeof(a->keys[0])) == 0;
}

static unsigned rel_cmp(uint8_t a, uint8_t b) { return a < b ? 0u : a == b ? 1u : 2u; }
static unsigned rel_gap(unsigned d) { return d == 1u ? 0u : d <= 3u ? 1u : d <= 7u ? 2u : 3u; }

static void make_relational_key(const item *s, relational_key *k)
{
    memset(k, 0, sizeof(*k));
    for (unsigned i = 0u; i < s->n; ++i) for (unsigned j = i + 1u; j < s->n; ++j)
        for (unsigned q = j + 1u; q < s->n; ++q) {
            unsigned order = rel_cmp(s->x[i], s->x[j]) * 9u + rel_cmp(s->x[i], s->x[q]) * 3u + rel_cmp(s->x[j], s->x[q]);
            unsigned key = order * 16u + rel_gap(j - i) * 4u + rel_gap(q - j);
            k->bits[key] = 1u;
        }
}

static int relational_equal(const relational_key *a, const relational_key *b)
{
    return memcmp(a->bits, b->bits, sizeof(a->bits)) == 0;
}

static size_t enumerate(void)
{
    size_t n = 0u;
    unsigned length;
    all[n++].n = 0u;
    for (length = 1u; length <= MAX_EXHAUSTIVE; ++length) {
        unsigned count = 1u;
        for (unsigned i = 0u; i < length; ++i) count *= ALPHABET;
        for (unsigned code = 0u; code < count; ++code) {
            unsigned q = code;
            item *v = &all[n++];
            v->n = (uint8_t)length;
            for (unsigned i = 0u; i < length; ++i) { v->x[i] = (uint8_t)(q % ALPHABET); q /= ALPHABET; }
        }
    }
    return n;
}

static void exhaustive_campaign(void)
{
    size_t n = enumerate(), bytes, alignment;
    void *arena;
    aa_sr_dag dag;
    uint64_t pairs = 0u, harm_bag = 0u, harm_pattern_symbol = 0u, harm_pattern_invariant = 0u, valid_pairs = 0u;
    uint64_t collisions_exact = 0u, collisions_canonical = 0u, collisions_runs = 0u;
    uint64_t collisions_dag = 0u, collisions_pattern = 0u, collisions_bag = 0u;
    uint64_t collisions_boundary = 0u, collisions_subsequence = 0u, collisions_relational = 0u;
    uint64_t harmful_boundary = 0u, harmful_subsequence = 0u, harmful_relational = 0u;
    assert(n == 1093u);
    assert(aa_sr_dag_requirements(2048u, &bytes, &alignment) == AA_SR_OK);
    arena = malloc(bytes + alignment);
    assert(arena != NULL);
    uintptr_t aligned = ((uintptr_t)arena + alignment - 1u) & ~(uintptr_t)(alignment - 1u);
    assert(aa_sr_dag_init(&dag, (void *)aligned, bytes, 2048u) == AA_SR_OK);
    for (size_t i = 0u; i < n; ++i) {
        aa_sr_sequence s = { all[i].x, all[i].n, 0u };
        assert(aa_sr_exact_make(s, &exacts[i]) == AA_SR_OK);
        assert(aa_sr_canonical_make(s, &canonicals[i]) == AA_SR_OK);
        patterns[i] = canonicals[i];
        assert(aa_sr_runs_make(s, &runs[i]) == AA_SR_OK);
        assert(aa_sr_transition_bag_make(s, &bags[i]) == AA_SR_OK);
        assert(aa_sr_dag_intern(&dag, s, &keys[i]) == AA_SR_OK);
        make_boundary_key(&all[i], &boundary_keys[i]);
        make_subsequence_key(&all[i], &subsequence_keys[i]);
        make_relational_key(&all[i], &relational_keys[i]);
    }
    for (size_t i = 0u; i < n; ++i) for (size_t j = i + 1u; j < n; ++j) {
        int vi, vj;
        int li = order_label(&all[i], &vi), lj = order_label(&all[j], &vj);
        ++pairs;
        if (aa_sr_exact_equal(&exacts[i], &exacts[j])) ++collisions_exact;
        if (aa_sr_canonical_equal(&canonicals[i], &canonicals[j])) ++collisions_canonical;
        if (aa_sr_runs_equal(&runs[i], &runs[j])) ++collisions_runs;
        if (keys[i].length == keys[j].length && keys[i].root == keys[j].root) ++collisions_dag;
        if (aa_sr_canonical_pattern_equal(&patterns[i], &patterns[j])) {
            ++collisions_pattern;
            if (pattern_label(&patterns[i]) != pattern_label(&patterns[j])) ++harm_pattern_invariant;
            if (vi && vj && li != lj) ++harm_pattern_symbol;
        }
        if (aa_sr_transition_bag_equal(&bags[i], &bags[j])) {
            ++collisions_bag;
            if (vi && vj) { ++valid_pairs; if (li != lj) ++harm_bag; }
        }
        if (boundary_equal(&boundary_keys[i], &boundary_keys[j])) {
            ++collisions_boundary;
            if (vi && vj && li != lj) ++harmful_boundary;
        }
        if (subsequence_equal(&subsequence_keys[i], &subsequence_keys[j])) {
            ++collisions_subsequence;
            if (vi && vj && li != lj) ++harmful_subsequence;
        }
        if (relational_equal(&relational_keys[i], &relational_keys[j])) {
            ++collisions_relational;
            if (vi && vj && li != lj) ++harmful_relational;
        }
        if (keys[i].length == keys[j].length && keys[i].root == keys[j].root) assert(0 && "injective DAG collision");
        if (aa_sr_exact_equal(&exacts[i], &exacts[j])) assert(0 && "exact encoding collision");
    }
    printf("phase8_exhaustive alphabet=3 max_length=6 sequences=%zu distinct_pairs=%llu exact_collisions=%llu canonical_identity_collisions=%llu rle_collisions=%llu dag_collisions=%llu canonical_pattern_collisions=%llu pattern_harmful_for_invariant_task=%llu transition_bag_collisions=%llu transition_bag_harmful_order_pairs=%llu ordered_task_pairs=%llu dag_nodes=%u dag_arena_bytes=%zu\n",
           n, (unsigned long long)pairs, (unsigned long long)collisions_exact,
           (unsigned long long)collisions_canonical, (unsigned long long)collisions_runs,
           (unsigned long long)collisions_dag, (unsigned long long)collisions_pattern,
           (unsigned long long)harm_pattern_invariant, (unsigned long long)collisions_bag,
           (unsigned long long)harm_bag, (unsigned long long)valid_pairs, dag.count, bytes);
    assert(collisions_exact == 0u && collisions_canonical == 0u && collisions_runs == 0u && collisions_dag == 0u);
    printf("phase8_canonical_pattern_symbol_identity_harmful_pairs=%llu (expected loss when literal identities matter)\n",
           (unsigned long long)harm_pattern_symbol);
    printf("phase8_previous_feature_collision_counts total_pairs=%llu boundary_collisions=%llu harmful=%llu subsequence_set_collisions=%llu harmful=%llu relational_triple_collisions=%llu harmful=%llu\n",
           (unsigned long long)pairs, (unsigned long long)collisions_boundary,
           (unsigned long long)harmful_boundary, (unsigned long long)collisions_subsequence,
           (unsigned long long)harmful_subsequence, (unsigned long long)collisions_relational,
           (unsigned long long)harmful_relational);
    assert(harm_pattern_invariant == 0u);
    free(arena);
}

static void round_trip_campaign(void)
{
    size_t bytes, align;
    void *raw;
    aa_sr_dag dag;
    uint32_t checks = 0u;
    assert(aa_sr_dag_requirements(16384u, &bytes, &align) == AA_SR_OK);
    raw = malloc(bytes + align);
    assert(raw != NULL);
    uintptr_t a = ((uintptr_t)raw + align - 1u) & ~(uintptr_t)(align - 1u);
    assert(aa_sr_dag_init(&dag, (void *)a, bytes, 16384u) == AA_SR_OK);
    for (unsigned seed = 0u; seed < RANDOM_SEEDS; ++seed) {
        uint32_t r = UINT32_C(0x9e3779b9) ^ (seed * UINT32_C(0x85ebca6b));
        for (unsigned k = 0u; k < RANDOM_CASES; ++k) {
            uint8_t x[32], y[32];
            uint8_t len = (uint8_t)(random_next(&r) % 33u);
            uint32_t b = len == 32u ? random_next(&r) : (len == 0u ? 0u : random_next(&r) & ((UINT32_C(1) << len) - 1u));
            aa_sr_sequence s = { x, len, b };
            aa_sr_exact ex, ex2;
            aa_sr_canonical ca, ca2;
            aa_sr_runs ru, ru2;
            aa_sr_dag_key key, key2;
            uint32_t expanded_boundaries;
            for (unsigned i = 0u; i < len; ++i) x[i] = (uint8_t)random_next(&r);
            assert(aa_sr_exact_make(s, &ex) == AA_SR_OK);
            assert(aa_sr_canonical_make(s, &ca) == AA_SR_OK);
            uint8_t packed[64], decoded[32], decoded_length;
            uint32_t decoded_boundaries;
            size_t packed_length = 0u;
            assert(aa_sr_canonical_packed_size(&ca) <= sizeof(packed));
            assert(aa_sr_canonical_pack(&ca, packed, sizeof(packed), &packed_length) == AA_SR_OK);
            assert(packed_length == aa_sr_canonical_packed_size(&ca));
            assert(aa_sr_canonical_unpack(packed, packed_length, decoded, &decoded_length, &decoded_boundaries) == AA_SR_OK);
            assert(decoded_length == len && decoded_boundaries == b && (len == 0u || memcmp(decoded, x, len) == 0));
            assert(aa_sr_runs_make(s, &ru) == AA_SR_OK);
            assert(aa_sr_dag_intern(&dag, s, &key) == AA_SR_OK);
            assert(aa_sr_dag_expand(&dag, key, y, sizeof(y), &expanded_boundaries) == AA_SR_OK);
            assert(expanded_boundaries == b && (len == 0u || memcmp(x, y, len) == 0));
            assert(aa_sr_dag_intern(&dag, s, &key2) == AA_SR_OK);
            assert(key.root == key2.root && key.length == key2.length);
            assert(aa_sr_exact_make((aa_sr_sequence){ y, len, expanded_boundaries }, &ex2) == AA_SR_OK);
            assert(aa_sr_canonical_make((aa_sr_sequence){ y, len, expanded_boundaries }, &ca2) == AA_SR_OK);
            assert(aa_sr_runs_make((aa_sr_sequence){ y, len, expanded_boundaries }, &ru2) == AA_SR_OK);
            assert(aa_sr_exact_equal(&ex, &ex2));
            assert(aa_sr_canonical_equal(&ca, &ca2));
            assert(aa_sr_runs_equal(&ru, &ru2));
            ++checks;
        }
    }
    printf("phase8_random_roundtrip seeds=%u cases=%u total=%u max_length=32 dag_nodes=%u PASS=1\n",
           RANDOM_SEEDS, RANDOM_CASES, checks, dag.count);
    free(raw);
}

static void canonical_and_component_tests(void)
{
    uint8_t a[] = { 4, 7, 4, 7 }, b[] = { 92, 17, 92, 17 }, c[] = { 4, 7, 7, 4 };
    aa_sr_canonical ca, cb, cc;
    aa_sr_exact ea, eb;
    aa_sr_sequence sa = { a, 4u, 5u }, sb = { b, 4u, 5u }, sc = { c, 4u, 5u };
    assert(aa_sr_canonical_make(sa, &ca) == AA_SR_OK);
    assert(aa_sr_canonical_make(sb, &cb) == AA_SR_OK);
    assert(aa_sr_canonical_make(sc, &cc) == AA_SR_OK);
    assert(aa_sr_canonical_pattern_equal(&ca, &cb));
    assert(!aa_sr_canonical_equal(&ca, &cb));
    assert(!aa_sr_canonical_pattern_equal(&ca, &cc));
    assert(aa_sr_exact_make(sa, &ea) == AA_SR_OK && aa_sr_exact_make(sb, &eb) == AA_SR_OK);
    assert(!aa_sr_exact_equal(&ea, &eb));
    /* Boundary metadata and symbols remain part of every exact/canonical key. */
    sb.boundaries = 1u;
    assert(aa_sr_canonical_make(sb, &cb) == AA_SR_OK && !aa_sr_canonical_pattern_equal(&ca, &cb));
    puts("phase8_canonical_alpha_quotient=PASS boundaries_and_symbol_identity=PASS");
}

static void exact_full_length_and_malformed_tests(void)
{
    uint8_t symbols[32], decoded[32];
    aa_sr_exact exact, same, malformed_exact;
    aa_sr_canonical canonical, malformed_canonical;
    aa_sr_runs run_value, malformed_runs;
    aa_sr_transition_bag bag, malformed_bag;
    for (unsigned i = 0u; i < 32u; ++i) symbols[i] = (uint8_t)(i * 7u + 3u);
    for (unsigned length = 0u; length <= 32u; ++length) {
        uint32_t boundaries = length == 32u ? UINT32_C(0x80000001) :
            (length == 0u ? 0u : (UINT32_C(1) | (UINT32_C(1) << (length - 1u))));
        aa_sr_sequence seq = { symbols, (uint8_t)length, boundaries };
        assert(aa_sr_exact_make(seq, &exact) == AA_SR_OK);
        assert(exact.length == 5u + length && exact.bytes[0] == length);
        assert(aa_sr_exact_make(seq, &same) == AA_SR_OK && aa_sr_exact_equal(&exact, &same));
        assert(aa_sr_canonical_make(seq, &canonical) == AA_SR_OK);
        assert(aa_sr_runs_make(seq, &run_value) == AA_SR_OK && aa_sr_runs_equal(&run_value, &run_value));
        assert(aa_sr_transition_bag_make(seq, &bag) == AA_SR_OK && aa_sr_transition_bag_equal(&bag, &bag));
        if (length == 32u) {
            uint8_t packed[64], decoded_length = 0u;
            uint32_t decoded_boundaries = 0u;
            size_t packed_length = 0u;
            assert(aa_sr_canonical_pack(&canonical, packed, sizeof(packed), &packed_length) == AA_SR_OK);
            assert(aa_sr_canonical_unpack(packed, packed_length, decoded, &decoded_length,
                                          &decoded_boundaries) == AA_SR_OK);
            assert(decoded_length == 32u && decoded_boundaries == boundaries &&
                   memcmp(decoded, symbols, 32u) == 0);
        }
    }
    memset(&malformed_exact, 0, sizeof(malformed_exact));
    malformed_exact.length = UINT8_MAX;
    assert(!aa_sr_exact_equal(&exact, &malformed_exact));
    malformed_canonical = canonical;
    malformed_canonical.length = UINT8_MAX;
    assert(!aa_sr_canonical_equal(&canonical, &malformed_canonical));
    assert(!aa_sr_canonical_pattern_equal(&canonical, &malformed_canonical));
    memset(&malformed_runs, 0, sizeof(malformed_runs));
    malformed_runs.length = 32u;
    malformed_runs.run_count = UINT8_MAX;
    assert(!aa_sr_runs_equal(&run_value, &malformed_runs));
    memset(&malformed_bag, 0, sizeof(malformed_bag));
    malformed_bag.length = 32u;
    malformed_bag.edge_count = UINT8_MAX;
    assert(!aa_sr_transition_bag_equal(&bag, &malformed_bag));
    puts("phase8_exact_length_0_to_32=PASS maximum_length_lossless=PASS malformed_comparators=PASS");
}

static void capacity_and_audit_tests(void)
{
    size_t bytes, align;
    void *raw;
    aa_sr_dag dag;
    aa_sr_dag_key key;
    uint8_t x[32];
    aa_sr_audit audit;
    aa_sr_audit_entry entries[2];
    for (unsigned i = 0u; i < sizeof(x); ++i) x[i] = (uint8_t)i;
    assert(aa_sr_dag_requirements(1u, &bytes, &align) == AA_SR_OK);
    raw = malloc(bytes + align);
    assert(raw != NULL);
    uintptr_t a = ((uintptr_t)raw + align - 1u) & ~(uintptr_t)(align - 1u);
    assert(aa_sr_dag_init(&dag, (void *)a, bytes, 1u) == AA_SR_OK);
    assert(aa_sr_dag_intern(&dag, (aa_sr_sequence){ x, 4u, 0u }, &key) == AA_SR_CAPACITY);
    assert(dag.count == 0u); /* staging makes capacity failure atomic */
    assert(aa_sr_dag_intern(&dag, (aa_sr_sequence){ NULL, 1u, 0u }, &key) == AA_SR_INVALID);
    assert(aa_sr_dag_intern(&dag, (aa_sr_sequence){ x, 1u, 2u }, &key) == AA_SR_INVALID);
    assert(aa_sr_dag_intern(&dag, (aa_sr_sequence){ x, 33u, 0u }, &key) == AA_SR_INVALID);
    assert(dag.count == 0u);
    free(raw);
    aa_sr_audit_init(&audit, entries, 2u);
    assert(aa_sr_audit_observe(&audit, (aa_sr_sequence){ x, 2u, 1u }, 10u) == AA_SR_OK);
    assert(aa_sr_audit_observe(&audit, (aa_sr_sequence){ x, 2u, 1u }, 10u) == AA_SR_OK);
    assert(aa_sr_audit_observe(&audit, (aa_sr_sequence){ x + 1u, 2u, 1u }, 10u) == AA_SR_AMBIGUOUS);
    assert(aa_sr_audit_observe(&audit, (aa_sr_sequence){ x + 1u, 2u, 1u }, 10u) == AA_SR_AMBIGUOUS);
    assert(aa_sr_audit_observe(&audit, (aa_sr_sequence){ x + 4u, 2u, 1u }, 11u) == AA_SR_OK);
    assert(aa_sr_audit_observe(&audit, (aa_sr_sequence){ x + 6u, 2u, 1u }, 12u) == AA_SR_CAPACITY);
    assert(audit.exhausted != 0u);
    {
        uint8_t symbols[3]={7u,8u,7u}, packed[64], decoded[32];uint8_t n;uint32_t bounds;size_t written=0u;
        aa_sr_canonical c;assert(aa_sr_canonical_make((aa_sr_sequence){symbols,3u,5u},&c)==AA_SR_OK);
        assert(aa_sr_canonical_pack(&c,packed,aa_sr_canonical_packed_size(&c)-1u,&written)==AA_SR_CAPACITY);
        assert(aa_sr_canonical_pack(&c,packed,sizeof(packed),&written)==AA_SR_OK);
        packed[1]|=0x80u;memset(decoded,0xa5,sizeof(decoded));
        assert(aa_sr_canonical_unpack(packed,written,decoded,&n,&bounds)==AA_SR_INVALID);
        for(unsigned i=0u;i<sizeof(decoded);++i)assert(decoded[i]==0xa5u);
    }
    puts("phase8_capacity_atomicity=PASS lossy_audit_collision_and_exhaustion=PASS");
}

static void reuse_campaign(void)
{
    size_t bytes, align;
    void *raw;
    aa_sr_dag dag;
    aa_sr_dag_key key;
    uint8_t components[8][4];
    uint8_t seq[12];
    uint16_t after_components;
    assert(aa_sr_dag_requirements(64u, &bytes, &align) == AA_SR_OK);
    raw = malloc(bytes + align);
    assert(raw != NULL);
    uintptr_t a = ((uintptr_t)raw + align - 1u) & ~(uintptr_t)(align - 1u);
    assert(aa_sr_dag_init(&dag, (void *)a, bytes, 64u) == AA_SR_OK);
    for (unsigned c = 0u; c < 8u; ++c) {
        for (unsigned j = 0u; j < 4u; ++j) components[c][j] = (uint8_t)(c * 17u + j);
        assert(aa_sr_dag_intern(&dag, (aa_sr_sequence){ components[c], 4u, 1u }, &key) == AA_SR_OK);
    }
    after_components = dag.count;
    for (unsigned i = 0u; i < 32u; ++i) {
        unsigned left = i & 7u, right = (i * 5u + 3u) & 7u;
        memcpy(seq, components[left], 4u);
        memcpy(seq + 4u, components[(left + 1u) & 7u], 4u);
        memcpy(seq + 8u, components[right], 4u);
        assert(aa_sr_dag_intern(&dag, (aa_sr_sequence){ seq, 12u, UINT32_C(0x111) }, &key) == AA_SR_OK);
    }
    printf("phase8_exact_reuse components=8 compositions=32 nodes_after_components=%u nodes_after_compositions=%u added_nodes=%u dag_arena=%zu encoded_roots=%zu flat_sequence_bytes=%u\n",
           after_components, dag.count, (unsigned)(dag.count - after_components), bytes,
           32u * sizeof(aa_sr_dag_key), 8u * 4u + 32u * 12u);
    free(raw);
}

int main(void)
{
    printf("phase8_storage sizeof_exact=%zu sizeof_canonical=%zu sizeof_rle=%zu sizeof_transition_bag=%zu sizeof_dag_node=%zu dag_capacity256_bytes=",
           sizeof(aa_sr_exact), sizeof(aa_sr_canonical), sizeof(aa_sr_runs),
           sizeof(aa_sr_transition_bag), sizeof(aa_sr_dag_node));
    { size_t bytes, alignment; assert(aa_sr_dag_requirements(256u, &bytes, &alignment) == AA_SR_OK); printf("%zu alignment=%zu\n", bytes, alignment); }
    canonical_and_component_tests();
    exhaustive_campaign();
    round_trip_campaign();
    exact_full_length_and_malformed_tests();
    capacity_and_audit_tests();
    reuse_campaign();
    return 0;
}
