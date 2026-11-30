#include "aa_hierarchical.h"

#include <string.h>

#define HIER_MAGIC UINT32_C(0x48494531)
#define HIER_MAX_LEN 32u
#define HIER_MOTIFS 363u
#define HIER_BASE 12u
#define HIER_PAIRS 144u
#define HIER_DFA_STATES 40u

typedef struct { uint16_t accept, reject; uint8_t active, outcome; uint32_t reuse, refine; } h_evidence;
typedef struct {
    uint32_t magic, kind, capacity, support;
    uint8_t purity, incomplete;
    uint16_t reserved;
    aa_hier_stats_data metrics;
} h_common;
typedef struct { h_common c; h_evidence item[HIER_MOTIFS]; uint16_t child[HIER_MOTIFS][2]; uint8_t depth[HIER_MOTIFS]; } h_motifs;
typedef struct { h_common c; h_evidence terminal[HIER_DFA_STATES]; uint8_t visits[HIER_DFA_STATES], part[HIER_DFA_STATES], rep[HIER_DFA_STATES], states; } h_dfa;
typedef struct { h_common c; h_evidence base[HIER_BASE], pair[HIER_PAIRS]; uint8_t child[HIER_PAIRS][2]; } h_composed;
_Static_assert(sizeof(h_motifs) < 10000u, "motif arena unexpectedly large");
_Static_assert(sizeof(h_composed) < 4096u, "composition arena unexpectedly large");

