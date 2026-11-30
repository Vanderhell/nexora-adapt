#include "aa_subsequence.h"

#include <limits.h>
#include <string.h>

#define SUBSEQ_MAGIC UINT32_C(0x53554231)
#define SUBSEQ_MAX_LENGTH 32u
#define SUBSEQ_MAX_MOTIF 4u

/* Rule: each distinct contiguous byte motif of length 1..4 contributes one
 * saturating class observation per sample, independent of its position.
 * Query evidence is eligible at min_support and configured purity; all eligible
 * votes must agree. An observed length-4 motif with both classes supported and
 * >=35% minority evidence vetoes the whole query as ambiguous. Capacity is
 * preflighted before updating counts, so AA_CAPACITY is atomic. Storage is a
 * caller arena; lookup is linear O(slots), training is O(length^2 + length*slots),
 * and classification is O(length*slots), with length <=32 and motif <=4.
 */
typedef struct { uint8_t key[SUBSEQ_MAX_MOTIF]; uint8_t length; uint8_t used; uint16_t accept, reject; } feature;
typedef struct {
    uint32_t magic, slots, used, training_calls;
    uint8_t max_length, purity;
    uint16_t min_support;
    feature *table;
} impl;
_Static_assert(sizeof(impl) <= sizeof(aa_subseq_context), "experimental context too small");

static impl *I(aa_subseq_context *c) { return (impl *)(void *)c; }
static const impl *CI(const aa_subseq_context *c) { return (const impl *)(const void *)c; }
static int valid(const aa_subseq_context *c) { return c && CI(c)->magic == SUBSEQ_MAGIC && CI(c)->table; }
static size_t align_up(size_t n, size_t a) { return (n + a - 1u) & ~(a - 1u); }

aa_status aa_subseq_memory_requirements(uint32_t slots, size_t *bytes, size_t *alignment) {
    size_t n;
    if (!bytes || !alignment || slots == 0u) return AA_INVALID_ARGUMENT;
    if ((size_t)slots > (SIZE_MAX - align_up(sizeof(impl), _Alignof(feature))) / sizeof(feature)) return AA_OVERFLOW;
    n = align_up(sizeof(impl), _Alignof(feature)) + (size_t)slots * sizeof(feature);
    *bytes = n; *alignment = _Alignof(impl); return AA_OK;
}

aa_status aa_subseq_init(aa_subseq_context *ctx, void *arena, size_t arena_bytes, uint32_t slots,
                         uint8_t max_sequence_length, uint16_t min_support, uint8_t purity_percent) {
    size_t required, alignment; uintptr_t base; impl tmp;
    if (!ctx || !arena) return AA_INVALID_ARGUMENT;
    if (max_sequence_length == 0u || max_sequence_length > SUBSEQ_MAX_LENGTH || min_support == 0u || purity_percent < 50u || purity_percent > 100u) return AA_INVALID_CONFIG;
    if (aa_subseq_memory_requirements(slots, &required, &alignment) != AA_OK) return AA_INVALID_CONFIG;
    base = (uintptr_t)arena;
    if (base % alignment != 0u) return AA_ALIGNMENT;
    if (arena_bytes < required) return AA_ARENA_TOO_SMALL;
    memset(arena, 0, required); memset(ctx, 0, sizeof(*ctx));
    tmp.magic = SUBSEQ_MAGIC; tmp.slots = slots; tmp.used = 0u; tmp.training_calls = 0u;
    tmp.max_length = max_sequence_length; tmp.purity = purity_percent; tmp.min_support = min_support;
    tmp.table = (feature *)((unsigned char *)arena + align_up(sizeof(impl), _Alignof(feature)));
    memcpy(ctx, &tmp, sizeof(tmp)); return AA_OK;
}

static feature *find(impl *m, const uint8_t *p, size_t n, int create) {
    uint32_t i;
    for (i = 0u; i < m->used; ++i) if (m->table[i].length == n && memcmp(m->table[i].key, p, n) == 0) return &m->table[i];
    if (!create || m->used == m->slots) return NULL;
    { feature *f = &m->table[m->used++]; memset(f, 0, sizeof(*f)); memcpy(f->key, p, n); f->length = (uint8_t)n; f->used = 1u; return f; }
}
static const feature *find_const(const impl *m, const uint8_t *p, size_t n) {
    uint32_t i; for (i = 0u; i < m->used; ++i) if (m->table[i].length == n && memcmp(m->table[i].key, p, n) == 0) return &m->table[i]; return NULL;
}
static int earlier_occurrence(const uint8_t *symbols, size_t position, size_t n) {
    size_t i; for (i = 0u; i < position; ++i) if (memcmp(symbols + i, symbols + position, n) == 0) return 1; return 0;
}

