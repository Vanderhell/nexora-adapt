#define _POSIX_C_SOURCE 200809L
#include "adaptive_automata.h"
#include "aa_generalization.h"
#include "aa_subsequence.h"
#include "aa_relational.h"
#include "aa_stream_relation.h"
#include "aa_hierarchical.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define SEEDS 10u
#define TRAIN 160u
#define VALID 96u
#define TEST 192u
#define MAXLEN 24u
#define BUDGET 10272u
#define MODELS 8u
typedef enum { T_COMPOSED, T_REPEAT, T_NOISE, T_DRIFT, T_RANDOM, T_AMBIGUOUS, T_ADV, T_EVENT, T_COUNT } task;
typedef struct { uint8_t x[MAXLEN], n, amb; aa_label y; } sample;
typedef struct { uint32_t total, classified, correct, fa, fr, amb_unknown, amb_false; } score;
typedef struct { uint16_t acc,cov,cond; uint64_t train_ns,query_ns; } result;
static const uint32_t seeds[SEEDS]={UINT32_C(0x18c4a27d),UINT32_C(0x29b7d331),UINT32_C(0x3a6e12f5),UINT32_C(0x4f8190ab),UINT32_C(0x56d72319),UINT32_C(0x6c02e4b7),UINT32_C(0x7da935c1),UINT32_C(0x8f10b26d),UINT32_C(0xa3817e45),UINT32_C(0xc5e20d97)};
static const char *tn[T_COUNT]={"unseen_component_compositions","long_distance_recurrence","noisy_compositions","concept_reversal","random_labels","ambiguous","adversarial_order","embedded_events"};
static const char *mn[MODELS]={"trie","boundary","subsequence","relational","stream_order4","recurring_motifs","merged_suffix_dfa","learned_relational_compositions"};
static uint32_t rng(uint32_t *s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}
static uint64_t now_ns(void){
#ifdef _WIN32
    LARGE_INTEGER q,f;QueryPerformanceCounter(&q);QueryPerformanceFrequency(&f);return (uint64_t)q.QuadPart*UINT64_C(1000000000)/(uint64_t)f.QuadPart;
#else
    struct timespec t;(void)timespec_get(&t,TIME_UTC);return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
#endif
}
static void make_sample(sample *s,task t,unsigned phase,unsigned mode,unsigned i,uint32_t *r,uint32_t *labels){
    unsigned j;uint8_t base=(uint8_t)((mode==0u&&phase!=0u)?128u:0u);int pos=(i&1u)==0u;s->n=(uint8_t)(phase==0u?12u+rng(r)%5u:phase==1u?17u+rng(r)%4u:21u+rng(r)%4u);s->amb=0u;
    for(j=0u;j<s->n;++j)s->x[j]=(uint8_t)(base+rng(r)%64u);
    if(t==T_COMPOSED){unsigned av=base+2u,bv=base+40u,ap=2u+i%3u,bp=phase==0u?ap:2u+(i+(phase==1u?1u:2u))%3u,starta=phase==0u?1u:phase==1u?2u:3u,startb=phase==0u?7u:phase==1u?10u:13u;pos=(i%4u)<2u;if(pos){for(j=0;j<ap;++j)s->x[starta+j]=(uint8_t)(av+j);for(j=0;j<bp;++j)s->x[startb+j]=(uint8_t)(bv+bp-j-1u);}else{for(j=0;j<bp;++j)s->x[starta+j]=(uint8_t)(bv+bp-j-1u);for(j=0;j<ap;++j)s->x[startb+j]=(uint8_t)(av+j);}s->y=pos?AA_ACCEPT:AA_REJECT;return;}
    if(t==T_REPEAT){if(pos)s->x[s->n-1u]=s->x[0];s->y=pos?AA_ACCEPT:AA_REJECT;return;}
    if(t==T_NOISE){if(phase==0u&&i%10u==0u)pos=!pos;if(pos)s->x[s->n-1u]=s->x[0];if(phase&&pos)for(j=2u;j+2u<s->n;j+=4u)s->x[j]=(uint8_t)(base+rng(r)%64u);s->y=pos?AA_ACCEPT:AA_REJECT;return;}
    if(t==T_DRIFT){if(phase)pos=!pos;else if(i>=TRAIN/2u)pos=!pos;if(pos)s->x[s->n-1u]=s->x[0];s->y=pos?AA_ACCEPT:AA_REJECT;return;}
    if(t==T_RANDOM){s->y=(rng(labels)&1u)?AA_ACCEPT:AA_REJECT;return;}
    if(t==T_AMBIGUOUS){s->x[s->n-1u]=s->x[0];s->y=(rng(labels)&1u)?AA_ACCEPT:AA_REJECT;s->amb=1u;return;}
    if(t==T_ADV){if(pos){s->x[s->n-1u]=s->x[0];}else{s->x[s->n/2u]=s->x[s->n/2u-1u];}s->y=pos?AA_ACCEPT:AA_REJECT;return;}
    /* Embedded trace: accepted sequences have heartbeat(1) before reset(4),
       rejected sequences reverse them; other event IDs are randomized. */
    for(j=0u;j<s->n;++j)s->x[j]=(uint8_t)(base+(rng(r)%4u)+1u);
    if(pos){s->x[1]=1u+base;s->x[s->n-2u]=4u+base;}else{s->x[1]=4u+base;s->x[s->n-2u]=1u+base;}s->y=pos?AA_ACCEPT:AA_REJECT;
}
static void score_one(score *s,aa_outcome out,const sample *x){++s->total;if(x->amb){if(out==AA_UNKNOWN)++s->amb_unknown;else{++s->amb_false;if(out==AA_PREDICT_ACCEPT)++s->fa;else ++s->fr;}return;}if(out==AA_UNKNOWN)return;++s->classified;if(out== (x->y==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT))++s->correct;else if(out==AA_PREDICT_ACCEPT)++s->fa;else ++s->fr;}
static aa_outcome pred(unsigned m,void *ctx,const sample *s){aa_result r;aa_status st=AA_OK;switch(m){case 0:st=aa_classify((aa_context*)ctx,s->x,s->n,&r);break;case 1:st=aa_gen_classify((aa_gen_context*)ctx,s->x,s->n,&r);break;case 2:st=aa_subseq_classify((aa_subseq_context*)ctx,s->x,s->n,&r);break;case 3:st=aa_rel_classify((aa_rel_context*)ctx,s->x,s->n,&r);break;case 4:st=aa_stream_classify((aa_stream_context*)ctx,s->x,s->n,&r);break;default:st=aa_hier_classify((aa_hier_context*)ctx,s->x,s->n,&r);break;}assert(st==AA_OK);return r.outcome;}
static aa_status learn(unsigned m,void *ctx,const sample *s){switch(m){case 0:return aa_train((aa_context*)ctx,s->x,s->n,s->y);case 1:return aa_gen_train((aa_gen_context*)ctx,s->x,s->n,s->y);case 2:return aa_subseq_train((aa_subseq_context*)ctx,s->x,s->n,s->y);case 3:return aa_rel_train((aa_rel_context*)ctx,s->x,s->n,s->y);case 4:return aa_stream_train((aa_stream_context*)ctx,s->x,s->n,s->y);default:return aa_hier_train((aa_hier_context*)ctx,s->x,s->n,s->y);}}
static void init_model(unsigned m,void *ctx,void *arena,size_t bytes,uint32_t triecap,uint32_t subcap,uint32_t gencap,uint32_t relcap,aa_hier_kind hk,uint16_t hcap){if(m==0){aa_config c={triecap,MAXLEN,1u,0u,1u};assert(aa_init(ctx,arena,bytes,&c)==AA_OK);}else if(m==1)assert(aa_gen_init(ctx,arena,bytes,AA_GEN_BIDIRECTIONAL_CONFIDENCE,gencap,MAXLEN)==AA_OK);else if(m==2)assert(aa_subseq_init(ctx,arena,bytes,subcap,MAXLEN,3u,85u)==AA_OK);else if(m==3)assert(aa_rel_init(ctx,arena,bytes,relcap,MAXLEN,3u,85u)==AA_OK);else if(m==4)assert(aa_stream_init(ctx,arena,bytes,121u,MAXLEN,4u,16u,85u)==AA_OK);else assert(aa_hier_init(ctx,arena,bytes,hk,3u,85u,hcap)==AA_OK);}
static uint32_t median_u32(uint32_t v[SEEDS]){for(unsigned i=0;i<SEEDS;++i)for(unsigned j=i+1;j<SEEDS;++j)if(v[j]<v[i]){uint32_t x=v[i];v[i]=v[j];v[j]=x;}return (v[SEEDS/2u]+v[SEEDS/2u-1u])/2u;}
static uint64_t median_u64(uint64_t v[SEEDS]){for(unsigned i=0;i<SEEDS;++i)for(unsigned j=i+1;j<SEEDS;++j)if(v[j]<v[i]){uint64_t x=v[i];v[i]=v[j];v[j]=x;}return (v[SEEDS/2u]+v[SEEDS/2u-1u])/2u;}
static void report(task t,unsigned mode,unsigned m,result *r,result *vr,uint64_t fa,uint64_t fr,uint64_t unknown,uint64_t capfail,size_t arena,aa_hier_stats_data hs[SEEDS]){uint16_t lo=1001u,hi=0u;uint32_t acc[SEEDS],vacc[SEEDS],vcov[SEEDS],cov[SEEDS],cond[SEEDS],learned[SEEDS],active[SEEDS],reuse[SEEDS],refine[SEEDS],merge[SEEDS],split[SEEDS],depth[SEEDS];uint64_t train[SEEDS],query[SEEDS];for(unsigned i=0;i<SEEDS;++i){if(r[i].acc<lo)lo=r[i].acc;if(r[i].acc>hi)hi=r[i].acc;acc[i]=r[i].acc;cov[i]=r[i].cov;cond[i]=r[i].cond;vacc[i]=vr[i].acc;vcov[i]=vr[i].cov;train[i]=r[i].train_ns;query[i]=r[i].query_ns;learned[i]=hs?hs[i].learned:0u;active[i]=hs?hs[i].active:0u;reuse[i]=hs?hs[i].reuse_events:0u;refine[i]=hs?hs[i].refinements:0u;merge[i]=hs?hs[i].merges:0u;split[i]=hs?hs[i].splits:0u;depth[i]=hs?hs[i].max_depth:0u;}printf("hier task=%s alphabet=%s model=%s seeds=%u validation_acc_pm=%u validation_coverage_pm=%u accuracy_pm_median=%u range=%u:%u coverage_pm_median=%u conditional_pm_median=%u false_accept=%llu false_reject=%llu ambiguous_unknown=%llu capacity_failures=%llu arena_bytes=%zu train_ns_median=%llu classify_ns_median=%llu",tn[t],mode?"shared":"disjoint",mn[m],SEEDS,median_u32(vacc),median_u32(vcov),median_u32(acc),lo,hi,median_u32(cov),median_u32(cond),(unsigned long long)fa,(unsigned long long)fr,(unsigned long long)unknown,(unsigned long long)capfail,arena,(unsigned long long)median_u64(train),(unsigned long long)median_u64(query));if(hs)printf(" learned_median=%u active_median=%u depth_max_median=%u reuse_median=%u refinements_median=%u merges_median=%u splits_median=%u incomplete=%u",median_u32(learned),median_u32(active),median_u32(depth),median_u32(reuse),median_u32(refine),median_u32(merge),median_u32(split),hs[0].incomplete);putchar('\n');}
static void invariant_tests(void){
    unsigned k;
    for(k=AA_HIER_MOTIFS;k<=AA_HIER_COMPOSED;++k){
        size_t n,a; aa_hier_context c,bad,smallctx; aa_result r; aa_hier_stats_data st;
        void *mem,*smallmem,*aligned; uint8_t x[]={1u,3u,5u,7u,9u,8u,6u,4u}; aa_status status;
        memset(&bad,0,sizeof(bad));
        assert(aa_hier_memory_requirements((aa_hier_kind)k,&n,&a)==AA_OK);
        mem=malloc(n+a); assert(mem);
        aligned=(void*)(((uintptr_t)mem+a-1u)&~(uintptr_t)(a-1u));
        assert(aa_hier_init(&c,aligned,n,(aa_hier_kind)k,2u,85u,UINT16_MAX)==AA_OK);
        assert(aa_hier_classify(&bad,x,sizeof(x),&r)==AA_INVALID_CONTEXT);
        for(unsigned j=0;j<8u;++j)assert(aa_hier_train(&c,x,sizeof(x),AA_ACCEPT)==AA_OK);
        assert(aa_hier_classify(&c,x,sizeof(x),&r)==AA_OK);
        assert(aa_hier_stats(&c,&st)==AA_OK&&st.learned>0u&&st.reuse_events>0u);
        assert(aa_hier_reset(&c)==AA_OK);
        assert(aa_hier_stats(&c,&st)==AA_OK&&st.active==0u&&st.removals>0u);
        free(mem);
        smallmem=malloc(n+a); assert(smallmem);
        aligned=(void*)(((uintptr_t)smallmem+a-1u)&~(uintptr_t)(a-1u));
        assert(aa_hier_init(&smallctx,aligned,n,(aa_hier_kind)k,2u,85u,1u)==AA_OK);
        status=AA_OK;
        for(unsigned j=0;j<8u&&status==AA_OK;++j)status=aa_hier_train(&smallctx,x,sizeof(x),AA_ACCEPT);
        assert(status==AA_CAPACITY);
        assert(aa_hier_classify(&smallctx,x,sizeof(x),&r)==AA_OK&&r.outcome==AA_UNKNOWN);
        assert(aa_hier_train(&smallctx,x,sizeof(x),AA_REJECT)==AA_CAPACITY);
        free(smallmem);
    }
}
static void ref_update(uint16_t *a,uint16_t *r,unsigned k,aa_label y){uint16_t *p=y==AA_ACCEPT?&a[k]:&r[k];if(*p<UINT16_MAX)++*p;}
static unsigned ref_rel(uint8_t a,uint8_t b){return a<b?0u:a==b?1u:2u;}
static unsigned ref_suffix_state(const uint8_t *x,size_t n){uint8_t h[3];unsigned count=0u,state=0u;for(size_t i=0;i+1u<n;++i){uint8_t r=(uint8_t)ref_rel(x[i],x[i+1u]);if(count<3u)h[count++]=r;else{h[0]=h[1];h[1]=h[2];h[2]=r;}state=count==0u?0u:count==1u?1u+h[0]:count==2u?4u+h[0]*3u+h[1]:13u+h[0]*9u+h[1]*3u+h[2];}return state;}
static void ref_motif_bits(const uint8_t *x,size_t n,uint8_t b[363]){uint8_t tr[31];static const unsigned off[5]={0u,3u,12u,39u,120u};size_t nt=n?n-1u:0u;memset(b,0,363u);for(size_t i=0;i<nt;++i)tr[i]=(uint8_t)ref_rel(x[i],x[i+1u]);for(unsigned w=1;w<=5u&&w<=nt;++w)for(size_t i=0;i+w<=nt;++i){unsigned code=0u;for(unsigned j=0;j<w;++j)code=code*3u+tr[i+j];b[off[w-1u]+code]=1u;}}
static void ref_base_features(const uint8_t *x,size_t n,uint8_t b[12],uint8_t first[12]){uint8_t tr[31];size_t nt=n?n-1u:0u;memset(b,0,12u);memset(first,UINT8_MAX,12u);for(size_t i=0;i<nt;++i){tr[i]=(uint8_t)ref_rel(x[i],x[i+1u]);if(!b[tr[i]])first[tr[i]]=(uint8_t)i;b[tr[i]]=1u;}for(size_t i=0;i+1u<nt;++i){unsigned k=3u+tr[i]*3u+tr[i+1u];if(!b[k])first[k]=(uint8_t)i;b[k]=1u;}}
static aa_outcome ref_vote(const uint8_t *bits,unsigned n,uint16_t *ac,uint16_t *rc,uint16_t support,uint8_t purity,uint16_t *oa,uint16_t *orr){uint32_t a=0u,r=0u;unsigned votes=0u;int d=0,conf=0;for(unsigned i=0;i<n;++i)if(bits[i]){uint32_t total=(uint32_t)ac[i]+rc[i],hi=ac[i]>rc[i]?ac[i]:rc[i];if(total<support||hi*100u<total*purity||ac[i]==rc[i])continue;int v=ac[i]>rc[i]?1:-1;++votes;a+=ac[i];r+=rc[i];if(d&&d!=v)conf=1;else d=v;}if(!votes||conf||a==r)d=0;*oa=(uint16_t)(a>UINT16_MAX?UINT16_MAX:a);*orr=(uint16_t)(r>UINT16_MAX?UINT16_MAX:r);return d>0?AA_PREDICT_ACCEPT:d<0?AA_PREDICT_REJECT:AA_UNKNOWN;}
static void differential_tests(void){uint16_t ma[363]={0},mr[363]={0},ba[12]={0},br[12]={0},pa[144]={0},pr[144]={0},da[40]={0},dr[40]={0};uint32_t seed=UINT32_C(0x8f9d3a71);uint64_t checked=0u;for(unsigned kind=AA_HIER_MOTIFS;kind<=AA_HIER_COMPOSED;++kind){size_t n,al;void *mem,*arena;aa_hier_context c;aa_hier_kind hk=(aa_hier_kind)kind;assert(aa_hier_memory_requirements(hk,&n,&al)==AA_OK);mem=malloc(n+al);assert(mem);arena=(void*)(((uintptr_t)mem+al-1u)&~(uintptr_t)(al-1u));assert(aa_hier_init(&c,arena,n,hk,2u,85u,UINT16_MAX)==AA_OK);memset(ma,0,sizeof(ma));memset(mr,0,sizeof(mr));memset(ba,0,sizeof(ba));memset(br,0,sizeof(br));memset(pa,0,sizeof(pa));memset(pr,0,sizeof(pr));memset(da,0,sizeof(da));memset(dr,0,sizeof(dr));for(unsigned op=0;op<10000u;++op){uint8_t x[24],mb[363],bb[12],first[12],pb[144]={0};size_t len=1u+rng(&seed)%24u;for(size_t i=0;i<len;++i)x[i]=(uint8_t)(rng(&seed)%32u);aa_label y=(rng(&seed)&1u)?AA_ACCEPT:AA_REJECT;int train=(rng(&seed)%4u)!=0u;if(train){assert(aa_hier_train(&c,x,len,y)==AA_OK);if(kind==AA_HIER_MOTIFS){ref_motif_bits(x,len,mb);for(unsigned k=0;k<363u;++k)if(mb[k])ref_update(ma,mr,k,y);}else if(kind==AA_HIER_COMPOSED){ref_base_features(x,len,bb,first);for(unsigned a=0;a<12u;++a)if(bb[a])ref_update(ba,br,a,y);for(unsigned a=0;a<12u;++a)for(unsigned b=0;b<12u;++b)if(a!=b&&bb[a]&&bb[b]&&first[a]<first[b])ref_update(pa,pr,a*12u+b,y);}else{unsigned state=ref_suffix_state(x,len);ref_update(da,dr,state,y);}}
            else{aa_result r;uint16_t ea=0u,er=0u;aa_outcome expected;if(kind==AA_HIER_MOTIFS){ref_motif_bits(x,len,mb);expected=ref_vote(mb,363u,ma,mr,2u,85u,&ea,&er);}else if(kind==AA_HIER_COMPOSED){ref_base_features(x,len,bb,first);for(unsigned a=0;a<12u;++a)for(unsigned b=0;b<12u;++b)if(a!=b&&bb[a]&&bb[b]&&first[a]<first[b])pb[a*12u+b]=1u;expected=ref_vote(pb,144u,pa,pr,2u,85u,&ea,&er);if(expected==AA_UNKNOWN)expected=ref_vote(bb,12u,ba,br,2u,85u,&ea,&er);}else{unsigned state=ref_suffix_state(x,len);uint32_t tot=(uint32_t)da[state]+dr[state],hi=da[state]>dr[state]?da[state]:dr[state];expected=tot>=2u&&hi*100u>=tot*85u&&da[state]!=dr[state]?(da[state]>dr[state]?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT):AA_UNKNOWN;ea=da[state];er=dr[state];}assert(aa_hier_classify(&c,x,len,&r)==AA_OK);if(kind==AA_HIER_DFA){if(r.outcome!=expected){fprintf(stderr,"DFA mismatch op=%u len=%zu raw=%u got=%d exp=%d counts=%u/%u gotcounts=%u/%u\n",op,len,ref_suffix_state(x,len),(int)r.outcome,(int)expected,ea,er,r.accept_count,r.reject_count);abort();}}else assert(r.outcome==expected&&r.accept_count==ea&&r.reject_count==er);++checked;}}
        free(mem);}printf("hierarchical_differential operations=%llu PASS=1\n",(unsigned long long)checked);}