static h_common *common(aa_hier_context *ctx) { void *p=NULL; if(ctx)memcpy(&p,ctx->_opaque,sizeof(p)); return (h_common*)p; }
static const h_common *ccommon(const aa_hier_context *ctx) { void *p=NULL; if(ctx)memcpy(&p,ctx->_opaque,sizeof(p)); return (const h_common*)p; }
static int valid(const aa_hier_context *ctx) {
    uint32_t magic=0u; const h_common *c;
    if(!ctx)return 0;
    memcpy(&magic,ctx->_opaque+sizeof(void*),sizeof(magic));
    c=ccommon(ctx);
    return magic==HIER_MAGIC&&c&&c->magic==HIER_MAGIC;
}
static size_t arena_size(aa_hier_kind kind) {
    return kind==AA_HIER_MOTIFS?sizeof(h_motifs):kind==AA_HIER_DFA?sizeof(h_dfa):kind==AA_HIER_COMPOSED?sizeof(h_composed):0u;
}
static unsigned pair_id(unsigned i,unsigned j);
aa_status aa_hier_memory_requirements(aa_hier_kind kind,size_t *bytes,size_t *alignment) {
    if(!bytes||!alignment)return AA_INVALID_ARGUMENT;
    *bytes=arena_size(kind);
    if(!*bytes)return AA_INVALID_CONFIG;
    *alignment=_Alignof(h_motifs);
    return AA_OK;
}
aa_status aa_hier_init(aa_hier_context *ctx,void *arena,size_t arena_bytes,aa_hier_kind kind,uint16_t min_support,uint8_t purity,uint16_t capacity) {
    size_t need,align; aa_status s; void *p;
    if(!ctx||!arena)return AA_INVALID_ARGUMENT;
    if(!min_support||purity<50u||purity>100u||!capacity)return AA_INVALID_CONFIG;
    s=aa_hier_memory_requirements(kind,&need,&align);if(s!=AA_OK)return s;
    if((uintptr_t)arena%align)return AA_ALIGNMENT;
    if(arena_bytes<need)return AA_ARENA_TOO_SMALL;
    memset(arena,0,need);h_common *c=(h_common*)arena;c->magic=HIER_MAGIC;c->kind=(uint32_t)kind;c->capacity=capacity;c->support=min_support;c->purity=purity;
    memset(ctx,0,sizeof(*ctx));p=arena;memcpy(ctx->_opaque,&p,sizeof(p));memcpy(ctx->_opaque+sizeof(void*),&c->magic,sizeof(c->magic));
    if(kind==AA_HIER_DFA){h_dfa *d=(h_dfa*)arena;d->states=1u;}
    if(kind==AA_HIER_MOTIFS){h_motifs *m=(h_motifs*)arena;unsigned off[5]={0u,3u,12u,39u,120u},len,code;for(len=1u;len<=5u;++len)for(code=0u;code<(len==1?3u:len==2?9u:len==3?27u:len==4?81u:243u);++code){unsigned id=off[len-1u]+code;m->depth[id]=(uint8_t)len;m->child[id][0]=UINT16_MAX;m->child[id][1]=UINT16_MAX;if(len>1u){unsigned left=len/2u,right=len-left,j,digits[5],v=code,lc=0u,rc=0u;for(j=len;j>0u;--j){digits[j-1u]=v%3u;v/=3u;}for(j=0u;j<left;++j)lc=lc*3u+digits[j];for(j=left;j<len;++j)rc=rc*3u+digits[j];m->child[id][0]=(uint16_t)(off[left-1u]+lc);m->child[id][1]=(uint16_t)(off[right-1u]+rc);}}}
    if(kind==AA_HIER_COMPOSED){h_composed *m=(h_composed*)arena;unsigned i,j;for(i=0u;i<HIER_BASE;++i)for(j=0u;j<HIER_BASE;++j){unsigned k=pair_id(i,j);m->child[k][0]=(uint8_t)i;m->child[k][1]=(uint8_t)j;}}
    return AA_OK;
}
static uint8_t rel(uint8_t a,uint8_t b){return a<b?0u:a==b?1u:2u;}
static void extract_motif(const uint8_t *s,size_t n,uint8_t bits[HIER_MOTIFS]) {
    uint8_t r[HIER_MAX_LEN-1u];size_t i,w,start,nt=n?n-1u:0u;static const unsigned off[5]={0u,3u,12u,39u,120u};memset(bits,0,HIER_MOTIFS);for(i=0u;i<nt;++i)r[i]=rel(s[i],s[i+1u]);
    for(w=1u;w<=5u&&w<=nt;++w)for(start=0u;start+w<=nt;++start){unsigned key=0u,j;for(j=0u;j<w;++j)key=key*3u+r[start+j];bits[off[w-1u]+key]=1u;}
}
static void extract_base(const uint8_t *s,size_t n,uint8_t bits[HIER_BASE],uint8_t first[HIER_BASE]) {
    uint8_t r[HIER_MAX_LEN-1u];size_t i,nt=n?n-1u:0u;memset(bits,0,HIER_BASE);memset(first,UINT8_MAX,HIER_BASE);for(i=0u;i<nt;++i){r[i]=rel(s[i],s[i+1u]);if(!bits[r[i]])first[r[i]]=(uint8_t)i;bits[r[i]]=1u;}for(i=0u;i+1u<nt;++i){unsigned k=3u+r[i]*3u+r[i+1u];if(!bits[k])first[k]=(uint8_t)i;bits[k]=1u;}
}
static unsigned pair_id(unsigned i,unsigned j){return i*HIER_BASE+j;}
static unsigned dfa_depth(unsigned state){return state==0u?0u:state<=3u?1u:state<=12u?2u:3u;}
static uint32_t total(const h_evidence *e){return (uint32_t)e->accept+e->reject;}
static aa_outcome evidence_out(const h_evidence *e,const h_common *c){uint32_t n=total(e),hi=e->accept>e->reject?e->accept:e->reject;if(!e->active||n<c->support||!n||hi*100u<n*c->purity||e->accept==e->reject)return AA_UNKNOWN;return e->accept>e->reject?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT;}
static int update_evidence(h_common *c,h_evidence *e,aa_label label){aa_outcome before=evidence_out(e,c),after;if(label==AA_ACCEPT){if(e->accept<UINT16_MAX)++e->accept;}else if(e->reject<UINT16_MAX)++e->reject;after=evidence_out(e,c);if(!e->active&&total(e)>=c->support){if(c->metrics.active>=c->capacity){c->incomplete=1u;c->metrics.incomplete=1u;return 0;}e->active=1u;++c->metrics.active;++c->metrics.learned;e->outcome=(uint8_t)after;}else if(e->active){if(e->reuse<UINT32_MAX)++e->reuse;if(c->metrics.reuse_events<UINT32_MAX)++c->metrics.reuse_events;if(before!=after){if(e->refine<UINT32_MAX)++e->refine;if(c->metrics.refinements<UINT32_MAX)++c->metrics.refinements;}e->outcome=(uint8_t)after;}return 1;}
static int add_saturating(uint16_t *p){if(*p==UINT16_MAX)return 0;++*p;return 1;}
static void update_terminal(h_common *c,h_evidence *e,aa_label label){aa_outcome before=evidence_out(e,c),after;if(label==AA_ACCEPT)(void)add_saturating(&e->accept);else (void)add_saturating(&e->reject);if(!e->active&&total(e)>=c->support){e->active=1u;e->outcome=(uint8_t)evidence_out(e,c);}else if(e->active){if(c->metrics.reuse_events<UINT32_MAX)++c->metrics.reuse_events;after=evidence_out(e,c);if(before!=after&&c->metrics.refinements<UINT32_MAX)++c->metrics.refinements;e->outcome=(uint8_t)after;}}
static unsigned dfa_next(unsigned state,unsigned symbol){if(state==0u)return 1u+symbol;if(state<=3u)return 4u+(state-1u)*3u+symbol;if(state<=12u)return 13u+(state-4u)*3u+symbol;return 13u+((state-13u)%9u)*3u+symbol;}
static aa_outcome dfa_output(const h_dfa *d,unsigned state){return evidence_out(&d->terminal[state],&d->c);}
static void dfa_refine(h_dfa *d){uint8_t p[HIER_DFA_STATES],q[HIER_DFA_STATES];unsigned i,j,k,oldstates=d->states,newstates=0u;for(i=0u;i<HIER_DFA_STATES;++i)p[i]=(uint8_t)dfa_output(d,i);for(k=0u;k<HIER_DFA_STATES;++k){newstates=0u;for(i=0u;i<HIER_DFA_STATES;++i){int found=-1;for(j=0u;j<i;++j){int same=dfa_output(d,i)==dfa_output(d,j);unsigned a;if(same)for(a=0u;a<3u;++a)if(p[dfa_next(i,a)]!=p[dfa_next(j,a)]){same=0;break;}if(same){found=q[j];break;}}if(found>=0)q[i]=(uint8_t)found;else q[i]=(uint8_t)newstates++;}if(memcmp(p,q,sizeof(p))==0)break;memcpy(p,q,sizeof(p));}for(i=0u;i<HIER_DFA_STATES;++i){d->part[i]=q[i];d->rep[q[i]]=(uint8_t)i;}d->states=(uint8_t)newstates;if(oldstates>newstates)d->c.metrics.merges+=oldstates-newstates;else if(newstates>oldstates)d->c.metrics.splits+=newstates-oldstates;d->c.metrics.active=newstates;}
aa_status aa_hier_train(aa_hier_context *ctx,const uint8_t *symbols,size_t length,aa_label label){h_common *c;size_t i;unsigned raw=0u;if(!valid(ctx))return AA_INVALID_CONTEXT;c=common(ctx);if((!symbols&&length)||length>HIER_MAX_LEN||(label!=AA_ACCEPT&&label!=AA_REJECT))return AA_INVALID_ARGUMENT;if(c->incomplete)return AA_CAPACITY;
    if(c->kind==AA_HIER_MOTIFS){h_motifs *m=(h_motifs*)c;uint8_t bits[HIER_MOTIFS];unsigned k;extract_motif(symbols,length,bits);for(k=0u;k<HIER_MOTIFS;++k)if(bits[k]){int was=m->item[k].active;if(!update_evidence(c,&m->item[k],label))return AA_CAPACITY;if(!was&&m->item[k].active&&m->depth[k]>c->metrics.max_depth)c->metrics.max_depth=m->depth[k];}}
    else if(c->kind==AA_HIER_COMPOSED){h_composed *m=(h_composed*)c;uint8_t bits[HIER_BASE],first[HIER_BASE];unsigned a,b;extract_base(symbols,length,bits,first);for(a=0u;a<HIER_BASE;++a)if(bits[a]){int was=m->base[a].active;if(!update_evidence(c,&m->base[a],label))return AA_CAPACITY;if(!was&&m->base[a].active&&c->metrics.max_depth<1u)c->metrics.max_depth=1u;}for(a=0u;a<HIER_BASE;++a)if(bits[a])for(b=0u;b<HIER_BASE;++b)if(a!=b&&bits[b]&&first[a]<first[b]){h_evidence *e=&m->pair[pair_id(a,b)];int was=e->active;if(!update_evidence(c,e,label))return AA_CAPACITY;if(!was&&e->active)c->metrics.max_depth=2u;}}
    else {h_dfa *d=(h_dfa*)c;for(i=0u;i+1u<length;++i){unsigned z=rel(symbols[i],symbols[i+1u]);raw=dfa_next(raw,z);if(!d->visits[raw]){if(c->metrics.learned>=c->capacity){c->incomplete=1u;c->metrics.incomplete=1u;return AA_CAPACITY;}d->visits[raw]=1u;++c->metrics.learned;if(c->metrics.max_depth<dfa_depth(raw))c->metrics.max_depth=dfa_depth(raw);}}update_terminal(c,&d->terminal[raw],label);dfa_refine(d);}
    return AA_OK;}
