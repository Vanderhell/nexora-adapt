#include "aa_relational.h"

#include <limits.h>
#include <string.h>

#define REL_MAGIC UINT32_C(0x52454c31)
#define REL_MAX_LENGTH 32u
#define REL_KEYS 432u
#define REL_MASK_WORDS 7u

/*
 * A generic feature is an ordered triple of positions. It retains all three
 * pairwise value comparisons (less/equal/greater) and logarithmic distances
 * between selected positions, but discards absolute position and symbol
 * identity. Each feature contributes at most one class observation per sample.
 * A small bitset deduplicates features without allocation. Arena entries use
 * deterministic open-address hashing. Training preflights all new keys before
 * changing counts. Expected lookup is O(1), worst case O(slots); extraction is
 * O(length^3), with length <=32. Classification abstains without eligible
 * evidence or when eligible features disagree.
 */
typedef struct { uint16_t accept, reject, key; uint8_t used, reserved; } rel_feature;
typedef struct {
    uint32_t magic, slots, used, calls;
    uint8_t max_length, purity;
    uint16_t min_support;
    rel_feature *table;
} rel_impl;
_Static_assert(sizeof(rel_impl) <= sizeof(aa_rel_context), "experimental context too small");

static rel_impl *M(aa_rel_context *c) { return (rel_impl *)(void *)c; }
static const rel_impl *CM(const aa_rel_context *c) { return (const rel_impl *)(const void *)c; }
static int valid(const aa_rel_context *c) { return c && CM(c)->magic == REL_MAGIC && CM(c)->table; }
static size_t up(size_t n, size_t a) { return (n + a - 1u) & ~(a - 1u); }

aa_status aa_rel_memory_requirements(uint32_t slots, size_t *bytes, size_t *alignment) {
    size_t base;
    if (!slots || !bytes || !alignment) return AA_INVALID_ARGUMENT;
    base = up(sizeof(rel_impl), _Alignof(rel_feature));
    if ((size_t)slots > (SIZE_MAX - base) / sizeof(rel_feature)) return AA_OVERFLOW;
    *bytes = base + (size_t)slots * sizeof(rel_feature);
    *alignment = _Alignof(rel_impl);
    return AA_OK;
}

aa_status aa_rel_init(aa_rel_context *ctx, void *arena, size_t arena_bytes,
                      uint32_t slots, uint8_t max_sequence_length,
                      uint16_t min_support, uint8_t purity_percent) {
    size_t need, align;
    uintptr_t addr;
    rel_impl tmp;
    if (!ctx || !arena) return AA_INVALID_ARGUMENT;
    if (max_sequence_length == 0u || max_sequence_length > REL_MAX_LENGTH || !min_support || purity_percent < 50u || purity_percent > 100u || (slots & (slots - 1u)) != 0u) return AA_INVALID_CONFIG;
    if (aa_rel_memory_requirements(slots, &need, &align) != AA_OK) return AA_INVALID_CONFIG;
    addr = (uintptr_t)arena;
    if (addr % align) return AA_ALIGNMENT;
    if (arena_bytes < need) return AA_ARENA_TOO_SMALL;
    memset(arena, 0, need); memset(ctx, 0, sizeof(*ctx));
    tmp.magic = REL_MAGIC; tmp.slots = slots; tmp.used = 0u; tmp.calls = 0u;
    tmp.max_length = max_sequence_length; tmp.purity = purity_percent; tmp.min_support = min_support;
    tmp.table = (rel_feature *)((unsigned char *)arena + up(sizeof(rel_impl), _Alignof(rel_feature)));
    memcpy(ctx, &tmp, sizeof(tmp));
    return AA_OK;
}

