#include "adaptive_automata.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEEDS 10u
#define MAX_EXAMPLES 32u
#define MAX_LENGTH 8u
#define MAX_TABLE 4096u

typedef struct { uint8_t length, symbols[MAX_LENGTH]; aa_label label; } sample;
typedef struct { uint16_t accept, reject; uint8_t length, symbols[MAX_LENGTH]; } entry;
typedef struct { uint32_t correct, classified, unknown, false_accept, false_reject; } score;
typedef enum { TASK_LANGUAGE, TASK_PREFIX, TASK_NOISE, TASK_CONFLICT, TASK_REVERSAL, TASK_RANDOM } task;
static const uint32_t seeds[SEEDS]={1u,7u,19u,42u,73u,101u,313u,997u,2027u,65537u};
static const uint32_t capacities[]={8,32,128,512,2048};
static const char *task_names[]={"language","prefix","noise","conflict","reversal","random_control"};

static uint32_t next_random(uint32_t *s){uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;*s=x;return *s=x;}
static aa_label truth(task t,const uint8_t *s,size_t n,int reversed){
    unsigned v=0,i;
    if(t==TASK_LANGUAGE||t==TASK_REVERSAL)return ((s[0]==0)^reversed)?AA_ACCEPT:AA_REJECT;
    if(t==TASK_PREFIX)return (n>=2&&s[0]==0&&s[1]==1)?AA_ACCEPT:AA_REJECT;
    if(t==TASK_NOISE){for(i=0;i<n;i++)v^=s[i];return (v&1u)?AA_ACCEPT:AA_REJECT;}
    return AA_REJECT;
}
static void add_sample(sample *a,unsigned *n,const uint8_t *s,size_t len,aa_label label){sample *p=&a[(*n)++];p->length=(uint8_t)len;memcpy(p->symbols,s,len);p->label=label;}
static void dataset(task t,uint32_t seed,sample *train,unsigned *tn,sample *test,unsigned *vn){
    uint32_t r=seed;unsigned i;uint8_t s[MAX_LENGTH];*tn=*vn=0;
    if(t==TASK_LANGUAGE){
        for(i=0;i<16;i+=2){s[0]=(uint8_t)(i>>3);s[1]=(uint8_t)((i>>2)&1);s[2]=(uint8_t)((i>>1)&1);s[3]=(uint8_t)(i&1);add_sample(train,tn,s,4,truth(t,s,4,0));}
        for(i=1;i<16;i+=2){s[0]=(uint8_t)(i>>3);s[1]=(uint8_t)((i>>2)&1);s[2]=(uint8_t)((i>>1)&1);s[3]=(uint8_t)(i&1);add_sample(test,vn,s,4,truth(t,s,4,0));}
    } else if(t==TASK_REVERSAL){
        for(i=0;i<16;i++){s[0]=(uint8_t)(i>>3);s[1]=(uint8_t)((i>>2)&1);s[2]=(uint8_t)((i>>1)&1);s[3]=(uint8_t)(i&1);add_sample(train,tn,s,4,truth(t,s,4,0));add_sample(test,vn,s,4,truth(t,s,4,1));}
    } else if(t==TASK_PREFIX){
        for(i=0;i<8;i++){s[0]=0;s[1]=(uint8_t)(i<4?1:2);s[2]=(uint8_t)(i%4);s[3]=(uint8_t)(i/4);add_sample(train,tn,s,4,truth(t,s,4,0));}
        for(i=0;i<8;i++){s[0]=0;s[1]=(uint8_t)(i<4?1:2);s[2]=(uint8_t)(4+i%4);s[3]=(uint8_t)(i/4);add_sample(test,vn,s,4,truth(t,s,4,0));}
    } else if(t==TASK_NOISE){
        for(i=0;i<32;i+=2){s[0]=(uint8_t)(i>>4);s[1]=(uint8_t)((i>>2)&3);s[2]=(uint8_t)(i&3);{aa_label y=truth(t,s,3,0);if(next_random(&r)%10u==0)y=y==AA_ACCEPT?AA_REJECT:AA_ACCEPT;add_sample(train,tn,s,3,y);}}
        for(i=1;i<32;i+=2){s[0]=(uint8_t)(i>>4);s[1]=(uint8_t)((i>>2)&3);s[2]=(uint8_t)(i&3);add_sample(test,vn,s,3,truth(t,s,3,0));}
    } else if(t==TASK_CONFLICT){
        s[0]=4;s[1]=2;s[2]=4;add_sample(train,tn,s,3,AA_ACCEPT);add_sample(train,tn,s,3,AA_REJECT);add_sample(train,tn,s,3,AA_ACCEPT);add_sample(train,tn,s,3,AA_REJECT);
        for(i=0;i<12;i++){s[0]=(uint8_t)(20+i);s[1]=(uint8_t)(i&3);s[2]=(uint8_t)(i>>2);add_sample(train,tn,s,3,(i&1)?AA_ACCEPT:AA_REJECT);}
        s[0]=4;s[1]=2;s[2]=4;add_sample(test,vn,s,3,AA_ACCEPT);
        for(i=0;i<4;i++){s[0]=(uint8_t)(20+i);s[1]=(uint8_t)(i&3);s[2]=(uint8_t)(i>>2);add_sample(test,vn,s,3,(i&1)?AA_ACCEPT:AA_REJECT);}
        s[0]=4;s[1]=2;s[2]=5;add_sample(test,vn,s,3,AA_ACCEPT);s[0]=4;s[1]=2;s[2]=6;add_sample(test,vn,s,3,AA_REJECT);s[0]=20;s[1]=1;s[2]=9;add_sample(test,vn,s,3,AA_REJECT);
    } else {
        for(i=0;i<32;i+=2){s[0]=(uint8_t)(i>>4);s[1]=(uint8_t)((i>>2)&3);s[2]=(uint8_t)(i&3);add_sample(train,tn,s,3,(next_random(&r)&1u)?AA_ACCEPT:AA_REJECT);}
        for(i=1;i<32;i+=2){s[0]=(uint8_t)(i>>4);s[1]=(uint8_t)((i>>2)&3);s[2]=(uint8_t)(i&3);add_sample(test,vn,s,3,(next_random(&r)&1u)?AA_ACCEPT:AA_REJECT);}
    }
}
static void score_one(score *s,aa_label expected,aa_outcome actual){if(actual==AA_UNKNOWN){s->unknown++;return;}s->classified++;if(actual==(expected==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT))s->correct++;else if(actual==AA_PREDICT_ACCEPT)s->false_accept++;else s->false_reject++;}
static score eval_aa(const aa_context *ctx,const sample *set,unsigned n){score z={0};unsigned i;for(i=0;i<n;i++){aa_result q;if(aa_classify(ctx,set[i].symbols,set[i].length,&q)==AA_OK)score_one(&z,set[i].label,q.outcome);}return z;}
static aa_outcome predict_table(const entry *table,size_t used,const sample *s,int suffix){int a=0,r=0;size_t i;for(i=0;i<used;i++){size_t len=table[i].length;if(suffix){size_t k=len<2?len:2;if(s->length<k)continue;if(k&&memcmp(table[i].symbols+len-k,s->symbols+s->length-k,k)==0){a+=table[i].accept;r+=table[i].reject;}}else if(s->length==len&&!memcmp(table[i].symbols,s->symbols,len)){a+=table[i].accept;r+=table[i].reject;}}return a>r?AA_PREDICT_ACCEPT:r>a?AA_PREDICT_REJECT:AA_UNKNOWN;}
static void train_table(entry *table,size_t slots,size_t *used,const sample *s,int suffix){size_t i,len=s->length;for(i=0;i<*used;i++){size_t old=table[i].length,k;if(suffix){k=old<len?old:len;if(k>2)k=2;if(old>=k&&len>=k&&memcmp(table[i].symbols+old-k,s->symbols+len-k,k)==0)break;}else if(old==len&&!memcmp(table[i].symbols,s->symbols,len))break;}if(i==*used){if(*used>=slots)return;memset(&table[i],0,sizeof(table[i]));table[i].length=(uint8_t)len;memcpy(table[i].symbols,s->symbols,len);++*used;}if(s->label==AA_ACCEPT){if(table[i].accept!=UINT16_MAX)++table[i].accept;}else if(table[i].reject!=UINT16_MAX)++table[i].reject;}
static score eval_table(const entry *tab,size_t used,const sample *set,unsigned n,int suffix){score z={0};unsigned i;for(i=0;i<n;i++)score_one(&z,set[i].label,predict_table(tab,used,&set[i],suffix));return z;}
static aa_outcome dfa_predict(task t,const sample*s,int reversed){aa_label y=truth(t,s->symbols,s->length,reversed);return y==AA_ACCEPT?AA_PREDICT_ACCEPT:AA_PREDICT_REJECT;}
static void print_score(const char *prefix,score s,unsigned n){printf("%s_correct=%u/%u accuracy_classified_permille=%u overall_accuracy_permille=%u coverage_permille=%u unknown_permille=%u false_accept=%u false_reject=%u",prefix,s.correct,n,s.classified?s.correct*1000u/s.classified:0,s.correct*1000u/n,s.classified*1000u/n,s.unknown*1000u/n,s.false_accept,s.false_reject);}
typedef struct {unsigned overall[SEEDS],conditional[SEEDS],coverage[SEEDS],unknown[SEEDS],false_accept[SEEDS],false_reject[SEEDS];} distribution;
static void collect(distribution*d,unsigned seed,score s,unsigned n){d->overall[seed]=s.correct*1000u/n;d->conditional[seed]=s.classified?s.correct*1000u/s.classified:0;d->coverage[seed]=s.classified*1000u/n;d->unknown[seed]=s.unknown*1000u/n;d->false_accept[seed]=s.false_accept*1000u/n;d->false_reject[seed]=s.false_reject*1000u/n;}
static void overlap_counts(const sample *train,unsigned tn,const sample *test,unsigned vn,unsigned *exact,unsigned *prefix){unsigned i,j;*exact=*prefix=0;for(i=0;i<vn;i++){int same=0,shared=0;for(j=0;j<tn;j++){size_t k,limit=train[j].length<test[i].length?train[j].length:test[i].length;if(train[j].length==test[i].length&&!memcmp(train[j].symbols,test[i].symbols,test[i].length))same=1;for(k=1;k<=limit;k++)if(!memcmp(train[j].symbols,test[i].symbols,k)){shared=1;break;}}if(same)++*exact;else if(shared)++*prefix;}}
static int cmp_u(const void*a,const void*b){unsigned x=*(const unsigned*)a,y=*(const unsigned*)b;return (x>y)-(x<y);}
static void aggregate(const char*model,const char*task_name,unsigned cap,distribution*d){qsort(d->overall,SEEDS,sizeof(unsigned),cmp_u);qsort(d->conditional,SEEDS,sizeof(unsigned),cmp_u);qsort(d->coverage,SEEDS,sizeof(unsigned),cmp_u);qsort(d->unknown,SEEDS,sizeof(unsigned),cmp_u);qsort(d->false_accept,SEEDS,sizeof(unsigned),cmp_u);qsort(d->false_reject,SEEDS,sizeof(unsigned),cmp_u);printf("aggregate model=%s task=%s cap=%u overall_median_permille=%u overall_IQR_permille=%u classified_accuracy_median_permille=%u classified_accuracy_IQR_permille=%u coverage_median_permille=%u unknown_median_permille=%u false_accept_median_permille=%u false_reject_median_permille=%u\n",model,task_name,cap,(d->overall[4]+d->overall[5])/2u,d->overall[7]-d->overall[2],(d->conditional[4]+d->conditional[5])/2u,d->conditional[7]-d->conditional[2],(d->coverage[4]+d->coverage[5])/2u,(d->unknown[4]+d->unknown[5])/2u,(d->false_accept[4]+d->false_accept[5])/2u,(d->false_reject[4]+d->false_reject[5])/2u);}

