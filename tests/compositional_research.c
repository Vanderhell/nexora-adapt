#include "adaptive_automata.h"
#include "aa_generalization.h"
#include "aa_subsequence.h"
#include "aa_relational.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define SEEDS 12u
#define TRAIN_N 256u
#define TEST_N 384u
#define MAX_LEN 24u
#define BUDGET 10272u

typedef enum { W_REPEAT, W_EVENT_TRACE, W_NOISY, W_RANDOM, W_REVERSAL, W_AMBIGUOUS, W_PARITY, W_ADVERSARIAL, W_MONOTONIC, W_ALTERNATING, W_ADV_INTERIOR, W_COUNT } workload;
typedef struct { uint8_t x[MAX_LEN], n; aa_label y; int ambiguous; } sample;
typedef struct { uint32_t total, classified, correct, fa, fr, amb_n, amb_bad, amb_unknown; } score;
static const uint32_t seeds[SEEDS]={5u,19u,53u,101u,199u,397u,797u,1597u,3191u,6421u,12853u,25717u};
static const char *wn[W_COUNT]={"far_repeat_clean","embedded_event_recovery_trace","far_repeat_noisy_labels_inputs","random_labels","concept_reversal","ambiguous_evidence","parity_control","near_repeat_adversarial","monotonic_order","alternating_recurrence","interior_repeat_adversarial"};
static uint32_t rng_next(uint32_t *s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}
static unsigned ref_cmp(uint8_t a,uint8_t b){return a<b?0u:a==b?1u:2u;}
static unsigned ref_gap(size_t d){return d==1u?0u:d<=3u?1u:d<=7u?2u:3u;}
static void ref_extract(const uint8_t *x,size_t n,uint8_t seen[432]){size_t i,j,k;memset(seen,0,432u);for(i=0;i<n;++i)for(j=i+1u;j<n;++j)for(k=j+1u;k<n;++k){unsigned ord=ref_cmp(x[i],x[j])*9u+ref_cmp(x[i],x[k])*3u+ref_cmp(x[j],x[k]);unsigned key=ord*16u+ref_gap(j-i)*4u+ref_gap(k-j);seen[key]=1u;}}
static aa_outcome ref_classify(const uint8_t seen[432],const uint16_t ac[432],const uint16_t rc[432],uint16_t *oa,uint16_t *orr){unsigned key,votes=0u;int decision=0,conflict=0;uint32_t a=0u,r=0u;for(key=0;key<432u;++key)if(seen[key]){uint32_t total=(uint32_t)ac[key]+rc[key],high=ac[key]>rc[key]?ac[key]:rc[key];if(total>=3u&&high*100u>=total*85u&&ac[key]!=rc[key]){int vote=ac[key]>rc[key]?1:-1;++votes;a+=ac[key];r+=rc[key];if(decision&&decision!=vote)conflict=1;else decision=vote;}}if(!votes||conflict||a==r)decision=0;*oa=(uint16_t)(a>UINT16_MAX?UINT16_MAX:a);*orr=(uint16_t)(r>UINT16_MAX?UINT16_MAX:r);return decision>0?AA_PREDICT_ACCEPT:decision<0?AA_PREDICT_REJECT:AA_UNKNOWN;}
static uint64_t tick(void){
#ifdef _WIN32
    LARGE_INTEGER q,f;QueryPerformanceCounter(&q);QueryPerformanceFrequency(&f);return (uint64_t)q.QuadPart*UINT64_C(1000000000)/(uint64_t)f.QuadPart;
#else
    struct timespec t;(void)timespec_get(&t,TIME_UTC);return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
#endif
}
static void build_sample(sample *s, workload w, unsigned phase, unsigned i, uint32_t *r, uint32_t *labels) {
    unsigned j,k,lo=phase*64u, hi=lo+64u; int positive=0;
    s->n=(uint8_t)(phase==2u?17u+rng_next(r)%8u:12u+rng_next(r)%5u);
    for(j=0;j<s->n;++j){uint8_t v;int dup;do{dup=0;v=(uint8_t)(lo+rng_next(r)%64u);for(k=0;k<j;++k)if(s->x[k]==v){dup=1;break;}}while(dup);s->x[j]=v;}
    if(w==W_MONOTONIC){positive=(i&1u)==0u;for(j=0;j<s->n;++j)for(k=j+1u;k<s->n;++k)if(s->x[j]>s->x[k]){uint8_t t=s->x[j];s->x[j]=s->x[k];s->x[k]=t;}if(!positive)for(j=0;j<s->n/2u;++j){uint8_t t=s->x[j];s->x[j]=s->x[s->n-1u-j];s->x[s->n-1u-j]=t;}s->y=positive?AA_ACCEPT:AA_REJECT;s->ambiguous=0;return;}
    if(w==W_ALTERNATING){uint8_t low,high;positive=(i&1u)==0u;if(positive){low=(uint8_t)(lo+rng_next(r)%64u);do{high=(uint8_t)(lo+rng_next(r)%64u);}while(high==low);if(low>high){uint8_t t=low;low=high;high=t;}for(j=0;j<s->n;++j)s->x[j]=(uint8_t)((j&1u)?high:low);}else{for(j=0;j<s->n;++j)for(k=j+1u;k<s->n;++k)if(s->x[j]>s->x[k]){uint8_t t=s->x[j];s->x[j]=s->x[k];s->x[k]=t;}}s->y=positive?AA_ACCEPT:AA_REJECT;s->ambiguous=0;return;}
    if(w==W_EVENT_TRACE){positive=(i&1u)==0u;if(positive)s->x[0]=s->x[s->n-1u];s->y=positive?AA_ACCEPT:AA_REJECT;s->ambiguous=0;return;}
    if(w==W_PARITY){unsigned p=0;for(j=0;j<s->n;++j)p^=(unsigned)(s->x[j]&1u);s->y=p?AA_ACCEPT:AA_REJECT;s->ambiguous=0;return;}
    if(w==W_RANDOM){s->y=(rng_next(labels)&1u)?AA_ACCEPT:AA_REJECT;s->ambiguous=0;return;}
    if(w==W_AMBIGUOUS){s->x[0]=s->x[s->n-1u];s->y=(rng_next(labels)&1u)?AA_ACCEPT:AA_REJECT;s->ambiguous=1;return;}
    if(w==W_ADV_INTERIOR){if(i%2u==0u){s->x[0]=s->x[s->n-1u];positive=1;}else{s->x[1]=s->x[s->n-2u];positive=0;}}
    else if(w==W_ADVERSARIAL){
        if(i%2u==0u){s->x[s->n/2u]=s->x[s->n/2u-1u];positive=0;}
        else {s->x[0]=s->x[s->n-1u];positive=1;}
    } else {
        positive=(i%2u)==0u;
        if(positive)s->x[0]=s->x[s->n-1u];
        if(w==W_REVERSAL&&((phase==0u&&i>=TRAIN_N/2u)||phase==2u))positive=!positive;
        if(w==W_NOISY&&phase==0u&&i%10u==0u)positive=!positive;
        if(w==W_NOISY&&phase==2u&&positive){for(j=1u;j+1u<s->n;j+=3u)s->x[j]=(uint8_t)(hi-1u-(j%64u));}
    }
    s->y=positive?AA_ACCEPT:AA_REJECT;s->ambiguous=0;
}
static void score_one(score *s, aa_outcome o, const sample *x){
    ++s->total;
    if(x->ambiguous){++s->amb_n;if(o==AA_UNKNOWN)++s->amb_unknown;else{++s->amb_bad;++s->classified;if(o==AA_PREDICT_ACCEPT)++s->fa;else ++s->fr;}return;}
    if(o==AA_UNKNOWN)return;
    ++s->classified;
    if(o==(x->y==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT))++s->correct;
    else if(o==AA_PREDICT_ACCEPT)++s->fa;else ++s->fr;
}
static aa_outcome query_trie(aa_context *m,const sample *s){aa_result r;assert(aa_classify(m,s->x,s->n,&r)==AA_OK);return r.outcome;}
static aa_outcome query_gen(aa_gen_context *m,const sample *s){aa_result r;assert(aa_gen_classify(m,s->x,s->n,&r)==AA_OK);return r.outcome;}
static aa_outcome query_sub(aa_subseq_context *m,const sample *s){aa_result r;assert(aa_subseq_classify(m,s->x,s->n,&r)==AA_OK);return r.outcome;}
static aa_outcome query_rel(aa_rel_context *m,const sample *s){aa_result r;assert(aa_rel_classify(m,s->x,s->n,&r)==AA_OK);return r.outcome;}
static void report(const char *model,workload w,const score *s,size_t arena,size_t required,uint32_t cap,uint32_t live,uint32_t capfail,uint64_t train_ns,uint64_t query_ns){
    unsigned acc=s->total?(s->correct+s->amb_unknown)*1000u/s->total:0u;
    unsigned cov=s->total?s->classified*1000u/s->total:0u;
    unsigned cond=s->classified?s->correct*1000u/s->classified:0u;
    printf("compose model=%s workload=%s n=%u accuracy_pm=%u conditional_pm=%u coverage_pm=%u unknown_pm=%u false_accept=%u false_reject=%u ambiguous=%u ambiguous_false=%u ambiguous_unknown=%u arena_budget=%zu arena_bytes=%zu capacity=%u live=%u capacity_failures=%u train_ns_op=%llu classify_ns_op=%llu\n",model,wn[w],s->total,acc,cond,cov,1000u-cov,s->fa,s->fr,s->amb_n,s->amb_bad,s->amb_unknown,arena,required,cap,live,capfail,(unsigned long long)train_ns,(unsigned long long)query_ns);
}
static void unit_checks(void){
    aa_rel_context m;aa_result r;size_t bytes,al;void *arena;uint32_t used,calls;unsigned i;uint8_t a[12]={3,20,7,40,9,60,11,80,13,100,15,3},b[12];for(i=0;i<12u;++i)b[i]=(uint8_t)(a[i]+120u);
    assert(aa_rel_memory_requirements(512u,&bytes,&al)==AA_OK);arena=malloc(bytes);assert(arena);
    assert(aa_rel_init(&m,arena,bytes,512u,MAX_LEN,3u,85u)==AA_OK);
    assert(aa_rel_train(&m,a,sizeof(a),AA_ACCEPT)==AA_OK);assert(aa_rel_train(&m,a,sizeof(a),AA_ACCEPT)==AA_OK);assert(aa_rel_train(&m,a,sizeof(a),AA_ACCEPT)==AA_OK);
    assert(aa_rel_classify(&m,b,sizeof(b),&r)==AA_OK&&r.outcome==AA_PREDICT_ACCEPT);
    assert(aa_rel_classify(&m,NULL,0u,&r)==AA_OK&&r.outcome==AA_UNKNOWN);
    assert(aa_rel_stats(&m,&used,&calls)==AA_OK&&used>0u&&calls==3u);
    free(arena);
}
static void differential_checks(void){
    aa_rel_context m;aa_result actual;size_t bytes,al;void *arena;uint16_t ac[432]={0},rc[432]={0};uint8_t x[MAX_LEN],seen[432];uint32_t seed=UINT32_C(0x6d2b79f5),i,trained=0u,checked=0u;uint16_t ea,er;
    assert(aa_rel_memory_requirements(512u,&bytes,&al)==AA_OK);arena=malloc(bytes);assert(arena);assert(aa_rel_init(&m,arena,bytes,512u,MAX_LEN,3u,85u)==AA_OK);
    for(i=0;i<100000u;++i){size_t n=1u+rng_next(&seed)%MAX_LEN,j;for(j=0;j<n;++j)x[j]=(uint8_t)rng_next(&seed);ref_extract(x,n,seen);
        if((rng_next(&seed)%4u)!=0u){aa_label y=(rng_next(&seed)&1u)?AA_ACCEPT:AA_REJECT;assert(aa_rel_train(&m,x,n,y)==AA_OK);for(j=0;j<432u;++j)if(seen[j]){uint16_t *c=y==AA_ACCEPT?&ac[j]:&rc[j];if(*c<UINT16_MAX)++*c;}++trained;}
        else{aa_outcome expected=ref_classify(seen,ac,rc,&ea,&er);assert(aa_rel_classify(&m,x,n,&actual)==AA_OK);assert(actual.outcome==expected&&actual.accept_count==ea&&actual.reject_count==er);++checked;}
    }
    {uint32_t used,calls,expected_used=0u;for(i=0;i<432u;++i)if(ac[i]||rc[i])++expected_used;assert(aa_rel_stats(&m,&used,&calls)==AA_OK&&used==expected_used&&calls==trained);}
    printf("relational_differential train=%u classify=%u PASS=1\n",trained,checked);free(arena);
}
int main(void){
    unsigned wi,si;unit_checks();differential_checks();
    for(wi=0;wi<W_COUNT;++wi)for(si=0;si<SEEDS;++si){
        sample *tr=(sample*)calloc(TRAIN_N,sizeof(*tr)),*te=(sample*)calloc(TEST_N,sizeof(*te));uint32_t r=seeds[si]|1u,lr=(seeds[si]^UINT32_C(0x7f4a7c15))|1u;unsigned i;uint64_t t0,t1;size_t tb,ta,ra,sb,sa,gb,ga,r16b,r64b,r512b,subb,bib;uint32_t tcap=2u,scap=1u,gcap=2u;aa_config cfg={2u,MAX_LEN,1u,0u,1u};
        void *mem[7];aa_context trie;aa_rel_context rel16,rel64,rel512;aa_subseq_context sub;aa_gen_context bigram,boundary;score st={0},sr16={0},sr64={0},sr512={0},ss={0},sg={0},sp={0};uint32_t live=0u,unused=0u,rlive=0u,r16live=0u,r64live=0u,sublive=0u;aa_stats_data stats;
        assert(tr&&te);
        for(i=0;i<TRAIN_N;++i)build_sample(&tr[i],(workload)wi,0u,i,&r,&lr);
        for(i=0;i<TEST_N;++i)build_sample(&te[i],(workload)wi,2u,i,&r,&lr);
        for(i=0;i<TRAIN_N;++i){unsigned j;assert(tr[i].n<=16u);for(j=0;j<TEST_N;++j)assert(tr[i].n!=te[j].n||memcmp(tr[i].x,te[j].x,tr[i].n)!=0);}
        for(i=0;i<TEST_N;++i)assert(te[i].n>=17u);
        while(tcap<UINT32_MAX){aa_config c={tcap+1u,MAX_LEN,1u,0u,1u};size_t z,a;if(aa_memory_requirements(&c,&z,&a)!=AA_OK||z>BUDGET)break;++tcap;}
        cfg.max_states=tcap;assert(aa_memory_requirements(&cfg,&tb,&ta)==AA_OK);
        while(scap<UINT32_MAX){size_t z,a;if(aa_subseq_memory_requirements(scap+1u,&z,&a)!=AA_OK||z>BUDGET)break;++scap;}
        while(gcap<UINT32_MAX){size_t z,a;if(aa_gen_memory_requirements(AA_GEN_CONTEXT2,gcap+1u,&z,&a)!=AA_OK||z>BUDGET)break;++gcap;}
        assert(aa_gen_memory_requirements(AA_GEN_CONTEXT2,gcap,&gb,&ga)==AA_OK);assert(aa_gen_memory_requirements(AA_GEN_BIDIRECTIONAL_CONFIDENCE,gcap,&bib,&ga)==AA_OK&&bib<=BUDGET);
        assert(aa_rel_memory_requirements(16u,&r16b,&ra)==AA_OK);assert(aa_rel_memory_requirements(64u,&r64b,&sa)==AA_OK);assert(aa_rel_memory_requirements(512u,&r512b,&sb)==AA_OK);
        assert(aa_subseq_memory_requirements(scap,&subb,&sa)==AA_OK);
        for(i=0;i<7u;++i){mem[i]=malloc(BUDGET);assert(mem[i]);}
        assert(aa_init(&trie,mem[0],BUDGET,&cfg)==AA_OK);assert(aa_rel_init(&rel16,mem[1],BUDGET,16u,MAX_LEN,3u,85u)==AA_OK);assert(aa_rel_init(&rel64,mem[2],BUDGET,64u,MAX_LEN,3u,85u)==AA_OK);assert(aa_rel_init(&rel512,mem[3],BUDGET,512u,MAX_LEN,3u,85u)==AA_OK);
        assert(aa_subseq_init(&sub,mem[4],BUDGET,scap,MAX_LEN,3u,85u)==AA_OK);
        assert(aa_gen_init(&bigram,mem[5],BUDGET,AA_GEN_CONTEXT2,gcap,MAX_LEN)==AA_OK);
        assert(aa_gen_init(&boundary,mem[6],BUDGET,AA_GEN_BIDIRECTIONAL_CONFIDENCE,gcap,MAX_LEN)==AA_OK);
#define TRAIN_ONE(MODEL,CALL,FAILS) do{t0=tick();for(i=0;i<TRAIN_N;++i){aa_status z=(CALL);if(z==AA_CAPACITY)++(FAILS);else assert(z==AA_OK);}t1=tick();(MODEL)=(t1-t0)/TRAIN_N;}while(0)
        {uint64_t tt,tr16,tr64,tr512,ts,tg,tp,qt,q16,q64,q512,qs,qg,qp;uint32_t ft=0u,f16=0u,f64=0u,f512=0u,fs=0u,fg=0u,fp=0u;TRAIN_ONE(tt,aa_train(&trie,tr[i].x,tr[i].n,tr[i].y),ft);TRAIN_ONE(tr16,aa_rel_train(&rel16,tr[i].x,tr[i].n,tr[i].y),f16);TRAIN_ONE(tr64,aa_rel_train(&rel64,tr[i].x,tr[i].n,tr[i].y),f64);TRAIN_ONE(tr512,aa_rel_train(&rel512,tr[i].x,tr[i].n,tr[i].y),f512);TRAIN_ONE(ts,aa_subseq_train(&sub,tr[i].x,tr[i].n,tr[i].y),fs);TRAIN_ONE(tg,aa_gen_train(&bigram,tr[i].x,tr[i].n,tr[i].y),fg);TRAIN_ONE(tp,aa_gen_train(&boundary,tr[i].x,tr[i].n,tr[i].y),fp);
#define QUERY_ONE(MODEL,EXPR,DEST) do{t0=tick();for(i=0;i<TEST_N;++i)score_one(&(DEST),(EXPR),&te[i]);t1=tick();(MODEL)=(t1-t0)/TEST_N;}while(0)
        QUERY_ONE(qt,query_trie(&trie,&te[i]),st);QUERY_ONE(q16,query_rel(&rel16,&te[i]),sr16);QUERY_ONE(q64,query_rel(&rel64,&te[i]),sr64);QUERY_ONE(q512,query_rel(&rel512,&te[i]),sr512);QUERY_ONE(qs,query_sub(&sub,&te[i]),ss);QUERY_ONE(qg,query_gen(&bigram,&te[i]),sg);QUERY_ONE(qp,query_gen(&boundary,&te[i]),sp);
#undef QUERY_ONE
        assert(aa_stats(&trie,&stats)==AA_OK);live=stats.live_states;assert(aa_rel_stats(&rel16,&r16live,&unused)==AA_OK);assert(aa_rel_stats(&rel64,&r64live,&unused)==AA_OK);assert(aa_rel_stats(&rel512,&rlive,&unused)==AA_OK);assert(aa_subseq_stats(&sub,&sublive,&unused)==AA_OK);
        report("prefix_trie_exact",(workload)wi,&st,BUDGET,tb,tcap,live,ft,tt,qt);report("relational_tuples_16",(workload)wi,&sr16,BUDGET,r16b,16u,r16live,f16,tr16,q16);report("relational_tuples_64",(workload)wi,&sr64,BUDGET,r64b,64u,r64live,f64,tr64,q64);report("relational_tuples_512",(workload)wi,&sr512,BUDGET,r512b,512u,rlive,f512,tr512,q512);report("subsequence_ngram_1_4",(workload)wi,&ss,BUDGET,subb,scap,sublive,fs,ts,qs);report("position_independent_bigram",(workload)wi,&sg,BUDGET,gb,gcap,0u,fg,tg,qg);report("boundary_confidence",(workload)wi,&sp,BUDGET,bib,gcap,0u,fp,tp,qp);}
        for(i=0;i<7u;++i)free(mem[i]);
        free(tr);free(te);
    }
    return 0;
}
