#include "aa_representation.h"
#include "aa_hierarchical.h"
#include "aa_relational.h"
#include "aa_stream_relation.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SEEDS 10u
#define TRAIN 160u
#define TEST 192u
#define MAXLEN 24u
#define BUDGET 8192u
#define CANDIDATES 3u

typedef struct { uint8_t x[MAXLEN], n; aa_label y; } sample;
typedef struct { uint32_t tp, tn, fa, fr, unk, total; } score;
static const uint32_t seed_list[SEEDS]={0x123u,0x9182u,0x5eedu,0xabcdu,0x73u,0x45a1u,0x921u,0xdeadbeefu,0x7f4a7c15u,0x8f9d3a71u};
static uint32_t rng(uint32_t *s){uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;return *s=x;}

static void make_component(uint8_t out[4],unsigned id,unsigned family,uint32_t *r){
    /* Components are learned from values in each run; no candidate knows these byte codes. */
    (void)r;out[0]=(uint8_t)(family+id*8u);out[1]=(uint8_t)(out[0]+2u);
    out[2]=(uint8_t)(out[1]+3u);out[3]=(uint8_t)(out[2]+2u);
}
static void make_sample(sample *o,unsigned task,unsigned split,unsigned mode,unsigned ix,uint32_t *r,uint32_t *labels){
    uint8_t a[4][4],b[4][4];unsigned family=mode?128u:0u,ai,bi,rev=0u;size_t n=0u;
    for(unsigned k=0;k<4u;++k){make_component(a[k],k,family,r);make_component(b[k],k+4u,family+48u,r);}
    ai=ix%4u;bi=(ix/4u+1u)%4u;
    switch(task){
    case 0: /* held-out Cartesian component pairs; train uses diagonal pairs */
        if(split==0u){ai=ix%4u;bi=ai;}else{ai=ix%4u;bi=(ai+1u+(ix/4u)%3u)%4u;}
        rev=(rng(r)&1u)!=0u;o->y=rev?AA_REJECT:AA_ACCEPT;break;
    case 1: /* nested/repeated component sequences */
        rev=(ix%2u)!=0u;o->y=rev?AA_REJECT:AA_ACCEPT;break;
    case 2: /* long-distance order */
        rev=(ix%2u)!=0u;o->y=rev?AA_REJECT:AA_ACCEPT;break;
    case 3: /* noisy labels and input symbols */
        rev=(ix%2u)!=0u;o->y=rev?AA_REJECT:AA_ACCEPT;break;
    case 4: /* reversal: train maps forward to ACCEPT, test reverses */
        rev=split==2u?1u:0u;o->y=rev?AA_REJECT:AA_ACCEPT;break;
    case 5: o->y=(rng(labels)&1u)?AA_ACCEPT:AA_REJECT;rev=(rng(r)&1u)!=0u;break;
    case 6: o->y=(ix&1u)?AA_REJECT:AA_ACCEPT;rev=0u;break; /* contradictory same sequence below */
    case 7: /* embedded event constraint, components are event pairs */
        rev=(ix%2u)!=0u;o->y=rev?AA_REJECT:AA_ACCEPT;break;
    case 8: /* adversarial repeated terminal component reverses the apparent order rule */
        rev=(ix%2u)!=0u;o->y=rev?AA_ACCEPT:AA_REJECT;break;
    default: o->y=AA_REJECT;break;
    }
    if(task==6u){ai=0u;bi=0u;rev=0u;}
    /* A B or B A separated by variable filler; nested task repeats one learned motif. */
    if(rev){memcpy(o->x+n,b[bi],4u);n+=4u;}else{memcpy(o->x+n,a[ai],4u);n+=4u;}
    if(task==1u){memcpy(o->x+n,a[ai],4u);n+=4u;}
    unsigned gap=task==2u?8u+(ix%4u):(split?split*3u:1u)+(ix%2u);
    for(unsigned k=0;k<gap;++k)o->x[n++]=(uint8_t)(family+112u+(rng(r)%32u));
    if(rev){memcpy(o->x+n,a[ai],4u);n+=4u;}else{memcpy(o->x+n,b[bi],4u);n+=4u;}
    if(task==1u){memcpy(o->x+n,a[ai],4u);n+=4u;}
    if(task==7u){o->x[0]=(uint8_t)(family+1u);o->x[1]=(uint8_t)(family+4u);o->x[n-4u]=(uint8_t)(family+2u);o->x[n-3u]=(uint8_t)(family+5u);}
    if(task==6u){n=12u;o->x[0]=20u;o->x[1]=21u;o->x[2]=22u;o->x[3]=23u;for(unsigned k=4u;k<8u;++k)o->x[k]=(uint8_t)(40u+k);o->x[8]=48u;o->x[9]=49u;o->x[10]=50u;o->x[11]=51u;}
    if(task==8u){if(!rev)memcpy(o->x+n,a[ai],4u);else memcpy(o->x+n,b[bi],4u);n+=4u;}
    if(task==3u&&split==0u&&(rng(r)%5u)==0u)o->y=o->y==AA_ACCEPT?AA_REJECT:AA_ACCEPT;
    if(task==3u&&split!=0u&&(rng(r)%8u)==0u)o->x[rng(r)%n]^=1u;
    o->n=(uint8_t)n;
}
static uint64_t hash_bytes(const uint8_t *x,size_t n){uint64_t h=UINT64_C(1469598103934665603);for(size_t i=0;i<n;++i){h^=x[i];h*=UINT64_C(1099511628211);}return h;}
static void score_add(score *s,aa_outcome p,aa_label y){++s->total;if(p==AA_UNKNOWN){++s->unk;return;}if(p==AA_PREDICT_ACCEPT){if(y==AA_ACCEPT)++s->tp;else ++s->fa;}else if(y==AA_REJECT)++s->tn;else ++s->fr;}
static int same_sample(const sample *a,const sample *b){return a->n==b->n&&!memcmp(a->x,b->x,a->n);}
static void preservation_tests(void){
    uint8_t x[2][8]={{1,2,3,2,1,8,9,10},{1,2,1,2,1,8,9,10}};
    uint64_t firstlast[2],unigrams[2],transition_bag[2];
    for(unsigned z=0;z<2u;++z){firstlast[z]=((uint64_t)x[z][0]<<32)|x[z][7];uint8_t seen[256]={0},tr[7];for(unsigned i=0;i<8u;++i)seen[x[z][i]]=1u;unigrams[z]=hash_bytes(seen,sizeof(seen));for(unsigned i=0;i<7u;++i)tr[i]=(uint8_t)(x[z][i]<x[z][i+1u]?0u:x[z][i]==x[z][i+1u]?1u:2u);for(unsigned i=0;i<7u;++i)for(unsigned j=i+1u;j<7u;++j)if(tr[i]>tr[j]){uint8_t t=tr[i];tr[i]=tr[j];tr[j]=t;}transition_bag[z]=hash_bytes(tr,sizeof(tr));}
    assert(firstlast[0]==firstlast[1]);assert(unigrams[0]!=unigrams[1]);assert(transition_bag[0]==transition_bag[1]);
    /* Counterfactual reversal has the same symbol multiset and boundaries after padding. */
    {uint8_t p[]={20,21,22,23,24,25},q[]={24,25,22,23,20,21};uint8_t sp[256]={0},sq[256]={0};for(unsigned i=0;i<6u;++i){sp[p[i]]++;sq[q[i]]++;}assert(memcmp(sp,sq,sizeof(sp))==0);}
    puts("representation_counterexamples previous_boundary_collision=1 previous_relation_bag_collision=1 previous_subsequence_order_loss=1 PASS=1");
}
static void exact_and_capacity_tests(void){
    size_t bytes,align;void *raw,*mem;aa_rep_context c;aa_result r;uint8_t s[]={1,2,3,4};aa_rep_stats_data st;
    assert(aa_rep_memory_requirements(AA_REP_PREDICTIVE_DFA,&bytes,&align)==AA_OK);raw=malloc(bytes+align);assert(raw);mem=(void*)(((uintptr_t)raw+align-1u)&~(uintptr_t)(align-1u));
    assert(aa_rep_init(&c,mem,bytes,AA_REP_PREDICTIVE_DFA,1u,85u,64u)==AA_OK);
    assert(aa_rep_train(&c,s,sizeof(s),AA_ACCEPT)==AA_OK);assert(aa_rep_classify(&c,s,sizeof(s),&r)==AA_OK);if(r.outcome!=AA_PREDICT_ACCEPT){fprintf(stderr,"predictive first exact got=%d counts=%u/%u\\n",(int)r.outcome,r.accept_count,r.reject_count);abort();}
    assert(aa_rep_train(&c,s,sizeof(s),AA_REJECT)==AA_OK);assert(aa_rep_classify(&c,s,sizeof(s),&r)==AA_OK&&r.outcome==AA_UNKNOWN);
    free(raw);
    assert(aa_rep_memory_requirements(AA_REP_PREDICTIVE_DFA,&bytes,&align)==AA_OK);raw=malloc(bytes+align);assert(raw);mem=(void*)(((uintptr_t)raw+align-1u)&~(uintptr_t)(align-1u));
    assert(aa_rep_init(&c,mem,bytes,AA_REP_PREDICTIVE_DFA,1u,85u,2u)==AA_OK);assert(aa_rep_train(&c,s,sizeof(s),AA_ACCEPT)==AA_CAPACITY);
    assert(aa_rep_stats(&c,&st)==AA_OK&&st.incomplete);assert(aa_rep_classify(&c,s,sizeof(s),&r)==AA_OK&&r.outcome==AA_UNKNOWN);free(raw);
}
static void api_boundary_tests(void){
    for(unsigned kind=AA_REP_GRAMMAR;kind<=AA_REP_PREDICTIVE_DFA;++kind){size_t n,a;void *raw,*arena;aa_rep_context c;aa_rep_stats_data st;aa_result r;uint8_t sample[33]={0};aa_rep_kind k=(aa_rep_kind)kind;assert(aa_rep_memory_requirements(k,&n,&a)==AA_OK);raw=malloc(n+a+2u);assert(raw);arena=(void*)(((uintptr_t)raw+a-1u)&~(uintptr_t)(a-1u));assert(aa_rep_init(&c,arena,n-1u,k,1u,80u,16u)==AA_ARENA_TOO_SMALL);if(a>1u)assert(aa_rep_init(&c,(uint8_t*)arena+1u,n,k,1u,80u,16u)==AA_ALIGNMENT);assert(aa_rep_init(&c,arena,n,k,1u,80u,16u)==AA_OK);assert(aa_rep_train(&c,NULL,1u,AA_ACCEPT)==AA_INVALID_ARGUMENT);assert(aa_rep_train(&c,sample,sizeof(sample),AA_ACCEPT)==AA_INVALID_ARGUMENT);assert(aa_rep_train(&c,sample,1u,(aa_label)0)==AA_INVALID_ARGUMENT);assert(aa_rep_classify(&c,NULL,1u,&r)==AA_INVALID_ARGUMENT);assert(aa_rep_classify(&c,sample,sizeof(sample),&r)==AA_INVALID_ARGUMENT);assert(aa_rep_classify(&c,sample,0u,NULL)==AA_INVALID_ARGUMENT);assert(aa_rep_reset(&c)==AA_OK);assert(aa_rep_stats(&c,&st)==AA_OK&&st.learned_symbols==0u&&st.learned_rules==0u&&st.incomplete==0u);assert(aa_rep_classify(&c,NULL,0u,&r)==AA_OK&&r.outcome==AA_UNKNOWN);free(raw);}
}
static void reference_dfa_tests(void){
    typedef struct{uint8_t x[MAXLEN],n;uint16_t a,r;} ref_item;
    ref_item ref[256];unsigned nr=0u;uint32_t state=0x72a5u;size_t bytes,align;void *raw,*mem;aa_rep_context c;aa_result got;uint64_t checks=0u;
    assert(aa_rep_memory_requirements(AA_REP_PREDICTIVE_DFA,&bytes,&align)==AA_OK);raw=malloc(bytes+align);assert(raw);mem=(void*)(((uintptr_t)raw+align-1u)&~(uintptr_t)(align-1u));assert(aa_rep_init(&c,mem,bytes,AA_REP_PREDICTIVE_DFA,1u,85u,128u)==AA_OK);
    for(unsigned i=0;i<20u;++i){uint8_t x[8];size_t n=2u+rng(&state)%6u;for(size_t j=0;j<n;++j)x[j]=(uint8_t)(rng(&state)%8u);aa_label y=(rng(&state)&1u)?AA_ACCEPT:AA_REJECT;assert(aa_rep_train(&c,x,n,y)==AA_OK);unsigned k;for(k=0;k<nr;++k)if(ref[k].n==n&&!memcmp(ref[k].x,x,n))break;if(k==nr){memcpy(ref[nr].x,x,n);ref[nr].n=(uint8_t)n;ref[nr].a=ref[nr].r=0u;++nr;}uint16_t *v=y==AA_ACCEPT?&ref[k].a:&ref[k].r;if(*v<UINT16_MAX)++*v;}
    for(unsigned k=0;k<nr;++k){aa_outcome expected=ref[k].a==ref[k].r?AA_UNKNOWN:ref[k].a>ref[k].r?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT;assert(aa_rep_classify(&c,ref[k].x,ref[k].n,&got)==AA_OK);assert(got.outcome==expected&&got.accept_count==ref[k].a&&got.reject_count==ref[k].r);++checks;}
    printf("predictive_dfa_independent_exact_reference checks=%llu unique=%u PASS=1\n",(unsigned long long)checks,nr);free(raw);
}

