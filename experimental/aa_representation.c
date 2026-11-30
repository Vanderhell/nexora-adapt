#include "aa_representation.h"

#include <limits.h>
#include <string.h>

#define REP_MAGIC UINT32_C(0x52505237)
#define REP_MAX_LEN 32u
#define REP_COMPONENTS 128u
#define REP_RELATIONS 256u
#define REP_DFA_NODES 128u
#define REP_DFA_EDGES 512u

typedef struct { uint16_t accept, reject; uint8_t active, reserved; } rep_evidence;
typedef struct { uint16_t left, right, support; uint8_t active, reserved; } rep_rule;
typedef struct { uint8_t a, b, used, active; rep_evidence evidence; } rep_relation;
typedef struct {
    uint32_t magic, kind, capacity, support, ablations;
    uint8_t purity, incomplete;
    uint16_t reserved;
    aa_rep_stats_data stats;
} rep_common;
typedef struct {
    rep_common c;
    rep_rule rule[REP_COMPONENTS];
    rep_relation relation[REP_RELATIONS];
} grammar_model;
typedef struct {
    rep_common c;
    uint8_t phrase[REP_COMPONENTS][REP_MAX_LEN];
    uint8_t phrase_len[REP_COMPONENTS];
    uint16_t phrase_support[REP_COMPONENTS];
    rep_relation relation[REP_RELATIONS];
} phrase_model;
typedef struct { uint16_t first_edge, depth_next, accept, reject; uint8_t depth, terminal; } dfa_node;
typedef struct { uint16_t parent, next; uint8_t symbol, child; } dfa_edge;
typedef struct {
    rep_common c;
    dfa_node node[REP_DFA_NODES];
    dfa_edge edge[REP_DFA_EDGES];
    uint8_t part[REP_DFA_NODES], representative[REP_DFA_NODES];
    uint16_t depth_head[REP_MAX_LEN + 1u];
    uint16_t node_count, edge_count;
} predictive_model;

_Static_assert(sizeof(grammar_model) < 4096u, "grammar model too large");
_Static_assert(sizeof(phrase_model) < 8192u, "phrase model too large");
_Static_assert(sizeof(predictive_model) < 8192u, "predictive model too large");

static void *rep_ptr(const aa_rep_context *ctx) { void *p = NULL; if (ctx) memcpy(&p, ctx->_opaque, sizeof(p)); return p; }
static rep_common *rep_common_mut(aa_rep_context *ctx) { return (rep_common *)rep_ptr(ctx); }
static const rep_common *rep_common_const(const aa_rep_context *ctx) { return (const rep_common *)rep_ptr(ctx); }
static int rep_valid(const aa_rep_context *ctx) {
    uint32_t magic = 0u;
    const rep_common *c;
    if (!ctx) return 0;
    memcpy(&magic, ctx->_opaque + sizeof(void *), sizeof(magic));
    c = rep_common_const(ctx);
    return magic == REP_MAGIC && c && c->magic == REP_MAGIC;
}
static size_t model_size(aa_rep_kind k) {
    return k == AA_REP_GRAMMAR ? sizeof(grammar_model) :
           k == AA_REP_PHRASES ? sizeof(phrase_model) :
           k == AA_REP_PREDICTIVE_DFA ? sizeof(predictive_model) : 0u;
}
aa_status aa_rep_memory_requirements(aa_rep_kind kind, size_t *bytes, size_t *alignment) {
    if (!bytes || !alignment) return AA_INVALID_ARGUMENT;
    *bytes = model_size(kind);
    if (!*bytes) return AA_INVALID_CONFIG;
    *alignment = _Alignof(predictive_model);
    return AA_OK;
}
aa_status aa_rep_init(aa_rep_context *ctx, void *arena, size_t arena_bytes,
                      aa_rep_kind kind, uint16_t support, uint8_t purity, uint16_t capacity) {
    size_t need, alignment;
    aa_status s;
    void *p;
    rep_common *c;
    if (!ctx || !arena) return AA_INVALID_ARGUMENT;
    if (!support || purity < 50u || purity > 100u || !capacity ||
        capacity > (kind == AA_REP_PREDICTIVE_DFA ? REP_DFA_NODES : REP_COMPONENTS)) return AA_INVALID_CONFIG;
    s = aa_rep_memory_requirements(kind, &need, &alignment);
    if (s != AA_OK) return s;
    if ((uintptr_t)arena % alignment) return AA_ALIGNMENT;
    if (arena_bytes < need) return AA_ARENA_TOO_SMALL;
    if (kind == AA_REP_PREDICTIVE_DFA && capacity > REP_DFA_NODES) return AA_INVALID_CONFIG;
    memset(arena, 0, need);
    c = (rep_common *)arena;
    c->magic = REP_MAGIC; c->kind = (uint32_t)kind; c->capacity = capacity;
    c->support = support; c->purity = purity;
    if (kind == AA_REP_PREDICTIVE_DFA) {
        predictive_model *d = (predictive_model *)arena;
        unsigned i; d->node_count = 1u; d->node[0].first_edge = UINT16_MAX; d->node[0].depth_next = UINT16_MAX;
        for (i = 0u; i <= REP_MAX_LEN; ++i) d->depth_head[i] = UINT16_MAX;
        d->depth_head[0] = 0u;
    }
    memset(ctx, 0, sizeof(*ctx)); p = arena;
    memcpy(ctx->_opaque, &p, sizeof(p));
    memcpy(ctx->_opaque + sizeof(void *), &c->magic, sizeof(c->magic));
    return AA_OK;
}

