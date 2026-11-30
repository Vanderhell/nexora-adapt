#include "aa_stream_relation.h"

#include <limits.h>
#include <string.h>

#define STREAM_MAGIC UINT32_C(0x53545231)
#define STREAM_MAX_LENGTH 32u
#define STREAM_NGRAM_FEATURES 120u
#define STREAM_REPEAT_FEATURE 120u
#define STREAM_FEATURES 121u

typedef struct {
    uint32_t magic, capacity, used, calls;
    uint8_t max_length, max_order, purity, incomplete;
    uint16_t min_support, map[STREAM_FEATURES];
} stream_impl;
typedef struct { uint16_t accept, reject; } stream_counts;
_Static_assert(sizeof(stream_impl) < 320u, "stream metadata unexpectedly large");
_Static_assert(sizeof(aa_stream_context) >= sizeof(void *) + sizeof(uint32_t), "stream context too small");

static void *context_impl(const aa_stream_context *ctx) {
    void *p = NULL;
    if (ctx) memcpy(&p, ctx->_opaque, sizeof(p));
    return p;
}
static stream_impl *impl(aa_stream_context *ctx) { return (stream_impl *)context_impl(ctx); }
static const stream_impl *cimpl(const aa_stream_context *ctx) { return (const stream_impl *)context_impl(ctx); }
static int valid(const aa_stream_context *ctx) {
    uint32_t magic = 0u;
    const stream_impl *m;
    if (!ctx) return 0;
    memcpy(&magic, ctx->_opaque + sizeof(void *), sizeof(magic));
    if (magic != STREAM_MAGIC) return 0;
    m = cimpl(ctx);
    if (!m) return 0;
    return magic == STREAM_MAGIC && m->magic == STREAM_MAGIC;
}
static size_t align_up(size_t value, size_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}
static stream_counts *counts(stream_impl *m) {
    return (stream_counts *)((unsigned char *)m + align_up(sizeof(*m), _Alignof(stream_counts)));
}
static const stream_counts *ccounts(const stream_impl *m) {
    return (const stream_counts *)((const unsigned char *)m + align_up(sizeof(*m), _Alignof(stream_counts)));
}

aa_status aa_stream_memory_requirements(uint32_t feature_capacity, size_t *bytes, size_t *alignment) {
    size_t base;
    if (!bytes || !alignment || !feature_capacity || feature_capacity > STREAM_FEATURES) return AA_INVALID_ARGUMENT;
    base = align_up(sizeof(stream_impl), _Alignof(stream_counts));
    if ((size_t)feature_capacity > (SIZE_MAX - base) / sizeof(stream_counts)) return AA_OVERFLOW;
    *bytes = base + (size_t)feature_capacity * sizeof(stream_counts);
    *alignment = _Alignof(stream_impl);
    return AA_OK;
}

aa_status aa_stream_init(aa_stream_context *ctx, void *arena, size_t arena_bytes,
                         uint32_t feature_capacity, uint8_t max_sequence_length,
                         uint8_t max_relation_order,
                         uint16_t min_support, uint8_t purity_percent) {
    size_t need, alignment;
    uintptr_t address;
    stream_impl *m;
    void *p;
    uint32_t i;
    if (!ctx || !arena) return AA_INVALID_ARGUMENT;
    if (!feature_capacity || feature_capacity > STREAM_FEATURES || !max_sequence_length ||
        max_sequence_length > STREAM_MAX_LENGTH || !max_relation_order || max_relation_order > 4u ||
        !min_support || purity_percent < 50u || purity_percent > 100u)
        return AA_INVALID_CONFIG;
    if (aa_stream_memory_requirements(feature_capacity, &need, &alignment) != AA_OK) return AA_INVALID_CONFIG;
    address = (uintptr_t)arena;
    if (address > UINTPTR_MAX - arena_bytes ||
        (uintptr_t)ctx > UINTPTR_MAX - sizeof(*ctx)) return AA_OVERFLOW;
    if ((uintptr_t)ctx < address + arena_bytes && address < (uintptr_t)ctx + sizeof(*ctx))
        return AA_INVALID_ARGUMENT;
    if (address % alignment) return AA_ALIGNMENT;
    if (arena_bytes < need) return AA_ARENA_TOO_SMALL;
    memset(arena, 0, need);
    m = (stream_impl *)arena;
    m->magic = STREAM_MAGIC;
    m->capacity = feature_capacity;
    m->max_length = max_sequence_length;
    m->max_order = max_relation_order;
    m->min_support = min_support;
    m->purity = purity_percent;
    for (i = 0u; i < STREAM_FEATURES; ++i) m->map[i] = UINT16_MAX;
    memset(ctx, 0, sizeof(*ctx));
    p = arena;
    memcpy(ctx->_opaque, &p, sizeof(p));
    memcpy(ctx->_opaque + sizeof(void *), &m->magic, sizeof(m->magic));
    return AA_OK;
}

static uint8_t relation(uint8_t a, uint8_t b) { return a < b ? 0u : a == b ? 1u : 2u; }
static void mark(uint64_t bits[2], unsigned key) { bits[key >> 6] |= UINT64_C(1) << (key & 63u); }
static int is_marked(const uint64_t bits[2], unsigned key) { return (int)((bits[key >> 6] >> (key & 63u)) & 1u); }