aa_status aa_subseq_train(aa_subseq_context *ctx, const uint8_t *symbols, size_t length, aa_label label) {
    impl *m; uint32_t new_features = 0u;
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    m = I(ctx);
    if ((!symbols && length) || length > m->max_length || (label != AA_ACCEPT && label != AA_REJECT)) return AA_INVALID_ARGUMENT;
    /* Preflight distinct unseen keys so capacity failure is atomic. */
    for (size_t n = 1u; n <= SUBSEQ_MAX_MOTIF && n <= length; ++n) for (size_t i = 0u; i + n <= length; ++i) {
        int earlier = earlier_occurrence(symbols, i, n);
        if (earlier) continue;
        if (find(m, symbols + i, n, 0)) continue;
        if (!earlier) ++new_features;
    }
    if (new_features > m->slots - m->used) return AA_CAPACITY;
    for (size_t n = 1u; n <= SUBSEQ_MAX_MOTIF && n <= length; ++n) for (size_t i = 0u; i + n <= length; ++i) {
        if (earlier_occurrence(symbols, i, n)) continue;
        feature *f = find(m, symbols + i, n, 1);
        if (!f) return AA_CAPACITY;
        if (label == AA_ACCEPT) { if (f->accept != UINT16_MAX) ++f->accept; }
        else if (f->reject != UINT16_MAX) ++f->reject;
    }
    if (m->training_calls != UINT32_MAX) ++m->training_calls;
    return AA_OK;
}

aa_status aa_subseq_classify(const aa_subseq_context *ctx, const uint8_t *symbols, size_t length, aa_result *result) {
    const impl *m; unsigned seen = 0u; int contradiction = 0; aa_outcome decision = AA_UNKNOWN; uint32_t accept = 0u, reject = 0u;
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    m = CI(ctx);
    if (!result || (!symbols && length) || length > m->max_length) return AA_INVALID_ARGUMENT;
    for (size_t n = 1u; n <= SUBSEQ_MAX_MOTIF && n <= length; ++n) for (size_t i = 0u; i + n <= length; ++i) {
        const feature *f = find_const(m, symbols + i, n); uint32_t total, hi;
        if (!f) continue;
        total = (uint32_t)f->accept + f->reject; hi = f->accept > f->reject ? f->accept : f->reject;
        if (n >= SUBSEQ_MAX_MOTIF && f->accept >= m->min_support && f->reject >= m->min_support && (uint32_t)(f->accept < f->reject ? f->accept : f->reject) * 100u >= total * 35u) contradiction = 1;
        if (total < m->min_support || hi * 100u < total * m->purity) continue;
        ++seen; accept += f->accept; reject += f->reject;
        { aa_outcome vote = f->accept > f->reject ? AA_PREDICT_ACCEPT : f->reject > f->accept ? AA_PREDICT_REJECT : AA_UNKNOWN;
          if (vote == AA_UNKNOWN) continue;
          if (decision != AA_UNKNOWN && decision != vote) { decision = AA_UNKNOWN; seen = UINT_MAX; break; }
          decision = vote; }
    }
    if (contradiction || seen == 0u || seen == UINT_MAX || accept == reject) decision = AA_UNKNOWN;
    result->outcome = decision; result->accept_count = (uint16_t)(accept > UINT16_MAX ? UINT16_MAX : accept); result->reject_count = (uint16_t)(reject > UINT16_MAX ? UINT16_MAX : reject);
    return AA_OK;
}

aa_status aa_subseq_stats(const aa_subseq_context *ctx, uint32_t *features, uint32_t *training_calls) {
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    if (!features || !training_calls) return AA_INVALID_ARGUMENT;
    *features = CI(ctx)->used; *training_calls = CI(ctx)->training_calls; return AA_OK;
}