static unsigned gap_class(unsigned d) { return d == 1u ? 0u : d <= 3u ? 1u : d <= 7u ? 2u : 3u; }
static unsigned cmp_class(uint8_t a, uint8_t b) { return a < b ? 0u : a == b ? 1u : 2u; }
static void mark(uint64_t seen[REL_MASK_WORDS], unsigned key) { seen[key >> 6] |= UINT64_C(1) << (key & 63u); }
static int marked(const uint64_t seen[REL_MASK_WORDS], unsigned key) { return (int)((seen[key >> 6] >> (key & 63u)) & 1u); }
static uint16_t triple_key(uint8_t a, uint8_t b, uint8_t c, unsigned d1, unsigned d2) {
    unsigned order = cmp_class(a,b) * 9u + cmp_class(a,c) * 3u + cmp_class(b,c);
    return (uint16_t)(order * 16u + gap_class(d1) * 4u + gap_class(d2));
}
static void extract(const uint8_t *x, size_t n, uint64_t seen[REL_MASK_WORDS]) {
    size_t i,j,k;
    memset(seen,0,REL_MASK_WORDS*sizeof(*seen));
    for(i=0;i<n;++i) for(j=i+1u;j<n;++j) for(k=j+1u;k<n;++k)
        mark(seen,triple_key(x[i],x[j],x[k],(unsigned)(j-i),(unsigned)(k-j)));
}
static unsigned hash_key(unsigned key, unsigned mask) {
    uint32_t h=(uint32_t)key*UINT32_C(0x9e3779b1);
    h^=h>>16; return (unsigned)h&mask;
}
static rel_feature *lookup(rel_impl *m, unsigned key, int create) {
    unsigned start=hash_key(key,m->slots-1u), step;
    for(step=0;step<m->slots;++step) {
        rel_feature *f=&m->table[(start+step)&(m->slots-1u)];
        if(!f->used) { if(!create)return NULL; f->used=1u;f->key=(uint16_t)key;++m->used;return f; }
        if(f->key==key)return f;
    }
    return NULL;
}
static const rel_feature *lookup_const(const rel_impl *m, unsigned key) {
    unsigned start=hash_key(key,m->slots-1u),step;
    for(step=0;step<m->slots;++step) {
        const rel_feature *f=&m->table[(start+step)&(m->slots-1u)];
        if(!f->used)return NULL;
        if(f->key==key)return f;
    }
    return NULL;
}
aa_status aa_rel_train(aa_rel_context *ctx, const uint8_t *symbols, size_t length, aa_label label) {
    rel_impl *m; uint64_t seen[REL_MASK_WORDS]; unsigned key,missing=0u;
    if(!valid(ctx))return AA_INVALID_CONTEXT;
    m=M(ctx);
    if((!symbols&&length)||length>m->max_length||(label!=AA_ACCEPT&&label!=AA_REJECT))return AA_INVALID_ARGUMENT;
    extract(symbols,length,seen);
    for(key=0;key<REL_KEYS;++key) if(marked(seen,key)&&!lookup(m,key,0))++missing;
    if(missing>m->slots-m->used)return AA_CAPACITY;
    for(key=0;key<REL_KEYS;++key) if(marked(seen,key)) {
        rel_feature *f=lookup(m,key,1);
        if(!f)return AA_CAPACITY;
        if(label==AA_ACCEPT) {if(f->accept<UINT16_MAX)++f->accept;}
        else if(f->reject<UINT16_MAX)++f->reject;
    }
    if(m->calls<UINT32_MAX)++m->calls;
    return AA_OK;
}
aa_status aa_rel_classify(const aa_rel_context *ctx, const uint8_t *symbols, size_t length, aa_result *result) {
    const rel_impl *m; uint64_t seen[REL_MASK_WORDS]; unsigned key,nvotes=0u; int decision=0,conflict=0; uint32_t ac=0u,rc=0u;
    if(!valid(ctx))return AA_INVALID_CONTEXT;
    m=CM(ctx);
    if(!result||(!symbols&&length)||length>m->max_length)return AA_INVALID_ARGUMENT;
    extract(symbols,length,seen);
    for(key=0;key<REL_KEYS;++key)if(marked(seen,key)) {
        const rel_feature *f=lookup_const(m,key);
        if(f) {
            uint32_t total=(uint32_t)f->accept+f->reject,hi=f->accept>f->reject?f->accept:f->reject;
            if(total>=m->min_support&&hi*100u>=total*m->purity&&f->accept!=f->reject) {
                int vote=f->accept>f->reject?1:-1;
                ++nvotes; ac+=f->accept;rc+=f->reject;
                if(decision&&decision!=vote)conflict=1;else decision=vote;
            }
        }
    }
    if(!nvotes||conflict||ac==rc)decision=0;
    result->outcome=decision>0?AA_PREDICT_ACCEPT:decision<0?AA_PREDICT_REJECT:AA_UNKNOWN;
    result->accept_count=(uint16_t)(ac>UINT16_MAX?UINT16_MAX:ac);
    result->reject_count=(uint16_t)(rc>UINT16_MAX?UINT16_MAX:rc);
    return AA_OK;
}
aa_status aa_rel_stats(const aa_rel_context *ctx, uint32_t *features, uint32_t *training_calls) {
    if(!valid(ctx))return AA_INVALID_CONTEXT;
    if(!features||!training_calls)return AA_INVALID_ARGUMENT;
    *features=CM(ctx)->used;*training_calls=CM(ctx)->calls;return AA_OK;
}
