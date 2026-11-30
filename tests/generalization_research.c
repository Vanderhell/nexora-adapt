#define _POSIX_C_SOURCE 200809L
#include "adaptive_automata.h"
#include "aa_generalization.h"
#include "aa_union_merge.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#define SEEDS 10u
#define MAX_SAMPLES 128u
#define MAX_LENGTH 7u
#define MAX_MODEL_BYTES (256u * 1024u)

typedef struct { uint8_t bytes[MAX_LENGTH]; aa_label label; uint8_t expected_unknown; } sample;
typedef struct { uint8_t bytes[MAX_LENGTH]; uint8_t length; uint16_t accept, reject; } exact_entry;
typedef struct { uint32_t correct, classified, classified_definite, unknown, false_accept, false_reject, unknown_correct, ambiguous_total, ambiguous_false; } score;
typedef enum { T_PREFIX, T_SUFFIX, T_PREFIX2, T_PARITY, T_NOISE, T_REVERSAL, T_RANDOM, T_ADVERSARIAL, T_AMBIGUOUS, T_COUNT } task_id;
typedef enum { M_TRIE, M_EXACT, M_SUFFIX, M_PREFIX, M_CONTEXT, M_CONFIDENCE, M_BIDIRECTIONAL, M_BIDIRECTIONAL_BYTE, M_UNION, M_MINIMIZED, M_MERGE, M_MERGE_CONFIDENCE, M_COUNT } model_id;

typedef struct {
    model_id kind;
    aa_context trie;
    aa_union_context union_model;
    aa_gen_context gen;
    void *arena;
    size_t budget;
    size_t required_bytes;
    uint32_t capacity;
    uint32_t used;
    exact_entry *exact;
    size_t exact_slots;
    uint64_t train_ns, classify_ns;
    uint64_t train_count, classify_count;
    uint32_t live, stored;
    uint32_t capacity_failures;
} model;

static const uint32_t seeds[SEEDS] = {1u,7u,19u,42u,73u,101u,313u,997u,2027u,65537u};
static const uint32_t trie_caps[] = {8u,32u,128u,512u,2048u};
static const char *task_names[T_COUNT] = {"prefix_rule","suffix_rule","shared_prefix_rule","parity_rule","noisy_labels_and_inputs","concept_reversal","random_control","adversarial_suffix_collision","ambiguous_should_unknown"};
static const char *model_names[M_COUNT] = {"trie","exact_lookup","suffix2","prefix2","context_bigram","confidence_prefix","confident_prefix_suffix","confident_prefix_suffix_byte","union_merge","strict_minimized","compatible_dfa_merge","merge_confidence"};
static uint64_t timer_overhead_ns;

static uint64_t now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER q, f;
    QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    return ((uint64_t)q.QuadPart / (uint64_t)f.QuadPart) * UINT64_C(1000000000) +
           ((uint64_t)q.QuadPart % (uint64_t)f.QuadPart) * UINT64_C(1000000000) / (uint64_t)f.QuadPart;
#else
    struct timespec t; (void)clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
#endif
}

static int cmp_u64(const void *a, const void *b);
static void calibrate_timer(void) {
    uint64_t samples[10001]; unsigned i;
    static volatile uint64_t timer_sink;
    for (i = 0u; i < 10001u; ++i) {
        unsigned j; uint64_t start = now_ns();
        for (j = 0u; j < 32u; ++j) timer_sink ^= now_ns();
        samples[i] = (now_ns() - start) / 32u;
    }
    qsort(samples, 10001u, sizeof(samples[0]), cmp_u64);
    timer_overhead_ns = 2u * samples[5000u];
}

static uint32_t random_next(uint32_t *state) {
    uint32_t x = *state; x ^= x << 13; x ^= x >> 17; x ^= x << 5; *state = x; return x;
}

