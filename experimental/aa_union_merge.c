#include "aa_union_merge.h"
#include <limits.h>
#include <string.h>
#include <stdint.h>

#define U_MAGIC UINT32_C(0x554e494f)
typedef struct { uint32_t parent, first, next; uint64_t used; uint16_t accept, reject; uint8_t symbol, depth, live; } unode;
typedef struct { uint32_t magic, cap, live, interval; uint8_t depth; uint16_t increment; unode *nodes; uint32_t *classes; } uimpl;
_Static_assert(sizeof(uimpl)<=sizeof(aa_union_context), "union context storage too small");
static uimpl *U(aa_union_context*c){return (uimpl*)(void*)c;}
static const uimpl *CU(const aa_union_context*c){return (const uimpl*)(const void*)c;}
static int valid(const aa_union_context*c){return c&&CU(c)->magic==U_MAGIC&&CU(c)->nodes&&CU(c)->classes;}
static int config_valid(const aa_config*c){return c&&c->max_states>=2&&c->max_sequence_length>=1&&c->max_sequence_length<=32&&c->evidence_increment;}
aa_status aa_union_memory_requirements(const aa_config*c,size_t*b,size_t*a){size_t n,s;if(!b||!a)return AA_INVALID_ARGUMENT;if(!config_valid(c))return AA_INVALID_CONFIG;n=(size_t)c->max_states*sizeof(unode);s=(size_t)c->max_states*sizeof(uint32_t);if(n/sizeof(unode)!=c->max_states||s/sizeof(uint32_t)!=c->max_states||n>SIZE_MAX-s||n+s>SIZE_MAX-sizeof(uimpl)-_Alignof(unode))return AA_OVERFLOW;*b=sizeof(uimpl)+_Alignof(unode)-1+n+s;*a=_Alignof(unode);return AA_OK;}
aa_status aa_union_init(aa_union_context*c,void*arena,size_t bytes,const aa_config*cfg){size_t need,al,i;uintptr_t p;uimpl x;aa_status s;if(!c||!arena)return AA_INVALID_ARGUMENT;s=aa_union_memory_requirements(cfg,&need,&al);if(s)return s;if((uintptr_t)arena%al)return AA_ALIGNMENT;if(bytes<need)return AA_ARENA_TOO_SMALL;if((uintptr_t)c<(uintptr_t)arena+bytes&&(uintptr_t)arena<(uintptr_t)c+sizeof(*c))return AA_INVALID_ARGUMENT;memset(&x,0,sizeof(x));p=((uintptr_t)arena+sizeof(uimpl)+al-1)&~(uintptr_t)(al-1);x.magic=U_MAGIC;x.cap=cfg->max_states;x.live=1;x.depth=cfg->max_sequence_length;x.increment=cfg->evidence_increment;x.nodes=(unode*)p;x.classes=(uint32_t*)(void*)(x.nodes+x.cap);memset(x.nodes,0,(size_t)x.cap*sizeof(unode));for(i=0;i<x.cap;i++){x.nodes[i].parent=UINT32_MAX;x.nodes[i].first=UINT32_MAX;x.nodes[i].next=UINT32_MAX;}x.nodes[0].live=1;memcpy(c,&x,sizeof(x));return AA_OK;}
static uint32_t edge(const uimpl*x,uint32_t p,uint8_t b){uint32_t q=x->nodes[p].first;while(q!=UINT32_MAX){if(x->nodes[q].symbol==b)return q;q=x->nodes[q].next;}return UINT32_MAX;}
static uint32_t free_slot(const uimpl*x){uint32_t i;for(i=1;i<x->cap;i++)if(!x->nodes[i].live)return i;return UINT32_MAX;}
static int path_less(const uimpl*x,uint32_t a,uint32_t b){uint8_t pa[32],pb[32];size_t na=0,nb=0,i,m;while(a&&na<32){pa[na++]=x->nodes[a].symbol;a=x->nodes[a].parent;}while(b&&nb<32){pb[nb++]=x->nodes[b].symbol;b=x->nodes[b].parent;}m=na<nb?na:nb;for(i=0;i<m;i++){uint8_t av=pa[na-1-i],bv=pb[nb-1-i];if(av!=bv)return av<bv;}return na<nb;}
static aa_outcome outcome(const unode*n){return n->accept>n->reject?AA_PREDICT_ACCEPT:n->reject>n->accept?AA_PREDICT_REJECT:AA_UNKNOWN;}
/* Experimental quotient rules (the trie evidence remains untouched):
 * union mode groups live nodes at equal depth with equal majority outcome.
 * For each input symbol, all matching edges from a quotient class are
 * candidates; choose the destination class with greatest summed terminal
 * evidence, breaking ties by its lexicographically least prefix. Exact
 * trained paths take precedence over quotient inference. The next query
 * recomputes the partition after training and splits changed outcome classes.
 * Strict mode groups bottom-up only when depth, both counters, and every
 * symbol-to-destination-class mapping match; missing transitions stay missing.
 * Thus strict mode preserves exact semantics while union mode intentionally
 * risks false generalization. Both keep root separate, use O(cap) storage,
 * and have bounded but potentially quadratic/cubic scan cost per query.
 */