/* Enumerates at most four adjacent relation symbols per start: O(length*4). */
static void extract(const uint8_t *symbols, size_t length, uint8_t max_order, uint64_t bits[2]) {
    uint8_t transitions[STREAM_MAX_LENGTH - 1u];
    uint8_t seen[32] = {0};
    size_t i, start, width, ntrans = length ? length - 1u : 0u;
    static const unsigned offset[4] = {0u, 3u, 12u, 39u};
    memset(bits, 0, 2u * sizeof(*bits));
    for (i = 0u; i < ntrans; ++i) transitions[i] = relation(symbols[i], symbols[i + 1u]);
    for (width = 1u; width <= max_order && width <= ntrans; ++width) {
        for (start = 0u; start + width <= ntrans; ++start) {
            unsigned key = 0u, j;
            for (j = 0u; j < width; ++j) key = key * 3u + transitions[start + j];
            mark(bits, offset[width - 1u] + key);
        }
    }
    for (i = 0u; i < length; ++i) {
        unsigned mask = 1u << (symbols[i] & 7u);
        uint8_t *byte = &seen[symbols[i] >> 3];
        if (*byte & mask) { mark(bits, STREAM_REPEAT_FEATURE); break; }
        *byte = (uint8_t)(*byte | mask);
    }
}

aa_status aa_stream_train(aa_stream_context *ctx, const uint8_t *symbols, size_t length, aa_label label) {
    stream_impl *m;
    uint64_t bits[2];
    unsigned key, missing = 0u;
    stream_counts *table;
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    m = impl(ctx);
    if ((!symbols && length) || length > m->max_length || (label != AA_ACCEPT && label != AA_REJECT)) return AA_INVALID_ARGUMENT;
    if (m->incomplete) return AA_CAPACITY;
    extract(symbols, length, m->max_order, bits);
    for (key = 0u; key < STREAM_FEATURES; ++key) if (is_marked(bits, key) && m->map[key] == UINT16_MAX) ++missing;
    if (missing > m->capacity - m->used) {
        /* Latch incompleteness: classifications cannot silently use partial training. */
        m->incomplete = 1u;
        return AA_CAPACITY;
    }
    table = counts(m);
    for (key = 0u; key < STREAM_FEATURES; ++key) if (is_marked(bits, key)) {
        uint16_t slot = m->map[key];
        if (slot == UINT16_MAX) { slot = (uint16_t)m->used++; m->map[key] = slot; }
        if (label == AA_ACCEPT) { if (table[slot].accept != UINT16_MAX) ++table[slot].accept; }
        else if (table[slot].reject != UINT16_MAX) ++table[slot].reject;
    }
    if (m->calls != UINT32_MAX) ++m->calls;
    return AA_OK;
}

aa_status aa_stream_classify(const aa_stream_context *ctx, const uint8_t *symbols, size_t length, aa_result *result) {
    const stream_impl *m;
    const stream_counts *table;
    uint64_t bits[2];
    uint32_t accept = 0u, reject = 0u;
    unsigned key, votes = 0u;
    int decision = 0, conflict = 0;
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    m = cimpl(ctx);
    if (!result || (!symbols && length) || length > m->max_length) return AA_INVALID_ARGUMENT;
    result->outcome = AA_UNKNOWN; result->accept_count = 0u; result->reject_count = 0u;
    if (m->incomplete) return AA_OK;
    extract(symbols, length, m->max_order, bits);
    table = ccounts(m);
    for (key = 0u; key < STREAM_FEATURES; ++key) if (is_marked(bits, key) && m->map[key] != UINT16_MAX) {
        const stream_counts *f = &table[m->map[key]];
        uint32_t total = (uint32_t)f->accept + f->reject;
        uint32_t majority = f->accept > f->reject ? f->accept : f->reject;
        int vote;
        if (total < m->min_support) continue;
        if (f->accept == f->reject) continue;
        if (majority * 100u < total * m->purity) continue;
        vote = f->accept > f->reject ? 1 : -1;
        ++votes; accept += f->accept; reject += f->reject;
        if (decision && decision != vote) conflict = 1;
        else decision = vote;
    }
    if (!votes || conflict || accept == reject) decision = 0;
    result->outcome = decision > 0 ? AA_PREDICT_ACCEPT : decision < 0 ? AA_PREDICT_REJECT : AA_UNKNOWN;
    result->accept_count = (uint16_t)(accept > UINT16_MAX ? UINT16_MAX : accept);
    result->reject_count = (uint16_t)(reject > UINT16_MAX ? UINT16_MAX : reject);
    return AA_OK;
}

aa_status aa_stream_stats(const aa_stream_context *ctx, uint32_t *features, uint32_t *training_calls, int *incomplete) {
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    if (!features || !training_calls || !incomplete) return AA_INVALID_ARGUMENT;
    *features = cimpl(ctx)->used;
    *training_calls = cimpl(ctx)->calls;
    *incomplete = cimpl(ctx)->incomplete != 0u;
    return AA_OK;
}
