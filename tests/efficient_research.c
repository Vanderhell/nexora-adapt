#include "adaptive_automata.h"
#include "aa_generalization.h"
#include "aa_subsequence.h"
#include "aa_relational.h"
#include "aa_stream_relation.h"
#include "aa_union_merge.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SEEDS 10u
#define TRAIN_N 256u
#define TEST_N 384u
#define MAX_LEN 24u
#define BUDGET 10272u
#define MODELS 11u
typedef enum { W_REPEAT, W_MONOTONIC, W_ALTERNATING, W_LONG_DEPENDENCY, W_NOISY,
               W_REVERSAL, W_RANDOM, W_AMBIGUOUS, W_ADVERSARIAL, W_EVENT, W_COUNT } workload;
typedef struct { uint8_t x[MAX_LEN], n; aa_label label; uint8_t ambiguous; } sample;
typedef struct { uint32_t total, classified, correct, fa, fr, amb, amb_bad, amb_unknown; } score;
typedef struct { uint16_t accuracy, coverage, conditional; uint64_t train_ns, classify_ns; } seed_result;
/* Final held-out campaign seeds; prior development used a separate seed list. */
static const uint32_t seeds[SEEDS] = {UINT32_C(0x8b8b1357),UINT32_C(0x91e10da5),UINT32_C(0xa511e9b3),UINT32_C(0xb5297a4d),UINT32_C(0xc2b2ae35),UINT32_C(0xd3a2646c),UINT32_C(0xe1f0a3d7),UINT32_C(0x5bd1e995),UINT32_C(0x7f4a7c15),UINT32_C(0xf1357aea)};
static const char *workload_name[W_COUNT] = {"repeat_relation", "monotonic_order", "alternating", "parity_long_dependency",
    "noisy_repeat", "concept_reversal", "random_labels", "ambiguous", "adversarial_repeat_location", "event_recurrence"};
static const char *model_name[MODELS] = {"trie", "boundary", "subsequence", "relational_512", "stream_order1", "stream_order2", "stream_order4_16", "stream_order4_64", "stream_order4_121", "union_merge", "strict_minimized"};