static aa_label ordinary_truth(task_id task, const uint8_t *x) {
    unsigned parity = 0u, i;
    for (i = 0u; i < MAX_LENGTH; ++i) parity ^= x[i];
    switch (task) {
    case T_PREFIX: case T_NOISE: case T_REVERSAL: case T_ADVERSARIAL: return x[0] == 0u ? AA_ACCEPT : AA_REJECT;
    case T_SUFFIX: return x[MAX_LENGTH-1u] == 0u ? AA_ACCEPT : AA_REJECT;
    case T_PREFIX2: return x[0] == 0u && x[1] == 1u ? AA_ACCEPT : AA_REJECT;
    case T_PARITY: return (parity & 1u) == 0u ? AA_ACCEPT : AA_REJECT;
    default: return AA_REJECT;
    }
}

static void append(sample *set, unsigned *count, const uint8_t *x, aa_label label, int expected_unknown) {
    memcpy(set[*count].bytes, x, MAX_LENGTH); set[*count].label = label;
    set[*count].expected_unknown = (uint8_t)(expected_unknown != 0); ++*count;
}

static void make_datasets(task_id task, uint32_t seed, sample *train, unsigned *train_count, sample *test, unsigned *test_count) {
    uint32_t rng = seed; uint8_t words[128][MAX_LENGTH]; unsigned i, j;
    *train_count = *test_count = 0u;
    for (i = 0; i < 128u; ++i) for (j = 0; j < MAX_LENGTH; ++j) words[i][j] = (uint8_t)((i >> (MAX_LENGTH - j - 1u)) & 1u);
    if (task == T_ADVERSARIAL) {
        for (i = 0; i < 128u; ++i) {
            if (words[i][0] == words[i][MAX_LENGTH-1u]) append(train, train_count, words[i], ordinary_truth(task, words[i]), 0);
            else append(test, test_count, words[i], ordinary_truth(task, words[i]), 0);
        }
    } else if (task == T_AMBIGUOUS) {
        uint8_t group0[64][MAX_LENGTH], group1[64][MAX_LENGTH]; unsigned n0 = 0u, n1 = 0u;
        for (i = 0; i < 128u; ++i) {
            if (words[i][0] == 0u) memcpy(group0[n0++], words[i], MAX_LENGTH);
            else memcpy(group1[n1++], words[i], MAX_LENGTH);
        }
        for (i = 63u; i > 0u; --i) { j = random_next(&rng) % (i + 1u); { uint8_t tmp[MAX_LENGTH]; memcpy(tmp, group0[i], MAX_LENGTH); memcpy(group0[i], group0[j], MAX_LENGTH); memcpy(group0[j], tmp, MAX_LENGTH); } }
        for (i = 63u; i > 0u; --i) { j = random_next(&rng) % (i + 1u); { uint8_t tmp[MAX_LENGTH]; memcpy(tmp, group1[i], MAX_LENGTH); memcpy(group1[i], group1[j], MAX_LENGTH); memcpy(group1[j], tmp, MAX_LENGTH); } }
        for (i = 0; i < 32u; ++i) append(train, train_count, group0[i], group0[i][2] ? AA_REJECT : AA_ACCEPT, 0);
        for (i = 0; i < 32u; ++i) append(train, train_count, group1[i], AA_ACCEPT, 0);
        for (i = 32u; i < 64u; ++i) append(test, test_count, group0[i], group0[i][2] ? AA_REJECT : AA_ACCEPT, 1);
        for (i = 32u; i < 64u; ++i) append(test, test_count, group1[i], AA_ACCEPT, 0);
    } else {
        uint8_t order[128];
        for (i = 0; i < 128u; ++i) order[i] = (uint8_t)i;
        for (i = 127u; i > 0u; --i) { j = random_next(&rng) % (i + 1u); { uint8_t tmp = order[i]; order[i] = order[j]; order[j] = tmp; } }
        for (i = 0; i < 128u; ++i) {
            uint8_t *x = words[order[i]]; aa_label label;
            if (task == T_RANDOM) label = (random_next(&rng) & 1u) ? AA_ACCEPT : AA_REJECT;
            else label = ordinary_truth(task, x);
            if (task == T_NOISE && random_next(&rng) % 10u == 0u) label = label == AA_ACCEPT ? AA_REJECT : AA_ACCEPT;
            if (i < 64u) {
                append(train, train_count, x, label, 0);
            } else {
                uint8_t noisy[MAX_LENGTH]; memcpy(noisy, x, MAX_LENGTH);
                if (task == T_NOISE) {
                    unsigned start=(unsigned)(random_next(&rng)%(MAX_LENGTH-1u)), attempt; int found=0;
                    for(attempt=0;attempt<MAX_LENGTH-1u;++attempt){unsigned pos=1u+(start+attempt)%(MAX_LENGTH-1u), k;int collision=0;memcpy(noisy,x,MAX_LENGTH);noisy[pos]^=1u;for(k=0;k<*train_count;++k)if(memcmp(noisy,train[k].bytes,MAX_LENGTH)==0){collision=1;break;}if(!collision){found=1;break;}}
                    if(!found)continue;
                }
                if (task == T_RANDOM) append(test, test_count, noisy, (random_next(&rng) & 1u) ? AA_ACCEPT : AA_REJECT, 0);
                else if (task == T_REVERSAL) append(test, test_count, noisy, label == AA_ACCEPT ? AA_REJECT : AA_ACCEPT, 0);
                else append(test, test_count, noisy, ordinary_truth(task, x), 0);
            }
        }
    }
    assert(*train_count <= MAX_SAMPLES && *test_count <= MAX_SAMPLES);
}