static uint32_t evidence_total(const rep_evidence *e) { return (uint32_t)e->accept + e->reject; }
static aa_outcome evidence_prediction(const rep_common *c, const rep_evidence *e) {
    uint32_t total = evidence_total(e), high = e->accept > e->reject ? e->accept : e->reject;
    if (!e->active || total < c->support || !total || high * 100u < total * c->purity || e->accept == e->reject) return AA_UNKNOWN;
    return e->accept > e->reject ? AA_PREDICT_ACCEPT : AA_PREDICT_REJECT;
}
static void evidence_add(rep_evidence *e, aa_label label) {
    uint16_t *v = label == AA_ACCEPT ? &e->accept : &e->reject;
    if (*v != UINT16_MAX) ++*v;
}
static int relation_slot(rep_common *c, rep_relation *edges, unsigned a, unsigned b, int create) {
    unsigned i, start = (a * 37u + b * 17u) % REP_RELATIONS;
    for (i = 0u; i < REP_RELATIONS; ++i) {
        unsigned slot = (start + i) % REP_RELATIONS;
        if (edges[slot].used) {
            if (edges[slot].a == a && edges[slot].b == b) return (int)slot;
        } else {
            if (!create) return -1;
            edges[slot].used = 1u; edges[slot].a = (uint8_t)a; edges[slot].b = (uint8_t)b;
            if (c->stats.learned_rules != UINT32_MAX) ++c->stats.learned_rules;
            return (int)slot;
        }
    }
    c->incomplete = 1u; c->stats.incomplete = 1u; return -1;
}
static void result_vote(const rep_common *c, const rep_relation *edges, size_t n,
                        const uint8_t *features, aa_result *r) {
    uint32_t accepts = 0u, rejects = 0u;
    int direction = 0, conflict = 0;
    size_t i;
    for (i = 0u; i < n; ++i) if (features[i] && edges[i].active) {
        aa_outcome p = evidence_prediction(c, &edges[i].evidence);
        if (p == AA_UNKNOWN) continue;
        if (direction && direction != (p == AA_PREDICT_ACCEPT ? 1 : -1)) conflict = 1;
        direction = p == AA_PREDICT_ACCEPT ? 1 : -1;
        accepts += edges[i].evidence.accept; rejects += edges[i].evidence.reject;
    }
    if (conflict || accepts == rejects) direction = 0;
    r->accept_count = (uint16_t)(accepts > UINT16_MAX ? UINT16_MAX : accepts);
    r->reject_count = (uint16_t)(rejects > UINT16_MAX ? UINT16_MAX : rejects);
    r->outcome = direction > 0 ? AA_PREDICT_ACCEPT : direction < 0 ? AA_PREDICT_REJECT : AA_UNKNOWN;
}
static void relation_update(rep_common *c, rep_relation *edges, size_t n,
                            const uint8_t *features, aa_label label) {
    size_t i;
    for (i = 0u; i < n; ++i) if (features[i]) {
        rep_relation *e = &edges[i];
        if (!e->active) {
            e->active = 1u; ++c->stats.active_rules;
        } else if (c->stats.reuse_events != UINT32_MAX) ++c->stats.reuse_events;
        evidence_add(&e->evidence, label);
        if (!e->evidence.active && evidence_total(&e->evidence) >= c->support) e->evidence.active = 1u;
        ++c->stats.refinements;
    }
}