static uint32_t rng_next(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static uint64_t tick_ns(void) { struct timespec t; (void)timespec_get(&t, TIME_UTC); return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec; }
static void make_sample(sample *s, workload w, unsigned phase, unsigned mode, unsigned i, uint32_t *rng, uint32_t *labels) {
    unsigned j, k, base = phase == 2u && mode == 0u ? 128u : 0u;
    int positive = (i & 1u) == 0u;
    s->n = (uint8_t)(phase == 2u ? 17u + rng_next(rng) % 8u : 12u + rng_next(rng) % 5u);
    for (j = 0u; j < s->n; ++j) {
        uint8_t v; int duplicate;
        do { duplicate = 0; v = (uint8_t)(base + rng_next(rng) % 64u);
            for (k = 0u; k < j; ++k) if (s->x[k] == v) { duplicate = 1; break; }
        } while (duplicate);
        s->x[j] = v;
    }
    if (w == W_REPEAT || w == W_EVENT || w == W_NOISY || w == W_REVERSAL || w == W_AMBIGUOUS || w == W_ADVERSARIAL) {
        if (w == W_AMBIGUOUS) { s->x[0] = s->x[s->n - 1u]; s->label = (rng_next(labels) & 1u) ? AA_ACCEPT : AA_REJECT; s->ambiguous = 1u; return; }
        if (w == W_ADVERSARIAL) { if (i & 1u) s->x[s->n - 1u] = s->x[0]; else s->x[s->n / 2u] = s->x[s->n / 2u - 1u]; positive = (i & 1u) != 0u; }
        else if (w == W_REVERSAL && ((phase == 0u && i >= TRAIN_N / 2u) || phase == 2u)) positive = !positive;
        else if (w == W_NOISY && phase == 0u && i % 10u == 0u) positive = !positive;
        if (positive) s->x[0] = s->x[s->n - 1u];
        if (w == W_NOISY && phase == 2u && positive) for (j = 1u; j + 1u < s->n; j += 3u) s->x[j] = (uint8_t)(base + (rng_next(rng) % 64u));
        s->label = positive ? AA_ACCEPT : AA_REJECT; s->ambiguous = 0u; return;
    }
    if (w == W_MONOTONIC) {
        for (j = 0u; j < s->n; ++j) for (k = j + 1u; k < s->n; ++k) if (s->x[j] > s->x[k]) { uint8_t t=s->x[j];s->x[j]=s->x[k];s->x[k]=t; }
        if (!positive) for (j = 0u; j < s->n / 2u; ++j) { uint8_t t=s->x[j];s->x[j]=s->x[s->n-1u-j];s->x[s->n-1u-j]=t; }
        s->label = positive ? AA_ACCEPT : AA_REJECT; s->ambiguous = 0u; return;
    }
    if (w == W_ALTERNATING) {
        if (positive) { uint8_t low=(uint8_t)(base+rng_next(rng)%64u), high; do { high=(uint8_t)(base+rng_next(rng)%64u); } while(high==low); if(low>high){uint8_t t=low;low=high;high=t;} for(j=0u;j<s->n;++j)s->x[j]=(j&1u)?high:low; }
        else for(j=0u;j<s->n;++j)for(k=j+1u;k<s->n;++k)if(s->x[j]>s->x[k]){uint8_t t=s->x[j];s->x[j]=s->x[k];s->x[k]=t;}
        s->label = positive ? AA_ACCEPT : AA_REJECT; s->ambiguous = 0u; return;
    }
    if (w == W_LONG_DEPENDENCY) { unsigned parity=0u; for(j=0u;j<s->n;++j) parity^=(unsigned)(s->x[j]&1u); s->label=parity?AA_ACCEPT:AA_REJECT; s->ambiguous=0u; return; }
    if (w == W_RANDOM) { s->label=(rng_next(labels)&1u)?AA_ACCEPT:AA_REJECT; s->ambiguous=0u; return; }
    s->label = positive ? AA_ACCEPT : AA_REJECT; s->ambiguous = 0u;
}
static aa_outcome classify(aa_context *trie, aa_gen_context *boundary, aa_subseq_context *sub,
                           aa_rel_context *rel, aa_stream_context *stream, aa_union_context *merged,
                           unsigned model, const sample *s, int poisoned) {
    aa_result r;
    switch (model) {
    case 0: assert(aa_classify(trie,s->x,s->n,&r)==AA_OK); break;
    case 1: assert(aa_gen_classify(boundary,s->x,s->n,&r)==AA_OK); break;
    case 2: assert(aa_subseq_classify(sub,s->x,s->n,&r)==AA_OK); break;
    case 3: assert(aa_rel_classify(rel,s->x,s->n,&r)==AA_OK); break;
    case 9: assert(aa_union_classify(merged,s->x,s->n,&r)==AA_OK); break;
    case 10: assert(aa_minimized_classify(merged,s->x,s->n,&r)==AA_OK); break;
    default: assert(aa_stream_classify(stream,s->x,s->n,&r)==AA_OK); break;
    }
    return poisoned ? AA_UNKNOWN : r.outcome;
}
static void add_score(score *s, aa_outcome out, const sample *x) {
    ++s->total;
    if (x->ambiguous) { ++s->amb; if(out==AA_UNKNOWN)++s->amb_unknown;else{++s->amb_bad;++s->classified;if(out==AA_PREDICT_ACCEPT)++s->fa;else ++s->fr;} return; }
    if(out==AA_UNKNOWN)return;
    ++s->classified;
    if(out==(x->label==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT))++s->correct;
    else if(out==AA_PREDICT_ACCEPT)++s->fa;else ++s->fr;
}
static void rate(seed_result *r, const score *s, uint64_t train, uint64_t classify_ns) {
    r->accuracy=(uint16_t)((s->correct+s->amb_unknown)*1000u/s->total);
    r->coverage=(uint16_t)(s->classified*1000u/s->total);
    r->conditional=(uint16_t)(s->classified?s->correct*1000u/s->classified:0u);
    r->train_ns=train; r->classify_ns=classify_ns;
}
static int cmp_u16(const void *a,const void *b){unsigned x=*(const uint16_t*)a,y=*(const uint16_t*)b;return x<y?-1:x>y?1:0;}
static int cmp_u64(const void *a,const void *b){uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;return x<y?-1:x>y?1:0;}
static uint16_t median16(seed_result v[SEEDS], unsigned field){uint16_t a[SEEDS];unsigned i;for(i=0u;i<SEEDS;++i)a[i]=field==0u?v[i].accuracy:field==1u?v[i].coverage:v[i].conditional;qsort(a,SEEDS,sizeof(a[0]),cmp_u16);return a[SEEDS/2u];}
static uint64_t median64(seed_result v[SEEDS], unsigned field){uint64_t a[SEEDS];unsigned i;for(i=0u;i<SEEDS;++i)a[i]=field==0u?v[i].train_ns:v[i].classify_ns;qsort(a,SEEDS,sizeof(a[0]),cmp_u64);return a[SEEDS/2u];}

static void model_init(unsigned model, void *mem, aa_context *trie, aa_gen_context *boundary,
                       aa_subseq_context *sub, aa_rel_context *rel, aa_stream_context *stream,
                       aa_union_context *merged, uint32_t trie_cap, uint32_t sub_cap,
                       uint32_t gen_cap, uint32_t union_cap) {
    aa_config cfg={trie_cap,MAX_LEN,1u,0u,1u};
    if(model==0u)assert(aa_init(trie,mem,BUDGET,&cfg)==AA_OK);
    else if(model==1u)assert(aa_gen_init(boundary,mem,BUDGET,AA_GEN_BIDIRECTIONAL_CONFIDENCE,gen_cap,MAX_LEN)==AA_OK);
    else if(model==2u)assert(aa_subseq_init(sub,mem,BUDGET,sub_cap,MAX_LEN,3u,85u)==AA_OK);
    else if(model==3u)assert(aa_rel_init(rel,mem,BUDGET,512u,MAX_LEN,3u,85u)==AA_OK);
    else if(model<9u){uint32_t cap=model==4u?4u:model==5u?13u:model==6u?16u:model==7u?64u:121u;uint8_t order=model==4u?1u:model==5u?2u:4u;assert(aa_stream_init(stream,mem,BUDGET,cap,MAX_LEN,order,16u,85u)==AA_OK);}
    else {aa_config uc={union_cap,MAX_LEN,1u,0u,1u};assert(aa_union_init(merged,mem,BUDGET,&uc)==AA_OK);}
}
static aa_status train_model(unsigned model, void *mem, aa_context *trie, aa_gen_context *boundary,
                             aa_subseq_context *sub, aa_rel_context *rel, aa_stream_context *stream,
                             aa_union_context *merged, const sample *s) {
    if(model==0u)return aa_train(trie,s->x,s->n,s->label);
    if(model==1u)return aa_gen_train(boundary,s->x,s->n,s->label);
    if(model==2u)return aa_subseq_train(sub,s->x,s->n,s->label);
    if(model==3u)return aa_rel_train(rel,s->x,s->n,s->label);
    if(model>=9u)return aa_union_train(merged,s->x,s->n,s->label);
    (void)mem; return aa_stream_train(stream,s->x,s->n,s->label);
}

static int unit_tests(void) {
    aa_stream_context m, bad={0}; aa_result r; uint8_t up[]={1u,3u,5u,7u,9u}, down[]={9u,7u,5u,3u,1u};
    size_t n,al; void *arena; int incomplete; uint32_t features,calls; unsigned i;
    assert(aa_stream_classify(&bad,up,sizeof(up),&r)==AA_INVALID_CONTEXT);
    for(i=0u;i<3u;++i){uint32_t cap=i==0u?16u:i==1u?64u:121u;assert(aa_stream_memory_requirements(cap,&n,&al)==AA_OK);arena=malloc(n);assert(arena);assert(aa_stream_init(&m,arena,n,cap,32u,4u,16u,85u)==AA_OK);
        if(cap==121u){for(unsigned j=0u;j<24u;++j){assert(aa_stream_train(&m,up,sizeof(up),AA_ACCEPT)==AA_OK);assert(aa_stream_train(&m,down,sizeof(down),AA_REJECT)==AA_OK);}assert(aa_stream_classify(&m,up,sizeof(up),&r)==AA_OK&&r.outcome==AA_PREDICT_ACCEPT);assert(aa_stream_classify(&m,down,sizeof(down),&r)==AA_OK&&r.outcome==AA_PREDICT_REJECT);}
        else {uint8_t noisy[32];uint32_t state=UINT32_C(0xa341316c);aa_status z=AA_OK;for(unsigned attempt=0u;attempt<1024u&&z==AA_OK;++attempt){for(unsigned j=0u;j<32u;++j){state^=state<<13;state^=state>>17;state^=state<<5;noisy[j]=(uint8_t)state;}z=aa_stream_train(&m,noisy,sizeof(noisy),AA_ACCEPT);}assert(z==AA_CAPACITY);assert(aa_stream_classify(&m,up,sizeof(up),&r)==AA_OK&&r.outcome==AA_UNKNOWN);assert(aa_stream_train(&m,up,sizeof(up),AA_ACCEPT)==AA_CAPACITY);}
        assert(aa_stream_stats(&m,&features,&calls,&incomplete)==AA_OK);assert(incomplete==(cap!=121u));free(arena);}
    {uint8_t alternating[]={1u,9u,1u,9u,1u,9u,1u,9u},ascending[]={1u,2u,3u,4u,5u,6u,7u,8u};assert(aa_stream_memory_requirements(121u,&n,&al)==AA_OK);arena=malloc(n);assert(arena);assert(aa_stream_init(&m,arena,n,121u,32u,4u,16u,85u)==AA_OK);for(i=0u;i<24u;++i){assert(aa_stream_train(&m,alternating,sizeof(alternating),AA_ACCEPT)==AA_OK);assert(aa_stream_train(&m,ascending,sizeof(ascending),AA_REJECT)==AA_OK);}assert(aa_stream_classify(&m,alternating,sizeof(alternating),&r)==AA_OK&&r.outcome==AA_PREDICT_ACCEPT);free(arena);}
    return 0;
}

int main(void) {
    unsigned w, mode, seed, model;
    unit_tests();
    for(mode=0u;mode<2u;++mode) for(w=0u;w<W_COUNT;++w){
        seed_result results[MODELS][SEEDS]; uint64_t fa[MODELS]={0},fr[MODELS]={0},capfail[MODELS]={0},ambfalse[MODELS]={0},ambunknown[MODELS]={0};
        for(seed=0u;seed<SEEDS;++seed){
            sample train[TRAIN_N],test[TEST_N];uint32_t rng=seeds[seed]|1u,label_rng=(seeds[seed]^UINT32_C(0x9e3779b9))|1u;
            aa_context trie;aa_gen_context boundary;aa_subseq_context sub;aa_rel_context rel;aa_stream_context stream[5];aa_union_context merged[2];
            void *mem[MODELS];uint32_t trie_cap=2u,sub_cap=1u,gen_cap=2u,union_cap=2u;size_t b,a;int poisoned[MODELS]={0};uint64_t train_time[MODELS]={0},query_time[MODELS]={0};score scores[MODELS]={0};
            for(unsigned i=0u;i<TRAIN_N;++i)make_sample(&train[i],(workload)w,0u,mode,i,&rng,&label_rng);
            for(unsigned i=0u;i<TEST_N;++i)make_sample(&test[i],(workload)w,2u,mode,i,&rng,&label_rng);
            while(trie_cap<UINT32_MAX){aa_config c={trie_cap+1u,MAX_LEN,1u,0u,1u};if(aa_memory_requirements(&c,&b,&a)!=AA_OK||b>BUDGET)break;++trie_cap;}
            while(sub_cap<UINT32_MAX){if(aa_subseq_memory_requirements(sub_cap+1u,&b,&a)!=AA_OK||b>BUDGET)break;++sub_cap;}
            while(gen_cap<UINT32_MAX){if(aa_gen_memory_requirements(AA_GEN_CONTEXT2,gen_cap+1u,&b,&a)!=AA_OK||b>BUDGET)break;++gen_cap;}
            while(union_cap<UINT32_MAX){aa_config c={union_cap+1u,MAX_LEN,1u,0u,1u};if(aa_union_memory_requirements(&c,&b,&a)!=AA_OK||b>BUDGET)break;++union_cap;}
            for(model=0u;model<MODELS;++model){mem[model]=malloc(BUDGET);assert(mem[model]);}
            for(model=0u;model<4u;++model)model_init(model,mem[model],&trie,&boundary,&sub,&rel,NULL,NULL,trie_cap,sub_cap,gen_cap,union_cap);
            for(model=4u;model<9u;++model)model_init(model,mem[model],NULL,NULL,NULL,NULL,&stream[model-4u],NULL,trie_cap,sub_cap,gen_cap,union_cap);
            for(model=9u;model<MODELS;++model)model_init(model,mem[model],NULL,NULL,NULL,NULL,NULL,&merged[model-9u],trie_cap,sub_cap,gen_cap,union_cap);
            for(model=0u;model<MODELS;++model){uint64_t t0=tick_ns();for(unsigned i=0u;i<TRAIN_N;++i){aa_status st;
                    if(model<4u)st=train_model(model,mem[model],&trie,&boundary,&sub,&rel,NULL,NULL,&train[i]);
                    else if(model<9u)st=train_model(model,mem[model],NULL,NULL,NULL,NULL,&stream[model-4u],NULL,&train[i]);
                    else st=train_model(model,mem[model],NULL,NULL,NULL,NULL,NULL,&merged[model-9u],&train[i]);
                    if(st==AA_CAPACITY){++capfail[model];poisoned[model]=1;}else assert(st==AA_OK);
                }train_time[model]=(tick_ns()-t0)/TRAIN_N;}
            for(model=0u;model<MODELS;++model){uint64_t t0=tick_ns();for(unsigned i=0u;i<TEST_N;++i){aa_outcome out;
                    if(model<4u)out=classify(&trie,&boundary,&sub,&rel,NULL,NULL,model,&test[i],poisoned[model]);
                    else if(model<9u)out=classify(NULL,NULL,NULL,NULL,&stream[model-4u],NULL,4u,&test[i],poisoned[model]);
                    else out=classify(NULL,NULL,NULL,NULL,NULL,&merged[model-9u],model,&test[i],poisoned[model]);
                    add_score(&scores[model],out,&test[i]);
                }query_time[model]=(tick_ns()-t0)/TEST_N;
            }
            for(model=0u;model<MODELS;++model){rate(&results[model][seed],&scores[model],train_time[model],query_time[model]);fa[model]+=scores[model].fa;fr[model]+=scores[model].fr;ambfalse[model]+=scores[model].amb_bad;ambunknown[model]+=scores[model].amb_unknown;}
            for(model=0u;model<MODELS;++model)free(mem[model]);
        }
        for(model=0u;model<MODELS;++model){uint16_t lo=1001u,hi=0u;
            for(seed=0u;seed<SEEDS;++seed){if(results[model][seed].accuracy<lo)lo=results[model][seed].accuracy;if(results[model][seed].accuracy>hi)hi=results[model][seed].accuracy;}
            printf("efficient mode=%s workload=%s model=%s seeds=%u accuracy_pm_median=%u accuracy_pm_range=%u:%u coverage_pm_median=%u conditional_pm_median=%u false_accept=%llu false_reject=%llu ambiguous_false=%llu ambiguous_unknown=%llu capacity_failures=%llu train_ns_median=%llu classify_ns_median=%llu arena_budget=%u\n",
                mode?"same_alphabet":"disjoint_alphabet",workload_name[w],model_name[model],SEEDS,median16(results[model],0u),lo,hi,median16(results[model],1u),median16(results[model],2u),(unsigned long long)fa[model],(unsigned long long)fr[model],(unsigned long long)ambfalse[model],(unsigned long long)ambunknown[model],(unsigned long long)capfail[model],(unsigned long long)median64(results[model],0u),(unsigned long long)median64(results[model],1u),BUDGET);
        }
    }
    return 0;
}