static void overlap_counts(const sample *train, unsigned tn, const sample *test, unsigned vn, unsigned *exact, unsigned *shared_prefix) {
    unsigned i,j; *exact=0u; *shared_prefix=0u;
    for(i=0u;i<vn;++i){int found_exact=0,found_prefix=0;for(j=0u;j<tn;++j){if(memcmp(train[j].bytes,test[i].bytes,MAX_LENGTH)==0)found_exact=1;if(train[j].bytes[0]==test[i].bytes[0])found_prefix=1;}if(found_exact)++*exact;else if(found_prefix)++*shared_prefix;}
}

static void observe(score *s, aa_outcome actual, aa_label expected, int expected_unknown) {
    if (expected_unknown) ++s->ambiguous_total;
    if (actual == AA_UNKNOWN) {
        ++s->unknown;
        if (expected_unknown) { ++s->correct; ++s->unknown_correct; }
        return;
    }
    ++s->classified;
    if (expected_unknown) {
        ++s->ambiguous_false;
        if (actual == AA_PREDICT_ACCEPT) ++s->false_accept; else ++s->false_reject;
    } else {
        ++s->classified_definite;
        if (actual == (expected == AA_ACCEPT ? AA_PREDICT_ACCEPT : AA_PREDICT_REJECT)) ++s->correct;
        else if (actual == AA_PREDICT_ACCEPT) ++s->false_accept; else ++s->false_reject;
    }
}

static aa_outcome lookup_exact(const model *m, const uint8_t *x) {
    size_t i;
    for (i = 0; i < m->used; ++i) if (m->exact[i].length == MAX_LENGTH && memcmp(m->exact[i].bytes, x, MAX_LENGTH) == 0) {
        return m->exact[i].accept > m->exact[i].reject ? AA_PREDICT_ACCEPT : m->exact[i].reject > m->exact[i].accept ? AA_PREDICT_REJECT : AA_UNKNOWN;
    }
    return AA_UNKNOWN;
}

static uint32_t max_gen_capacity(aa_gen_kind kind, size_t budget) {
    uint32_t n, best = 0u;
    for (n = 2u; n <= MAX_MODEL_BYTES; ++n) { size_t bytes, alignment; if (aa_gen_memory_requirements(kind, n, &bytes, &alignment) != AA_OK || bytes > budget) break; best = n; }
    return best;
}
static uint32_t max_union_capacity(size_t budget) {
    uint32_t n, best = 0u;
    for (n = 2u; n <= MAX_MODEL_BYTES; ++n) { aa_config c = {n, MAX_LENGTH, 1u, 0u, 1u}; size_t bytes, alignment; if (aa_union_memory_requirements(&c, &bytes, &alignment) != AA_OK || bytes > budget) break; best = n; }
    return best;
}