/* Grammar tokens are bytes 0..255 followed by learned pair productions. */
static size_t grammar_parse(const grammar_model *m, const uint8_t *s, size_t n, uint16_t out[REP_MAX_LEN]) {
    size_t i, len = n;
    unsigned pass;
    for (i = 0u; i < n; ++i) out[i] = s[i];
    if (m->c.ablations & AA_REP_ABLATE_ABSTRACTION) return len;
    for (pass = 0u; pass < REP_COMPONENTS && len > 1u; ++pass) {
        int changed = 0;
        i = 0u;
        while (i + 1u < len) {
            int found = -1;
            unsigned k;
            for (k = 0u; k < m->c.stats.learned_symbols; ++k) {
                const rep_rule *r = &m->rule[k];
                if (r->active && r->left == out[i] && r->right == out[i + 1u]) { found = (int)k; break; }
            }
            if (found >= 0) {
                out[i] = (uint16_t)(256u + (unsigned)found);
                memmove(&out[i + 1u], &out[i + 2u], (len - i - 2u) * sizeof(out[0]));
                --len; changed = 1;
            } else ++i;
        }
        if (!changed) break;
    }
    return len;
}
static void grammar_extract(grammar_model *m, const uint8_t *s, size_t n,
                            uint8_t *features, int train, aa_label label) {
    uint16_t tokens[REP_MAX_LEN];
    size_t len = grammar_parse(m, s, n, tokens), i;
    uint8_t present[REP_COMPONENTS] = {0u}, first[REP_COMPONENTS];
    memset(first, UINT8_MAX, sizeof(first)); memset(features, 0, REP_RELATIONS);
    for (i = 0u; i < len; ++i) if (tokens[i] >= 256u) {
        unsigned id = tokens[i] - 256u;
        if (id < REP_COMPONENTS) { present[id] = 1u; if (first[id] == UINT8_MAX) first[id] = (uint8_t)i; }
    }
    for (i = 0u; i < REP_COMPONENTS; ++i) if (present[i]) {
        unsigned j;
        for (j = 0u; j < REP_COMPONENTS; ++j) if (i != j && present[j] && first[i] < first[j]) {
            int slot = relation_slot(&m->c, m->relation, (unsigned)i, j, train);
            if (slot >= 0) features[slot] = 1u;
        }
    }
    if (train) {
        for (i = 0u; i + 1u < len; ++i) {
            unsigned k;
            for (k = 0u; k < m->c.stats.learned_symbols; ++k) if (m->rule[k].left == tokens[i] && m->rule[k].right == tokens[i + 1u]) break;
            if (k == m->c.stats.learned_symbols) {
                unsigned id = m->c.stats.learned_symbols;
                if (id >= m->c.capacity) {
                    uint16_t weakest = UINT16_MAX;
                    id = REP_COMPONENTS;
                    for (unsigned candidate = 0u; candidate < m->c.stats.learned_symbols; ++candidate)
                        if (!m->rule[candidate].active && m->rule[candidate].support < weakest) { weakest = m->rule[candidate].support; id = candidate; }
                    if (id == REP_COMPONENTS) { m->c.incomplete = 1u; m->c.stats.incomplete = 1u; return; }
                    if (m->c.stats.removals != UINT32_MAX) ++m->c.stats.removals;
                } else ++m->c.stats.learned_symbols;
                m->rule[id].left = tokens[i]; m->rule[id].right = tokens[i + 1u];
                m->rule[id].support = 1u; m->rule[id].active = 0u;
                if (m->c.stats.learned_rules != UINT32_MAX) ++m->c.stats.learned_rules;
            } else if (k < REP_COMPONENTS && m->rule[k].support < UINT16_MAX) ++m->rule[k].support;
            else if (k == m->c.stats.learned_symbols) { m->c.incomplete = 1u; m->c.stats.incomplete = 1u; return; }
        }
        /* Activate stable productions after recurring evidence; future parses reuse them. */
        for (i = 0u; i < m->c.stats.learned_rules && i < REP_COMPONENTS; ++i) {
            rep_rule *r = &m->rule[i];
            if (!r->active && r->support >= m->c.support) { r->active = 1u; ++m->c.stats.active_rules; ++m->c.stats.reuse_events; }
        }
        relation_update(&m->c, m->relation, REP_RELATIONS, features, label);
    }
}

