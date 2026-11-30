#include "aa_structural_repr.h"

#include <limits.h>
#include <string.h>

#define SR_LEAF_BOUNDARY UINT16_C(256)
#define SR_FIRST_NODE UINT16_C(512)

static int valid_sequence(aa_sr_sequence s)
{
    uint32_t allowed;
    if (s.length > 32u || (s.length != 0u && s.symbols == NULL)) return 0;
    allowed = s.length == 32u ? UINT32_MAX : (s.length == 0u ? 0u : (UINT32_C(1) << s.length) - 1u);
    return (s.boundaries & ~allowed) == 0u;
}

aa_sr_status aa_sr_exact_make(aa_sr_sequence s, aa_sr_exact *out)
{
    size_t i;
    if (out == NULL || !valid_sequence(s)) return AA_SR_INVALID;
    out->bytes[0] = s.length;
    for (i = 0u; i < 4u; ++i) out->bytes[1u + i] = (uint8_t)(s.boundaries >> (8u * i));
    if (s.length != 0u) memcpy(out->bytes + 5u, s.symbols, s.length);
    out->length = (uint8_t)(5u + s.length);
    return AA_SR_OK;
}

int aa_sr_exact_equal(const aa_sr_exact *a, const aa_sr_exact *b)
{
    return a != NULL && b != NULL && a->length >= 5u && a->length <= sizeof(a->bytes) &&
           b->length >= 5u && b->length <= sizeof(b->bytes) &&
           a->bytes[0] == a->length - 5u && b->bytes[0] == b->length - 5u &&
           a->length == b->length &&
           memcmp(a->bytes, b->bytes, a->length) == 0;
}

aa_sr_status aa_sr_canonical_make(aa_sr_sequence s, aa_sr_canonical *out)
{
    size_t i, j;
    if (out == NULL || !valid_sequence(s)) return AA_SR_INVALID;
    memset(out, 0, sizeof(*out));
    out->length = s.length;
    out->boundaries = s.boundaries;
    for (i = 0u; i < s.length; ++i) {
        for (j = 0u; j < out->alphabet_size; ++j) if (out->alphabet[j] == s.symbols[i]) break;
        if (j == out->alphabet_size) {
            if (out->alphabet_size == 32u) return AA_SR_CAPACITY;
            out->alphabet[j] = s.symbols[i];
            ++out->alphabet_size;
        }
        out->ranks[i] = (uint8_t)j;
    }
    return AA_SR_OK;
}

int aa_sr_canonical_equal(const aa_sr_canonical *a, const aa_sr_canonical *b)
{
    if (a == NULL || b == NULL || a->length > 32u || b->length > 32u ||
        a->alphabet_size > 32u || b->alphabet_size > 32u) return 0;
    for (unsigned i = 0u; i < a->length; ++i) if (a->ranks[i] >= a->alphabet_size) return 0;
    for (unsigned i = 0u; i < b->length; ++i) if (b->ranks[i] >= b->alphabet_size) return 0;
    return a->length == b->length &&
           a->alphabet_size == b->alphabet_size && a->boundaries == b->boundaries &&
           memcmp(a->alphabet, b->alphabet, a->alphabet_size) == 0 &&
           memcmp(a->ranks, b->ranks, a->length) == 0;
}

int aa_sr_canonical_pattern_equal(const aa_sr_canonical *a, const aa_sr_canonical *b)
{
    if (a == NULL || b == NULL || a->length > 32u || b->length > 32u) return 0;
    for (unsigned i = 0u; i < a->length; ++i) if (a->ranks[i] >= 32u) return 0;
    for (unsigned i = 0u; i < b->length; ++i) if (b->ranks[i] >= 32u) return 0;
    return a->length == b->length &&
           a->boundaries == b->boundaries && memcmp(a->ranks, b->ranks, a->length) == 0;
}

static unsigned canonical_rank_bits(unsigned alphabet_size)
{
    unsigned bits = 0u, n;
    if (alphabet_size <= 1u) return 0u;
    n = alphabet_size - 1u;
    while (n != 0u) { ++bits; n >>= 1u; }
    return bits;
}