static int model_init(model *m, model_id kind, size_t budget, uint32_t states) {
    aa_config cfg = {states, MAX_LENGTH, 1u, 0u, 1u}; size_t bytes, alignment;
    memset(m, 0, sizeof(*m)); m->kind = kind; m->budget = budget; m->arena = malloc(budget); if (!m->arena) return 0;
    if (kind == M_TRIE) { if (aa_memory_requirements(&cfg, &bytes, &alignment) != AA_OK || bytes > budget) return 0; m->capacity = states; m->required_bytes=bytes; return aa_init(&m->trie, m->arena, budget, &cfg) == AA_OK; }
    if (kind == M_EXACT) { m->exact_slots = budget / sizeof(exact_entry); if (!m->exact_slots) return 0; m->exact = (exact_entry *)m->arena; memset(m->exact, 0, m->exact_slots * sizeof(exact_entry)); m->capacity = (uint32_t)m->exact_slots; m->required_bytes=m->exact_slots*sizeof(exact_entry); return 1; }
    if (kind == M_UNION || kind == M_MINIMIZED) { m->capacity = max_union_capacity(budget); if (m->capacity < 2u) return 0; cfg.max_states = m->capacity; if (aa_union_memory_requirements(&cfg,&m->required_bytes,&alignment)!=AA_OK || m->required_bytes>budget || aa_union_init(&m->union_model, m->arena, budget, &cfg) != AA_OK) return 0; return 1; }
    {
        aa_gen_kind gkind = kind == M_SUFFIX ? AA_GEN_SUFFIX2 : kind == M_PREFIX ? AA_GEN_PREFIX2 : kind == M_CONTEXT ? AA_GEN_CONTEXT2 : kind == M_CONFIDENCE ? AA_GEN_CONFIDENT_PREFIX : kind == M_BIDIRECTIONAL ? AA_GEN_BIDIRECTIONAL_CONFIDENCE : kind == M_BIDIRECTIONAL_BYTE ? AA_GEN_BIDIRECTIONAL_BYTE_CONFIDENCE : kind == M_MERGE_CONFIDENCE ? AA_GEN_CONFIDENT_MERGE : AA_GEN_MERGE_DFA;
        m->capacity = max_gen_capacity(gkind, budget); if (m->capacity < 2u) return 0;
        if (aa_gen_memory_requirements(gkind,m->capacity,&m->required_bytes,&alignment)!=AA_OK || m->required_bytes>budget) return 0;
        return aa_gen_init(&m->gen, m->arena, budget, gkind, m->capacity, MAX_LENGTH) == AA_OK;
    }
}

static aa_status model_train(model *m, const sample *s) {
    uint64_t begin = now_ns(); aa_status status = AA_OK;
    if (m->kind == M_TRIE) status = aa_train(&m->trie, s->bytes, MAX_LENGTH, s->label);
    else if (m->kind == M_UNION || m->kind == M_MINIMIZED) status = aa_union_train(&m->union_model, s->bytes, MAX_LENGTH, s->label);
    else if (m->kind == M_EXACT) {
        size_t i; for (i = 0; i < m->used; ++i) if (memcmp(m->exact[i].bytes, s->bytes, MAX_LENGTH) == 0) break;
        if (i == m->used) { if (m->used == m->exact_slots) status = AA_CAPACITY; else { m->exact[i].length = MAX_LENGTH; memcpy(m->exact[i].bytes, s->bytes, MAX_LENGTH); ++m->used; } }
        if (status == AA_OK) { uint16_t *counter = s->label == AA_ACCEPT ? &m->exact[i].accept : &m->exact[i].reject; if (*counter != UINT16_MAX) ++*counter; }
    } else status = aa_gen_train(&m->gen, s->bytes, MAX_LENGTH, s->label);
    { uint64_t elapsed=now_ns()-begin; m->train_ns += elapsed>timer_overhead_ns?elapsed-timer_overhead_ns:0u; }
    ++m->train_count;
    return status;
}

