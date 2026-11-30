#include "adaptive_automata.h"
#include "aa_generalization.h"
#include "aa_subsequence.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define MAX_LEN 16u
#define TRAIN_N 384u
#define TEST_N 512u
#define SEEDS 12u
#define MOTIFS 1024u
#define BYTE_BUDGET 10272u

typedef enum { W_RELOCATED_MOTIF, W_NOISY_MOTIF, W_RANDOM_LABEL, W_CONFLICT, W_PARITY, W_AMBIGUOUS, W_COUNT } workload;
typedef struct { uint8_t x[MAX_LEN], n, expected_unknown; aa_label y; } sample;
typedef struct { unsigned total, classified, correct, false_accept, false_reject, unknown_correct, ambiguous_total, ambiguous_false; } score;
static const uint32_t seeds[SEEDS] = {3u,11u,29u,47u,83u,131u,257u,509u,1021u,4093u,8191u,65537u};
static const char *names[W_COUNT] = {"relocated_internal_motif","noisy_motif","random_label","conflicting_motif","parity","ambiguous_motif"};
static uint64_t now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER q,f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    return (uint64_t)q.QuadPart*UINT64_C(1000000000)/(uint64_t)f.QuadPart;
#else
    struct timespec t; (void)timespec_get(&t,TIME_UTC); return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
#endif
}

