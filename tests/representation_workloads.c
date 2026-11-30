#include "aa_structural_repr.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { RECORDS = 128, MAX_LENGTH = 32, DAG_CAPACITY = RECORDS * (MAX_LENGTH - 1) };

typedef struct { uint8_t bytes[MAX_LENGTH], length; uint32_t boundaries; } record;
typedef struct { uint16_t child, sibling; uint8_t symbol, boundary, terminal, pad; } prefix_node;
typedef struct {
    prefix_node *nodes;
    uint16_t used, capacity;
} prefix_store;
typedef struct { uint8_t rank[256], present[32], symbols[256], bits; uint16_t alphabet_size; } dictionary;

static uint32_t rng_step(uint32_t *s)
{
    uint32_t x = *s; x ^= x << 13u; x ^= x >> 17u; x ^= x << 5u; *s = x; return x;
}

static void build_record(unsigned workload, unsigned ix, uint32_t *rng, record *r)
{
    unsigned j;
    memset(r, 0, sizeof(*r));
    if (workload == 0u) { /* repeated configuration schema, varying values */
        const uint8_t x[16] = { 0xc1u, (uint8_t)(ix % 8u), 0x10u, 0x20u, (uint8_t)(ix % 8u), (uint8_t)(ix % 4u), 0x30u, 0x40u,
                                0xc1u, (uint8_t)(ix % 8u), 0x10u, 0x20u, (uint8_t)(ix % 8u), (uint8_t)(ix % 4u), 0x30u, 0xffu };
        memcpy(r->bytes, x, sizeof(x)); r->length = sizeof(x); r->boundaries = UINT32_C(0x0101);
    } else if (workload == 1u) { /* event stream composed from a small recurring vocabulary */
        for (j = 0u; j < 8u; ++j) {
            unsigned e = (ix * 5u + j * 3u + (j / 3u) * (ix % 7u)) % 12u;
            r->bytes[4u*j] = (uint8_t)(0x80u + e); r->bytes[4u*j+1u] = (uint8_t)(e % 3u);
            r->bytes[4u*j+2u] = (uint8_t)(0x20u + (e % 4u)); r->bytes[4u*j+3u] = (uint8_t)(e & 1u);
            r->boundaries |= UINT32_C(1) << (4u*j);
        }
        r->length = 32u;
    } else if (workload == 2u) { /* hierarchical state descriptors with shared ancestry */
        r->bytes[0]=0x51u; r->bytes[1]=0x10u; r->bytes[2]=0x20u; r->bytes[3]=0x30u;
        r->bytes[4]=0x52u; r->bytes[5]=(uint8_t)(ix%4u); r->bytes[6]=0x21u; r->bytes[7]=0x31u;
        r->bytes[8]=0x53u; r->bytes[9]=(uint8_t)(ix%8u); r->bytes[10]=0x22u; r->bytes[11]=0x32u;
        r->bytes[12]=0x54u; r->bytes[13]=(uint8_t)(ix%16u); r->bytes[14]=0x23u; r->bytes[15]=0x33u;
        r->bytes[16]=0x55u; r->bytes[17]=(uint8_t)(ix%32u); r->bytes[18]=0x24u; r->bytes[19]=0x34u;
        r->length=20u; r->boundaries=UINT32_C(0x11111);
    } else if (workload == 3u) { /* protocol messages with common envelope and typed payload */
        r->bytes[0]=0x7eu; r->bytes[1]=0x01u; r->bytes[2]=(uint8_t)(ix%8u); r->bytes[3]=(uint8_t)(ix%16u);
        r->bytes[4]=0x10u; r->bytes[5]=0x20u;
        for (j=6u;j<22u;++j) r->bytes[j]=(uint8_t)((j<10u)?(0x30u+(ix%4u)):((ix+j)%8u));
        r->bytes[22]=0x03u; r->bytes[23]=0x7fu; r->length=24u; r->boundaries=UINT32_C(0x400001);
    } else if (workload == 4u) { /* same internal pattern over per-record renamed symbols */
        uint8_t alphabet[4];
        for (j=0u;j<4u;++j) alphabet[j]=(uint8_t)(rng_step(rng)>>24u);
        for (j=0u;j<32u;++j) { unsigned category=(j%8u<4u)?(j%4u):((3u-(j%4u))&3u); r->bytes[j]=alphabet[category]; }
        r->length=32u; r->boundaries=UINT32_C(0x01010101);
    } else if (workload == 5u) { /* random byte sequences */
        for (j=0u;j<32u;++j) r->bytes[j]=(uint8_t)rng_step(rng);
        r->length=32u; r->boundaries=UINT32_C(0x01010101);
    } else { /* adversarial periodic prefix with varying late discriminator */
        for (j=0u;j<32u;++j) r->bytes[j]=(uint8_t)(((j+ix)&1u)?0xaau:0x55u);
        r->bytes[28]=(uint8_t)(ix>>24u); r->bytes[29]=(uint8_t)(ix>>16u);
        r->bytes[30]=(uint8_t)(ix>>8u); r->bytes[31]=(uint8_t)ix;
        r->length=32u; r->boundaries=UINT32_C(0x01010101);
    }
}

