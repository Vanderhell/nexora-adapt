#define _POSIX_C_SOURCE 200809L
#include "adaptive_automata.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define SAMPLES 20000u
#define CALIBRATION 4000u
#define PRUNE_SAMPLES 64u

static uint64_t timer_frequency(void) {
#ifdef _WIN32
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return (uint64_t)frequency.QuadPart;
#else
    return UINT64_C(1000000000);
#endif
}

static uint64_t now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER counter;
    uint64_t frequency, ticks, seconds, remainder;
    QueryPerformanceCounter(&counter);
    frequency = timer_frequency();
    ticks = (uint64_t)counter.QuadPart;
    seconds = ticks / frequency;
    remainder = ticks % frequency;
    return seconds * UINT64_C(1000000000) + remainder * UINT64_C(1000000000) / frequency;
#else
    struct timespec time;
    (void)clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
#endif
}

static int compare_u64(const void *left, const void *right) {
    uint64_t a=*(const uint64_t *)left,b=*(const uint64_t *)right;
    return (a>b)-(a<b);
}

static uint64_t timer_overhead(uint64_t *scratch) {
    size_t i;
    uint64_t total=0;
    for(i=0;i<CALIBRATION;i++){uint64_t start=now_ns();scratch[i]=now_ns()-start;}
    for(i=0;i<CALIBRATION;i++)total+=scratch[i];
    qsort(scratch,CALIBRATION,sizeof(*scratch),compare_u64);
    return total/CALIBRATION;
}

static void report(const char *name,uint64_t *values,size_t count,uint64_t overhead) {
    size_t p95=(count*95u)/100u,p99=(count*99u)/100u;
    qsort(values,count,sizeof(*values),compare_u64);
    printf("%s_corrected_ns median=%llu p95=%llu p99=%llu max=%llu samples=%zu timer_pair_overhead_mean_ns=%llu\n",name,
           (unsigned long long)values[count/2],(unsigned long long)values[p95],
           (unsigned long long)values[p99],(unsigned long long)values[count-1],count,
           (unsigned long long)overhead);
}

static uint64_t corrected(uint64_t elapsed,uint64_t overhead){return elapsed>overhead?elapsed-overhead:0;}

static int init_model(aa_context *ctx,void **arena,const aa_config *config,size_t *bytes,size_t *alignment){
    if(aa_memory_requirements(config,bytes,alignment)!=AA_OK)return 0;
    *arena=malloc(*bytes);
    return *arena&&((uintptr_t)*arena%*alignment)==0&&aa_init(ctx,*arena,*bytes,config)==AA_OK;
}

int main(void) {
    aa_config config={128,8,1,0,1},prune_config={128,1,1,0,1},decay_config={512,2,UINT16_MAX,1,1};
    aa_context context,prune_context,decay_context;
    uint8_t sequence[8]={0,1,2,3,4,5,6,7},pair[2];
    uint64_t *training=(uint64_t*)malloc(SAMPLES*sizeof(*training));
    uint64_t *classification=(uint64_t*)malloc(SAMPLES*sizeof(*classification));
    uint64_t *pruning=(uint64_t*)malloc(PRUNE_SAMPLES*sizeof(*pruning));
    uint64_t *decay=(uint64_t*)malloc(SAMPLES*sizeof(*decay));
    uint64_t *calibration=(uint64_t*)malloc(CALIBRATION*sizeof(*calibration));
    size_t bytes,alignment,i,j;
    void *arena,*prune_arena,*decay_arena;
    aa_result result;
    uint64_t overhead,start,elapsed;
    if(!training||!classification||!pruning||!decay||!calibration)return 2;
    overhead=timer_overhead(calibration);
    if(!init_model(&context,&arena,&config,&bytes,&alignment))return 3;
    printf("compiler=%s timer_frequency_hz=%llu timer_pair_overhead_mean_ns=%llu calibration_pairs=%u sample_set=fixed_sequence samples=%u arena_bytes=%zu alignment=%zu\n",
#ifdef _MSC_VER
           "MSVC",
#elif defined(__clang__)
           "Clang",
#elif defined(__GNUC__)
           "GCC",
#else
           "unknown",
#endif
           (unsigned long long)timer_frequency(),(unsigned long long)overhead,CALIBRATION,SAMPLES,bytes,alignment);
    for(i=0;i<SAMPLES;i++){start=now_ns();if(aa_train(&context,sequence,sizeof(sequence),AA_ACCEPT)!=AA_OK)return 4;training[i]=corrected(now_ns()-start,overhead);}
    for(i=0;i<SAMPLES;i++){start=now_ns();if(aa_classify(&context,sequence,sizeof(sequence),&result)!=AA_OK)return 5;classification[i]=corrected(now_ns()-start,overhead);}
    report("train",training,SAMPLES,overhead);report("classify",classification,SAMPLES,overhead);

    if(!init_model(&prune_context,&prune_arena,&prune_config,&bytes,&alignment))return 6;
    for(i=0;i<PRUNE_SAMPLES;i++){
        if(aa_reset(&prune_context)!=AA_OK)return 7;
        for(j=0;j<127;j++){uint8_t symbol=(uint8_t)j;if(aa_train(&prune_context,&symbol,1,AA_ACCEPT)!=AA_OK)return 8;}
        pair[0]=(uint8_t)127;start=now_ns();if(aa_train(&prune_context,pair,1,AA_ACCEPT)!=AA_OK)return 9;elapsed=now_ns()-start;pruning[i]=corrected(elapsed,overhead);
    }
    report("prune_insert",pruning,PRUNE_SAMPLES,overhead);

    if(!init_model(&decay_context,&decay_arena,&decay_config,&bytes,&alignment))return 10;
    for(i=0;i<256;i++){uint8_t symbol=(uint8_t)i;if(aa_train(&decay_context,&symbol,1,AA_ACCEPT)!=AA_OK)return 11;}
    for(i=0;i<255;i++){pair[0]=(uint8_t)i;pair[1]=(uint8_t)1;if(aa_train(&decay_context,pair,2,AA_ACCEPT)!=AA_OK)return 11;}
    {aa_stats_data stats;if(aa_stats(&decay_context,&stats)!=AA_OK)return 12;printf("decay_before_fill=%u\n",stats.live_states);}
    pair[0]=255;pair[1]=1;if(aa_train(&decay_context,pair,2,AA_ACCEPT)!=AA_OK)return 12;
    {aa_stats_data stats;if(aa_stats(&decay_context,&stats)!=AA_OK)return 13;printf("decay_model_live_states=%u target=%u\n",stats.live_states,decay_config.max_states);if(stats.live_states!=decay_config.max_states)return 13;}
    pair[0]=0;pair[1]=1;
    for(i=0;i<SAMPLES;i++){start=now_ns();if(aa_train(&decay_context,pair,2,AA_ACCEPT)!=AA_OK)return 14;decay[i]=corrected(now_ns()-start,overhead);}
    report("decay_sweep_train",decay,SAMPLES,overhead);
    free(arena);free(prune_arena);free(decay_arena);free(training);free(classification);free(pruning);free(decay);free(calibration);return 0;
}