static uint32_t rng_next(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static int contains(const uint8_t *x, unsigned n, const uint8_t *motif, unsigned m) {
    unsigned i; for (i=0;i+m<=n;++i) if (memcmp(x+i,motif,m)==0) return 1; return 0;
}
static aa_label truth(workload w, const uint8_t *x, unsigned n, const uint8_t *motif, uint32_t *rng) {
    int has = contains(x,n,motif,3u);
    if (w == W_RANDOM_LABEL || (w == W_AMBIGUOUS && has)) return (rng_next(rng)&1u) ? AA_ACCEPT : AA_REJECT;
    if (w == W_PARITY) { unsigned p=0,i; for(i=0;i<n;++i)p^=(unsigned)(x[i]&1u); return p?AA_ACCEPT:AA_REJECT; }
    if (w == W_CONFLICT && has && (x[0]&1u)) return AA_REJECT;
    return has ? AA_ACCEPT : AA_REJECT;
}
static void make_data(workload w, uint32_t seed, sample *tr, sample *te, uint8_t motif[3], const uint8_t *rule) {
    uint32_t r=seed|1u, noise=seed^UINT32_C(0x9e3779b9); unsigned i;
    if(rule)memcpy(motif,rule,3u); else for(i=0;i<3u;++i)motif[i]=(uint8_t)(1u+rng_next(&r)%3u);
    for(i=0;i<TRAIN_N+TEST_N;++i) {
        sample *s=i<TRAIN_N?&tr[i]:&te[i-TRAIN_N]; unsigned j; int duplicate;
        do {
            unsigned k; duplicate=0; s->n=(uint8_t)(8u+rng_next(&r)%9u);
            for(j=0;j<s->n;++j)s->x[j]=(uint8_t)(rng_next(&r)%4u);
            for(k=0;k<i;++k) { const sample *prior=k<TRAIN_N?&tr[k]:&te[k-TRAIN_N]; if(prior->n==s->n && memcmp(prior->x,s->x,s->n)==0){duplicate=1;break;} }
        } while(duplicate);
        s->y=truth(w,s->x,s->n,motif,&noise);
        s->expected_unknown=(uint8_t)(w==W_AMBIGUOUS && contains(s->x,s->n,motif,3u));
        if(i<TRAIN_N && w==W_NOISY_MOTIF && rng_next(&r)%10u==0u) s->y=s->y==AA_ACCEPT?AA_REJECT:AA_ACCEPT;
    }
}
static void observe(score *s, aa_outcome o, aa_label y, uint8_t expected_unknown) {
    ++s->total;
    if(expected_unknown) {
        ++s->ambiguous_total;
        if(o==AA_UNKNOWN) ++s->unknown_correct;
        else { ++s->classified; ++s->ambiguous_false; if(o==AA_PREDICT_ACCEPT)++s->false_accept;else ++s->false_reject; }
        return;
    }
    if(o==AA_UNKNOWN)return;
    ++s->classified;
    if(o==(y==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT))++s->correct;
    else if(o==AA_PREDICT_ACCEPT)++s->false_accept; else ++s->false_reject;
}
static aa_outcome subseq_query(aa_subseq_context *m,const sample *s) { aa_result r; assert(aa_subseq_classify(m,s->x,s->n,&r)==AA_OK); return r.outcome; }
static aa_outcome gen_query(aa_gen_context *m,const sample *s) { aa_result r; assert(aa_gen_classify(m,s->x,s->n,&r)==AA_OK); return r.outcome; }
static aa_outcome trie_query(aa_context *m,const sample *s) { aa_result r; assert(aa_classify(m,s->x,s->n,&r)==AA_OK); return r.outcome; }
static void print_score(const char *phase, const char *model, workload w, unsigned seed, const score *s, size_t bytes, uint32_t capacity, uint32_t live, uint64_t train_ticks, uint64_t query_ticks) {
    unsigned unk=s->total-s->classified;
    printf("structural seed=%u phase=%s workload=%s model=%s samples=%u accuracy_pm=%u classified_accuracy_pm=%u coverage_pm=%u unknown_pm=%u false_accept=%u false_reject=%u ambiguous_n=%u ambiguous_false=%u unknown_correct=%u arena_budget=%zu capacity=%u live=%u train_ns_op=%llu classify_ns_op=%llu\n",
        seed,phase,names[w],model,s->total,s->total?((s->correct+s->unknown_correct)*1000u/s->total):0u,s->classified?s->correct*1000u/s->classified:0u,s->total?s->classified*1000u/s->total:0u,s->total?unk*1000u/s->total:0u,s->false_accept,s->false_reject,s->ambiguous_total,s->ambiguous_false,s->unknown_correct,bytes,capacity,live,(unsigned long long)train_ticks,(unsigned long long)query_ticks);
}
static void model_invariants(void) {
    aa_subseq_context small_ctx, ctx; aa_result r; uint32_t features, calls; size_t bytes, alignment; void *arena; uint8_t x[3]={1u,2u,1u};
    assert(aa_subseq_memory_requirements(1u,&bytes,&alignment)==AA_OK); arena=malloc(bytes); assert(arena);
    assert(aa_subseq_init(&small_ctx,arena,bytes,1u,8u,1u,85u)==AA_OK);
    assert(aa_subseq_train(&small_ctx,x,sizeof(x),AA_ACCEPT)==AA_CAPACITY);
    assert(aa_subseq_stats(&small_ctx,&features,&calls)==AA_OK&&features==0u&&calls==0u);
    free(arena);
    assert(aa_subseq_memory_requirements(64u,&bytes,&alignment)==AA_OK); arena=malloc(bytes); assert(arena);
    assert(aa_subseq_init(&ctx,arena,bytes,64u,8u,2u,85u)==AA_OK);
    assert(aa_subseq_train(&ctx,x,sizeof(x),AA_ACCEPT)==AA_OK);
    assert(aa_subseq_train(&ctx,x,sizeof(x),AA_REJECT)==AA_OK);
    assert(aa_subseq_classify(&ctx,x,sizeof(x),&r)==AA_OK&&r.outcome==AA_UNKNOWN);
    assert(aa_subseq_stats(&ctx,&features,&calls)==AA_OK&&features>0u&&calls==2u);
    assert(aa_subseq_train(&ctx,NULL,1u,AA_ACCEPT)==AA_INVALID_ARGUMENT);
    free(arena);
}
int main(void) {
    unsigned wi,si;
    model_invariants();
    for(wi=0;wi<W_COUNT;++wi)for(si=0;si<SEEDS;++si) {
        sample *tr=(sample*)calloc(TRAIN_N,sizeof(*tr)),*te=(sample*)calloc(TEST_N,sizeof(*te)),*va=(sample*)calloc(TRAIN_N,sizeof(*va)),*vextra=(sample*)calloc(TEST_N,sizeof(*vextra)); uint8_t motif[3],vmotif[3];
        uint32_t budget_states=2u,sub_slots=1u,gen_slots=2u,prefix_slots=2u,suffix_slots=2u,bi_slots=2u; aa_config cfg={budget_states,MAX_LEN,1u,0u,1u}; size_t trie_bytes,align,sub_bytes,sub_align,gen_bytes,gen_align,prefix_bytes,suffix_bytes,bi_bytes,ga;
        void *trie_arena,*sub_arena,*sub70_arena,*sub95_arena,*gen_arena,*prefix_arena,*suffix_arena,*bi_arena; aa_context trie; aa_subseq_context sub,sub70,sub95; aa_gen_context gen,prefix,suffix,bidir; score st={0},ss={0},ss70={0},ss95={0},sg={0},sp={0},sx={0},sb={0}; unsigned i; uint64_t tt=0,tq=0,sn=0,sq=0,s70n=0,s70q=0,s95n=0,s95q=0,gn=0,gq=0,pn=0,pq=0,xn=0,xq=0,bn=0,bq=0;
        assert(tr&&te&&va&&vextra); make_data((workload)wi,seeds[si],tr,te,motif,NULL);
        { unsigned salt=0u; int overlap; do { unsigned a,b; overlap=0; make_data((workload)wi,seeds[si]^UINT32_C(0xa511e9b3)^(salt++*UINT32_C(0x9e3779b9)),va,vextra,vmotif,motif); assert(memcmp(motif,vmotif,3u)==0);
          for(a=0;a<TRAIN_N&&!overlap;++a)for(b=0;b<TRAIN_N;++b)if(tr[a].n==va[b].n&&memcmp(tr[a].x,va[b].x,tr[a].n)==0){overlap=1;break;}
          for(a=0;a<TEST_N&&!overlap;++a)for(b=0;b<TRAIN_N;++b)if(te[a].n==va[b].n&&memcmp(te[a].x,va[b].x,te[a].n)==0){overlap=1;break;}
          assert(salt<100u);
        } while(overlap); }
        while(budget_states<UINT32_MAX) { aa_config c={budget_states+1u,MAX_LEN,1u,0u,1u}; size_t z,a; if(aa_memory_requirements(&c,&z,&a)!=AA_OK||z>BYTE_BUDGET)break; ++budget_states; }
        cfg.max_states=budget_states; assert(aa_memory_requirements(&cfg,&trie_bytes,&align)==AA_OK);
        while(sub_slots<UINT32_MAX) { size_t z,a; if(aa_subseq_memory_requirements(sub_slots+1u,&z,&a)!=AA_OK||z>BYTE_BUDGET)break; ++sub_slots; }
        assert(aa_subseq_memory_requirements(sub_slots,&sub_bytes,&sub_align)==AA_OK);
        while(gen_slots<UINT32_MAX) { size_t z,a; if(aa_gen_memory_requirements(AA_GEN_CONTEXT2,gen_slots+1u,&z,&a)!=AA_OK||z>BYTE_BUDGET)break; ++gen_slots; }
        assert(aa_gen_memory_requirements(AA_GEN_CONTEXT2,gen_slots,&gen_bytes,&gen_align)==AA_OK);
        while(prefix_slots<UINT32_MAX) { size_t z,a; if(aa_gen_memory_requirements(AA_GEN_PREFIX2,prefix_slots+1u,&z,&a)!=AA_OK||z>BYTE_BUDGET)break; ++prefix_slots; }
        assert(aa_gen_memory_requirements(AA_GEN_PREFIX2,prefix_slots,&prefix_bytes,&ga)==AA_OK);
        while(suffix_slots<UINT32_MAX) { size_t z,a; if(aa_gen_memory_requirements(AA_GEN_SUFFIX2,suffix_slots+1u,&z,&a)!=AA_OK||z>BYTE_BUDGET)break; ++suffix_slots; }
        assert(aa_gen_memory_requirements(AA_GEN_SUFFIX2,suffix_slots,&suffix_bytes,&ga)==AA_OK);
        while(bi_slots<UINT32_MAX) { size_t z,a; if(aa_gen_memory_requirements(AA_GEN_BIDIRECTIONAL_CONFIDENCE,bi_slots+1u,&z,&a)!=AA_OK||z>BYTE_BUDGET)break; ++bi_slots; }
        assert(aa_gen_memory_requirements(AA_GEN_BIDIRECTIONAL_CONFIDENCE,bi_slots,&bi_bytes,&ga)==AA_OK);
        /* Same external RAM ceiling; each representation uses its largest fit. */
        trie_arena=malloc(BYTE_BUDGET); sub_arena=malloc(BYTE_BUDGET); sub70_arena=malloc(BYTE_BUDGET); sub95_arena=malloc(BYTE_BUDGET); gen_arena=malloc(BYTE_BUDGET); prefix_arena=malloc(BYTE_BUDGET); suffix_arena=malloc(BYTE_BUDGET); bi_arena=malloc(BYTE_BUDGET);
        assert(trie_arena&&sub_arena&&sub70_arena&&sub95_arena&&gen_arena&&prefix_arena&&suffix_arena&&bi_arena);
        assert(trie_bytes<=BYTE_BUDGET&&sub_bytes<=BYTE_BUDGET&&gen_bytes<=BYTE_BUDGET&&prefix_bytes<=BYTE_BUDGET&&suffix_bytes<=BYTE_BUDGET&&bi_bytes<=BYTE_BUDGET);
        assert(aa_init(&trie,trie_arena,BYTE_BUDGET,&cfg)==AA_OK);
        assert(aa_subseq_init(&sub,sub_arena,BYTE_BUDGET,sub_slots,MAX_LEN,3u,85u)==AA_OK);
        assert(aa_subseq_init(&sub70,sub70_arena,BYTE_BUDGET,sub_slots,MAX_LEN,3u,70u)==AA_OK);
        assert(aa_subseq_init(&sub95,sub95_arena,BYTE_BUDGET,sub_slots,MAX_LEN,3u,95u)==AA_OK);
        assert(aa_gen_init(&gen,gen_arena,BYTE_BUDGET,AA_GEN_CONTEXT2,gen_slots,MAX_LEN)==AA_OK);
        assert(aa_gen_init(&prefix,prefix_arena,BYTE_BUDGET,AA_GEN_PREFIX2,prefix_slots,MAX_LEN)==AA_OK);
        assert(aa_gen_init(&suffix,suffix_arena,BYTE_BUDGET,AA_GEN_SUFFIX2,suffix_slots,MAX_LEN)==AA_OK);
        assert(aa_gen_init(&bidir,bi_arena,BYTE_BUDGET,AA_GEN_BIDIRECTIONAL_CONFIDENCE,bi_slots,MAX_LEN)==AA_OK);
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_train(&trie,tr[i].x,tr[i].n,tr[i].y)==AA_OK); tt=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_subseq_train(&sub,tr[i].x,tr[i].n,tr[i].y)==AA_OK); sn=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_subseq_train(&sub70,tr[i].x,tr[i].n,tr[i].y)==AA_OK); s70n=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_subseq_train(&sub95,tr[i].x,tr[i].n,tr[i].y)==AA_OK); s95n=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_gen_train(&gen,tr[i].x,tr[i].n,tr[i].y)==AA_OK); gn=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_gen_train(&prefix,tr[i].x,tr[i].n,tr[i].y)==AA_OK); pn=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_gen_train(&suffix,tr[i].x,tr[i].n,tr[i].y)==AA_OK); xn=(now_ns()-ts)/TRAIN_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TRAIN_N;++i) assert(aa_gen_train(&bidir,tr[i].x,tr[i].n,tr[i].y)==AA_OK); bn=(now_ns()-ts)/TRAIN_N; }
        { score svt={0},svs={0},sv70={0},sv95={0},svg={0},svp={0},svx={0},svb={0}; unsigned j; for(j=0;j<TRAIN_N;++j){observe(&svt,trie_query(&trie,&va[j]),va[j].y,va[j].expected_unknown);observe(&svs,subseq_query(&sub,&va[j]),va[j].y,va[j].expected_unknown);observe(&sv70,subseq_query(&sub70,&va[j]),va[j].y,va[j].expected_unknown);observe(&sv95,subseq_query(&sub95,&va[j]),va[j].y,va[j].expected_unknown);observe(&svg,gen_query(&gen,&va[j]),va[j].y,va[j].expected_unknown);observe(&svp,gen_query(&prefix,&va[j]),va[j].y,va[j].expected_unknown);observe(&svx,gen_query(&suffix,&va[j]),va[j].y,va[j].expected_unknown);observe(&svb,gen_query(&bidir,&va[j]),va[j].y,va[j].expected_unknown);}
          print_score("validation","prefix_trie",(workload)wi,seeds[si],&svt,BYTE_BUDGET,budget_states,budget_states,0u,0u);
          print_score("validation","all_subsequences_k1_4_support3_purity85",(workload)wi,seeds[si],&svs,BYTE_BUDGET,sub_slots,0u,0u,0u);
          print_score("validation","all_subsequences_k1_4_support3_purity70",(workload)wi,seeds[si],&sv70,BYTE_BUDGET,sub_slots,0u,0u,0u);
          print_score("validation","all_subsequences_k1_4_support3_purity95",(workload)wi,seeds[si],&sv95,BYTE_BUDGET,sub_slots,0u,0u,0u);
          print_score("validation","position_independent_bigram",(workload)wi,seeds[si],&svg,BYTE_BUDGET,gen_slots,0u,0u,0u);
          print_score("validation","prefix2",(workload)wi,seeds[si],&svp,BYTE_BUDGET,prefix_slots,0u,0u,0u);
          print_score("validation","suffix2",(workload)wi,seeds[si],&svx,BYTE_BUDGET,suffix_slots,0u,0u,0u);
          print_score("validation","bidirectional_confidence",(workload)wi,seeds[si],&svb,BYTE_BUDGET,bi_slots,0u,0u,0u); }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&st,trie_query(&trie,&te[i]),te[i].y,te[i].expected_unknown); tq=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&ss,subseq_query(&sub,&te[i]),te[i].y,te[i].expected_unknown); sq=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&ss70,subseq_query(&sub70,&te[i]),te[i].y,te[i].expected_unknown); s70q=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&ss95,subseq_query(&sub95,&te[i]),te[i].y,te[i].expected_unknown); s95q=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&sg,gen_query(&gen,&te[i]),te[i].y,te[i].expected_unknown); gq=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&sp,gen_query(&prefix,&te[i]),te[i].y,te[i].expected_unknown); pq=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&sx,gen_query(&suffix,&te[i]),te[i].y,te[i].expected_unknown); xq=(now_ns()-ts)/TEST_N; }
        { uint64_t ts=now_ns(); for(i=0;i<TEST_N;++i)observe(&sb,gen_query(&bidir,&te[i]),te[i].y,te[i].expected_unknown); bq=(now_ns()-ts)/TEST_N; }
        /* Train/test exact overlap must remain zero for these independently sampled length>=8 strings. */
        for(i=0;i<TRAIN_N;++i) { unsigned j; for(j=0;j<TEST_N;++j) assert(tr[i].n!=te[j].n || memcmp(tr[i].x,te[j].x,tr[i].n)!=0); for(j=0;j<TRAIN_N;++j)assert(tr[i].n!=va[j].n||memcmp(tr[i].x,va[j].x,tr[i].n)!=0); }
        for(i=0;i<TRAIN_N;++i) { unsigned j; for(j=0;j<TEST_N;++j)assert(va[i].n!=te[j].n||memcmp(va[i].x,te[j].x,va[i].n)!=0); }
        { aa_stats_data stats; uint32_t f,calls,gstates,gedges,pstates,pedges,xstates,xedges,bstates,bedges; assert(aa_stats(&trie,&stats)==AA_OK); assert(aa_subseq_stats(&sub,&f,&calls)==AA_OK); assert(aa_gen_stats(&gen,&gstates,&gedges)==AA_OK); assert(aa_gen_stats(&prefix,&pstates,&pedges)==AA_OK);assert(aa_gen_stats(&suffix,&xstates,&xedges)==AA_OK);assert(aa_gen_stats(&bidir,&bstates,&bedges)==AA_OK); (void)calls; (void)gedges; (void)pedges; (void)xedges; (void)bedges;
          print_score("heldout","prefix_trie",(workload)wi,seeds[si],&st,BYTE_BUDGET,budget_states,stats.live_states,tt,tq);
          print_score("heldout","all_subsequences_k1_4_support3_purity85",(workload)wi,seeds[si],&ss,BYTE_BUDGET,sub_slots,f,sn,sq);
          print_score("heldout","all_subsequences_k1_4_support3_purity70",(workload)wi,seeds[si],&ss70,BYTE_BUDGET,sub_slots,f,s70n,s70q);
          print_score("heldout","all_subsequences_k1_4_support3_purity95",(workload)wi,seeds[si],&ss95,BYTE_BUDGET,sub_slots,f,s95n,s95q);
          print_score("heldout","position_independent_bigram",(workload)wi,seeds[si],&sg,BYTE_BUDGET,gen_slots,gstates,gn,gq);
          print_score("heldout","prefix2",(workload)wi,seeds[si],&sp,BYTE_BUDGET,prefix_slots,pstates,pn,pq);
          print_score("heldout","suffix2",(workload)wi,seeds[si],&sx,BYTE_BUDGET,suffix_slots,xstates,xn,xq);
          print_score("heldout","bidirectional_confidence",(workload)wi,seeds[si],&sb,BYTE_BUDGET,bi_slots,bstates,bn,bq); }
        free(trie_arena); free(sub_arena); free(sub70_arena); free(sub95_arena); free(gen_arena); free(prefix_arena); free(suffix_arena); free(bi_arena); free(tr); free(te); free(va); free(vextra);
    }
    return 0;
}