static size_t phrase_parse(const phrase_model *m, const uint8_t *s, size_t n, uint16_t out[REP_MAX_LEN]) {
    size_t pos = 0u, count = 0u;
    while (pos < n && count < REP_MAX_LEN) {
        unsigned best = UINT_MAX, best_len = 0u, k;
        if (m->c.ablations & AA_REP_ABLATE_COMPONENT_REUSE) { out[count++] = s[pos++]; continue; }
        for (k = 0u; k < m->c.stats.learned_symbols && k < REP_COMPONENTS; ++k) {
            unsigned l = m->phrase_len[k];
            if (l > best_len && l <= n - pos && memcmp(m->phrase[k], s + pos, l) == 0) { best = k; best_len = l; }
        }
        if (best != UINT_MAX) { out[count++] = (uint16_t)(256u + best); pos += best_len; }
        else { out[count++] = s[pos++]; }
    }
    return count;
}
static void phrase_extract(phrase_model *m, const uint8_t *s, size_t n,
                           uint8_t *features, int train, aa_label label) {
    uint16_t tokens[REP_MAX_LEN]; uint8_t present[REP_COMPONENTS] = {0u}, first[REP_COMPONENTS];
    size_t len = phrase_parse(m, s, n, tokens), i;
    memset(first, UINT8_MAX, sizeof(first)); memset(features, 0, REP_RELATIONS);
    for (i = 0u; i < len; ++i) if (tokens[i] >= 256u && tokens[i] - 256u < REP_COMPONENTS && m->phrase_support[tokens[i] - 256u] >= m->c.support) {
        unsigned id = tokens[i] - 256u; present[id] = 1u; if (first[id] == UINT8_MAX) first[id] = (uint8_t)i;
    }
    for (i = 0u; i < REP_COMPONENTS; ++i) if (present[i]) for (unsigned j = 0u; j < REP_COMPONENTS; ++j)
        if (i != j && present[j] && first[i] < first[j]) { int slot = relation_slot(&m->c, m->relation, (unsigned)i, j, train); if (slot >= 0) features[slot] = 1u; }
    if (train) {
        /* LZ-style longest-known-phrase extension. Creation is deterministic in input order. */
        size_t pos = 0u;
        while (pos < n && m->c.stats.learned_symbols < m->c.capacity) {
            unsigned best = UINT_MAX, best_len = 0u, k;
            for (k = 0u; k < m->c.stats.learned_symbols; ++k) {
                unsigned l = m->phrase_len[k];
                if (l > best_len && l <= n - pos && memcmp(m->phrase[k], s + pos, l) == 0) { best = k; best_len = l; }
            }
            if (best != UINT_MAX && m->phrase_support[best] < UINT16_MAX) ++m->phrase_support[best];
            if (best_len < REP_MAX_LEN && pos + best_len < n) {
                unsigned id = m->c.stats.learned_symbols++;
                if (id >= m->c.capacity) { --m->c.stats.learned_symbols; pos += best_len ? best_len : 1u; continue; }
                if (best_len) memcpy(m->phrase[id], m->phrase[best], best_len);
                m->phrase[id][best_len] = s[pos + best_len]; m->phrase_len[id] = (uint8_t)(best_len + 1u);
                m->phrase_support[id] = 1u; ++m->c.stats.learned_rules; ++m->c.stats.active_rules;
                if (best_len) ++m->c.stats.reuse_events;
                pos += best_len + 1u;
            } else pos += best_len ? best_len : 1u;
        }
        /* Evidence over directed order of discovered phrase symbols. */
        len = phrase_parse(m, s, n, tokens);
        memset(present, 0, sizeof(present)); memset(first, UINT8_MAX, sizeof(first));
        for (i = 0u; i < len; ++i) if (tokens[i] >= 256u && tokens[i] - 256u < REP_COMPONENTS && m->phrase_support[tokens[i] - 256u] >= m->c.support) {
            unsigned id = tokens[i] - 256u; present[id] = 1u; if (first[id] == UINT8_MAX) first[id] = (uint8_t)i;
        }
        memset(features, 0, REP_RELATIONS);
        for (i = 0u; i < REP_COMPONENTS; ++i) if (present[i]) for (unsigned j = 0u; j < REP_COMPONENTS; ++j)
            if (i != j && present[j] && first[i] < first[j]) { int slot = relation_slot(&m->c, m->relation, (unsigned)i, j, 1); if (slot >= 0) features[slot] = 1u; }
        relation_update(&m->c, m->relation, REP_RELATIONS, features, label);
    }
}

