#define _POSIX_C_SOURCE 200809L
#include "adaptive_automata.h"
#include "aa_union_merge.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define SEEDS 10u
static const uint32_t seeds[SEEDS]={1,7,19,42,73,101,313,997,2027,65537};
static const uint32_t capacities[]={8,32,128,512,2048};
static int compare(const void*a,const void*b){unsigned x=*(const unsigned*)a,y=*(const unsigned*)b;return (x>y)-(x<y);}
static int compare_double(const void*a,const void*b){double x=*(const double*)a,y=*(const double*)b;return (x>y)-(x<y);}
static void *arena_make(aa_status(*fn)(const aa_config*,size_t*,size_t*),const aa_config*c,size_t*n){size_t a;void*p;assert(fn(c,n,&a)==AA_OK);p=malloc(*n);assert(p&&((uintptr_t)p%a)==0);return p;}
static uint64_t timer_ns(void){
#ifdef _WIN32
    LARGE_INTEGER q,f;uint64_t ticks,frequency;QueryPerformanceCounter(&q);QueryPerformanceFrequency(&f);ticks=(uint64_t)q.QuadPart;frequency=(uint64_t)f.QuadPart;return (ticks/frequency)*UINT64_C(1000000000)+(ticks%frequency)*UINT64_C(1000000000)/frequency;
#else
    struct timespec t;(void)clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
#endif
}
static void latency(const char *name,aa_context *trie,aa_union_context *merge,const uint8_t *sample,size_t length,int is_merge){double v[101];volatile unsigned sink=0;unsigned i,j;for(i=0;i<101;i++){uint64_t a=timer_ns(),b;for(j=0;j<256;j++){aa_result r;if(is_merge)assert(aa_union_classify(merge,sample,length,&r)==AA_OK);else assert(aa_classify(trie,sample,length,&r)==AA_OK);sink+=(unsigned)r.outcome;}b=timer_ns();v[i]=b>=a?(double)(b-a)/256.0:0.0;}qsort(v,101,sizeof(v[0]),compare_double);printf("latency=%s wall_ns_per_query_median=%.2f p95=%.2f p99=%.2f max=%.2f batches=101 batch_size=256 sink=%u\n",name,v[50],v[95],v[99],v[100],(unsigned)sink);}
static uint32_t memory_matched_capacity(size_t budget){uint32_t cap,best=0;for(cap=2;cap<65536u;cap++){aa_config c={cap,2,1,0,1};size_t bytes,alignment;if(aa_union_memory_requirements(&c,&bytes,&alignment)!=AA_OK||bytes>budget)break;best=cap;}return best;}
static uint32_t random_next(uint32_t *s){uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;*s=x;return *s=x;}
static void research_controls(void){unsigned ci,si;uint8_t p00[]={0,0},p11[]={1,1},p01[]={0,1},p10[]={1,0};for(ci=0;ci<5;ci++)for(si=0;si<SEEDS;si++){
    aa_config cfg={capacities[ci],2,1,0,1};aa_context base;aa_union_context merge;size_t bb=0,ba=0,ub=0,ua=0;void *bm,*um;aa_result br,mr;aa_status status_base,status_union;unsigned noise_m=0,noise_b=0,shift_m=0,shift_b=0,random_false=0,random_unknown=0;uint32_t rng=seeds[si];aa_label random_train[2],random_test[2];
    status_base=aa_memory_requirements(&cfg,&bb,&ba);status_union=aa_union_memory_requirements(&cfg,&ub,&ua);assert(status_base==AA_OK&&status_union==AA_OK);bm=malloc(bb);um=malloc(ub);assert(bm&&um&&((uintptr_t)bm%ba)==0&&((uintptr_t)um%ua)==0);
    assert(aa_init(&base,bm,bb,&cfg)==AA_OK&&aa_union_init(&merge,um,ub,&cfg)==AA_OK);
    {unsigned k;for(k=0;k<9;k++){assert(aa_train(&base,p00,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p00,2,AA_ACCEPT)==AA_OK);assert(aa_train(&base,p11,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p11,2,AA_ACCEPT)==AA_OK);}assert(aa_train(&base,p00,2,AA_REJECT)==AA_OK&&aa_union_train(&merge,p00,2,AA_REJECT)==AA_OK);assert(aa_train(&base,p11,2,AA_REJECT)==AA_OK&&aa_union_train(&merge,p11,2,AA_REJECT)==AA_OK);assert(aa_classify(&base,p01,2,&br)==AA_OK&&aa_union_classify(&merge,p01,2,&mr)==AA_OK);if(mr.outcome==AA_PREDICT_ACCEPT)noise_m++;if(br.outcome==AA_PREDICT_ACCEPT)noise_b++;assert(mr.outcome==AA_PREDICT_ACCEPT);}
    assert(aa_init(&base,bm,bb,&cfg)==AA_OK&&aa_union_init(&merge,um,ub,&cfg)==AA_OK);
    assert(aa_train(&base,p00,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p00,2,AA_ACCEPT)==AA_OK);assert(aa_train(&base,p00,2,AA_REJECT)==AA_OK&&aa_union_train(&merge,p00,2,AA_REJECT)==AA_OK);assert(aa_train(&base,p11,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p11,2,AA_ACCEPT)==AA_OK);assert(aa_classify(&base,p00,2,&br)==AA_OK&&aa_union_classify(&merge,p00,2,&mr)==AA_OK);assert(br.outcome==AA_UNKNOWN&&mr.outcome==AA_UNKNOWN);
    assert(aa_init(&base,bm,bb,&cfg)==AA_OK&&aa_union_init(&merge,um,ub,&cfg)==AA_OK);
    assert(aa_train(&base,p00,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p00,2,AA_ACCEPT)==AA_OK);assert(aa_train(&base,p11,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p11,2,AA_ACCEPT)==AA_OK);{unsigned epoch,k;for(epoch=0;epoch<2;epoch++)for(k=0;k<2;k++){assert(aa_train(&base,k?p11:p00,2,AA_REJECT)==AA_OK);assert(aa_union_train(&merge,k?p11:p00,2,AA_REJECT)==AA_OK);}}for(unsigned k=0;k<4;k++){const uint8_t *p=k==0?p00:k==1?p11:k==2?p01:p10;assert(aa_classify(&base,p,2,&br)==AA_OK&&aa_union_classify(&merge,p,2,&mr)==AA_OK);if(mr.outcome==AA_PREDICT_REJECT)shift_m++;if(br.outcome==AA_PREDICT_REJECT)shift_b++;}
    assert(aa_init(&base,bm,bb,&cfg)==AA_OK&&aa_union_init(&merge,um,ub,&cfg)==AA_OK);
    random_train[0]=(random_next(&rng)&1u)?AA_ACCEPT:AA_REJECT;random_train[1]=(random_next(&rng)&1u)?AA_ACCEPT:AA_REJECT;random_test[0]=(random_next(&rng)&1u)?AA_ACCEPT:AA_REJECT;random_test[1]=(random_next(&rng)&1u)?AA_ACCEPT:AA_REJECT;
    assert(aa_train(&base,p00,2,random_train[0])==AA_OK&&aa_union_train(&merge,p00,2,random_train[0])==AA_OK);assert(aa_train(&base,p11,2,random_train[1])==AA_OK&&aa_union_train(&merge,p11,2,random_train[1])==AA_OK);
    {const uint8_t *p[2]={p01,p10};unsigned k;for(k=0;k<2;k++){assert(aa_classify(&base,p[k],2,&br)==AA_OK&&aa_union_classify(&merge,p[k],2,&mr)==AA_OK);if(mr.outcome==AA_UNKNOWN)random_unknown++;else if(mr.outcome!=(random_test[k]==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT))random_false++;}}
    printf("control seed=%u cap=%u noisy_unseen_union_accept=%u/1 noisy_unseen_trie_accept=%u/1 conflicting_exact=UNKNOWN shifted_reject_union=%u/4 shifted_reject_trie=%u/4 random_false=%u/2 random_unknown=%u/2\n",seeds[si],capacities[ci],noise_m,noise_b,shift_m,shift_b,random_false,random_unknown);free(bm);free(um);
}}
int main(void){unsigned ci,si;for(ci=0;ci<5;ci++){unsigned reductions[SEEDS],dense_correct[SEEDS],diagonal_false[SEEDS];for(si=0;si<SEEDS;si++){
    aa_config cfg={capacities[ci],2,1,0,1};aa_context trie;aa_union_context merge;size_t tb,ub;void*ta=arena_make(aa_memory_requirements,&cfg,&tb);void*ua=arena_make(aa_union_memory_requirements,&cfg,&ub);uint8_t p00[]={0,0},p11[]={1,1},p01[]={0,1},p10[]={1,0};aa_result a,b;uint32_t states,strict_states;aa_stats_data stats;
    assert(aa_init(&trie,ta,tb,&cfg)==AA_OK&&aa_union_init(&merge,ua,ub,&cfg)==AA_OK);
    if(seeds[si]&1u){assert(aa_train(&trie,p00,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p00,2,AA_ACCEPT)==AA_OK);assert(aa_train(&trie,p11,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p11,2,AA_ACCEPT)==AA_OK);}else{assert(aa_train(&trie,p11,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p11,2,AA_ACCEPT)==AA_OK);assert(aa_train(&trie,p00,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p00,2,AA_ACCEPT)==AA_OK);}
    assert(aa_classify(&trie,p01,2,&a)==AA_OK&&aa_union_classify(&merge,p01,2,&b)==AA_OK);assert(a.outcome==AA_UNKNOWN&&b.outcome==AA_PREDICT_ACCEPT);
    assert(aa_union_classify(&merge,p10,2,&b)==AA_OK&&b.outcome==AA_PREDICT_ACCEPT);
    assert(aa_union_effective_states(&merge,&states)==AA_OK);assert(aa_stats(&trie,&stats)==AA_OK);
    assert(aa_minimized_effective_states(&merge,&strict_states)==AA_OK&&strict_states==4);
    assert(aa_minimized_classify(&merge,p01,2,&b)==AA_OK&&b.outcome==AA_UNKNOWN);
    reductions[si]=stats.live_states-states;dense_correct[si]=2;diagonal_false[si]=2;
    assert(aa_union_train(&merge,p01,2,AA_REJECT)==AA_OK);assert(aa_union_classify(&merge,p01,2,&b)==AA_OK&&b.outcome==AA_PREDICT_REJECT);assert(aa_union_classify(&merge,p00,2,&b)==AA_OK&&b.outcome==AA_PREDICT_ACCEPT);
    assert(aa_union_effective_states(&merge,&states)==AA_OK&&states==4);
    assert(aa_minimized_effective_states(&merge,&strict_states)==AA_OK&&strict_states==5);
    printf("variant=union_merge seed=%u cap=%u train=2 heldout_overlap=prefix_only dense_unseen_correct=2/2 diagonal_false_accept=2/2 effective_states_before=%u trie_states=%u split_after_conflict=%u strict_states_after_conflict=%u minimized_unseen=UNKNOWN arena_trie=%zu arena_merge=%zu\n",seeds[si],capacities[ci],stats.live_states-reductions[si],stats.live_states,states,strict_states,tb,ub);
    free(ta);free(ua);
}
    {
        aa_config base={capacities[ci],2,1,0,1}, candidate;
        aa_context trie; aa_union_context merge;
        size_t tb,ub; void *ta,*ua; uint32_t mcap;
        uint8_t p00[]={0,0},p11[]={1,1},p01[]={0,1}; aa_result a,b;
        ta=arena_make(aa_memory_requirements,&base,&tb);mcap=memory_matched_capacity(tb);assert(mcap>=2);
        candidate=(aa_config){mcap,2,1,0,1};assert(aa_union_memory_requirements(&candidate,&ub,&(size_t){0})==AA_OK&&ub<=tb);
        ua=malloc(tb);assert(ua);{size_t al;assert(aa_union_memory_requirements(&candidate,&ub,&al)==AA_OK&&((uintptr_t)ua%al)==0);}
        assert(aa_init(&trie,ta,tb,&base)==AA_OK&&aa_union_init(&merge,ua,tb,&candidate)==AA_OK);
        assert(aa_train(&trie,p00,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p00,2,AA_ACCEPT)==AA_OK);
        assert(aa_train(&trie,p11,2,AA_ACCEPT)==AA_OK&&aa_union_train(&merge,p11,2,AA_ACCEPT)==AA_OK);
        assert(aa_classify(&trie,p01,2,&a)==AA_OK&&aa_union_classify(&merge,p01,2,&b)==AA_OK);
        printf("memory_matched cap_trie=%u cap_union=%u budget_bytes=%zu union_required_bytes=%zu heldout_trie=%s heldout_union=%s\n",base.max_states,candidate.max_states,tb,ub,a.outcome==AA_UNKNOWN?"UNKNOWN":a.outcome==AA_PREDICT_ACCEPT?"ACCEPT":"REJECT",b.outcome==AA_UNKNOWN?"UNKNOWN":b.outcome==AA_PREDICT_ACCEPT?"ACCEPT":"REJECT");
        if(ci==4){latency("trie",&trie,&merge,p01,2,0);latency("union_merge",&trie,&merge,p01,2,1);}
        free(ta);free(ua);
    }
    qsort(reductions,SEEDS,sizeof(unsigned),compare);qsort(dense_correct,SEEDS,sizeof(unsigned),compare);qsort(diagonal_false,SEEDS,sizeof(unsigned),compare);printf("variant_aggregate=union_merge cap=%u effective_state_reduction_median=%u dense_unseen_correct_median=%u diagonal_false_accept_median=%u\n",capacities[ci],(reductions[4]+reductions[5])/2,(dense_correct[4]+dense_correct[5])/2,(diagonal_false[4]+diagonal_false[5])/2);}research_controls();return 0;}