size_t aa_sr_canonical_packed_size(const aa_sr_canonical *c)
{
    unsigned bits;
    if (c == NULL || c->length > 32u || c->alphabet_size > 32u ||
        (c->length != 0u && c->alphabet_size == 0u)) return 0u;
    bits = canonical_rank_bits(c->alphabet_size);
    return 6u + c->alphabet_size + ((size_t)c->length * bits + 7u) / 8u;
}

aa_sr_status aa_sr_canonical_pack(const aa_sr_canonical *c, uint8_t *out,
                                  size_t capacity, size_t *written)
{
    size_t need, bit = 0u;
    uint32_t allowed;
    if (c == NULL || out == NULL || written == NULL) return AA_SR_INVALID;
    need = aa_sr_canonical_packed_size(c);
    if (need == 0u) return AA_SR_INVALID;
    allowed = c->length == 32u ? UINT32_MAX : (c->length == 0u ? 0u : (UINT32_C(1) << c->length) - 1u);
    if ((c->boundaries & ~allowed) != 0u) return AA_SR_INVALID;
    for (unsigned i = 0u; i < c->alphabet_size; ++i) {
        for (unsigned j = 0u; j < i; ++j) if (c->alphabet[i] == c->alphabet[j]) return AA_SR_INVALID;
    }
    for (unsigned i = 0u; i < c->length; ++i) if (c->ranks[i] >= c->alphabet_size) return AA_SR_INVALID;
    if (capacity < need) return AA_SR_CAPACITY;
    memset(out, 0, need);
    out[0] = c->length;
    for (unsigned i = 0u; i < 4u; ++i) out[1u + i] = (uint8_t)(c->boundaries >> (8u * i));
    out[5] = c->alphabet_size;
    memcpy(out + 6u, c->alphabet, c->alphabet_size);
    unsigned bits = canonical_rank_bits(c->alphabet_size);
    for (unsigned i = 0u; i < c->length; ++i) for (unsigned b = 0u; b < bits; ++b, ++bit)
        if (((unsigned)c->ranks[i] >> b) & 1u) out[6u + c->alphabet_size + (bit >> 3u)] |= (uint8_t)(1u << (bit & 7u));
    *written = need;
    return AA_SR_OK;
}

aa_sr_status aa_sr_canonical_unpack(const uint8_t *bytes, size_t length, uint8_t symbols[32],
                                    uint8_t *symbol_count, uint32_t *boundaries)
{
    uint8_t decoded[32];
    unsigned n, alphabet, bits;
    size_t need, bit = 0u;
    uint32_t bmask, allowed;
    if (bytes == NULL || symbol_count == NULL || boundaries == NULL || length < 6u) return AA_SR_INVALID;
    n = bytes[0]; alphabet = bytes[5];
    if (n > 32u || alphabet > 32u || (n != 0u && (alphabet == 0u || symbols == NULL)) || length < 6u + alphabet)
        return AA_SR_INVALID;
    bits = canonical_rank_bits(alphabet);
    need = 6u + alphabet + ((size_t)n * bits + 7u) / 8u;
    if (length != need) return AA_SR_INVALID;
    for (unsigned i = 0u; i < alphabet; ++i) for (unsigned j = 0u; j < i; ++j)
        if (bytes[6u + i] == bytes[6u + j]) return AA_SR_INVALID;
    bmask = (uint32_t)bytes[1] | ((uint32_t)bytes[2] << 8u) | ((uint32_t)bytes[3] << 16u) | ((uint32_t)bytes[4] << 24u);
    allowed = n == 32u ? UINT32_MAX : (n == 0u ? 0u : (UINT32_C(1) << n) - 1u);
    if ((bmask & ~allowed) != 0u) return AA_SR_INVALID;
    for (unsigned i = 0u; i < n; ++i) {
        unsigned rank = 0u;
        for (unsigned j = 0u; j < bits; ++j, ++bit)
            rank |= ((bytes[6u + alphabet + (bit >> 3u)] >> (bit & 7u)) & 1u) << j;
        if (rank >= alphabet) return AA_SR_INVALID;
        decoded[i] = bytes[6u + rank];
    }
    if (n != 0u) memcpy(symbols, decoded, n);
    *symbol_count = (uint8_t)n;
    *boundaries = bmask;
    return AA_SR_OK;
}