static int record_equal(const record *a, const record *b)
{
    return a->length==b->length && a->boundaries==b->boundaries && memcmp(a->bytes,b->bytes,a->length)==0;
}

static unsigned make_corpus(unsigned workload, unsigned seed, record out[RECORDS])
{
    uint32_t state=UINT32_C(0x31415927)^(workload*UINT32_C(0x9e3779b9))^(seed*UINT32_C(0x85ebca6b));
    unsigned used=0u;
    for(unsigned i=0u;i<RECORDS;++i){record x;build_record(workload,i,&state,&x);unsigned j;for(j=0u;j<used;++j)if(record_equal(&out[j],&x))break;if(j==used)out[used++]=x;}
    return used;
}

static unsigned prefix_insert(prefix_store *p, const record *r)
{
    uint16_t parent=0u;
    for(unsigned i=0u;i<r->length;++i){uint8_t boundary=(uint8_t)((r->boundaries>>i)&1u);uint16_t id=p->nodes[parent].child;
        while(id!=UINT16_MAX&&(p->nodes[id].symbol!=r->bytes[i]||p->nodes[id].boundary!=boundary))id=p->nodes[id].sibling;
        if(id==UINT16_MAX){if(p->used==p->capacity)return 0u;id=p->used++;p->nodes[id].symbol=r->bytes[i];p->nodes[id].boundary=boundary;p->nodes[id].child=UINT16_MAX;p->nodes[id].sibling=p->nodes[parent].child;p->nodes[id].terminal=0u;p->nodes[parent].child=id;}
        parent=id;
    }
    p->nodes[parent].terminal=1u;return 1u;
}

static int prefix_lookup(const prefix_store *p, const record *r)
{
    uint16_t parent=0u;
    for(unsigned i=0u;i<r->length;++i){uint8_t boundary=(uint8_t)((r->boundaries>>i)&1u);uint16_t id=p->nodes[parent].child;
        while(id!=UINT16_MAX&&(p->nodes[id].symbol!=r->bytes[i]||p->nodes[id].boundary!=boundary))id=p->nodes[id].sibling;
        if(id==UINT16_MAX)return 0;
        parent=id;
    }
    return p->nodes[parent].terminal!=0u;
}

static unsigned bit_width(unsigned n)
{
    unsigned b=0u; if(n<=1u)return 0u;--n;while(n){++b;n>>=1u;}return b;
}

static void make_dictionary(const record *r,unsigned count,dictionary *d)
{
    memset(d,0,sizeof(*d));
    for(unsigned i=0u;i<count;++i)for(unsigned j=0u;j<r[i].length;++j){uint8_t c=r[i].bytes[j];if((d->present[c>>3u]&(uint8_t)(1u<<(c&7u)))==0u){d->present[c>>3u]|=(uint8_t)(1u<<(c&7u));d->symbols[d->alphabet_size++]=c;}}
    d->bits=(uint8_t)bit_width(d->alphabet_size);
    for(unsigned i=0u;i<d->alphabet_size;++i)d->rank[d->symbols[i]]=(uint8_t)i;
}