static aa_outcome vote_features(const h_common *c,const h_evidence *e,const uint8_t *bits,unsigned n,aa_result *r){uint32_t a=0u,b=0u;unsigned i,votes=0u;int dec=0,conflict=0;for(i=0u;i<n;++i)if(bits[i]&&e[i].active){aa_outcome o=evidence_out(&e[i],c);if(o==AA_UNKNOWN)continue;++votes;a+=e[i].accept;b+=e[i].reject;if(dec&&dec!=(o==AA_PREDICT_ACCEPT?1:-1))conflict=1;else dec=o==AA_PREDICT_ACCEPT?1:-1;}if(!votes||conflict||a==b)dec=0;r->accept_count=(uint16_t)(a>UINT16_MAX?UINT16_MAX:a);r->reject_count=(uint16_t)(b>UINT16_MAX?UINT16_MAX:b);return dec>0?AA_PREDICT_ACCEPT:dec<0?AA_PREDICT_REJECT:AA_UNKNOWN;}
aa_status aa_hier_classify(const aa_hier_context *ctx,const uint8_t *symbols,size_t length,aa_result *result){const h_common *c;uint8_t bits[HIER_MOTIFS];if(!valid(ctx))return AA_INVALID_CONTEXT;c=ccommon(ctx);if(!result||(!symbols&&length)||length>HIER_MAX_LEN)return AA_INVALID_ARGUMENT;result->outcome=AA_UNKNOWN;result->accept_count=0u;result->reject_count=0u;if(c->incomplete)return AA_OK;
    if(c->kind==AA_HIER_MOTIFS){const h_motifs *m=(const h_motifs*)c;extract_motif(symbols,length,bits);result->outcome=vote_features(c,m->item,bits,HIER_MOTIFS,result);}
    else if(c->kind==AA_HIER_COMPOSED){const h_composed *m=(const h_composed*)c;uint8_t base[HIER_BASE],first[HIER_BASE],pairs[HIER_PAIRS]={0};unsigned i,j;extract_base(symbols,length,base,first);for(i=0u;i<HIER_BASE;++i)if(base[i])for(j=0u;j<HIER_BASE;++j)if(i!=j&&base[j]&&first[i]<first[j])pairs[pair_id(i,j)]=1u;result->outcome=vote_features(c,m->pair,pairs,HIER_PAIRS,result);if(result->outcome==AA_UNKNOWN)result->outcome=vote_features(c,m->base,base,HIER_BASE,result);}
    else {const h_dfa *d=(const h_dfa*)c;unsigned state=d->part[0];for(size_t i=0u;i+1u<length;++i)state=d->part[dfa_next(d->rep[state],rel(symbols[i],symbols[i+1u]))];result->outcome=dfa_output(d,d->rep[state]);result->accept_count=d->terminal[d->rep[state]].accept;result->reject_count=d->terminal[d->rep[state]].reject;}
    return AA_OK;}