aa_sr_status aa_sr_runs_make(aa_sr_sequence s, aa_sr_runs *out)
{
    size_t i;
    if (out == NULL || !valid_sequence(s)) return AA_SR_INVALID;
    memset(out, 0, sizeof(*out));
    out->length = s.length;
    out->boundaries = s.boundaries;
    for (i = 0u; i < s.length; ++i) {
        if (out->run_count == 0u || out->symbol[out->run_count - 1u] != s.symbols[i] ||
            (s.boundaries & (UINT32_C(1) << i)) != 0u) {
            unsigned r = out->run_count++;
            out->symbol[r] = s.symbols[i];
            out->run_length[r] = 1u;
        } else {
            ++out->run_length[out->run_count - 1u];
        }
    }
    return AA_SR_OK;
}

int aa_sr_runs_equal(const aa_sr_runs *a, const aa_sr_runs *b)
{
    if (a == NULL || b == NULL || a->length > 32u || b->length > 32u ||
        a->run_count > 32u || b->run_count > 32u || a->run_count > a->length ||
        b->run_count > b->length) return 0;
    for (unsigned i = 0u, total = 0u; i < a->run_count; ++i) { if (a->run_length[i] == 0u) return 0; total += a->run_length[i]; if (total > a->length) return 0; if (i + 1u == a->run_count && total != a->length) return 0; }
    for (unsigned i = 0u, total = 0u; i < b->run_count; ++i) { if (b->run_length[i] == 0u) return 0; total += b->run_length[i]; if (total > b->length) return 0; if (i + 1u == b->run_count && total != b->length) return 0; }
    if ((a->length == 0u) != (a->run_count == 0u) || (b->length == 0u) != (b->run_count == 0u)) return 0;
    return a->length == b->length &&
           a->run_count == b->run_count && a->boundaries == b->boundaries &&
           memcmp(a->symbol, b->symbol, a->run_count) == 0 &&
           memcmp(a->run_length, b->run_length, a->run_count) == 0;
}

static uint16_t edge_code(aa_sr_sequence s, size_t i)
{
    return (uint16_t)(s.symbols[i] + (((s.boundaries >> i) & 1u) != 0u ? SR_LEAF_BOUNDARY : 0u));
}

aa_sr_status aa_sr_transition_bag_make(aa_sr_sequence s, aa_sr_transition_bag *out)
{
    size_t i, j;
    if (out == NULL || !valid_sequence(s)) return AA_SR_INVALID;
    memset(out, 0, sizeof(*out));
    out->length = s.length;
    out->boundaries = s.boundaries;
    for (i = 0u; i < s.length; ++i) ++out->histogram[s.symbols[i]];
    for (i = 1u; i < s.length; ++i) {
        uint16_t code = (uint16_t)(((s.boundaries >> i) & 1u) << 15u) |
                        (uint16_t)((uint16_t)s.symbols[i - 1u] << 8u) | s.symbols[i];
        j = out->edge_count++;
        while (j != 0u && out->edges[j - 1u] > code) {
            out->edges[j] = out->edges[j - 1u];
            --j;
        }
        out->edges[j] = code;
    }
    return AA_SR_OK;
}

int aa_sr_transition_bag_equal(const aa_sr_transition_bag *a, const aa_sr_transition_bag *b)
{
    if (a == NULL || b == NULL || a->length > 32u || b->length > 32u ||
        a->edge_count > 31u || b->edge_count > 31u ||
        a->edge_count != (a->length == 0u ? 0u : a->length - 1u) ||
        b->edge_count != (b->length == 0u ? 0u : b->length - 1u)) return 0;
    return a->length == b->length && a->boundaries == b->boundaries && a->edge_count == b->edge_count &&
           memcmp(a->histogram, b->histogram, sizeof(a->histogram)) == 0 &&
           memcmp(a->edges, b->edges, (size_t)a->edge_count * sizeof(a->edges[0])) == 0;
}

static size_t table_slots(uint16_t capacity)
{
    size_t n = 2u;
    while (n < (size_t)capacity * 2u) n *= 2u;
    return n;
}