int main(void){unsigned ti,ci,si;for(ti=0;ti<6;ti++)for(ci=0;ci<5;ci++){
    distribution aa_dist={0},exact_dist={0},suffix_dist={0},dfa_dist={0};
    for(si=0;si<SEEDS;si++){aa_config cfg={capacities[ci],8,1,0,1};aa_context ctx;sample train[MAX_EXAMPLES],test[MAX_EXAMPLES];unsigned tn,vn,exact_overlap,prefix_overlap,adaptation=0;size_t arena_bytes,align,table_slots,used_exact=0,used_suffix=0,i;void*arena;entry *exact,*suffix;score sa,se,ss,sd,initial;aa_stats_data stats;dataset((task)ti,seeds[si],train,&tn,test,&vn);overlap_counts(train,tn,test,vn,&exact_overlap,&prefix_overlap);if(aa_memory_requirements(&cfg,&arena_bytes,&align)!=AA_OK)return 2;arena=malloc(arena_bytes);if(!arena||((uintptr_t)arena%align))return 3;if(aa_init(&ctx,arena,arena_bytes,&cfg)!=AA_OK)return 4;table_slots=arena_bytes/sizeof(entry);if(table_slots>MAX_TABLE)table_slots=MAX_TABLE;exact=(entry*)calloc(table_slots,sizeof(entry));suffix=(entry*)calloc(table_slots,sizeof(entry));if(!exact||!suffix)return 5;
        for(i=0;i<tn;i++){(void)aa_train(&ctx,train[i].symbols,train[i].length,train[i].label);train_table(exact,table_slots,&used_exact,&train[i],0);train_table(suffix,table_slots,&used_suffix,&train[i],1);}
        sa=eval_aa(&ctx,test,vn);initial=sa;se=eval_table(exact,used_exact,test,vn,0);ss=eval_table(suffix,used_suffix,test,vn,1);sd=(score){0};if(ti!=TASK_RANDOM&&ti!=TASK_CONFLICT)for(i=0;i<vn;i++)score_one(&sd,test[i].label,dfa_predict((task)ti,&test[i],ti==TASK_REVERSAL));
        if(ti==TASK_REVERSAL){unsigned epoch;for(epoch=1;epoch<=8;epoch++){for(i=0;i<tn;i++)(void)aa_train(&ctx,train[i].symbols,train[i].length,train[i].label==AA_ACCEPT?AA_REJECT:AA_ACCEPT);adaptation+=tn;sa=eval_aa(&ctx,test,vn);if(sa.correct==vn)break;}printf("task=%s seed=%u cap=%u exact_overlap=%u prefix_only_overlap=%u reversal_initial_permille=%u reversal_adaptation_calls=%u ",task_names[ti],seeds[si],capacities[ci],exact_overlap,prefix_overlap,initial.correct*1000u/vn,adaptation);}
        else printf("task=%s seed=%u cap=%u exact_overlap=%u prefix_only_overlap=%u ",task_names[ti],seeds[si],capacities[ci],exact_overlap,prefix_overlap);
        print_score("AA",sa,vn);putchar(' ');print_score("exact",se,vn);putchar(' ');print_score("suffix2",ss,vn);if(ti!=TASK_RANDOM&&ti!=TASK_CONFLICT){putchar(' ');print_score("oracle_DFA",sd,vn);}aa_stats(&ctx,&stats);printf(" live=%u train_success=%llu train_capacity_failures=%llu arena_bytes=%zu table_budget_bytes=%zu exact_slots=%zu suffix_slots=%zu\n",stats.live_states,(unsigned long long)stats.training_calls,(unsigned long long)stats.capacity_failures,arena_bytes,table_slots*sizeof(entry),table_slots,table_slots);
        collect(&aa_dist,si,sa,vn);collect(&exact_dist,si,se,vn);collect(&suffix_dist,si,ss,vn);collect(&dfa_dist,si,sd,vn);free(exact);free(suffix);free(arena);
    }
    aggregate("AA",task_names[ti],capacities[ci],&aa_dist);aggregate("exact",task_names[ti],capacities[ci],&exact_dist);aggregate("suffix2",task_names[ti],capacities[ci],&suffix_dist);if(ti!=TASK_RANDOM&&ti!=TASK_CONFLICT)aggregate("oracle_DFA",task_names[ti],capacities[ci],&dfa_dist);
    }
    return 0;
}