static size_t raw_bytes(const record *r,unsigned count)
{
    size_t n=0u;for(unsigned i=0u;i<count;++i)n+=5u+r[i].length;return n;
}

static size_t local_canonical_bytes(const record *r,unsigned count)
{
    size_t total=0u;
    for(unsigned i=0u;i<count;++i){aa_sr_canonical c;aa_sr_sequence s={r[i].bytes,r[i].length,r[i].boundaries};assert(aa_sr_canonical_make(s,&c)==AA_SR_OK);total+=aa_sr_canonical_packed_size(&c);}
    return total;
}

static size_t global_dictionary_bytes(const record *r,unsigned count,const dictionary *d)
{
    size_t symbols=0u;for(unsigned i=0u;i<count;++i)symbols+=r[i].length;
    return 288u+d->alphabet_size+9u*count+(symbols*d->bits+7u)/8u; /* map, presence bits, codebook, framing, offsets, packed codes */
}

static size_t pack_dictionary(const record *r,unsigned count,const dictionary *d,uint8_t *packed,size_t packed_capacity,uint32_t offsets[RECORDS])
{
    size_t bit=0u;memset(packed,0,packed_capacity);
    for(unsigned i=0u;i<count;++i){offsets[i]=(uint32_t)bit;for(unsigned j=0u;j<r[i].length;++j){unsigned code=d->rank[r[i].bytes[j]];for(unsigned b=0u;b<d->bits;++b,++bit)if((code>>b)&1u)packed[bit>>3u]|=(uint8_t)(1u<<(bit&7u));}}
    return (bit+7u)/8u;
}

static void unpack_record(const dictionary *d,const uint8_t *packed,uint32_t start,unsigned length,uint8_t out[32])
{
    size_t bit=start;
    for(unsigned j=0u;j<length;++j){unsigned code=0u;for(unsigned b=0u;b<d->bits;++b,++bit)code|=((packed[bit>>3u]>>(bit&7u))&1u)<<b;out[j]=d->symbols[code];}
}

static int packed_record_equal(const dictionary *d,const uint8_t *packed,uint32_t start,const record *stored,const record *query)
{
    uint8_t decoded[32];if(stored->length!=query->length||stored->boundaries!=query->boundaries)return 0;
    unpack_record(d,packed,start,stored->length,decoded);return memcmp(decoded,query->bytes,stored->length)==0;
}

static uint64_t ns_per_call(clock_t ticks,unsigned operations)
{
    if(operations==0u)return 0u;
    return (uint64_t)ticks*UINT64_C(1000000000)/(uint64_t)CLOCKS_PER_SEC/operations;
}