static aa_outcome model_classify(model *m, const sample *s) {
    uint64_t begin = now_ns(); aa_result r = {AA_UNKNOWN, 0u, 0u};
    if (m->kind == M_TRIE) assert(aa_classify(&m->trie, s->bytes, MAX_LENGTH, &r) == AA_OK);
    else if (m->kind == M_EXACT) r.outcome = lookup_exact(m, s->bytes);
    else if (m->kind == M_UNION) assert(aa_union_classify(&m->union_model, s->bytes, MAX_LENGTH, &r) == AA_OK);
    else if (m->kind == M_MINIMIZED) assert(aa_minimized_classify(&m->union_model, s->bytes, MAX_LENGTH, &r) == AA_OK);
    else assert(aa_gen_classify(&m->gen, s->bytes, MAX_LENGTH, &r) == AA_OK);
    { uint64_t elapsed=now_ns()-begin; m->classify_ns += elapsed>timer_overhead_ns?elapsed-timer_overhead_ns:0u; }
    ++m->classify_count;
    return r.outcome;
}

static void model_stats(model *m) {
    uint32_t x = 0u, y = 0u;
    if (m->kind == M_TRIE) { aa_stats_data stats; assert(aa_stats(&m->trie, &stats) == AA_OK); m->live = stats.live_states; m->stored = stats.live_transitions; }
    else if (m->kind == M_UNION) { assert(aa_union_effective_states(&m->union_model, &x) == AA_OK); m->live = x; m->stored = x; }
    else if (m->kind == M_MINIMIZED) { assert(aa_minimized_effective_states(&m->union_model, &x) == AA_OK); m->live = x; m->stored = x; }
    else if (m->kind == M_EXACT) { m->live = (uint32_t)m->used; m->stored = (uint32_t)m->used; }
    else { assert(aa_gen_stats(&m->gen, &x, &y) == AA_OK); m->live = x; m->stored = y; }
}

static void print_metrics(const score *s, unsigned count) {
    uint32_t denom = count ? count : 1u, definite = count - s->ambiguous_total;
    printf("n=%u correct=%u overall_pm=%u classified=%u classified_accuracy_pm=%u coverage_pm=%u unknown=%u unknown_pm=%u false_accept=%u false_reject=%u ambiguous_false=%u unknown_truth_correct=%u",
        count,s->correct,s->correct*1000u/denom,s->classified,s->classified_definite?(s->correct-s->unknown_correct)*1000u/s->classified_definite:0u,
        definite?s->classified_definite*1000u/definite:0u,s->unknown,s->unknown*1000u/denom,s->false_accept,s->false_reject,s->ambiguous_false,s->unknown_correct);
}

static int cmp_uint(const void *a, const void *b) { unsigned x=*(const unsigned*)a,y=*(const unsigned*)b; return (x>y)-(x<y); }
static int cmp_u64(const void *a, const void *b) { uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b; return (x>y)-(x<y); }