aa_status aa_hier_stats(const aa_hier_context *ctx,aa_hier_stats_data *stats){if(!valid(ctx))return AA_INVALID_CONTEXT;if(!stats)return AA_INVALID_ARGUMENT;*stats=ccommon(ctx)->metrics;if(ccommon(ctx)->incomplete)stats->incomplete=1u;return AA_OK;}
aa_status aa_hier_reset(aa_hier_context *ctx){h_common *c;size_t n;uint32_t kind,cap,support;uint8_t purity;aa_hier_stats_data old;if(!valid(ctx))return AA_INVALID_CONTEXT;c=common(ctx);kind=c->kind;cap=c->capacity;support=c->support;purity=c->purity;old=c->metrics;n=arena_size((aa_hier_kind)kind);memset(c,0,n);c->magic=HIER_MAGIC;c->kind=kind;c->capacity=cap;c->support=support;c->purity=purity;c->metrics.removals=old.removals+old.learned;if(kind==AA_HIER_DFA)((h_dfa*)c)->states=1u;if(kind==AA_HIER_MOTIFS){h_motifs*m=(h_motifs*)c;unsigned off[5]={0u,3u,12u,39u,120u},len,code;for(len=1u;len<=5u;++len)for(code=0u;code<(len==1?3u:len==2?9u:len==3?27u:len==4?81u:243u);++code){unsigned id=off[len-1u]+code;m->depth[id]=(uint8_t)len;m->child[id][0]=m->child[id][1]=UINT16_MAX;if(len>1u){unsigned digits[5],v=code,j,left=len/2u,right=len-left,lc=0u,rc=0u;for(j=len;j>0u;--j){digits[j-1u]=v%3u;v/=3u;}for(j=0u;j<left;++j)lc=lc*3u+digits[j];for(j=left;j<len;++j)rc=rc*3u+digits[j];m->child[id][0]=(uint16_t)(off[left-1u]+lc);m->child[id][1]=(uint16_t)(off[right-1u]+rc);}}}if(kind==AA_HIER_COMPOSED){h_composed*m=(h_composed*)c;unsigned i,j;for(i=0u;i<HIER_BASE;++i)for(j=0u;j<HIER_BASE;++j){unsigned k=pair_id(i,j);m->child[k][0]=(uint8_t)i;m->child[k][1]=(uint8_t)j;}}return AA_OK;}
