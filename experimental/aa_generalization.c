#include "aa_generalization.h"

#include <limits.h>
#include <string.h>

#define G_MAGIC UINT32_C(0x47454e31)
#define G_NONE UINT32_MAX
#define G_MAX_LENGTH 32u

typedef struct {
    uint8_t key[2];
    uint8_t length;
    uint8_t kind;
    uint16_t accept;
    uint16_t reject;
} gen_feature;

typedef struct {
    uint32_t child[2];
    uint16_t accept;
    uint16_t reject;
    uint8_t depth;
    uint8_t live;
} gen_node;

typedef struct {
    uint32_t magic;
    uint32_t capacity;
    uint32_t used;
    uint32_t states;
    uint8_t max_length;
    uint8_t kind;
    uint16_t reserved;
    void *arena;
    gen_feature *features;
    gen_node *nodes;
    uint32_t *classes;
    uint32_t *class_scratch;
} gen_impl;

/* Experimental fixed rules: PREFIX2 and SUFFIX2 vote on the first/last
 * min(2,length) bytes. CONTEXT2 stores every distinct adjacent byte bigram;
 * it predicts only when every observed query bigram has non-tied evidence
 * and all such votes agree. CONFIDENT_PREFIX backs off to the first byte but
 * requires >=4 examples and >=80% majority. These feature models use saturating
 * class counts and never use time, randomness, or pointer order. The
 * BIDIRECTIONAL mode stores prefix2 and suffix2 evidence, requires at least
 * eight examples and 90% majority in every observed feature bucket for a
 * direction, predicts when one direction is globally reliable, and abstains
 * when two reliable directions disagree. BIDIRECTIONAL_BYTE_CONFIDENCE uses
 * the first and last symbol instead, with support >=4 and purity >=80%; its
 * two directions must each be reliable in every observed bucket.
 *
 * MERGE_DFA is the incremental compatible-prefix-tree experiment over the
 * binary alphabet {0,1}. After each training sample it rebuilds a partition
 * in descending depth and stable slot order. Two same-depth classes may merge
 * iff (1) their terminal evidence sets contain no opposite labels, (2) every
 * common-symbol transition's destination classes can themselves be merged by
 * the same rule, and (3) neither class already contains contradictory labels.
 * A transition present on only one side is a don't-care and is unioned. This
 * rule is deterministic and can generalize cross-combinations, but is risky.
 * Rebuilding from the unmerged prefix tree after every update naturally splits
 * a formerly compatible class when new contradictory evidence arrives. Exact
 * labeled paths retain their original counters and take precedence at query
 * time. The confident mode additionally requires each transition out of a
 * multi-member class to occur in at least two members and final class evidence
 * to have support >=2 and >=80% majority; otherwise it abstains.
 */

_Static_assert(sizeof(gen_impl) <= sizeof(aa_gen_context), "experimental context too small");

static gen_impl *G(aa_gen_context *ctx) { return (gen_impl *)(void *)ctx; }
static const gen_impl *CG(const aa_gen_context *ctx) { return (const gen_impl *)(const void *)ctx; }
static int valid(const aa_gen_context *ctx) { return ctx && CG(ctx)->magic == G_MAGIC && CG(ctx)->arena; }
static int is_merge_kind(aa_gen_kind kind) { return kind == AA_GEN_MERGE_DFA || kind == AA_GEN_CONFIDENT_MERGE; }
static int kind_valid(aa_gen_kind kind) { return kind >= AA_GEN_PREFIX2 && kind <= AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE; }