static void candidate_invariants(void) {
    aa_gen_context ctx; aa_result result; uint32_t states_before, stored_before, states_after, stored_after;
    size_t bytes, alignment; uint8_t word[MAX_LENGTH]; unsigned i, j; void *arena;
    assert(aa_gen_memory_requirements(AA_GEN_MERGE_DFA, 2u, &bytes, &alignment) == AA_OK);
    arena = malloc(bytes); assert(arena && (uintptr_t)arena % alignment == 0u);
    assert(aa_gen_init(&ctx, arena, bytes, AA_GEN_MERGE_DFA, 2u, MAX_LENGTH) == AA_OK);
    memset(word, 0, sizeof(word)); assert(aa_gen_train(&ctx, word, MAX_LENGTH, AA_ACCEPT) == AA_CAPACITY);
    assert(aa_gen_stats(&ctx, &states_before, &stored_before) == AA_OK && states_before == 1u && stored_before == 1u);
    free(arena);

    assert(aa_gen_memory_requirements(AA_GEN_MERGE_DFA, 256u, &bytes, &alignment) == AA_OK);
    arena = malloc(bytes); assert(arena && (uintptr_t)arena % alignment == 0u);
    assert(aa_gen_init(&ctx, arena, bytes, AA_GEN_MERGE_DFA, 256u, MAX_LENGTH) == AA_OK);
    for (i = 0u; i < 128u; ++i) {
        unsigned parity = 0u;
        for (j = 0u; j < MAX_LENGTH; ++j) { word[j] = (uint8_t)((i >> (MAX_LENGTH - j - 1u)) & 1u); parity ^= word[j]; }
        assert(aa_gen_train(&ctx, word, MAX_LENGTH, (parity & 1u) ? AA_REJECT : AA_ACCEPT) == AA_OK);
    }
    assert(aa_gen_stats(&ctx, &states_before, &stored_before) == AA_OK);
    memset(word, 0, sizeof(word));
    assert(aa_gen_train(&ctx, word, MAX_LENGTH, AA_REJECT) == AA_OK);
    assert(aa_gen_train(&ctx, word, MAX_LENGTH, AA_REJECT) == AA_OK);
    assert(aa_gen_classify(&ctx, word, MAX_LENGTH, &result) == AA_OK && result.outcome == AA_PREDICT_REJECT);
    word[3] = 1u;
    assert(aa_gen_classify(&ctx, word, MAX_LENGTH, &result) == AA_OK && result.outcome == AA_PREDICT_REJECT);
    assert(aa_gen_stats(&ctx, &states_after, &stored_after) == AA_OK && states_after > states_before);
    printf("invariant compatible_dfa_capacity_atomic=yes incremental_split_states=%u->%u exact_conflict_reclassified=yes\n", states_before, states_after);
    free(arena);
}