aa_sr_status aa_sr_dag_requirements(uint16_t capacity, size_t *bytes, size_t *alignment)
{
    size_t slots, node_bytes;
    if (capacity == 0u || bytes == NULL || alignment == NULL || capacity > 65023u) return AA_SR_INVALID;
    slots = table_slots(capacity);
    node_bytes = (size_t)capacity * sizeof(aa_sr_dag_node);
    if (slots > (SIZE_MAX - node_bytes) / sizeof(uint16_t)) return AA_SR_INVALID;
    *bytes = node_bytes + slots * sizeof(uint16_t);
    *alignment = _Alignof(aa_sr_dag_node);
    return AA_SR_OK;
}

aa_sr_status aa_sr_dag_init(aa_sr_dag *dag, void *arena, size_t arena_bytes, uint16_t capacity)
{
    size_t need, align, slots;
    if (dag == NULL || arena == NULL) return AA_SR_INVALID;
    if (aa_sr_dag_requirements(capacity, &need, &align) != AA_SR_OK) return AA_SR_INVALID;
    if ((uintptr_t)arena % align != 0u) return AA_SR_INVALID;
    if (arena_bytes < need) return AA_SR_CAPACITY;
    slots = table_slots(capacity);
    dag->nodes = (aa_sr_dag_node *)arena;
    dag->slots = (uint16_t *)((uint8_t *)arena + (size_t)capacity * sizeof(aa_sr_dag_node));
    dag->capacity = capacity;
    dag->count = 0u;
    dag->slot_count = slots;
    memset(dag->slots, 0, slots * sizeof(dag->slots[0]));
    return AA_SR_OK;
}

static uint32_t pair_hash(uint16_t a, uint16_t b)
{
    uint32_t x = ((uint32_t)a << 16u) | b;
    x ^= x >> 16u; x *= UINT32_C(0x7feb352d); x ^= x >> 15u;
    x *= UINT32_C(0x846ca68b); x ^= x >> 16u;
    return x;
}

static uint16_t dag_find(const aa_sr_dag *dag, uint16_t left, uint16_t right)
{
    size_t at = pair_hash(left, right) & (dag->slot_count - 1u), probes;
    for (probes = 0u; probes < dag->slot_count; ++probes) {
        uint16_t slot = dag->slots[at];
        if (slot == 0u) return UINT16_MAX;
        if (dag->nodes[slot - 1u].left == left && dag->nodes[slot - 1u].right == right)
            return (uint16_t)(SR_FIRST_NODE + slot - 1u);
        at = (at + 1u) & (dag->slot_count - 1u);
    }
    return UINT16_MAX;
}

typedef struct { uint16_t left, right, id; } staged_node;

static uint16_t staged_find(const staged_node *staged, size_t count, uint16_t left, uint16_t right)
{
    size_t i;
    for (i = 0u; i < count; ++i) if (staged[i].left == left && staged[i].right == right) return staged[i].id;
    return UINT16_MAX;
}

static void dag_insert(aa_sr_dag *dag, uint16_t left, uint16_t right)
{
    size_t at = pair_hash(left, right) & (dag->slot_count - 1u);
    while (dag->slots[at] != 0u) at = (at + 1u) & (dag->slot_count - 1u);
    dag->nodes[dag->count].left = left;
    dag->nodes[dag->count].right = right;
    dag->slots[at] = (uint16_t)(dag->count + 1u);
    ++dag->count;
}

aa_sr_status aa_sr_dag_intern(aa_sr_dag *dag, aa_sr_sequence s, aa_sr_dag_key *key)
{
    uint16_t current[32], next[32];
    staged_node staged[31];
    size_t len, staged_count = 0u, i;
    if (dag == NULL || key == NULL || !valid_sequence(s)) return AA_SR_INVALID;
    len = s.length;
    for (i = 0u; i < len; ++i) current[i] = edge_code(s, i);
    while (len > 1u) {
        size_t out = 0u;
        for (i = 0u; i + 1u < len; i += 2u) {
            uint16_t left = current[i], right = current[i + 1u];
            uint16_t id = dag_find(dag, left, right);
            if (id == UINT16_MAX) id = staged_find(staged, staged_count, left, right);
            if (id == UINT16_MAX) {
                if ((size_t)dag->count + staged_count >= dag->capacity) return AA_SR_CAPACITY;
                id = (uint16_t)(SR_FIRST_NODE + dag->count + staged_count);
                staged[staged_count].left = left;
                staged[staged_count].right = right;
                staged[staged_count].id = id;
                ++staged_count;
            }
            next[out++] = id;
        }
        if ((len & 1u) != 0u) next[out++] = current[len - 1u];
        memcpy(current, next, out * sizeof(current[0]));
        len = out;
    }
    for (i = 0u; i < staged_count; ++i) dag_insert(dag, staged[i].left, staged[i].right);
    key->root = s.length == 0u ? UINT16_MAX : current[0];
    key->length = s.length;
    key->reserved = 0u;
    return AA_SR_OK;
}