static void run_workload(unsigned workload,const char *name)
{
    record corpus[RECORDS];unsigned n=make_corpus(workload,0u,corpus);size_t raw=raw_bytes(corpus,n),dag_bytes,dag_align;
    uint32_t nodecap=DAG_CAPACITY;size_t initial_bytes,initial_align;void *raw_arena;aa_sr_dag sizing;aa_sr_dag_key roots[RECORDS];dictionary d;
    prefix_node *prefix;prefix_store ps;unsigned total_symbols=0u;size_t prefix_bytes;uint32_t prefix_nodes;
    aa_sr_canonical canonical_keys[RECORDS];uint8_t local_codes[RECORDS][64],local_lengths[RECORDS];
    uint8_t *packed;uint32_t packed_offsets[RECORDS];size_t packed_bytes;
    assert(aa_sr_dag_requirements((uint16_t)nodecap,&initial_bytes,&initial_align)==AA_SR_OK);raw_arena=malloc(initial_bytes+initial_align);assert(raw_arena);uintptr_t ap=((uintptr_t)raw_arena+initial_align-1u)&~(uintptr_t)(initial_align-1u);assert(aa_sr_dag_init(&sizing,(void*)ap,initial_bytes,(uint16_t)nodecap)==AA_SR_OK);
    for(unsigned i=0u;i<n;++i){aa_sr_sequence s={corpus[i].bytes,corpus[i].length,corpus[i].boundaries};assert(aa_sr_dag_intern(&sizing,s,&roots[i])==AA_SR_OK);total_symbols+=corpus[i].length;}
    unsigned unique_nodes=sizing.count;free(raw_arena);if(unique_nodes==0u)nodecap=1u;else nodecap=unique_nodes;
    assert(aa_sr_dag_requirements((uint16_t)nodecap,&dag_bytes,&dag_align)==AA_SR_OK);
    assert(aa_sr_dag_requirements((uint16_t)(DAG_CAPACITY),&initial_bytes,&initial_align)==AA_SR_OK);
    make_dictionary(corpus,n,&d);
    packed=(uint8_t*)malloc((size_t)total_symbols*d.bits/8u+8u);assert(packed);packed_bytes=pack_dictionary(corpus,n,&d,packed,(size_t)total_symbols*d.bits/8u+8u,packed_offsets);
    for(unsigned i=0u;i<n;++i){uint8_t out[32],len;uint32_t b;aa_sr_sequence s={corpus[i].bytes,corpus[i].length,corpus[i].boundaries};aa_sr_canonical c;size_t z;assert(aa_sr_canonical_make(s,&c)==AA_SR_OK);canonical_keys[i]=c;assert(aa_sr_canonical_pack(&c,local_codes[i],sizeof(local_codes[i]),&z)==AA_SR_OK);assert(z<=sizeof(local_codes[i]));local_lengths[i]=(uint8_t)z;assert(aa_sr_canonical_unpack(local_codes[i],z,out,&len,&b)==AA_SR_OK);assert(len==s.length&&b==s.boundaries&&memcmp(out,s.symbols,len)==0);uint8_t global_out[32];unpack_record(&d,packed,packed_offsets[i],corpus[i].length,global_out);assert(memcmp(global_out,corpus[i].bytes,corpus[i].length)==0);}
    prefix_nodes=1u; /* root */
    prefix=(prefix_node*)calloc((size_t)n*MAX_LENGTH+1u,sizeof(*prefix));assert(prefix);ps.nodes=prefix;ps.used=1u;ps.capacity=(uint16_t)(n*MAX_LENGTH+1u);prefix[0].child=UINT16_MAX;
    for(unsigned i=0u;i<n;++i){assert(prefix_insert(&ps,&corpus[i]));}
    prefix_nodes=ps.used;prefix_bytes=(size_t)prefix_nodes*sizeof(prefix_node);

    /* Build minimum-capacity DAG and verify independent expansion against raw source bytes. */
    raw_arena=malloc(dag_bytes+dag_align);assert(raw_arena);ap=((uintptr_t)raw_arena+dag_align-1u)&~(uintptr_t)(dag_align-1u);aa_sr_dag dag;assert(aa_sr_dag_init(&dag,(void*)ap,dag_bytes,(uint16_t)nodecap)==AA_SR_OK);
    uint64_t exact_checksum=0u;
    for(unsigned i=0u;i<n;++i){aa_sr_sequence s={corpus[i].bytes,corpus[i].length,corpus[i].boundaries};uint8_t out[MAX_LENGTH];uint32_t b;aa_sr_dag_key k;
        aa_sr_exact e;aa_sr_canonical c;assert(aa_sr_exact_make(s,&e)==AA_SR_OK);assert(aa_sr_canonical_make(s,&c)==AA_SR_OK);
        assert(aa_sr_dag_intern(&dag,s,&k)==AA_SR_OK);roots[i]=k;assert(aa_sr_dag_expand(&dag,k,out,sizeof(out),&b)==AA_SR_OK);assert(b==s.boundaries&&memcmp(out,s.symbols,s.length)==0);
        exact_checksum+=e.length+c.alphabet_size;
    }
    assert(dag.count==unique_nodes);

    /* Timed batches are long enough to exceed the coarse clock tick. */
    unsigned repeats=100000u/n, build_repeats=100u, lookup_repeats=10000u/n;
    if(repeats<500u)repeats=500u;
    if(lookup_repeats<100u)lookup_repeats=100u;
    uint8_t raw_buffer[RECORDS*(MAX_LENGTH+5u)];
    clock_t t0=clock();
    for(unsigned rep=0u;rep<repeats;++rep)for(unsigned i=0u;i<n;++i){aa_sr_exact e;assert(aa_sr_exact_make((aa_sr_sequence){corpus[i].bytes,corpus[i].length,corpus[i].boundaries},&e)==AA_SR_OK);exact_checksum+=e.bytes[0];}
    clock_t exact_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<repeats;++rep)for(unsigned i=0u;i<n;++i){aa_sr_canonical c;uint8_t temp[64];size_t written;assert(aa_sr_canonical_make((aa_sr_sequence){corpus[i].bytes,corpus[i].length,corpus[i].boundaries},&c)==AA_SR_OK);assert(aa_sr_canonical_pack(&c,temp,sizeof(temp),&written)==AA_SR_OK);exact_checksum+=written;}
    clock_t canonical_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<build_repeats;++rep){assert(aa_sr_dag_init(&dag,(void*)ap,dag_bytes,(uint16_t)nodecap)==AA_SR_OK);for(unsigned i=0u;i<n;++i)assert(aa_sr_dag_intern(&dag,(aa_sr_sequence){corpus[i].bytes,corpus[i].length,corpus[i].boundaries},&roots[i])==AA_SR_OK);}
    clock_t dag_build_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<build_repeats;++rep){memset(prefix,0,((size_t)n*MAX_LENGTH+1u)*sizeof(*prefix));ps.used=1u;ps.nodes=prefix;ps.capacity=(uint16_t)(n*MAX_LENGTH+1u);prefix[0].child=UINT16_MAX;for(unsigned i=0u;i<n;++i)assert(prefix_insert(&ps,&corpus[i]));}
    clock_t prefix_build_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<lookup_repeats;++rep)for(unsigned i=0u;i<n;++i){record q=corpus[i];unsigned j;for(j=0u;j<n;++j)if(record_equal(&q,&corpus[j]))break;assert(j<n);}
    clock_t raw_lookup_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<lookup_repeats;++rep)for(unsigned i=0u;i<n;++i)assert(prefix_lookup(&ps,&corpus[i]));
    clock_t prefix_lookup_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<lookup_repeats;++rep)for(unsigned i=0u;i<n;++i){aa_sr_dag_key k;assert(aa_sr_dag_intern(&dag,(aa_sr_sequence){corpus[i].bytes,corpus[i].length,corpus[i].boundaries},&k)==AA_SR_OK);assert(k.root==roots[i].root);}
    clock_t dag_lookup_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<lookup_repeats;++rep)for(unsigned i=0u;i<n;++i){aa_sr_canonical query;assert(aa_sr_canonical_make((aa_sr_sequence){corpus[i].bytes,corpus[i].length,corpus[i].boundaries},&query)==AA_SR_OK);unsigned j;for(j=0u;j<n;++j)if(aa_sr_canonical_equal(&query,&canonical_keys[j]))break;assert(j<n);}
    clock_t canonical_lookup_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<lookup_repeats;++rep)for(unsigned i=0u;i<n;++i){unsigned j;for(j=0u;j<n;++j)if(packed_record_equal(&d,packed,packed_offsets[j],&corpus[j],&corpus[i]))break;assert(j<n);}
    clock_t dictionary_lookup_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<repeats;++rep)for(unsigned i=0u;i<n;++i){uint8_t out[MAX_LENGTH];uint32_t b;assert(aa_sr_dag_expand(&dag,roots[i],out,sizeof(out),&b)==AA_SR_OK);assert(b==corpus[i].boundaries&&memcmp(out,corpus[i].bytes,corpus[i].length)==0);}
    clock_t expansion_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<repeats;++rep)for(unsigned i=0u;i<n;++i){uint8_t out[32],len;uint32_t b;assert(aa_sr_canonical_unpack(local_codes[i],local_lengths[i],out,&len,&b)==AA_SR_OK);assert(b==corpus[i].boundaries&&len==corpus[i].length&&memcmp(out,corpus[i].bytes,len)==0);}
    clock_t canonical_expand_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<repeats;++rep)for(unsigned i=0u;i<n;++i){uint8_t out[32];unpack_record(&d,packed,packed_offsets[i],corpus[i].length,out);assert(memcmp(out,corpus[i].bytes,corpus[i].length)==0);}
    clock_t dictionary_expand_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<repeats;++rep){size_t pos=0u;for(unsigned i=0u;i<n;++i){raw_buffer[pos++]=corpus[i].length;for(unsigned b=0u;b<4u;++b)raw_buffer[pos++]=(uint8_t)(corpus[i].boundaries>>(8u*b));memcpy(raw_buffer+pos,corpus[i].bytes,corpus[i].length);pos+=corpus[i].length;}exact_checksum+=pos;}
    clock_t raw_build_ticks=clock()-t0;
    t0=clock();
    for(unsigned rep=0u;rep<build_repeats;++rep){dictionary temp;make_dictionary(corpus,n,&temp);exact_checksum+=temp.alphabet_size;}
    clock_t dictionary_build_ticks=clock()-t0;

    size_t dag_persistent=dag_bytes+(size_t)n*sizeof(aa_sr_dag_key)+sizeof(aa_sr_dag);
    size_t dag_peak=dag_persistent+416u;
    size_t global_dict=global_dictionary_bytes(corpus,n,&d);
    size_t local_can=local_canonical_bytes(corpus,n);
    size_t prefix_total=prefix_bytes;
    printf("phase8_workload name=%s records=%u symbols=%u distinct_dag_nodes=%u alphabet=%u avg_length_milli=%u\n",name,n,total_symbols,unique_nodes,d.alphabet_size,(unsigned)(1000u*total_symbols/n));
    printf("phase8_memory workload=%s raw=%zu exact_key=%zu local_canonical=%zu canonical_temp=%zu global_dictionary=%zu dictionary_build_temp=%zu prefix_tree=%zu dag_arena=%zu dag_roots=%zu dag_context=%zu dag_persistent=%zu dag_stack_workspace=%zu dag_peak=%zu prefix_nodes=%u dag_capacity=%u packed_dictionary_data=%zu\n",
           name,raw,raw,local_can,sizeof(aa_sr_canonical),global_dict,sizeof(dictionary)-288u,prefix_total,dag_bytes,n*sizeof(aa_sr_dag_key),sizeof(aa_sr_dag),dag_persistent,(size_t)416u,dag_peak,prefix_nodes,nodecap,packed_bytes);
    printf("phase8_timing_ns_host workload=%s construct_per_record raw=%llu exact=%llu canonical=%llu global_dictionary=%llu prefix=%llu dag=%llu lookup_per_record raw_linear=%llu canonical_linear=%llu packed_dictionary=%llu prefix=%llu dag_reencode=%llu expand_per_record canonical=%llu global_dictionary=%llu dag=%llu repeats=%u lookup_repeats=%u build_repeats=%u checksum=%llu\n",
           name,(unsigned long long)ns_per_call(raw_build_ticks,repeats*n),(unsigned long long)ns_per_call(exact_ticks,repeats*n),(unsigned long long)ns_per_call(canonical_ticks,repeats*n),(unsigned long long)ns_per_call(dictionary_build_ticks,build_repeats*n),(unsigned long long)ns_per_call(prefix_build_ticks,build_repeats*n),(unsigned long long)ns_per_call(dag_build_ticks,build_repeats*n),(unsigned long long)ns_per_call(raw_lookup_ticks,lookup_repeats*n),(unsigned long long)ns_per_call(canonical_lookup_ticks,lookup_repeats*n),(unsigned long long)ns_per_call(dictionary_lookup_ticks,lookup_repeats*n),(unsigned long long)ns_per_call(prefix_lookup_ticks,lookup_repeats*n),(unsigned long long)ns_per_call(dag_lookup_ticks,lookup_repeats*n),(unsigned long long)ns_per_call(canonical_expand_ticks,repeats*n),(unsigned long long)ns_per_call(dictionary_expand_ticks,repeats*n),(unsigned long long)ns_per_call(expansion_ticks,repeats*n),repeats,lookup_repeats,build_repeats,(unsigned long long)exact_checksum);

    /* Compact alpha-rank pattern equivalence is valid only if literal IDs do not define semantics. */
    if(workload==4u){aa_sr_canonical a,b;record x,y;uint32_t st=99u;build_record(workload,3u,&st,&x);build_record(workload,4u,&st,&y);assert(aa_sr_canonical_make((aa_sr_sequence){x.bytes,x.length,x.boundaries},&a)==AA_SR_OK);assert(aa_sr_canonical_make((aa_sr_sequence){y.bytes,y.length,y.boundaries},&b)==AA_SR_OK);assert(aa_sr_canonical_pattern_equal(&a,&b));assert(!aa_sr_canonical_equal(&a,&b));printf("phase8_renaming workload=%s pattern_equal=1 identity_equal=0 semantic_preservation=only_if_task_is_renaming_invariant\n",name);}
    free(prefix);free(raw_arena);free(packed);
}