static size_t align_up(size_t value, size_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

aa_status aa_gen_memory_requirements(aa_gen_kind kind, uint32_t capacity, size_t *bytes, size_t *alignment) {
    size_t header, body, unit;
    if (!bytes || !alignment) return AA_INVALID_ARGUMENT;
    if (!kind_valid(kind) || capacity < 2u) return AA_INVALID_CONFIG;
    header = align_up(sizeof(gen_impl), _Alignof(gen_node));
    if (is_merge_kind(kind)) {
        unit = sizeof(gen_node) + 2u * sizeof(uint32_t);
    } else {
        unit = sizeof(gen_feature);
    }
    if ((size_t)capacity > (SIZE_MAX - header) / unit) return AA_OVERFLOW;
    body = (size_t)capacity * unit;
    *bytes = header + body;
    *alignment = _Alignof(gen_node);
    return AA_OK;
}

aa_status aa_gen_init(aa_gen_context *ctx, void *arena, size_t arena_bytes, aa_gen_kind kind, uint32_t capacity, uint8_t max_length) {
    size_t need, alignment, offset;
    uintptr_t address;
    gen_impl impl;
    aa_status status;
    if (!ctx || !arena) return AA_INVALID_ARGUMENT;
    status = aa_gen_memory_requirements(kind, capacity, &need, &alignment);
    if (status != AA_OK) return status;
    if (max_length == 0u || max_length > G_MAX_LENGTH) return AA_INVALID_CONFIG;
    if ((uintptr_t)arena % alignment != 0u) return AA_ALIGNMENT;
    if (arena_bytes < need) return AA_ARENA_TOO_SMALL;
    if ((uintptr_t)arena > UINTPTR_MAX - arena_bytes || (uintptr_t)ctx > UINTPTR_MAX - sizeof(*ctx)) return AA_OVERFLOW;
    if ((uintptr_t)ctx < (uintptr_t)arena + arena_bytes && (uintptr_t)arena < (uintptr_t)ctx + sizeof(*ctx)) return AA_INVALID_ARGUMENT;
    memset(&impl, 0, sizeof(impl));
    impl.magic = G_MAGIC;
    impl.capacity = capacity;
    impl.max_length = max_length;
    impl.kind = (uint8_t)kind;
    impl.arena = arena;
    address = (uintptr_t)arena + align_up(sizeof(gen_impl), _Alignof(gen_node));
    if (is_merge_kind(kind)) {
        impl.nodes = (gen_node *)(void *)address;
        offset = (size_t)capacity * sizeof(gen_node);
        impl.classes = (uint32_t *)(void *)(address + offset);
        impl.class_scratch = impl.classes + capacity;
        memset(impl.nodes, 0, (size_t)capacity * sizeof(gen_node));
        memset(impl.classes, 0, 2u * (size_t)capacity * sizeof(uint32_t));
        impl.nodes[0].live = 1u;
        impl.nodes[0].child[0] = impl.nodes[0].child[1] = G_NONE;
        impl.states = 1u;
    } else {
        impl.features = (gen_feature *)(void *)address;
        memset(impl.features, 0, (size_t)capacity * sizeof(gen_feature));
    }
    memcpy(ctx, &impl, sizeof(impl));
    return AA_OK;
}

static aa_outcome vote(uint32_t accept, uint32_t reject) {
    if (accept > reject) return AA_PREDICT_ACCEPT;
    if (reject > accept) return AA_PREDICT_REJECT;
    return AA_UNKNOWN;
}

typedef struct { uint8_t kind, length, key[2]; } feature_key;

static size_t extract_keys(const gen_impl *impl, const uint8_t *symbols, size_t length, feature_key *keys) {
    size_t count = 0u, i, j;
    if (impl->kind == AA_GEN_PREFIX2 || impl->kind == AA_GEN_CONFIDENT_PREFIX) {
        size_t n = impl->kind == AA_GEN_CONFIDENT_PREFIX ? 1u : (length < 2u ? length : 2u);
        if (length == 0u) n = 0u;
        if (n) { keys[0].kind = 1u; keys[0].length = (uint8_t)n; keys[0].key[0] = symbols[0]; keys[0].key[1] = n > 1u ? symbols[1] : 0u; return 1u; }
    } else if (impl->kind == AA_GEN_BIDIRECTIONAL_CONFIDENCE || impl->kind == AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE) {
        size_t n = impl->kind == AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE ? 1u : (length < 2u ? length : 2u);
        if (n) {
            keys[0].kind=1u; keys[0].length=(uint8_t)n; keys[0].key[0]=symbols[0]; keys[0].key[1]=n>1u?symbols[1]:0u;
            keys[1].kind=2u; keys[1].length=(uint8_t)n; keys[1].key[0]=symbols[length-n]; keys[1].key[1]=n>1u?symbols[length-1u]:0u;
            return 2u;
        }
    } else if (impl->kind == AA_GEN_SUFFIX2) {
        size_t n = length < 2u ? length : 2u;
        if (n) { keys[0].kind = 2u; keys[0].length = (uint8_t)n; keys[0].key[0] = symbols[length - n]; keys[0].key[1] = n > 1u ? symbols[length - 1u] : 0u; return 1u; }
    } else if (impl->kind == AA_GEN_CONTEXT2) {
        for (i = 1u; i < length; ++i) {
            feature_key key;
            key.kind = 3u; key.length = 2u; key.key[0] = symbols[i - 1u]; key.key[1] = symbols[i];
            for (j = 0u; j < count; ++j) if (keys[j].kind == key.kind && keys[j].length == key.length && keys[j].key[0] == key.key[0] && keys[j].key[1] == key.key[1]) break;
            if (j == count) keys[count++] = key;
        }
    }
    return count;
}

static uint32_t feature_find(const gen_impl *impl, const feature_key *key) {
    uint32_t i;
    for (i = 0u; i < impl->used; ++i) {
        const gen_feature *f = &impl->features[i];
        if (f->kind == key->kind && f->length == key->length && f->key[0] == key->key[0] && f->key[1] == key->key[1]) return i;
    }
    return G_NONE;
}

static int direction_reliable(const gen_impl *impl, uint8_t kind) {
    uint32_t i; int found = 0;
    uint32_t min_support = impl->kind == AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE ? 4u : 8u;
    uint32_t purity_num = impl->kind == AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE ? 4u : 9u;
    uint32_t purity_den = impl->kind == AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE ? 5u : 10u;
    for (i = 0u; i < impl->used; ++i) if (impl->features[i].kind == kind) {
        uint32_t accept=impl->features[i].accept, reject=impl->features[i].reject;
        uint32_t total=accept+reject, majority=accept>reject?accept:reject;
        found=1;
        if (total < min_support || majority * purity_den < total * purity_num) return 0;
    }
    return found;
}

aa_status aa_gen_train(aa_gen_context *ctx, const uint8_t *symbols, size_t length, aa_label label) {
    gen_impl *impl;
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    impl = G(ctx);
    if ((!symbols && length) || length > impl->max_length || (label != AA_ACCEPT && label != AA_REJECT)) return AA_INVALID_ARGUMENT;
    if (is_merge_kind((aa_gen_kind)impl->kind)) {
        uint32_t state = 0u, i;
        for (i = 0u; i < length; ++i) if (symbols[i] > 1u) return AA_INVALID_ARGUMENT;
        {
            uint32_t missing = 0u;
            state = 0u;
            for (i = 0u; i < length; ++i) {
                if (state == G_NONE || impl->nodes[state].child[symbols[i]] == G_NONE) { ++missing; state = G_NONE; }
                else state = impl->nodes[state].child[symbols[i]];
            }
            if (missing > impl->capacity - impl->states) return AA_CAPACITY;
        }
        state = 0u;
        for (i = 0u; i < length; ++i) {
            uint32_t child = impl->nodes[state].child[symbols[i]];
            if (child == G_NONE) {
                child = impl->states++;
                memset(&impl->nodes[child], 0, sizeof(impl->nodes[child]));
                impl->nodes[child].live = 1u;
                impl->nodes[child].depth = (uint8_t)(impl->nodes[state].depth + 1u);
                impl->nodes[child].child[0] = impl->nodes[child].child[1] = G_NONE;
                impl->nodes[state].child[symbols[i]] = child;
            }
            state = child;
        }
        if (label == AA_ACCEPT) { if (impl->nodes[state].accept != UINT16_MAX) ++impl->nodes[state].accept; }
        else if (impl->nodes[state].reject != UINT16_MAX) ++impl->nodes[state].reject;
        /* Re-infer the compatible quotient from scratch. New counter conflicts
         * therefore split formerly merged states instead of preserving a bad merge. */
        for (i = 0u; i < impl->states; ++i) impl->classes[i] = i;
        {
            int depth;
            for (depth = (int)impl->max_length; depth >= 1; --depth) {
                uint32_t a, b;
                for (a = 1u; a < impl->states; ++a) if (impl->nodes[a].depth == (uint8_t)depth) {
                    for (b = a + 1u; b < impl->states; ++b) if (impl->nodes[b].depth == (uint8_t)depth && impl->classes[a] != impl->classes[b]) {
                        uint32_t stack_a[G_MAX_LENGTH + 1u], stack_b[G_MAX_LENGTH + 1u], top = 0u, n;
                        int compatible = 1;
                        memcpy(impl->class_scratch, impl->classes, (size_t)impl->states * sizeof(uint32_t));
                        stack_a[top] = impl->class_scratch[a]; stack_b[top++] = impl->class_scratch[b];
                        while (top && compatible) {
                            uint32_t x = impl->class_scratch[stack_a[--top]], y = impl->class_scratch[stack_b[top]];
                            uint32_t ax = 0u, rx = 0u, ay = 0u, ry = 0u;
                            if (x == y) continue;
                            for (n = 1u; n < impl->states; ++n) if (impl->class_scratch[n] == x) {
                                ax += impl->nodes[n].accept != 0u; rx += impl->nodes[n].reject != 0u;
                            }
                            for (n = 1u; n < impl->states; ++n) if (impl->class_scratch[n] == y) {
                                ay += impl->nodes[n].accept != 0u; ry += impl->nodes[n].reject != 0u;
                            }
                            if ((ax && ry) || (rx && ay) || (ax && rx) || (ay && ry)) { compatible = 0; break; }
                            for (n = 0u; n < 2u; ++n) {
                                uint32_t tx = G_NONE, ty = G_NONE, k;
                                for (k = 1u; k < impl->states; ++k) if (impl->class_scratch[k] == x && impl->nodes[k].child[n] != G_NONE) { tx = impl->class_scratch[impl->nodes[k].child[n]]; break; }
                                for (k = 1u; k < impl->states; ++k) if (impl->class_scratch[k] == y && impl->nodes[k].child[n] != G_NONE) { ty = impl->class_scratch[impl->nodes[k].child[n]]; break; }
                                if (tx != G_NONE && ty != G_NONE && tx != ty) {
                                    if (top >= G_MAX_LENGTH + 1u) { compatible = 0; break; }
                                    stack_a[top] = tx; stack_b[top++] = ty;
                                }
                            }
                            if (compatible) for (n = 1u; n < impl->states; ++n) if (impl->class_scratch[n] == y) impl->class_scratch[n] = x;
                        }
                        if (compatible) memcpy(impl->classes, impl->class_scratch, (size_t)impl->states * sizeof(uint32_t));
                    }
                }
            }
        }
        return AA_OK;
    } else {
        feature_key keys[G_MAX_LENGTH];
        size_t count = extract_keys(impl, symbols, length, keys), i;
        uint32_t missing = 0u;
        for (i = 0u; i < count; ++i) if (feature_find(impl, &keys[i]) == G_NONE) ++missing;
        if (missing > impl->capacity - impl->used) return AA_CAPACITY;
        for (i = 0u; i < count; ++i) {
            uint32_t index = feature_find(impl, &keys[i]);
            gen_feature *f;
            if (index == G_NONE) {
                index = impl->used++;
                memset(&impl->features[index], 0, sizeof(impl->features[index]));
                impl->features[index].kind = keys[i].kind;
                impl->features[index].length = keys[i].length;
                impl->features[index].key[0] = keys[i].key[0];
                impl->features[index].key[1] = keys[i].key[1];
            }
            f = &impl->features[index];
            if (label == AA_ACCEPT) { if (f->accept != UINT16_MAX) ++f->accept; }
            else if (f->reject != UINT16_MAX) ++f->reject;
        }
    }
    return AA_OK;
}

static uint32_t class_target(const gen_impl *impl, const uint32_t *classes, uint32_t cls, uint8_t symbol) {
    uint32_t i, target = G_NONE;
    for (i = 1u; i < impl->states; ++i) if (classes[i] == cls && impl->nodes[i].child[symbol] != G_NONE) {
        uint32_t candidate = classes[impl->nodes[i].child[symbol]];
        if (target == G_NONE) target = candidate;
        else if (target != candidate) return G_NONE; /* Defensive: quotient invariant violation. */
    }
    if (cls == 0u) return impl->nodes[0].child[symbol] == G_NONE ? G_NONE : classes[impl->nodes[0].child[symbol]];
    return target;
}

static uint32_t class_members(const gen_impl *impl, const uint32_t *classes, uint32_t cls) {
    uint32_t i, count = cls == 0u ? 1u : 0u;
    for (i = 1u; i < impl->states; ++i) if (classes[i] == cls) ++count;
    return count;
}

static uint32_t class_edge_support(const gen_impl *impl, const uint32_t *classes, uint32_t cls, uint8_t symbol) {
    uint32_t i, count = 0u;
    for (i = 1u; i < impl->states; ++i) if (classes[i] == cls && impl->nodes[i].child[symbol] != G_NONE) ++count;
    return count;
}

aa_status aa_gen_classify(const aa_gen_context *ctx, const uint8_t *symbols, size_t length, aa_result *result) {
    const gen_impl *impl;
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    impl = CG(ctx);
    if (!result || (!symbols && length) || length > impl->max_length) return AA_INVALID_ARGUMENT;
    result->outcome = AA_UNKNOWN; result->accept_count = 0u; result->reject_count = 0u;
    if (is_merge_kind((aa_gen_kind)impl->kind)) {
        uint32_t state = 0u, i, accept = 0u, reject = 0u;
        int confident = impl->kind == AA_GEN_CONFIDENT_MERGE;
        for (i = 0u; i < length; ++i) if (symbols[i] > 1u) return AA_INVALID_ARGUMENT;
        {
            uint32_t exact = 0u;
            int present = 1;
            for (i = 0u; i < length; ++i) {
                uint32_t child = impl->nodes[exact].child[symbols[i]];
                if (child == G_NONE) { present = 0; break; }
                exact = child;
            }
            if (present && (impl->nodes[exact].accept || impl->nodes[exact].reject)) {
                result->accept_count = impl->nodes[exact].accept;
                result->reject_count = impl->nodes[exact].reject;
                result->outcome = vote(result->accept_count, result->reject_count);
                return AA_OK;
            }
        }
        for (i = 0u; i < length; ++i) {
            uint32_t from = impl->classes[state];
            if (confident && from != 0u && class_members(impl, impl->classes, from) > 1u &&
                class_edge_support(impl, impl->classes, from, symbols[i]) < 2u) return AA_OK;
            state = class_target(impl, impl->classes, from, symbols[i]);
            if (state == G_NONE) return AA_OK;
        }
        if (state == 0u) { accept = impl->nodes[0].accept; reject = impl->nodes[0].reject; }
        for (i = 1u; i < impl->states; ++i) if (impl->classes[i] == impl->classes[state]) {
            accept += impl->nodes[i].accept;
            reject += impl->nodes[i].reject;
        }
        result->accept_count = (uint16_t)(accept > UINT16_MAX ? UINT16_MAX : accept);
        result->reject_count = (uint16_t)(reject > UINT16_MAX ? UINT16_MAX : reject);
        result->outcome = vote(accept, reject);
        if (impl->kind == AA_GEN_CONFIDENT_MERGE) {
            uint32_t total = accept + reject;
            uint32_t majority = accept > reject ? accept : reject;
            if (total < 2u || majority * 5u < total * 4u) result->outcome = AA_UNKNOWN;
        }
        return AA_OK;
    } else {
        feature_key keys[G_MAX_LENGTH];
        size_t count = extract_keys(impl, symbols, length, keys), i;
        uint32_t accept = 0u, reject = 0u;
        if (impl->kind == AA_GEN_CONTEXT2) {
            aa_outcome agreed = AA_UNKNOWN;
            int have = 0;
            for (i = 0u; i < count; ++i) {
                uint32_t index = feature_find(impl, &keys[i]);
                aa_outcome current;
                if (index == G_NONE) continue;
                current = vote(impl->features[index].accept, impl->features[index].reject);
                if (current == AA_UNKNOWN || (have && current != agreed)) return AA_OK;
                agreed = current; have = 1;
                accept += impl->features[index].accept;
                reject += impl->features[index].reject;
            }
            if (!have) return AA_OK;
        } else if (impl->kind == AA_GEN_BIDIRECTIONAL_CONFIDENCE || impl->kind == AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE) {
            aa_outcome prefix_vote = AA_UNKNOWN, suffix_vote = AA_UNKNOWN;
            uint32_t prefix_index = G_NONE, suffix_index = G_NONE;
            int prefix_reliable=direction_reliable(impl,1u), suffix_reliable=direction_reliable(impl,2u);
            for (i = 0u; i < count; ++i) {
                uint32_t index = feature_find(impl, &keys[i]);
                aa_outcome current;
                if (index == G_NONE) continue;
                current=vote(impl->features[index].accept,impl->features[index].reject);
                if (keys[i].kind == 1u && prefix_reliable) { prefix_vote=current;prefix_index=index; }
                else if (keys[i].kind == 2u && suffix_reliable) { suffix_vote=current;suffix_index=index; }
            }
            if (prefix_vote != AA_UNKNOWN && suffix_vote != AA_UNKNOWN && prefix_vote != suffix_vote) return AA_OK;
            if (prefix_vote != AA_UNKNOWN) { accept=impl->features[prefix_index].accept;reject=impl->features[prefix_index].reject; }
            else if (suffix_vote != AA_UNKNOWN) { accept=impl->features[suffix_index].accept;reject=impl->features[suffix_index].reject; }
            else return AA_OK;
        } else {
            uint32_t index;
            if (!count) return AA_OK;
            index = feature_find(impl, &keys[0]);
            if (index == G_NONE) return AA_OK;
            accept = impl->features[index].accept;
            reject = impl->features[index].reject;
            if (impl->kind == AA_GEN_CONFIDENT_PREFIX) {
                uint32_t total = accept + reject;
                uint32_t majority = accept > reject ? accept : reject;
                if (total < 4u || majority * 5u < total * 4u) return AA_OK;
            }
        }
        result->accept_count = (uint16_t)(accept > UINT16_MAX ? UINT16_MAX : accept);
        result->reject_count = (uint16_t)(reject > UINT16_MAX ? UINT16_MAX : reject);
        result->outcome = vote(accept, reject);
        return AA_OK;
    }
}

aa_status aa_gen_stats(const aa_gen_context *ctx, uint32_t *live_states, uint32_t *stored_features) {
    if (!valid(ctx)) return AA_INVALID_CONTEXT;
    if (!live_states || !stored_features) return AA_INVALID_ARGUMENT;
    if (is_merge_kind((aa_gen_kind)CG(ctx)->kind)) {
        uint32_t i, classes = 0u;
        for (i = 0u; i < CG(ctx)->states; ++i) if (CG(ctx)->nodes[i].live && CG(ctx)->classes[i] == i) ++classes;
        *live_states = classes; *stored_features = CG(ctx)->states;
    } else {
        *live_states = CG(ctx)->used; *stored_features = CG(ctx)->used;
    }
    return AA_OK;
}