int main(void){invariant_tests();differential_tests();for(unsigned t=0;t<T_COUNT;++t)for(unsigned mode=0;mode<2u;++mode){result all[MODELS][SEEDS],validation[MODELS][SEEDS];aa_hier_stats_data hstats[3][SEEDS]={0};uint64_t fa[MODELS]={0},fr[MODELS]={0},unknown[MODELS]={0},capfail[MODELS]={0};size_t bytes[MODELS];for(unsigned s=0;s<SEEDS;++s){sample tr[TRAIN],va[VALID],te[TEST];uint32_t rr=seeds[s]|1u,lr=(seeds[s]^UINT32_C(0x9e3779b9))|1u,vr=(seeds[s]^UINT32_C(0xa511e9b3))|1u,vl=(seeds[s]^UINT32_C(0x5bd1e995))|1u,er=(seeds[s]^UINT32_C(0x7f4a7c15))|1u,el=(seeds[s]^UINT32_C(0x91e10da5))|1u;uint32_t triecap=2u,subcap=1u,gencap=2u,relcap=2u;size_t q,a;aa_context trie;aa_gen_context gen;aa_subseq_context sub;aa_rel_context rel;aa_stream_context stream;aa_hier_context hier[3];void *mem[MODELS];int poisoned[MODELS]={0};score sc[MODELS]={0},vsc[MODELS]={0};uint64_t train_ns[MODELS],query_ns[MODELS];for(unsigned i=0;i<TRAIN;++i)make_sample(&tr[i],(task)t,0u,mode,i,&rr,&lr);for(unsigned i=0;i<VALID;++i)make_sample(&va[i],(task)t,1u,mode,i,&vr,&vl);for(unsigned i=0;i<TEST;++i)make_sample(&te[i],(task)t,2u,mode,i,&er,&el);
        while(triecap<UINT32_MAX){aa_config c={triecap+1u,MAXLEN,1u,0u,1u};if(aa_memory_requirements(&c,&q,&a)!=AA_OK||q>BUDGET)break;++triecap;}while(subcap<UINT32_MAX){if(aa_subseq_memory_requirements(subcap+1u,&q,&a)!=AA_OK||q>BUDGET)break;++subcap;}while(gencap<UINT32_MAX){if(aa_gen_memory_requirements(AA_GEN_BIDIRECTIONAL_CONFIDENCE,gencap+1u,&q,&a)!=AA_OK||q>BUDGET)break;++gencap;}while(relcap<=UINT32_MAX/2u){if(aa_rel_memory_requirements(relcap*2u,&q,&a)!=AA_OK||q>BUDGET)break;relcap*=2u;}
        for(unsigned m=0;m<MODELS;++m){aa_hier_kind hk=m==5?AA_HIER_MOTIFS:m==6?AA_HIER_DFA:AA_HIER_COMPOSED;uint16_t hc=m==5?363u:m==6?40u:156u;if(m<5){mem[m]=malloc(BUDGET);bytes[m]=BUDGET;}else{assert(aa_hier_memory_requirements(hk,&bytes[m],&a)==AA_OK);mem[m]=malloc(bytes[m]+a);}assert(mem[m]);if(m==0)init_model(m,&trie,mem[m],bytes[m],triecap,subcap,gencap,relcap,hk,hc);else if(m==1)init_model(m,&gen,mem[m],bytes[m],triecap,subcap,gencap,relcap,hk,hc);else if(m==2)init_model(m,&sub,mem[m],bytes[m],triecap,subcap,gencap,relcap,hk,hc);else if(m==3)init_model(m,&rel,mem[m],bytes[m],triecap,subcap,gencap,relcap,hk,hc);else if(m==4)init_model(m,&stream,mem[m],bytes[m],triecap,subcap,gencap,relcap,hk,hc);else init_model(m,&hier[m-5u],mem[m],bytes[m],triecap,subcap,gencap,relcap,hk,hc);}
        for(unsigned m=0;m<MODELS;++m){void *ctx=m==0?(void*)&trie:m==1?(void*)&gen:m==2?(void*)&sub:m==3?(void*)&rel:m==4?(void*)&stream:(void*)&hier[m-5u];uint64_t z=now_ns();for(unsigned i=0;i<TRAIN;++i){aa_status x=learn(m,ctx,&tr[i]);if(x==AA_CAPACITY){++capfail[m];poisoned[m]=1;}else assert(x==AA_OK);}train_ns[m]=(now_ns()-z)/TRAIN;for(unsigned i=0;i<VALID;++i)score_one(&vsc[m],poisoned[m]?AA_UNKNOWN:pred(m,ctx,&va[i]),&va[i]);validation[m][s].acc=(uint16_t)((vsc[m].correct+vsc[m].amb_unknown)*1000u/vsc[m].total);validation[m][s].cov=(uint16_t)(vsc[m].classified*1000u/vsc[m].total);z=now_ns();for(unsigned i=0;i<TEST;++i){aa_outcome o=poisoned[m]?AA_UNKNOWN:pred(m,ctx,&te[i]);score_one(&sc[m],o,&te[i]);}query_ns[m]=(now_ns()-z)/TEST;fa[m]+=sc[m].fa;fr[m]+=sc[m].fr;unknown[m]+=sc[m].total-sc[m].classified;all[m][s].acc=(uint16_t)((sc[m].correct+sc[m].amb_unknown)*1000u/sc[m].total);all[m][s].cov=(uint16_t)(sc[m].classified*1000u/sc[m].total);all[m][s].cond=(uint16_t)(sc[m].classified?sc[m].correct*1000u/sc[m].classified:0u);all[m][s].train_ns=train_ns[m];all[m][s].query_ns=query_ns[m];if(m>=5u)assert(aa_hier_stats(&hier[m-5u],&hstats[m-5u][s])==AA_OK);}for(unsigned m=0;m<MODELS;++m)free(mem[m]);}
    for(unsigned m=0;m<MODELS;++m)report((task)t,mode,m,all[m],validation[m],fa[m],fr[m],unknown[m],capfail[m],bytes[m],m>=5u?hstats[m-5u]:NULL);}
    puts("hierarchical_campaign_complete seeds=10 tasks=8 alphabet_modes=2 train=160 heldout=192 exact_overlap=impossible_by_length");return 0;}