static int dfa_edge_find(const predictive_model *m, unsigned node, uint8_t symbol) {
    uint16_t e = m->node[node].first_edge;
    while (e != UINT16_MAX) { if (m->edge[e].symbol == symbol) return (int)e; e = m->edge[e].next; }
    return -1;
}
static aa_outcome dfa_output(const rep_common *c, const dfa_node *n) {
    rep_evidence e; e.accept = n->accept; e.reject = n->reject; e.active = n->terminal; e.reserved = 0u;
    return evidence_prediction(c, &e);
}
static int dfa_equivalent(const predictive_model *m, unsigned a, unsigned b) {
    uint16_t e;
    if (m->node[a].accept != m->node[b].accept || m->node[a].reject != m->node[b].reject || m->node[a].terminal != m->node[b].terminal) return 0;
    for (e = m->node[a].first_edge; e != UINT16_MAX; e = m->edge[e].next) {
        int f = dfa_edge_find(m, b, m->edge[e].symbol);
        if (f < 0 || m->part[m->edge[e].child] != m->part[m->edge[f].child]) return 0;
    }
    for (e = m->node[b].first_edge; e != UINT16_MAX; e = m->edge[e].next) if (dfa_edge_find(m, a, m->edge[e].symbol) < 0) return 0;
    return 1;
}
static void dfa_minimize(predictive_model *m) {
    unsigned depth, i, j, classes = 0u, prev;
    if (m->c.ablations & AA_REP_ABLATE_STATE_REFINEMENT) {
        for (i = 0u; i < m->node_count; ++i) { m->part[i] = (uint8_t)i; m->representative[i] = (uint8_t)i; }
        prev = m->c.stats.active_states; m->c.stats.raw_states = m->node_count; m->c.stats.active_states = m->node_count;
        if (prev > m->node_count) m->c.stats.state_merges += prev - m->node_count;
        else if (m->node_count > prev) m->c.stats.state_splits += m->node_count - prev;
        return;
    }
    memset(m->part, 0, sizeof(m->part));
    for (depth = REP_MAX_LEN + 1u; depth-- > 0u;) {
        for (i = m->depth_head[depth]; i != UINT16_MAX; i = m->node[i].depth_next) {
            int found = -1;
            for (j = m->depth_head[depth]; j != i; j = m->node[j].depth_next) if (dfa_equivalent(m, i, j)) { found = (int)m->part[j]; break; }
            if (found >= 0) m->part[i] = (uint8_t)found;
            else m->part[i] = (uint8_t)classes++;
        }
    }
    memset(m->representative, 0, sizeof(m->representative));
    for (i = 0u; i < m->node_count; ++i) m->representative[m->part[i]] = (uint8_t)i;
    prev = m->c.stats.active_states;
    m->c.stats.raw_states = m->node_count; m->c.stats.active_states = classes;
    if (prev > classes) m->c.stats.state_merges += prev - classes;
    else if (classes > prev) m->c.stats.state_splits += classes - prev;
}