int main(void) {
    unsigned ti, ci, si, mi;
    calibrate_timer();
    printf("generalization_campaign seed_count=%u seeds=1,7,19,42,73,101,313,997,2027,65537 workload_count=%u max_seq=%u alphabet={0,1} corrected_timer_pair_overhead_ns=%" PRIu64 " metric=UNKNOWN-on-ambiguous-correct false_classification-penalized=yes\n", SEEDS, (unsigned)T_COUNT, MAX_LENGTH, timer_overhead_ns);
    candidate_invariants();
    for (ti = 0; ti < T_COUNT; ++ti) for (ci = 0; ci < sizeof(trie_caps)/sizeof(trie_caps[0]); ++ci) {
        unsigned overall[M_COUNT][SEEDS], conditional[M_COUNT][SEEDS], coverage[M_COUNT][SEEDS], unknown[M_COUNT][SEEDS], falsepos[M_COUNT][SEEDS], falseneg[M_COUNT][SEEDS];
        uint64_t train_latency[M_COUNT][SEEDS], query_latency[M_COUNT][SEEDS];
        uint32_t state_samples[M_COUNT][SEEDS], stored_samples[M_COUNT][SEEDS], capacity_samples[M_COUNT][SEEDS], failure_samples[M_COUNT][SEEDS];
        size_t required_samples[M_COUNT][SEEDS];
        memset(overall,0,sizeof(overall)); memset(conditional,0,sizeof(conditional)); memset(coverage,0,sizeof(coverage)); memset(unknown,0,sizeof(unknown)); memset(falsepos,0,sizeof(falsepos)); memset(falseneg,0,sizeof(falseneg)); memset(train_latency,0,sizeof(train_latency)); memset(query_latency,0,sizeof(query_latency)); memset(state_samples,0,sizeof(state_samples)); memset(stored_samples,0,sizeof(stored_samples)); memset(capacity_samples,0,sizeof(capacity_samples)); memset(failure_samples,0,sizeof(failure_samples)); memset(required_samples,0,sizeof(required_samples));
        for (si = 0; si < SEEDS; ++si) {
            sample train[MAX_SAMPLES], test[MAX_SAMPLES]; unsigned tn,vn,i,exact_overlap,prefix_overlap; uint32_t seed=seeds[si]; aa_config cfg={trie_caps[ci],MAX_LENGTH,1u,0u,1u}; size_t budget,align; model models[M_COUNT]; score scores[M_COUNT];
            make_datasets((task_id)ti,seed,train,&tn,test,&vn); assert(aa_memory_requirements(&cfg,&budget,&align)==AA_OK); assert(budget<=MAX_MODEL_BYTES);
            overlap_counts(train,tn,test,vn,&exact_overlap,&prefix_overlap); assert(exact_overlap==0u);
            for(mi=0;mi<M_COUNT;++mi){assert(model_init(&models[mi],(model_id)mi,budget,trie_caps[ci]));scores[mi]=(score){0};}
            for(i=0;i<tn;++i) {
                for(mi=0;mi<M_COUNT;++mi) { aa_status st=model_train(&models[mi],&train[i]); if(st==AA_CAPACITY) ++models[mi].capacity_failures; else assert(st==AA_OK); }
                if(ci==sizeof(trie_caps)/sizeof(trie_caps[0])-1u && (i+1u)==(tn/4u) ) {
                    for(mi=0;mi<M_COUNT;++mi) { score checkpoint={0}; unsigned q; model_stats(&models[mi]); for(q=0;q<vn;++q) observe(&checkpoint,model_classify(&models[mi],&test[q]),test[q].label,test[q].expected_unknown); printf("checkpoint task=%s seed=%u model=%s trained=%u/%u states=%u ",task_names[ti],seed,model_names[mi],i+1u,tn,models[mi].live); print_metrics(&checkpoint,vn); putchar('\n'); }
                }
                if(ci==sizeof(trie_caps)/sizeof(trie_caps[0])-1u && (i+1u)==(tn/2u) ) {
                    for(mi=0;mi<M_COUNT;++mi) { score checkpoint={0}; unsigned q; model_stats(&models[mi]); for(q=0;q<vn;++q) observe(&checkpoint,model_classify(&models[mi],&test[q]),test[q].label,test[q].expected_unknown); printf("checkpoint task=%s seed=%u model=%s trained=%u/%u states=%u ",task_names[ti],seed,model_names[mi],i+1u,tn,models[mi].live); print_metrics(&checkpoint,vn); putchar('\n'); }
                }
                if(ci==sizeof(trie_caps)/sizeof(trie_caps[0])-1u && (i+1u)==(3u*tn/4u) ) {
                    for(mi=0;mi<M_COUNT;++mi) { score checkpoint={0}; unsigned q; model_stats(&models[mi]); for(q=0;q<vn;++q) observe(&checkpoint,model_classify(&models[mi],&test[q]),test[q].label,test[q].expected_unknown); printf("checkpoint task=%s seed=%u model=%s trained=%u/%u states=%u ",task_names[ti],seed,model_names[mi],i+1u,tn,models[mi].live); print_metrics(&checkpoint,vn); putchar('\n'); }
                }
            }
            if(ti==T_REVERSAL) for(i=0;i<tn;++i) for(mi=0;mi<M_COUNT;++mi){sample flip=train[i];unsigned repeat;flip.label=flip.label==AA_ACCEPT?AA_REJECT:AA_ACCEPT;for(repeat=0;repeat<9u;++repeat){aa_status st=model_train(&models[mi],&flip);if(st==AA_CAPACITY)++models[mi].capacity_failures;else assert(st==AA_OK);}}
            for(i=0;i<vn;++i) for(mi=0;mi<M_COUNT;++mi) observe(&scores[mi],model_classify(&models[mi],&test[i]),test[i].label,test[i].expected_unknown);
            for(mi=0;mi<M_COUNT;++mi){
                model_stats(&models[mi]);
                overall[mi][si]=scores[mi].correct*1000u/vn;
                conditional[mi][si]=scores[mi].classified_definite?(scores[mi].correct-scores[mi].unknown_correct)*1000u/scores[mi].classified_definite:0u;
                {unsigned def=vn-scores[mi].ambiguous_total;coverage[mi][si]=def?scores[mi].classified_definite*1000u/def:0u;}
                unknown[mi][si]=scores[mi].unknown*1000u/vn;falsepos[mi][si]=scores[mi].false_accept*1000u/vn;falseneg[mi][si]=scores[mi].false_reject*1000u/vn;
                train_latency[mi][si]=models[mi].train_count?models[mi].train_ns/models[mi].train_count:0u;query_latency[mi][si]=models[mi].classify_count?models[mi].classify_ns/models[mi].classify_count:0u;
                state_samples[mi][si]=models[mi].live;stored_samples[mi][si]=models[mi].stored;capacity_samples[mi][si]=models[mi].capacity;failure_samples[mi][si]=models[mi].capacity_failures;required_samples[mi][si]=models[mi].required_bytes;
                printf("seed task=%s seed=%u train=%u test=%u exact_overlap=%u shared_prefix=%u budget=%zu model=%s candidate_capacity=%u arena_required=%zu states_or_features=%u stored=%u capacity_failures=%u train_ns_op_corrected=%" PRIu64 " classify_ns_op_corrected=%" PRIu64 " ",task_names[ti],seed,tn,vn,exact_overlap,prefix_overlap,budget,model_names[mi],models[mi].capacity,models[mi].required_bytes,models[mi].live,models[mi].stored,models[mi].capacity_failures,train_latency[mi][si],query_latency[mi][si]);
                print_metrics(&scores[mi],vn);putchar('\n');free(models[mi].arena);
            }
        }
        for(mi=0;mi<M_COUNT;++mi){
            unsigned *arrays[]={overall[mi],conditional[mi],coverage[mi],unknown[mi],falsepos[mi],falseneg[mi]}; unsigned k;
            for(k=0;k<6u;++k)qsort(arrays[k],SEEDS,sizeof(unsigned),cmp_uint);
            qsort(train_latency[mi],SEEDS,sizeof(uint64_t),cmp_u64);qsort(query_latency[mi],SEEDS,sizeof(uint64_t),cmp_u64);
            qsort(state_samples[mi],SEEDS,sizeof(uint32_t),cmp_uint);qsort(stored_samples[mi],SEEDS,sizeof(uint32_t),cmp_uint);qsort(capacity_samples[mi],SEEDS,sizeof(uint32_t),cmp_uint);qsort(failure_samples[mi],SEEDS,sizeof(uint32_t),cmp_uint);
            printf("aggregate task=%s budget_cap=%u model=%s overall_pm_med=%u min=%u max=%u iqr=%u classified_acc_pm_med=%u coverage_pm_med=%u unknown_pm_med=%u unknown_max=%u false_accept_pm_med=%u false_accept_max=%u false_reject_pm_med=%u false_reject_max=%u states_or_features_med=%u min=%u max=%u stored_med=%u state_capacity_med=%u required_bytes_med=%zu capacity_failures_max=%u train_ns_op_med=%" PRIu64 " train_ns_op_max=%" PRIu64 " classify_ns_op_med=%" PRIu64 " classify_ns_op_max=%" PRIu64 "\n",
                task_names[ti],trie_caps[ci],model_names[mi],(overall[mi][4]+overall[mi][5])/2u,overall[mi][0],overall[mi][9],overall[mi][7]-overall[mi][2],(conditional[mi][4]+conditional[mi][5])/2u,(coverage[mi][4]+coverage[mi][5])/2u,(unknown[mi][4]+unknown[mi][5])/2u,unknown[mi][9],(falsepos[mi][4]+falsepos[mi][5])/2u,falsepos[mi][9],(falseneg[mi][4]+falseneg[mi][5])/2u,falseneg[mi][9],(state_samples[mi][4]+state_samples[mi][5])/2u,state_samples[mi][0],state_samples[mi][9],(stored_samples[mi][4]+stored_samples[mi][5])/2u,(capacity_samples[mi][4]+capacity_samples[mi][5])/2u,required_samples[mi][5],failure_samples[mi][9],(train_latency[mi][4]+train_latency[mi][5])/2u,train_latency[mi][9],(query_latency[mi][4]+query_latency[mi][5])/2u,query_latency[mi][9]);
        }
    }
    return 0;
}
