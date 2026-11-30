#include "adaptive_automata.h"
#include <limits.h>
#include <string.h>
#include <stdint.h>

#define AA_MAGIC UINT32_C(0x32414141)
#define AA_VERSION 1u
typedef struct { uint32_t parent, first, next; uint64_t used; uint16_t ac, rc; uint8_t symbol, live; } node;
typedef struct { uint32_t magic, cap, live, transitions; uint8_t depth; uint16_t inc, decay; uint32_t interval, decay_phase; uint64_t ordinal; aa_stats_data stats; node *nodes; uint32_t *scratch; void *arena; size_t arena_bytes; } impl;
_Static_assert(sizeof(impl)<=sizeof(aa_context), "aa_context storage too small");
static impl *I(aa_context *c){ return (impl *)(void *)c; }
static const impl *CI(const aa_context *c){ return (const impl *)(const void *)c; }
static int valid(const aa_context *c){ return c && CI(c)->magic==AA_MAGIC && CI(c)->nodes; }
static int overlaps(const void*a,size_t an,const void*b,size_t bn){uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;if(!an||!bn)return 0;if(x>UINTPTR_MAX-an||y>UINTPTR_MAX-bn)return 1;return x<y+bn&&y<x+an;}
static int cfg_ok(const aa_config *c){ return c && c->max_states>=2 && c->max_sequence_length>=1 && c->max_sequence_length<=32 && c->evidence_increment && (!c->decay_interval || c->decay_amount); }
aa_status aa_memory_requirements(const aa_config *c,size_t *bytes,size_t *alignment){ size_t n,scratch; if(!bytes||!alignment)return AA_INVALID_ARGUMENT; if(!cfg_ok(c))return AA_INVALID_CONFIG;n=(size_t)c->max_states*sizeof(node);scratch=(size_t)c->max_states*3u*sizeof(uint32_t);if(n/sizeof(node)!=c->max_states||scratch/(3u*sizeof(uint32_t))!=c->max_states)return AA_OVERFLOW;if(n>SIZE_MAX-scratch||n+scratch>SIZE_MAX-sizeof(impl)-_Alignof(node))return AA_OVERFLOW; *bytes=sizeof(impl)+_Alignof(node)-1+n+scratch; *alignment=_Alignof(node); return AA_OK; }
aa_status aa_init(aa_context *ctx,void *arena,size_t bytes,const aa_config *c){ size_t need,al,i; uintptr_t p; impl t; aa_status s; if(!ctx||!arena)return AA_INVALID_ARGUMENT; s=aa_memory_requirements(c,&need,&al);if(s)return s;if(((uintptr_t)arena%al)!=0)return AA_ALIGNMENT;if(bytes<need)return AA_ARENA_TOO_SMALL;if(overlaps(ctx,sizeof(*ctx),arena,bytes))return AA_INVALID_ARGUMENT; memset(ctx,0,sizeof(*ctx)); memset(&t,0,sizeof(t));p=(uintptr_t)arena+sizeof(impl);p=(p+al-1)&~(uintptr_t)(al-1);t.magic=AA_MAGIC;t.cap=c->max_states;t.live=1;t.depth=c->max_sequence_length;t.inc=c->evidence_increment;t.interval=c->decay_interval;t.decay=c->decay_amount;t.nodes=(node *)p;t.scratch=(uint32_t *)(void *)(t.nodes+t.cap);t.arena=arena;t.arena_bytes=bytes;memset(t.nodes,0,(size_t)t.cap*sizeof(node));for(i=0;i<t.cap;i++){t.nodes[i].first=UINT32_MAX;t.nodes[i].next=UINT32_MAX;}t.nodes[0].live=1;t.nodes[0].parent=UINT32_MAX;memcpy(ctx,&t,sizeof(t));return AA_OK; }
static uint32_t edge(const impl *x,uint32_t p,uint8_t b){uint32_t q=x->nodes[p].first;while(q!=UINT32_MAX){if(x->nodes[q].symbol==b)return q;q=x->nodes[q].next;}return UINT32_MAX;}
static uint32_t free_slot(const impl*x){uint32_t i;for(i=1;i<x->cap;i++)if(!x->nodes[i].live)return i;return UINT32_MAX;}
static int is_prefix(const uint8_t *s,size_t n,uint32_t id,const impl*x){uint8_t rev[32];size_t k=0,j;if(id==0)return 1;while(id && k<32){rev[k++]=x->nodes[id].symbol;id=x->nodes[id].parent;}if(k>n)return 0;for(j=0;j<k;j++)if(rev[k-1-j]!=s[j])return 0;return 1;}
static int lex_less(const impl*x,uint32_t a,uint32_t b){uint8_t aa[32],bb[32];size_t na=0,nb=0,i,m;while(a&&na<32){aa[na++]=x->nodes[a].symbol;a=x->nodes[a].parent;}while(b&&nb<32){bb[nb++]=x->nodes[b].symbol;b=x->nodes[b].parent;}m=na<nb?na:nb;for(i=0;i<m;i++){uint8_t u=aa[na-1-i],v=bb[nb-1-i];if(u!=v)return u<v;}return na<nb;}
static uint32_t victim(const impl*x,const uint8_t*s,size_t n){uint32_t i,best=UINT32_MAX;uint32_t ev,bev;for(i=1;i<x->cap;i++){const node*q=&x->nodes[i];if(!q->live||q->first!=UINT32_MAX||is_prefix(s,n,i,x))continue;ev=(uint32_t)q->ac+q->rc;if(best==UINT32_MAX){best=i;continue;}bev=(uint32_t)x->nodes[best].ac+x->nodes[best].rc;if(ev<bev||(ev==bev&&(q->used<x->nodes[best].used||(q->used==x->nodes[best].used&&lex_less(x,i,best)))))best=i;}return best;}
static void unlink_node(impl*x,uint32_t id){uint32_t p=x->nodes[id].parent,*link=&x->nodes[p].first;while(*link!=id)link=&x->nodes[*link].next;*link=x->nodes[id].next;x->nodes[id].live=0;x->live--;x->transitions--;}
static void prune(impl*x,const uint8_t*s,size_t n){uint32_t v=victim(x,s,n);if(v!=UINT32_MAX){unlink_node(x,v);if(x->stats.pruned_leaves!=UINT64_MAX)x->stats.pruned_leaves++;}}
static void compact(impl*x){uint32_t i,j;uint64_t rank,maxrank=0;for(i=0;i<x->cap;i++)if(x->nodes[i].live){rank=0;for(j=0;j<x->cap;j++)if(x->nodes[j].live&&x->nodes[j].used<x->nodes[i].used)rank++;x->nodes[i].used=rank;if(rank>maxrank)maxrank=rank;}x->ordinal=maxrank+1;}
static void decay(impl*x){uint32_t i,changed;for(i=0;i<x->cap;i++)if(x->nodes[i].live){x->nodes[i].ac=x->nodes[i].ac>x->decay?(uint16_t)(x->nodes[i].ac-x->decay):0;x->nodes[i].rc=x->nodes[i].rc>x->decay?(uint16_t)(x->nodes[i].rc-x->decay):0;}do{changed=0;for(i=1;i<x->cap;i++)if(x->nodes[i].live&&x->nodes[i].first==UINT32_MAX&&x->nodes[i].ac==0&&x->nodes[i].rc==0){unlink_node(x,i);changed=1;}}while(changed);if(x->stats.decay_sweeps!=UINT64_MAX)x->stats.decay_sweeps++;}
aa_status aa_train(aa_context *c, const uint8_t *s, size_t n, aa_label l) {
    impl *x;
    uint8_t input[32];
    const uint8_t *symbols = s;
    uint32_t p = 0, q, i, missing = 0, reclaim = 0;
    size_t k;
    if (!valid(c)) return AA_INVALID_CONTEXT;
    if ((!s && n) || n > CI(c)->depth || (l != AA_ACCEPT && l != AA_REJECT)) return AA_INVALID_ARGUMENT;
    if (n) { memcpy(input, s, n); symbols = input; }
    x = I(c);
    for (k = 0; k < n; ++k) {
        q = p == UINT32_MAX ? UINT32_MAX : edge(x, p, symbols[k]);
        if (q == UINT32_MAX) { ++missing; p = UINT32_MAX; }
        else p = q;
    }
    if (missing > x->cap - x->live) {
        for (i = 1; i < x->cap; ++i)
            if (x->nodes[i].live && !is_prefix(symbols, n, i, x)) ++reclaim;
        if (missing > x->cap - x->live + reclaim) {
            if (x->stats.capacity_failures != UINT64_MAX) ++x->stats.capacity_failures;
            return AA_CAPACITY;
        }
    }
    if (x->ordinal == UINT64_MAX) compact(x);
    if (x->ordinal != UINT64_MAX) ++x->ordinal;
    p = 0;
    x->nodes[0].used = x->ordinal;
    for (k = 0; k < n; ++k) {
        q = edge(x, p, symbols[k]);
        if (q == UINT32_MAX) {
            if (x->live == x->cap) prune(x, symbols, n);
            q = free_slot(x);
            if (q == UINT32_MAX) {
                if (x->stats.capacity_failures != UINT64_MAX) ++x->stats.capacity_failures;
                return AA_CAPACITY;
            }
            memset(&x->nodes[q], 0, sizeof(node));
            x->nodes[q].live = 1;
            x->nodes[q].parent = p;
            x->nodes[q].symbol = symbols[k];
            x->nodes[q].first = UINT32_MAX;
            x->nodes[q].next = x->nodes[p].first;
            x->nodes[p].first = q;
            ++x->live;
            ++x->transitions;
        }
        p = q;
        x->nodes[p].used = x->ordinal;
    }
    if (l == AA_ACCEPT) {
        uint32_t value = (uint32_t)x->nodes[p].ac + x->inc;
        x->nodes[p].ac = (uint16_t)(value > UINT16_MAX ? UINT16_MAX : value);
        if (x->stats.accept_updates != UINT64_MAX) ++x->stats.accept_updates;
    } else {
        uint32_t value = (uint32_t)x->nodes[p].rc + x->inc;
        x->nodes[p].rc = (uint16_t)(value > UINT16_MAX ? UINT16_MAX : value);
        if (x->stats.reject_updates != UINT64_MAX) ++x->stats.reject_updates;
    }
    if (x->stats.training_calls != UINT64_MAX) ++x->stats.training_calls;
    if (x->interval) {
        ++x->decay_phase;
        if (x->decay_phase == x->interval) { decay(x); x->decay_phase = 0; }
    }
    return AA_OK;
}
aa_status aa_classify(const aa_context*c,const uint8_t*s,size_t n,aa_result*r){const impl*x;uint32_t p=0,q;size_t i;if(!valid(c))return AA_INVALID_CONTEXT;if(!r||(!s&&n)||n>CI(c)->depth)return AA_INVALID_ARGUMENT;x=CI(c);if(overlaps(r,sizeof(*r),c,sizeof(*c))||overlaps(r,sizeof(*r),x->arena,x->arena_bytes))return AA_INVALID_ARGUMENT;for(i=0;i<n;i++){q=edge(x,p,s[i]);if(q==UINT32_MAX){r->outcome=AA_UNKNOWN;r->accept_count=r->reject_count=0;return AA_OK;}p=q;}r->accept_count=x->nodes[p].ac;r->reject_count=x->nodes[p].rc;r->outcome=r->accept_count>r->reject_count?AA_PREDICT_ACCEPT:r->reject_count>r->accept_count?AA_PREDICT_REJECT:AA_UNKNOWN;return AA_OK;}
aa_status aa_reset(aa_context*c){impl*x;uint32_t cap,i;uint8_t d;uint16_t inc,dec;uint32_t interval;node*nodes;uint32_t*scratch;void*arena;size_t arena_bytes;if(!valid(c))return AA_INVALID_CONTEXT;x=I(c);cap=x->cap;d=x->depth;inc=x->inc;dec=x->decay;interval=x->interval;nodes=x->nodes;scratch=x->scratch;arena=x->arena;arena_bytes=x->arena_bytes;memset(nodes,0,(size_t)cap*sizeof(node));for(i=0;i<cap;i++){nodes[i].first=UINT32_MAX;nodes[i].next=UINT32_MAX;}memset(x,0,sizeof(*x));x->magic=AA_MAGIC;x->cap=cap;x->live=1;x->depth=d;x->inc=inc;x->decay=dec;x->interval=interval;x->nodes=nodes;x->scratch=scratch;x->arena=arena;x->arena_bytes=arena_bytes;x->nodes[0].live=1;x->nodes[0].parent=UINT32_MAX;x->nodes[0].first=UINT32_MAX;return AA_OK;}
aa_status aa_stats(const aa_context*c,aa_stats_data*s){if(!valid(c))return AA_INVALID_CONTEXT;if(!s)return AA_INVALID_ARGUMENT;if(overlaps(s,sizeof(*s),c,sizeof(*c))||overlaps(s,sizeof(*s),CI(c)->arena,CI(c)->arena_bytes))return AA_INVALID_ARGUMENT;*s=CI(c)->stats;s->live_states=CI(c)->live;s->live_transitions=CI(c)->transitions;return AA_OK;}