aa_status aa_rep_train(aa_rep_context *ctx, const uint8_t *symbols, size_t length, aa_label label) {
    rep_common *c;
    size_t i;
    if (!rep_valid(ctx)) return AA_INVALID_CONTEXT;
    c = rep_common_mut(ctx);
    if ((!symbols && length) || length > REP_MAX_LEN || (label != AA_ACCEPT && label != AA_REJECT)) return AA_INVALID_ARGUMENT;
    if (c->incomplete) return AA_CAPACITY;
    if (c->kind == AA_REP_GRAMMAR) {
        uint8_t features[REP_RELATIONS]; grammar_extract((grammar_model *)c, symbols, length, features, 1, label);
    } else if (c->kind == AA_REP_PHRASES) {
        uint8_t features[REP_RELATIONS]; phrase_extract((phrase_model *)c, symbols, length, features, 1, label);
    } else {
        predictive_model *m = (predictive_model *)c; unsigned node = 0u, missing = 0u;
        for (i = 0u; i < length; ++i) { int e = dfa_edge_find(m, node, symbols[i]); if (e < 0) { missing = (unsigned)(length - i); break; } else node = m->edge[e].child; }
        if (m->node_count + missing > c->capacity || m->edge_count + missing > REP_DFA_EDGES) {
            c->incomplete = 1u; c->stats.incomplete = 1u; return AA_CAPACITY;
        }
        node = 0u;
        for (i = 0u; i < length; ++i) {
            int e = dfa_edge_find(m, node, symbols[i]);
            if (e < 0) {
                unsigned child = m->node_count++, edge = m->edge_count++;
                unsigned depth = (unsigned)i + 1u;
                m->node[child].depth = (uint8_t)depth; m->node[child].first_edge = UINT16_MAX;
                m->node[child].depth_next = m->depth_head[depth]; m->depth_head[depth] = (uint16_t)child;
                m->edge[edge].parent = (uint16_t)node; m->edge[edge].child = (uint8_t)child; m->edge[edge].symbol = symbols[i];
                m->edge[edge].next = m->node[node].first_edge; m->node[node].first_edge = (uint16_t)edge;
                node = child;
            } else node = m->edge[e].child;
        }
        if (label == AA_ACCEPT) { if (m->node[node].accept != UINT16_MAX) ++m->node[node].accept; }
        else if (m->node[node].reject != UINT16_MAX) ++m->node[node].reject;
        m->node[node].terminal = 1u;
        if (c->stats.learned_symbols != UINT32_MAX) ++c->stats.learned_symbols;
        dfa_minimize(m);
    }
    return c->incomplete ? AA_CAPACITY : AA_OK;
}