aa_sr_status aa_sr_dag_expand(const aa_sr_dag *dag, aa_sr_dag_key key, uint8_t *symbols,
                              size_t capacity, uint32_t *boundaries)
{
    uint16_t stack[64];
    size_t sp = 0u, out = 0u;
    uint32_t b = 0u;
    if (dag == NULL || boundaries == NULL || key.length > 32u || (key.length != 0u && symbols == NULL) || capacity < key.length)
        return AA_SR_INVALID;
    if (key.length == 0u) {
        if (key.root != UINT16_MAX) return AA_SR_INVALID;
        *boundaries = 0u;
        return AA_SR_OK;
    }
    if (key.root == UINT16_MAX) return AA_SR_INVALID;
    stack[sp++] = key.root;
    while (sp != 0u) {
        uint16_t id = stack[--sp];
        if (id < SR_FIRST_NODE) {
            if (out >= key.length) return AA_SR_INVALID;
            if ((id & SR_LEAF_BOUNDARY) != 0u) b |= UINT32_C(1) << out;
            symbols[out++] = (uint8_t)(id & UINT16_C(255));
        } else {
            size_t index = (size_t)id - SR_FIRST_NODE;
            if (index >= dag->count || sp + 2u > sizeof(stack) / sizeof(stack[0])) return AA_SR_INVALID;
            stack[sp++] = dag->nodes[index].right;
            stack[sp++] = dag->nodes[index].left;
        }
    }
    if (out != key.length) return AA_SR_INVALID;
    *boundaries = b;
    return AA_SR_OK;
}

void aa_sr_audit_init(aa_sr_audit *audit, aa_sr_audit_entry *storage, size_t capacity)
{
    if (audit == NULL) return;
    audit->entries = storage;
    audit->capacity = capacity;
    audit->count = 0u;
    audit->exhausted = 0u;
    if (capacity > SIZE_MAX / sizeof(storage[0])) {
        audit->entries = NULL;
        audit->capacity = 0u;
        audit->exhausted = 1u;
        return;
    }
    if (storage != NULL && capacity != 0u) memset(storage, 0, capacity * sizeof(storage[0]));
}

aa_sr_status aa_sr_audit_observe(aa_sr_audit *audit, aa_sr_sequence s, uint64_t signature)
{
    size_t i;
    if (audit == NULL || !valid_sequence(s) || (audit->capacity != 0u && audit->entries == NULL)) return AA_SR_INVALID;
    for (i = 0u; i < audit->count; ++i) {
        aa_sr_audit_entry *e = &audit->entries[i];
        if (e->signature == signature) {
            if (e->length != s.length || e->boundaries != s.boundaries ||
                (s.length != 0u && memcmp(e->symbols, s.symbols, s.length) != 0)) {
                e->ambiguous = 1u;
                return AA_SR_AMBIGUOUS;
            }
            return e->ambiguous ? AA_SR_AMBIGUOUS : AA_SR_OK;
        }
    }
    if (audit->count == audit->capacity) {
        audit->exhausted = 1u;
        return AA_SR_CAPACITY;
    }
    {
        aa_sr_audit_entry *e = &audit->entries[audit->count++];
        e->signature = signature;
        e->length = s.length;
        e->boundaries = s.boundaries;
        if (s.length != 0u) memcpy(e->symbols, s.symbols, s.length);
        e->used = 1u;
    }
    return AA_SR_OK;
}