static void break_even_table(void)
{
    puts("phase8_dag_break_even: with N records and C unique pair nodes, minimum persistent bytes = 4*C + 2*pow2ceil(2*C) + 4*N + sizeof(context); peak adds 416-byte intern workspace. It beats raw only when that total < sum(length+5). This excludes application labels equally from both.");
    for(unsigned c=1u;c<=64u;c*=2u){size_t b,a;assert(aa_sr_dag_requirements((uint16_t)c,&b,&a)==AA_SR_OK);printf("phase8_dag_capacity capacity=%u arena_bytes=%zu bytes_per_possible_node_milli=%u\n",c,b,(unsigned)(1000u*b/c));}
}

static void canonical_seed_campaign(void)
{
    size_t rawv[10],codev[10];
    for(unsigned seed=0u;seed<10u;++seed){record corpus[RECORDS];unsigned n=make_corpus(4u,seed+1u,corpus);rawv[seed]=raw_bytes(corpus,n);codev[seed]=local_canonical_bytes(corpus,n);assert(codev[seed]<rawv[seed]);for(unsigned i=0u;i<n;++i){aa_sr_canonical c;uint8_t packed[64],decoded[32],len;uint32_t b;size_t written;assert(aa_sr_canonical_make((aa_sr_sequence){corpus[i].bytes,corpus[i].length,corpus[i].boundaries},&c)==AA_SR_OK);assert(aa_sr_canonical_pack(&c,packed,sizeof(packed),&written)==AA_SR_OK);assert(aa_sr_canonical_unpack(packed,written,decoded,&len,&b)==AA_SR_OK);assert(len==corpus[i].length&&b==corpus[i].boundaries&&memcmp(decoded,corpus[i].bytes,len)==0);}}
    size_t min_save=SIZE_MAX,max_save=0u,total_save=0u;for(unsigned i=0u;i<10u;++i){size_t save=100u-(100u*codev[i]/rawv[i]);if(save<min_save)min_save=save;if(save>max_save)max_save=save;total_save+=save;}
    printf("phase8_canonical_memory_repro seeds=10 corpus=renamed_repeated_subsequences records=%u raw_bytes_seed0=%zu packed_bytes_seed0=%zu saving_percent_min=%zu mean=%zu max=%zu all_roundtrips=PASS\n",RECORDS,rawv[0],codev[0],min_save,total_save/10u,max_save);
}

int main(void)
{
    static const char *names[]={"repeated_configurations","repeated_events","hierarchical_states","protocol_patterns","renamed_repeated_subsequences","random_bytes","adversarial_periodic"};
    break_even_table();
    for(unsigned i=0u;i<sizeof(names)/sizeof(names[0]);++i)run_workload(i,names[i]);
    canonical_seed_campaign();
    puts("phase8_workload_campaign PASS datasets=7 deterministic_seeded=1 reference_roundtrips=all");
    return 0;
}