enum { M_TRIE, M_STREAM, M_SUFFIX, M_RELATIONAL, M_GRAMMAR, M_PHRASES, M_PREDICTIVE, M_COUNT };
typedef union {aa_context trie;aa_stream_context stream;aa_hier_context suffix;aa_rel_context rel;aa_rep_context rep;} model_context;
static void model_init(unsigned m,model_context *c,void *arena,size_t n,uint32_t tc,uint32_t sc,uint32_t rc){
    aa_status s;
    if(m==M_TRIE){aa_config q={tc,MAXLEN,1u,0u,1u};s=aa_init(&c->trie,arena,n,&q);}
    else if(m==M_STREAM)s=aa_stream_init(&c->stream,arena,n,sc,MAXLEN,4u,2u,80u);
    else if(m==M_SUFFIX)s=aa_hier_init(&c->suffix,arena,n,AA_HIER_DFA,2u,80u,40u);
    else if(m==M_RELATIONAL)s=aa_rel_init(&c->rel,arena,n,rc,MAXLEN,2u,80u);
    else {size_t b,a;aa_rep_kind k=(aa_rep_kind)(m-M_GRAMMAR+AA_REP_GRAMMAR);assert(aa_rep_memory_requirements(k,&b,&a)==AA_OK);s=aa_rep_init(&c->rep,arena,n,k,2u,80u,128u);}
    assert(s==AA_OK);
}
static aa_status model_train(unsigned m,model_context *c,const sample *s){
    if(m==M_TRIE)return aa_train(&c->trie,s->x,s->n,s->y);
    if(m==M_STREAM)return aa_stream_train(&c->stream,s->x,s->n,s->y);
    if(m==M_SUFFIX)return aa_hier_train(&c->suffix,s->x,s->n,s->y);
    if(m==M_RELATIONAL)return aa_rel_train(&c->rel,s->x,s->n,s->y);
    return aa_rep_train(&c->rep,s->x,s->n,s->y);
}
static aa_outcome model_query(unsigned m,const model_context *c,const sample *s){aa_result r;if(m==M_TRIE){if(aa_classify(&c->trie,s->x,s->n,&r)!=AA_OK)return AA_UNKNOWN;}else if(m==M_STREAM){if(aa_stream_classify(&c->stream,s->x,s->n,&r)!=AA_OK)return AA_UNKNOWN;}else if(m==M_SUFFIX){if(aa_hier_classify(&c->suffix,s->x,s->n,&r)!=AA_OK)return AA_UNKNOWN;}else if(m==M_RELATIONAL){if(aa_rel_classify(&c->rel,s->x,s->n,&r)!=AA_OK)return AA_UNKNOWN;}else if(aa_rep_classify(&c->rep,s->x,s->n,&r)!=AA_OK)return AA_UNKNOWN;return r.outcome;}
static size_t model_bytes(unsigned m,uint32_t cap){size_t n,a;if(m==M_TRIE){aa_config q={cap,MAXLEN,1u,0u,1u};assert(aa_memory_requirements(&q,&n,&a)==AA_OK);}else if(m==M_STREAM)assert(aa_stream_memory_requirements(cap,&n,&a)==AA_OK);else if(m==M_SUFFIX)assert(aa_hier_memory_requirements(AA_HIER_DFA,&n,&a)==AA_OK);else if(m==M_RELATIONAL)assert(aa_rel_memory_requirements(cap,&n,&a)==AA_OK);else assert(aa_rep_memory_requirements((aa_rep_kind)(m-M_GRAMMAR+AA_REP_GRAMMAR),&n,&a)==AA_OK);return n;}
static uint32_t fit_capacity(unsigned m){uint32_t cap=m==M_TRIE?2u:1u;while(cap<UINT16_MAX/2u){if(m==M_STREAM&&cap>=121u)break;uint32_t next=m==M_TRIE?cap+1u:m==M_STREAM?cap+1u:cap*2u;if(model_bytes(m,next)>BUDGET)break;cap=next;}return cap;}
static void run_campaign(void){
    static const char *names[M_COUNT]={"production_trie","stream_order4","phase6_suffix_dfa","flat_relational","online_grammar","lz_phrase_relations","predictive_dfa"};
    static const char *tasks[]={"unseen_combinations","nested_repetition","long_distance","noise","concept_reversal","random_labels","ambiguous","embedded_events","adversarial_repetition"};
    uint64_t total_train_ns[M_COUNT]={0},total_query_ns[M_COUNT]={0};uint32_t model_bytes_used[M_COUNT],cap[M_COUNT],capfail[9][2][M_COUNT]={0};score aggregate[9][2][2][M_COUNT]={0};uint16_t seed_accuracy[9][2][M_COUNT][SEEDS]={0};uint64_t collisions[3][9][2]={0},pairs[3][9][2]={0};uint64_t trained_symbols[3]={0},learned_rules[3]={0},reused[3]={0},merges[3]={0},splits[3]={0},active_states[3]={0},raw_states[3]={0};
    for(unsigned m=0;m<M_COUNT;++m){cap[m]=m==M_SUFFIX?40u:fit_capacity(m);model_bytes_used[m]=model_bytes(m,cap[m]);}
    for(unsigned task=0;task<9u;++task)for(unsigned mode=0;mode<2u;++mode)for(unsigned seed=0;seed<SEEDS;++seed){
        sample tr[TRAIN],va[TEST],te[TEST];uint32_t rr=seed_list[seed]^(task*0x9e3779b9u)^(mode*0xa511e9b3u),lr=seed_list[seed]^0x7f4a7c15u,vr=seed_list[seed]^0x5bd1e995u,vl=seed_list[seed]^0x91e10da5u,er=seed_list[seed]^0x243f6a88u,el=seed_list[seed]^0xb7e15162u;model_context c[M_COUNT];void *raw[M_COUNT],*arena[M_COUNT];int poisoned[M_COUNT]={0};
        for(unsigned i=0;i<TRAIN;++i)make_sample(&tr[i],task,0u,0u,i,&rr,&lr);
        for(unsigned i=0;i<TEST;++i){make_sample(&va[i],task,1u,0u,i,&vr,&vl);make_sample(&te[i],task,2u,mode,i,&er,&el);}
        if(task!=6u)for(unsigned i=0;i<TRAIN;++i)for(unsigned j=0;j<TEST;++j){assert(!same_sample(&tr[i],&va[j]));assert(!same_sample(&tr[i],&te[j]));}
        if(task!=6u)for(unsigned i=0;i<TEST;++i)for(unsigned j=0;j<TEST;++j)assert(!same_sample(&va[i],&te[j]));
        for(unsigned m=0;m<M_COUNT;++m){size_t n=model_bytes_used[m],a=8u;if(m==M_TRIE){aa_config q={cap[m],MAXLEN,1u,0u,1u};(void)aa_memory_requirements(&q,&n,&a);}else if(m==M_STREAM)(void)aa_stream_memory_requirements(cap[m],&n,&a);else if(m==M_SUFFIX)(void)aa_hier_memory_requirements(AA_HIER_DFA,&n,&a);else if(m==M_RELATIONAL)(void)aa_rel_memory_requirements(cap[m],&n,&a);else (void)aa_rep_memory_requirements((aa_rep_kind)(m-M_GRAMMAR+AA_REP_GRAMMAR),&n,&a);raw[m]=malloc(n+a);assert(raw[m]);arena[m]=(void*)(((uintptr_t)raw[m]+a-1u)&~(uintptr_t)(a-1u));model_init(m,&c[m],arena[m],n,cap[M_TRIE],cap[M_STREAM],cap[M_RELATIONAL]);}
        for(unsigned m=0;m<M_COUNT;++m){score held={0};clock_t z=clock();for(unsigned i=0;i<TRAIN;++i){aa_status s=model_train(m,&c[m],&tr[i]);if(s==AA_CAPACITY){poisoned[m]=1;++capfail[task][mode][m];}else assert(s==AA_OK);}total_train_ns[m]+=(uint64_t)(clock()-z)*1000000000u/CLOCKS_PER_SEC;z=clock();for(unsigned i=0;i<TEST;++i){aa_outcome p=poisoned[m]?AA_UNKNOWN:model_query(m,&c[m],&va[i]);score_add(&aggregate[task][mode][0][m],p,va[i].y);}for(unsigned i=0;i<TEST;++i){aa_outcome p=poisoned[m]?AA_UNKNOWN:model_query(m,&c[m],&te[i]);score_add(&held,p,te[i].y);score_add(&aggregate[task][mode][1][m],p,te[i].y);}seed_accuracy[task][mode][m][seed]=(uint16_t)((uint64_t)(held.tp+held.tn)*1000u/TEST);total_query_ns[m]+=(uint64_t)(clock()-z)*1000000000u/CLOCKS_PER_SEC;
            if(m>=M_GRAMMAR){unsigned k=m-M_GRAMMAR;aa_rep_stats_data st;assert(aa_rep_stats(&c[m].rep,&st)==AA_OK);trained_symbols[k]+=st.learned_symbols;learned_rules[k]+=st.learned_rules;reused[k]+=st.reuse_events;merges[k]+=st.state_merges;splits[k]+=st.state_splits;active_states[k]+=st.active_states;raw_states[k]+=st.raw_states;}
        }
        /* Representation collision probe pairs are counterfactual reversals under fixed symbols. */
        for(unsigned m=M_GRAMMAR;m<M_COUNT;++m){uint64_t sig_a,sig_b;sample p={0},q={0};unsigned k=m-M_GRAMMAR,family=mode?128u:0u;uint8_t aa[4],bb[4];make_component(aa,0u,family,&rr);make_component(bb,4u,family+48u,&rr);memcpy(p.x,aa,4u);memset(p.x+4u,(uint8_t)(family+115u),4u);memcpy(p.x+8u,bb,4u);memcpy(q.x,bb,4u);memset(q.x+4u,(uint8_t)(family+115u),4u);memcpy(q.x+8u,aa,4u);p.n=q.n=12u;assert(aa_rep_signature(&c[m].rep,p.x,p.n,&sig_a)==AA_OK);assert(aa_rep_signature(&c[m].rep,q.x,q.n,&sig_b)==AA_OK);++pairs[k][task][mode];if(sig_a==sig_b)++collisions[k][task][mode];}
        for(unsigned m=0;m<M_COUNT;++m)free(raw[m]);
    }
    for(unsigned t=0;t<9u;++t)for(unsigned mo=0;mo<2u;++mo)for(unsigned sp=0;sp<2u;++sp)for(unsigned m=0;m<M_COUNT;++m){score s=aggregate[t][mo][sp][m];uint64_t all=(uint64_t)s.total;uint32_t known=s.total-s.unk;uint32_t correct=s.tp+s.tn;uint16_t vals[SEEDS];for(unsigned q=0;q<SEEDS;++q)vals[q]=seed_accuracy[t][mo][m][q];for(unsigned q=0;q<SEEDS;++q)for(unsigned z=q+1u;z<SEEDS;++z)if(vals[z]<vals[q]){uint16_t v=vals[q];vals[q]=vals[z];vals[z]=v;}printf("phase7 task=%s split=%s alphabet=%s model=%s seeds=%u overall_pm=%u coverage_pm=%u conditional_pm=%u unknown_pm=%u false_accept=%u false_reject=%u classified=%u total=%u seed_acc_median_pm=%u seed_acc_range_pm=%u:%u capacity_failures=%u arena=%u train_ns_per_sample=%llu query_ns_per_sample=%llu\n",tasks[t],sp?"heldout":"validation",mo?"disjoint":"shared",names[m],SEEDS,(unsigned)((uint64_t)correct*1000u/all),(unsigned)((uint64_t)known*1000u/all),(unsigned)(known?(uint64_t)correct*1000u/known:0u),(unsigned)((uint64_t)s.unk*1000u/all),s.fa,s.fr,known,s.total,(unsigned)((vals[4]+vals[5])/2u),vals[0],vals[9],capfail[t][mo][m],model_bytes_used[m],(unsigned long long)(total_train_ns[m]/(SEEDS*18u*TRAIN)),(unsigned long long)(total_query_ns[m]/(SEEDS*18u*TEST*2u)));}
    for(unsigned k=0;k<CANDIDATES;++k)printf("phase7_representation model=%s mean_symbols=%llu mean_rules=%llu mean_reuse=%llu mean_raw_states=%llu mean_active_states=%llu merges=%llu splits=%llu collision_pairs=%llu collisions=%llu arena=%zu\n",names[M_GRAMMAR+k],(unsigned long long)(trained_symbols[k]/180u),(unsigned long long)(learned_rules[k]/180u),(unsigned long long)(reused[k]/180u),(unsigned long long)(raw_states[k]/180u),(unsigned long long)(active_states[k]/180u),(unsigned long long)(merges[k]/180u),(unsigned long long)(splits[k]/180u),(unsigned long long)(pairs[k][0][0]+pairs[k][0][1]),(unsigned long long)(collisions[k][0][0]+collisions[k][0][1]),(size_t)model_bytes_used[M_GRAMMAR+k]);
    puts("phase7_campaign_complete seeds=10 tasks=9 alphabet_modes=2 train=160 validation=192 heldout=192");
}
static void ablation_campaign(void){
    static const uint32_t flags[CANDIDATES]={AA_REP_ABLATE_ABSTRACTION,AA_REP_ABLATE_COMPONENT_REUSE,AA_REP_ABLATE_STATE_REFINEMENT};
    static const char *names[CANDIDATES]={"disable_grammar_abstraction","disable_phrase_reuse","disable_dfa_refinement"};
    for(unsigned k=0;k<CANDIDATES;++k){uint32_t tp=0u,tn=0u,fa=0u,fr=0u,unknown=0u,total=0u;size_t arena_bytes=0u;uint64_t learned=0u;
        for(unsigned mode=0;mode<2u;++mode)for(unsigned seed=0;seed<SEEDS;++seed){size_t n,a;aa_rep_kind kind=(aa_rep_kind)(AA_REP_GRAMMAR+k);void *raw,*arena;aa_rep_context c;sample tr[TRAIN],te[TEST];uint32_t rr=seed_list[seed]^0x67b1u^(mode*0x9e3779b9u),lr=seed_list[seed]^0x1537u,er=seed_list[seed]^0x56231u,el=seed_list[seed]^0x739u;int poisoned=0;assert(aa_rep_memory_requirements(kind,&n,&a)==AA_OK);arena_bytes=n;raw=malloc(n+a);assert(raw);arena=(void*)(((uintptr_t)raw+a-1u)&~(uintptr_t)(a-1u));assert(aa_rep_init(&c,arena,n,kind,2u,80u,128u)==AA_OK);assert(aa_rep_set_ablation(&c,flags[k])==AA_OK);for(unsigned i=0;i<TRAIN;++i)make_sample(&tr[i],0u,0u,0u,i,&rr,&lr);for(unsigned i=0;i<TEST;++i)make_sample(&te[i],0u,2u,mode,i,&er,&el);for(unsigned i=0;i<TRAIN;++i){aa_status s=aa_rep_train(&c,tr[i].x,tr[i].n,tr[i].y);if(s==AA_CAPACITY)poisoned=1;else assert(s==AA_OK);}aa_rep_stats_data st;assert(aa_rep_stats(&c,&st)==AA_OK);learned+=st.learned_symbols;for(unsigned i=0;i<TEST;++i){aa_result r;aa_outcome p=poisoned?AA_UNKNOWN:(aa_rep_classify(&c,te[i].x,te[i].n,&r)==AA_OK?r.outcome:AA_UNKNOWN);++total;if(p==AA_UNKNOWN)++unknown;else if(p==AA_PREDICT_ACCEPT){if(te[i].y==AA_ACCEPT)++tp;else ++fa;}else if(te[i].y==AA_REJECT)++tn;else ++fr;}free(raw);}
        uint32_t classified=total-unknown,correct=tp+tn;printf("phase7_ablation=%s seeds=10 heldout=%u overall_pm=%u coverage_pm=%u conditional_pm=%u unknown_pm=%u false_accept=%u false_reject=%u mean_learned=%llu arena=%zu\n",names[k],total,(unsigned)((uint64_t)correct*1000u/total),(unsigned)((uint64_t)classified*1000u/total),(unsigned)(classified?(uint64_t)correct*1000u/classified:0u),(unsigned)((uint64_t)unknown*1000u/total),fa,fr,(unsigned long long)(learned/20u),arena_bytes);
    }
}
static void deterministic_replay_tests(void){
    for(unsigned k=0;k<2u;++k){aa_rep_kind kind=(aa_rep_kind)(AA_REP_GRAMMAR+k);size_t n,a;void *raw1,*raw2,*m1,*m2;aa_rep_context c1,c2;uint32_t r1=0x6157u,l1=0x781u;assert(aa_rep_memory_requirements(kind,&n,&a)==AA_OK);raw1=malloc(n+a);raw2=malloc(n+a);assert(raw1&&raw2);m1=(void*)(((uintptr_t)raw1+a-1u)&~(uintptr_t)(a-1u));m2=(void*)(((uintptr_t)raw2+a-1u)&~(uintptr_t)(a-1u));assert(aa_rep_init(&c1,m1,n,kind,2u,80u,128u)==AA_OK);assert(aa_rep_init(&c2,m2,n,kind,2u,80u,128u)==AA_OK);for(unsigned i=0;i<60u;++i){sample s;uint64_t h1,h2;make_sample(&s,i%8u,0u,0u,i,&r1,&l1);assert(aa_rep_train(&c1,s.x,s.n,s.y)==aa_rep_train(&c2,s.x,s.n,s.y));assert(aa_rep_signature(&c1,s.x,s.n,&h1)==AA_OK);assert(aa_rep_signature(&c2,s.x,s.n,&h2)==AA_OK);assert(h1==h2);}free(raw1);free(raw2);}
    puts("representation_deterministic_replay seeds=2 models=2 PASS=1");
}
static void confidence_grid(void){
    static const uint16_t support[]={2u,3u,4u};static const uint8_t purity[]={80u,90u,95u};static const unsigned tasks[]={0u,1u,3u,5u,6u,8u};
    for(unsigned cfg=0;cfg<3u;++cfg)for(unsigned ti=0;ti<sizeof(tasks)/sizeof(tasks[0]);++ti){score valid={0},held={0};uint32_t capfail=0u;
        for(unsigned seed=0;seed<SEEDS;++seed){size_t n,a;void *raw,*arena;aa_rep_context c;sample tr[TRAIN],va[TEST],te[TEST];uint32_t rr=seed_list[seed]^0x1873u,lr=seed_list[seed]^0x2971u,vr=seed_list[seed]^0x367u,vl=seed_list[seed]^0x81u,er=seed_list[seed]^0x5791u,el=seed_list[seed]^0x98u;int incomplete=0;assert(aa_rep_memory_requirements(AA_REP_PHRASES,&n,&a)==AA_OK);raw=malloc(n+a);assert(raw);arena=(void*)(((uintptr_t)raw+a-1u)&~(uintptr_t)(a-1u));assert(aa_rep_init(&c,arena,n,AA_REP_PHRASES,support[cfg],purity[cfg],128u)==AA_OK);for(unsigned i=0;i<TRAIN;++i)make_sample(&tr[i],tasks[ti],0u,0u,i,&rr,&lr);for(unsigned i=0;i<TEST;++i){make_sample(&va[i],tasks[ti],1u,0u,i,&vr,&vl);make_sample(&te[i],tasks[ti],2u,0u,i,&er,&el);}for(unsigned i=0;i<TRAIN;++i)if(aa_rep_train(&c,tr[i].x,tr[i].n,tr[i].y)==AA_CAPACITY){incomplete=1;++capfail;}for(unsigned i=0;i<TEST;++i){aa_result r;aa_outcome p=incomplete?AA_UNKNOWN:(aa_rep_classify(&c,va[i].x,va[i].n,&r)==AA_OK?r.outcome:AA_UNKNOWN);score_add(&valid,p,va[i].y);p=incomplete?AA_UNKNOWN:(aa_rep_classify(&c,te[i].x,te[i].n,&r)==AA_OK?r.outcome:AA_UNKNOWN);score_add(&held,p,te[i].y);}free(raw);}
        for(unsigned split=0;split<2u;++split){score s=split?held:valid;uint32_t classified=s.total-s.unk,correct=s.tp+s.tn;printf("phase7_confidence support=%u purity=%u task=%u split=%s seeds=10 overall_pm=%u coverage_pm=%u conditional_pm=%u unknown_pm=%u false_accept=%u false_reject=%u capacity_failures=%u\n",support[cfg],purity[cfg],tasks[ti],split?"heldout":"validation",(unsigned)((uint64_t)correct*1000u/s.total),(unsigned)((uint64_t)classified*1000u/s.total),(unsigned)(classified?(uint64_t)correct*1000u/classified:0u),(unsigned)((uint64_t)s.unk*1000u/s.total),s.fa,s.fr,capfail);}
    }
}
static void counterfactual_composition_campaign(void){
    for(unsigned ablated=0;ablated<2u;++ablated){uint32_t tp=0u,tn=0u,fa=0u,fr=0u,unknown=0u,total=0u;uint16_t per_seed[SEEDS]={0};
        for(unsigned seed=0;seed<SEEDS;++seed){size_t n,a;void *raw,*arena;aa_rep_context c;uint32_t rr=seed_list[seed]^0x451u,lr=seed_list[seed]^0x791u;assert(aa_rep_memory_requirements(AA_REP_PHRASES,&n,&a)==AA_OK);raw=malloc(n+a);assert(raw);arena=(void*)(((uintptr_t)raw+a-1u)&~(uintptr_t)(a-1u));assert(aa_rep_init(&c,arena,n,AA_REP_PHRASES,2u,80u,128u)==AA_OK);if(ablated)assert(aa_rep_set_ablation(&c,AA_REP_ABLATE_COMPONENT_REUSE)==AA_OK);for(unsigned i=0;i<TRAIN;++i){sample s;make_sample(&s,0u,0u,0u,i,&rr,&lr);aa_status z=aa_rep_train(&c,s.x,s.n,s.y);assert(z==AA_OK||z==AA_CAPACITY);}
            for(unsigned ai=0;ai<4u;++ai)for(unsigned bi=0;bi<4u;++bi)if(ai!=bi)for(unsigned reverse=0;reverse<2u;++reverse){uint8_t aa[4],bb[4],x[12];aa_result r;make_component(aa,ai,0u,&rr);make_component(bb,bi,48u,&rr);if(reverse){memcpy(x,bb,4u);memcpy(x+8u,aa,4u);}else{memcpy(x,aa,4u);memcpy(x+8u,bb,4u);}x[4]=112u;x[5]=113u;x[6]=114u;x[7]=115u;aa_label y=reverse?AA_REJECT:AA_ACCEPT;aa_outcome p=aa_rep_classify(&c,x,sizeof(x),&r)==AA_OK?r.outcome:AA_UNKNOWN;++total;if(p==AA_UNKNOWN)++unknown;else if((p==AA_PREDICT_ACCEPT)==(y==AA_ACCEPT)){++per_seed[seed];if(y==AA_ACCEPT)++tp;else ++tn;}else if(p==AA_PREDICT_ACCEPT)++fa;else ++fr;}
            free(raw);
        }
        uint32_t known=total-unknown,min=per_seed[0],max=per_seed[0];for(unsigned i=1;i<SEEDS;++i){if(per_seed[i]<min)min=per_seed[i];if(per_seed[i]>max)max=per_seed[i];}printf("phase7_counterfactual_components reuse_ablation=%u seeds=10 pairs_per_seed=12 order_variants=2 unseen_combinations=240 accuracy_pm=%u coverage_pm=%u conditional_pm=%u unknown_pm=%u false_accept=%u false_reject=%u per_seed_correct_range=%u:%u\n",ablated,(unsigned)((uint64_t)(tp+tn)*1000u/(total?total:1u)),(unsigned)((uint64_t)known*1000u/(total?total:1u)),(unsigned)(known?(uint64_t)(tp+tn)*1000u/known:0u),(unsigned)((uint64_t)unknown*1000u/(total?total:1u)),fa,fr,min,max);
    }
}
int main(void){preservation_tests();exact_and_capacity_tests();api_boundary_tests();reference_dfa_tests();deterministic_replay_tests();run_campaign();ablation_campaign();confidence_grid();counterfactual_composition_campaign();return 0;}