/* Canonical snapshots use BFS lexicographic prefix order. Header: magic,version,config,count,ordinal,stats; records: parent-id,symbol,counts,last-used. */
static uint32_t crc32(const uint8_t*p,size_t n){uint32_t c=UINT32_MAX;size_t i;unsigned b;for(i=0;i<n;i++){c^=p[i];for(b=0;b<8;b++)c=(c>>1)^((c&1)?UINT32_C(0xedb88320):0);}return c^UINT32_MAX;}
static void put(uint8_t*b,size_t*o,uint64_t v,unsigned n){unsigned i;for(i=0;i<n;i++)b[(*o)++]=(uint8_t)(v>>(8*i));}
static uint64_t get(const uint8_t*b,size_t*o,unsigned n){uint64_t v=0;unsigned i;for(i=0;i<n;i++)v|=(uint64_t)b[(*o)++]<<(8*i);return v;}
static int snapshot_path_less(const uint8_t*b,size_t base,uint32_t left,uint32_t right){uint8_t a[32],c[32];size_t na=0,nc=0,i,m;while(left){size_t p=base+(size_t)left*17;a[na++]=b[p+4];left=(uint32_t)b[p]|((uint32_t)b[p+1]<<8)|((uint32_t)b[p+2]<<16)|((uint32_t)b[p+3]<<24);}while(right){size_t p=base+(size_t)right*17;c[nc++]=b[p+4];right=(uint32_t)b[p]|((uint32_t)b[p+1]<<8)|((uint32_t)b[p+2]<<16)|((uint32_t)b[p+3]<<24);}m=na<nc?na:nc;for(i=0;i<m;i++){uint8_t x=a[na-1-i],y=c[nc-1-i];if(x!=y)return x<y;}return na<nc;}
aa_status aa_export_size(const aa_context*c,size_t*b){size_t records;if(!valid(c))return AA_INVALID_CONTEXT;if(!b)return AA_INVALID_ARGUMENT;records=(size_t)CI(c)->live*17u;if(records/17u!=CI(c)->live||records>SIZE_MAX-87)return AA_OVERFLOW;*b=87+records;return AA_OK;}
static uint32_t order_states(const impl*x,uint32_t*out){uint32_t n=0,i,j,v;for(i=0;i<x->cap;i++)if(x->nodes[i].live)out[n++]=i;for(i=1;i<n;i++){v=out[i];j=i;while(j&&lex_less(x,v,out[j-1])){out[j]=out[j-1];j--;}out[j]=v;}return n;}
aa_status aa_export(const aa_context*c,void*buf,size_t cap,size_t*w){const impl*x;uint8_t*b=(uint8_t*)buf;size_t need,o=0;uint32_t n,i,id,parent,*order,*map;aa_status status;if(!valid(c))return AA_INVALID_CONTEXT;if(!w||!buf)return AA_INVALID_ARGUMENT;status=aa_export_size(c,&need);if(status!=AA_OK)return status;if(cap<need)return AA_ARENA_TOO_SMALL;x=CI(c);if(overlaps(buf,cap,c,sizeof(*c))||overlaps(buf,cap,x->arena,x->arena_bytes)||overlaps(w,sizeof(*w),c,sizeof(*c))||overlaps(w,sizeof(*w),x->arena,x->arena_bytes)||overlaps(w,sizeof(*w),buf,cap))return AA_INVALID_ARGUMENT;order=x->scratch;map=order+x->cap;n=order_states(x,order);for(i=0;i<n;i++)map[order[i]]=i;put(b,&o,AA_MAGIC,4);put(b,&o,AA_VERSION,2);put(b,&o,x->cap,4);put(b,&o,x->depth,1);put(b,&o,x->inc,2);put(b,&o,x->interval,4);put(b,&o,x->decay_phase,4);put(b,&o,x->decay,2);put(b,&o,n,4);put(b,&o,x->ordinal,8);put(b,&o,x->stats.training_calls,8);put(b,&o,x->stats.accept_updates,8);put(b,&o,x->stats.reject_updates,8);put(b,&o,x->stats.pruned_leaves,8);put(b,&o,x->stats.decay_sweeps,8);put(b,&o,x->stats.capacity_failures,8);for(i=0;i<n;i++){id=order[i];parent=id?map[x->nodes[id].parent]:UINT32_MAX;put(b,&o,parent,4);put(b,&o,x->nodes[id].symbol,1);put(b,&o,x->nodes[id].ac,2);put(b,&o,x->nodes[id].rc,2);put(b,&o,x->nodes[id].used,8);}put(b,&o,crc32(b,o),4);*w=o;return AA_OK;}
aa_status aa_import(aa_context*c,const void*data,size_t len){const uint8_t*b=(const uint8_t*)data;impl*x;size_t o=0,expect,rec,records;uint32_t magic,cap,n,i,parent,orig_parent,crc,d,j,pj,phase;uint16_t ver,inc,dec;uint8_t depth;uint32_t interval;uint64_t ordinal,st[6],last;uint8_t sym,psym;if(!valid(c))return AA_INVALID_CONTEXT;if(!data)return AA_INVALID_ARGUMENT;x=I(c);if(overlaps(data,len,c,sizeof(*c))||overlaps(data,len,x->arena,x->arena_bytes))return AA_INVALID_ARGUMENT;if(len<87)return AA_MALFORMED;magic=(uint32_t)get(b,&o,4);ver=(uint16_t)get(b,&o,2);cap=(uint32_t)get(b,&o,4);depth=(uint8_t)get(b,&o,1);inc=(uint16_t)get(b,&o,2);interval=(uint32_t)get(b,&o,4);phase=(uint32_t)get(b,&o,4);dec=(uint16_t)get(b,&o,2);n=(uint32_t)get(b,&o,4);ordinal=get(b,&o,8);for(i=0;i<6;i++)st[i]=get(b,&o,8);if(magic!=AA_MAGIC)return AA_MALFORMED;if(ver!=AA_VERSION)return AA_INCOMPATIBLE;if(cap!=x->cap||depth!=x->depth||inc!=x->inc||interval!=x->interval||dec!=x->decay)return AA_INCOMPATIBLE;if((interval==0&&phase!=0)||(interval&&phase>=interval))return AA_MALFORMED;if(n==0||n>cap)return AA_MALFORMED;records=(size_t)n*17u;if(records/17u!=n||records>SIZE_MAX-87||len!=87+records)return AA_MALFORMED;expect=o+records;if(expect+4!=len)return AA_MALFORMED;crc=(uint32_t)b[expect]|((uint32_t)b[expect+1]<<8)|((uint32_t)b[expect+2]<<16)|((uint32_t)b[expect+3]<<24);if(crc32(b,expect)!=crc)return AA_MALFORMED;
for(i=0;i<n;i++){rec=o+(size_t)i*17;parent=(uint32_t)get(b,&rec,4);orig_parent=parent;sym=(uint8_t)get(b,&rec,1);(void)get(b,&rec,2);(void)get(b,&rec,2);last=get(b,&rec,8);if(last>ordinal)return AA_MALFORMED;if(i==0){if(parent!=UINT32_MAX||sym!=0)return AA_MALFORMED;}else{if(parent>=i)return AA_MALFORMED;d=1;while(parent){size_t ancestor=o+(size_t)parent*17;parent=(uint32_t)get(b,&ancestor,4);d++;if(d>depth)return AA_MALFORMED;}if(!snapshot_path_less(b,o,i-1,i))return AA_MALFORMED;for(j=1;j<i;j++){size_t prev=o+(size_t)j*17;pj=(uint32_t)get(b,&prev,4);psym=(uint8_t)get(b,&prev,1);if(pj==orig_parent&&psym==sym)return AA_MALFORMED;}}}
memset(x->nodes,0,(size_t)x->cap*sizeof(node));for(i=0;i<x->cap;i++){x->nodes[i].first=UINT32_MAX;x->nodes[i].next=UINT32_MAX;}for(i=0;i<n;i++){node*q=&x->nodes[i];rec=o+(size_t)i*17;q->parent=(uint32_t)get(b,&rec,4);q->symbol=(uint8_t)get(b,&rec,1);q->ac=(uint16_t)get(b,&rec,2);q->rc=(uint16_t)get(b,&rec,2);q->used=get(b,&rec,8);q->live=1;if(i){q->next=x->nodes[q->parent].first;x->nodes[q->parent].first=i;}}x->live=n;x->transitions=n-1;x->ordinal=ordinal;x->decay_phase=phase;x->stats.training_calls=st[0];x->stats.accept_updates=st[1];x->stats.reject_updates=st[2];x->stats.pruned_leaves=st[3];x->stats.decay_sweeps=st[4];x->stats.capacity_failures=st[5];return AA_OK;}