static uint32_t quotient(uimpl*x,int strict){uint32_t i,j,representatives=0;if(!strict){for(i=0;i<x->cap;i++)if(x->nodes[i].live){uint32_t rep=i;if(i){for(j=1;j<x->cap;j++)if(x->nodes[j].live&&x->nodes[j].depth==x->nodes[i].depth&&outcome(&x->nodes[j])==outcome(&x->nodes[i])&&path_less(x,j,rep))rep=j;}x->classes[i]=rep;if(rep==i)representatives++;}return representatives;}
    for(i=0;i<x->cap;i++)if(x->nodes[i].live)x->classes[i]=i;
    {int depth;for(depth=(int)x->depth;depth>=1;--depth)for(i=1;i<x->cap;i++)if(x->nodes[i].live&&x->nodes[i].depth==(uint8_t)depth){uint32_t rep=i;for(j=1;j<x->cap;j++)if(j!=i&&x->nodes[j].live&&x->nodes[j].depth==x->nodes[i].depth&&x->nodes[j].accept==x->nodes[i].accept&&x->nodes[j].reject==x->nodes[i].reject){uint32_t a=x->nodes[i].first;int same=1;while(a!=UINT32_MAX){uint32_t b=edge(x,j,x->nodes[a].symbol);if(b==UINT32_MAX||x->classes[a]!=x->classes[b]){same=0;break;}a=x->nodes[a].next;}if(same){uint32_t b=x->nodes[j].first;while(b!=UINT32_MAX){if(edge(x,i,x->nodes[b].symbol)==UINT32_MAX){same=0;break;}b=x->nodes[b].next;}}if(same&&path_less(x,j,rep))rep=j;}x->classes[i]=rep;}}
    for(i=0;i<x->cap;i++){
        if(x->nodes[i].live&&x->classes[i]==i)representatives++;
    }
    x->classes[0]=0;
    return representatives;
}
aa_status aa_union_train(aa_union_context*c,const uint8_t*s,size_t n,aa_label label){uimpl*x;uint8_t in[32];const uint8_t*v=s;uint32_t p=0,q,missing=0,i;size_t k;if(!valid(c))return AA_INVALID_CONTEXT;if((!s&&n)||n>CU(c)->depth||(label!=AA_ACCEPT&&label!=AA_REJECT))return AA_INVALID_ARGUMENT;if(n){memcpy(in,s,n);v=in;}x=U(c);for(k=0;k<n;k++){q=p==UINT32_MAX?UINT32_MAX:edge(x,p,v[k]);if(q==UINT32_MAX){missing++;p=UINT32_MAX;}else p=q;}if(missing>x->cap-x->live)return AA_CAPACITY;p=0;for(k=0;k<n;k++){q=edge(x,p,v[k]);if(q==UINT32_MAX){i=free_slot(x);if(i==UINT32_MAX)return AA_CAPACITY;x->nodes[i].live=1;x->nodes[i].parent=p;x->nodes[i].symbol=v[k];x->nodes[i].depth=(uint8_t)(x->nodes[p].depth+1);x->nodes[i].next=x->nodes[p].first;x->nodes[p].first=i;x->live++;q=i;}p=q;}if(label==AA_ACCEPT){uint32_t z=(uint32_t)x->nodes[p].accept+x->increment;x->nodes[p].accept=(uint16_t)(z>UINT16_MAX?UINT16_MAX:z);}else{uint32_t z=(uint32_t)x->nodes[p].reject+x->increment;x->nodes[p].reject=(uint16_t)(z>UINT16_MAX?UINT16_MAX:z);}return AA_OK;}
static aa_status classify_mode(aa_union_context*c,const uint8_t*s,size_t n,aa_result*r,int strict){uimpl*x;uint32_t exact=0,clazz=0,q,representatives;size_t k;int has_exact=1;if(!valid(c))return AA_INVALID_CONTEXT;if(!r||(!s&&n)||n>CU(c)->depth)return AA_INVALID_ARGUMENT;x=U(c);for(k=0;k<n;k++){exact=edge(x,exact,s[k]);if(exact==UINT32_MAX){has_exact=0;break;}}if(has_exact&&(x->nodes[exact].accept||x->nodes[exact].reject)){r->accept_count=x->nodes[exact].accept;r->reject_count=x->nodes[exact].reject;r->outcome=outcome(&x->nodes[exact]);return AA_OK;}representatives=quotient(x,strict);clazz=x->classes[0];for(k=0;k<n;k++){uint32_t i,best=UINT32_MAX;uint64_t best_weight=0;for(i=0;i<x->cap;i++)if(x->nodes[i].live&&x->classes[i]==clazz){q=edge(x,i,s[k]);if(q!=UINT32_MAX){uint32_t d=x->classes[q],j;uint64_t weight=0;for(j=0;j<x->cap;j++)if(x->nodes[j].live&&x->classes[j]==d)weight+=(uint32_t)x->nodes[j].accept+x->nodes[j].reject;if(best==UINT32_MAX||weight>best_weight||(weight==best_weight&&path_less(x,d,best))){best=d;best_weight=weight;}}}if(best==UINT32_MAX){r->outcome=AA_UNKNOWN;r->accept_count=0;r->reject_count=0;return AA_OK;}clazz=best;}q=clazz;if(q>=x->cap||!x->nodes[q].live){r->outcome=AA_UNKNOWN;r->accept_count=0;r->reject_count=0;return AA_OK;}r->accept_count=x->nodes[q].accept;r->reject_count=x->nodes[q].reject;r->outcome=outcome(&x->nodes[q]);(void)representatives;return AA_OK;}
aa_status aa_union_classify(aa_union_context*c,const uint8_t*s,size_t n,aa_result*r){return classify_mode(c,s,n,r,0);}
aa_status aa_minimized_classify(aa_union_context*c,const uint8_t*s,size_t n,aa_result*r){return classify_mode(c,s,n,r,1);}
aa_status aa_union_effective_states(aa_union_context*c,uint32_t*out){if(!valid(c))return AA_INVALID_CONTEXT;if(!out)return AA_INVALID_ARGUMENT;*out=quotient(U(c),0);return AA_OK;}
aa_status aa_minimized_effective_states(aa_union_context*c,uint32_t*out){if(!valid(c))return AA_INVALID_CONTEXT;if(!out)return AA_INVALID_ARGUMENT;*out=quotient(U(c),1);return AA_OK;}