aa_status aa_rep_classify(const aa_rep_context *ctx, const uint8_t *symbols, size_t length, aa_result *result) {
    const rep_common *c;
    if (!rep_valid(ctx)) return AA_INVALID_CONTEXT;
    c = rep_common_const(ctx);
    if (!result || (!symbols && length) || length > REP_MAX_LEN) return AA_INVALID_ARGUMENT;
    result->outcome = AA_UNKNOWN; result->accept_count = 0u; result->reject_count = 0u;
    if (c->incomplete) return AA_OK;
    if (c->kind == AA_REP_GRAMMAR) {
        uint8_t features[REP_RELATIONS]; grammar_model *m = (grammar_model *)c;
        grammar_extract(m, symbols, length, features, 0, AA_ACCEPT); result_vote(c, m->relation, REP_RELATIONS, features, result);
    } else if (c->kind == AA_REP_PHRASES) {
        uint8_t features[REP_RELATIONS]; phrase_model *m = (phrase_model *)c;
        phrase_extract(m, symbols, length, features, 0, AA_ACCEPT); result_vote(c, m->relation, REP_RELATIONS, features, result);
    } else {
        const predictive_model *m = (const predictive_model *)c; unsigned state = m->part[0]; size_t i;
        for (i = 0u; i < length; ++i) {
            unsigned rep = m->representative[state]; int e = dfa_edge_find(m, rep, symbols[i]);
            if (e < 0) return AA_OK;
            state = m->part[m->edge[e].child];
        }
        state = m->representative[state];
        result->outcome = dfa_output(c, &m->node[state]); result->accept_count = m->node[state].accept; result->reject_count = m->node[state].reject;
    }
    return AA_OK;
}
aa_status aa_rep_signature(const aa_rep_context *ctx, const uint8_t *symbols, size_t length, uint64_t *signature) {
    const rep_common *c;
    uint64_t h = UINT64_C(1469598103934665603);
    size_t i;
    if (!rep_valid(ctx)) return AA_INVALID_CONTEXT;
    c = rep_common_const(ctx);
    if (!signature || (!symbols && length) || length > REP_MAX_LEN) return AA_INVALID_ARGUMENT;
    if (c->kind == AA_REP_GRAMMAR) {
        uint8_t f[REP_RELATIONS]; grammar_extract((grammar_model *)c, symbols, length, f, 0, AA_ACCEPT);
        for (i = 0u; i < REP_RELATIONS; ++i) { h ^= f[i]; h *= UINT64_C(1099511628211); }
    } else if (c->kind == AA_REP_PHRASES) {
        uint8_t f[REP_RELATIONS]; phrase_extract((phrase_model *)c, symbols, length, f, 0, AA_ACCEPT);
        for (i = 0u; i < REP_RELATIONS; ++i) { h ^= f[i]; h *= UINT64_C(1099511628211); }
    } else {
        const predictive_model *m = (const predictive_model *)c; unsigned state = m->part[0];
        for (i = 0u; i < length; ++i) {
            unsigned rep = m->representative[state]; int e = dfa_edge_find(m, rep, symbols[i]);
            if (e < 0) { state = UINT_MAX; break; }
            state = m->part[m->edge[e].child];
        }
        h ^= state; h *= UINT64_C(1099511628211);
        if (state != UINT_MAX) {
            unsigned rep = m->representative[state];
            h ^= m->node[rep].accept; h *= UINT64_C(1099511628211);
            h ^= m->node[rep].reject; h *= UINT64_C(1099511628211);
        }
    }
    *signature = h;
    return AA_OK;
}
aa_status aa_rep_stats(const aa_rep_context *ctx, aa_rep_stats_data *stats) {
    if (!rep_valid(ctx)) return AA_INVALID_CONTEXT;
    if (!stats) return AA_INVALID_ARGUMENT;
    *stats = rep_common_const(ctx)->stats; return AA_OK;
}
aa_status aa_rep_reset(aa_rep_context *ctx) {
    rep_common *c; size_t n; uint32_t k, capacity, support, ablations; uint8_t purity;
    if (!rep_valid(ctx)) return AA_INVALID_CONTEXT;
    c = rep_common_mut(ctx); k = c->kind; capacity = c->capacity; support = c->support; purity = c->purity; ablations = c->ablations; n = model_size((aa_rep_kind)k);
    memset(c, 0, n); c->magic = REP_MAGIC; c->kind = k; c->capacity = capacity; c->support = support; c->purity = purity; c->ablations = ablations;
    if (k == AA_REP_PREDICTIVE_DFA) {
        predictive_model *d = (predictive_model *)c; unsigned i;
        d->node_count = 1u; d->node[0].first_edge = UINT16_MAX; d->node[0].depth_next = UINT16_MAX;
        for (i = 0u; i <= REP_MAX_LEN; ++i) d->depth_head[i] = UINT16_MAX;
        d->depth_head[0] = 0u;
    }
    return AA_OK;
}
aa_status aa_rep_set_ablation(aa_rep_context *ctx, uint32_t ablations) {
    rep_common *c;
    if (!rep_valid(ctx)) return AA_INVALID_CONTEXT;
    if (ablations & ~(uint32_t)(AA_REP_ABLATE_ABSTRACTION | AA_REP_ABLATE_COMPONENT_REUSE | AA_REP_ABLATE_STATE_REFINEMENT)) return AA_INVALID_ARGUMENT;
    c = rep_common_mut(ctx); c->ablations = ablations;
    if (c->kind == AA_REP_PREDICTIVE_DFA && ((predictive_model *)c)->node_count > 1u) dfa_minimize((predictive_model *)c);
    return AA_OK;
}
