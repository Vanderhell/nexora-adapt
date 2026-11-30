#include "adaptive_automata.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static uint32_t crc32(const uint8_t *data, size_t length) {
    uint32_t crc = UINT32_MAX;
    size_t i;
    unsigned bit;
    for (i = 0; i < length; ++i) {
        crc ^= data[i];
        for (bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return crc ^ UINT32_MAX;
}

static void put32(uint8_t *p, uint32_t value) {
    p[0]=(uint8_t)value; p[1]=(uint8_t)(value>>8); p[2]=(uint8_t)(value>>16); p[3]=(uint8_t)(value>>24);
}

static uint32_t fuzz_next(uint32_t *state) {
    uint32_t x=*state; x^=x<<13; x^=x>>17; x^=x<<5; *state=x; return x;
}

static aa_status reject_snapshot_preserving(aa_context *ctx, const uint8_t *bad, size_t length,
                                            uint8_t *before, uint8_t *after, size_t capacity) {
    size_t written, current;
    aa_status status;
    assert(aa_export(ctx,before,capacity,&written)==AA_OK);
    status=aa_import(ctx,bad,length);
    assert(status!=AA_OK);
    assert(aa_export(ctx,after,capacity,&current)==AA_OK);
    assert(current==written && memcmp(before,after,written)==0);
    return status;
}

static void *arena_make(const aa_config *config, size_t *bytes) {
    size_t alignment;
    void *memory;
    assert(aa_memory_requirements(config, bytes, &alignment) == AA_OK);
    memory = malloc(*bytes);
    assert(memory != NULL);
    assert(((uintptr_t)memory % alignment) == 0);
    return memory;
}

int main(void) {
    aa_config config = {32, 8, 1, 0, 1};
    aa_context first, second;
    size_t arena_bytes, second_bytes, snapshot_bytes;
    void *arena = arena_make(&config, &arena_bytes);
    void *second_arena = arena_make(&config, &second_bytes);
    uint8_t edge_values[] = {0, 1, 127, 128, 255};
    aa_result result;
    aa_stats_data stats;
    unsigned i;
    assert(arena_bytes == second_bytes);
    assert(aa_init(&first, arena, arena_bytes, &config) == AA_OK);
    assert(aa_init(&second, second_arena, second_bytes, &config) == AA_OK);
    {
        aa_context invalid_context = {{0}, {0}};
        size_t required = 0, written = SIZE_MAX;
        uint8_t snapshot[104];
        memset(snapshot, 0xa5, sizeof(snapshot));
        assert(aa_export_size(&first, &required) == AA_OK && required == sizeof(snapshot));
        assert(aa_export_size(NULL, &required) == AA_INVALID_CONTEXT);
        assert(aa_export_size(&first, NULL) == AA_INVALID_ARGUMENT);
        assert(aa_export_size(&invalid_context, &required) == AA_INVALID_CONTEXT);
        assert(aa_export(NULL, snapshot, sizeof(snapshot), &written) == AA_INVALID_CONTEXT);
        assert(aa_export(&first, NULL, sizeof(snapshot), &written) == AA_INVALID_ARGUMENT);
        assert(aa_export(&first, snapshot, sizeof(snapshot), NULL) == AA_INVALID_ARGUMENT);
        assert(aa_export(&invalid_context, snapshot, sizeof(snapshot), &written) == AA_INVALID_CONTEXT);
        assert(written == SIZE_MAX);
        assert(aa_export(&first, snapshot, sizeof(snapshot) - 1u, &written) == AA_ARENA_TOO_SMALL);
        assert(written == SIZE_MAX);
        for (i = 0; i < sizeof(snapshot); ++i) assert(snapshot[i] == 0xa5);
        assert(aa_export(&first, snapshot, sizeof(snapshot), &written) == AA_OK);
        assert(written == sizeof(snapshot));
    }
    assert(aa_train(&first, NULL, 0, AA_ACCEPT) == AA_OK);
    assert(aa_classify(&first, NULL, 0, &result) == AA_OK);
    assert(result.outcome == AA_PREDICT_ACCEPT && result.accept_count == 1);
    assert(aa_train(&first, edge_values, sizeof(edge_values), AA_ACCEPT) == AA_OK);
    assert(aa_classify(&first, edge_values, sizeof(edge_values), &result) == AA_OK);
    assert(result.outcome == AA_PREDICT_ACCEPT && result.accept_count == 1);
    assert(aa_train(&first, edge_values, sizeof(edge_values), AA_REJECT) == AA_OK);
    assert(aa_classify(&first, edge_values, sizeof(edge_values), &result) == AA_OK);
    assert(result.outcome == AA_UNKNOWN);
    for (i = 0; i < 400; ++i) {
        uint8_t sample[3] = {(uint8_t)i, (uint8_t)(i >> 1), (uint8_t)(i >> 2)};
        assert(aa_train(&first, sample, sizeof(sample), (i & 1) ? AA_ACCEPT : AA_REJECT) == AA_OK);
    }
    assert(aa_stats(&first, &stats) == AA_OK);
    assert(stats.live_states <= config.max_states && stats.pruned_leaves > 0);
    assert(aa_export_size(&first, &snapshot_bytes) == AA_OK);
    {
        void *snapshot = malloc(snapshot_bytes);
        void *second_snapshot = malloc(snapshot_bytes);
        size_t written, second_written;
        uint8_t *mutated;
        uint32_t fuzz=UINT32_C(0x6d2b79f5);
        assert(snapshot && second_snapshot);
        mutated=(uint8_t *)malloc(snapshot_bytes);
        assert(mutated != NULL);
        assert(aa_export(&first, snapshot, snapshot_bytes, &written) == AA_OK);
        assert(aa_import(&second, snapshot, written) == AA_OK);
        assert(aa_export(&second, second_snapshot, snapshot_bytes, &second_written) == AA_OK);
        assert(written == second_written && memcmp(snapshot, second_snapshot, written) == 0);
        for(i=0;i<1024;i++){
            size_t at=(size_t)(fuzz_next(&fuzz)%written);
            memcpy(mutated,snapshot,written);
            mutated[at]^=(uint8_t)(1u<<(fuzz_next(&fuzz)&7u));
            (void)reject_snapshot_preserving(&second,mutated,written,second_snapshot,(uint8_t *)snapshot,snapshot_bytes);
        }
        for(i=1;i<((uint32_t)((uint8_t *)snapshot)[23]|((uint32_t)((uint8_t *)snapshot)[24]<<8)|((uint32_t)((uint8_t *)snapshot)[25]<<16)|((uint32_t)((uint8_t *)snapshot)[26]<<24));i++){
            memcpy(mutated,snapshot,written);
            put32(mutated+83u+(size_t)i*17u,UINT32_MAX);
            put32(mutated+written-4,crc32(mutated,written-4));
            (void)reject_snapshot_preserving(&second,mutated,written,second_snapshot,(uint8_t *)snapshot,snapshot_bytes);
        }
        for (i = 0; i < written; ++i) {
            aa_status status = aa_import(&second, snapshot, i);
            assert(status == AA_MALFORMED);
            assert(aa_export(&second, second_snapshot, snapshot_bytes, &second_written) == AA_OK);
            assert(second_written == written && memcmp(snapshot, second_snapshot, written) == 0);
        }
        {
            uint8_t *trailing = (uint8_t *)malloc(written + 1);
            assert(trailing != NULL);
            memcpy(trailing, snapshot, written);
            trailing[written] = 0;
            assert(aa_import(&second, trailing, written + 1) == AA_MALFORMED);
            free(trailing);
        }
        ((uint8_t *)snapshot)[4] = 2;
        put32((uint8_t *)snapshot + written - 4, crc32(snapshot, written - 4));
        assert(aa_import(&second, snapshot, written) == AA_INCOMPATIBLE);
        ((uint8_t *)snapshot)[4] = 1;
        put32((uint8_t *)snapshot + written - 4, crc32(snapshot, written - 4));
        put32((uint8_t *)snapshot + 83, 0);
        put32((uint8_t *)snapshot + written - 4, crc32(snapshot, written - 4));
        assert(aa_import(&second, snapshot, written) == AA_MALFORMED);
        put32((uint8_t *)snapshot + 83, UINT32_MAX);
        put32((uint8_t *)snapshot + written - 4, crc32(snapshot, written - 4));
        ((uint8_t *)snapshot)[written / 2] ^= 1;
        assert(aa_import(&second, snapshot, written) == AA_MALFORMED);
        ((uint8_t *)snapshot)[written / 2] ^= 1;
        assert(aa_import(&second, snapshot, written - 1) == AA_MALFORMED);
        put32((uint8_t *)snapshot + 27, UINT32_MAX);
        put32((uint8_t *)snapshot + 31, UINT32_MAX);
        put32((uint8_t *)snapshot + written - 4, crc32(snapshot, written - 4));
        assert(aa_import(&second, snapshot, written) == AA_OK);
        assert(aa_train(&second, NULL, 0, AA_ACCEPT) == AA_OK);
        assert(aa_export(&second, second_snapshot, snapshot_bytes, &second_written) == AA_OK);
        assert(memcmp((uint8_t *)second_snapshot + 27, "\xff\xff\xff\xff\xff\xff\xff\xff", 8) != 0);
        free(snapshot);
        free(second_snapshot);
        free(mutated);
    }
    assert(aa_reset(&first) == AA_OK);
    assert(aa_classify(&first, NULL, 0, &result) == AA_OK && result.outcome == AA_UNKNOWN);
    assert(aa_train(&first, NULL, 0, AA_REJECT) == AA_OK);
    assert(aa_classify(&first, NULL, 0, &result) == AA_OK && result.outcome == AA_PREDICT_REJECT);
    assert(aa_classify(&first, edge_values, 33, &result) == AA_INVALID_ARGUMENT);
    assert(aa_train(&first, NULL, 1, AA_ACCEPT) == AA_INVALID_ARGUMENT);
    assert(aa_train(&first, edge_values, 1, (aa_label)0) == AA_INVALID_ARGUMENT);
    {
        aa_config invalid = {1, 8, 1, 0, 1};
        size_t required, alignment;
        assert(aa_memory_requirements(&invalid, &required, &alignment) == AA_INVALID_CONFIG);
        assert(aa_memory_requirements(&config, NULL, &alignment) == AA_INVALID_ARGUMENT);
        assert(aa_init(&first, arena, arena_bytes - 1, &config) == AA_ARENA_TOO_SMALL);
        assert(aa_init(&first, (uint8_t *)arena + 1, arena_bytes, &config) == AA_ALIGNMENT);
    }
    {
        aa_config malformed_cfg={16,3,1,0,1};
        aa_context malformed_ctx;
        uint8_t first_path[]={9,1},second_path[]={9,2};
        size_t malformed_bytes,malformed_size,malformed_written;
        void *malformed_arena=arena_make(&malformed_cfg,&malformed_bytes);
        uint8_t *valid,*bad,*before,*after;
        assert(aa_init(&malformed_ctx,malformed_arena,malformed_bytes,&malformed_cfg)==AA_OK);
        assert(aa_train(&malformed_ctx,first_path,2,AA_ACCEPT)==AA_OK);
        assert(aa_train(&malformed_ctx,second_path,2,AA_REJECT)==AA_OK);
        assert(aa_export_size(&malformed_ctx,&malformed_size)==AA_OK);
        valid=(uint8_t *)malloc(malformed_size);bad=(uint8_t *)malloc(malformed_size);
        before=(uint8_t *)malloc(malformed_size);after=(uint8_t *)malloc(malformed_size);
        assert(valid&&bad&&before&&after);
        assert(aa_export(&malformed_ctx,valid,malformed_size,&malformed_written)==AA_OK);
        memcpy(bad,valid,malformed_written);put32(bad+83u+17u,1u);put32(bad+malformed_written-4,crc32(bad,malformed_written-4));
        assert(reject_snapshot_preserving(&malformed_ctx,bad,malformed_written,before,after,malformed_size)==AA_MALFORMED);
        memcpy(bad,valid,malformed_written);put32(bad+83u+17u,UINT32_MAX);put32(bad+malformed_written-4,crc32(bad,malformed_written-4));
        assert(reject_snapshot_preserving(&malformed_ctx,bad,malformed_written,before,after,malformed_size)==AA_MALFORMED);
        memcpy(bad,valid,malformed_written);bad[83u+3u*17u+4u]=1u;put32(bad+malformed_written-4,crc32(bad,malformed_written-4));
        assert(reject_snapshot_preserving(&malformed_ctx,bad,malformed_written,before,after,malformed_size)==AA_MALFORMED);
        free(valid);free(bad);free(before);free(after);free(malformed_arena);
    }
    {
        static const uint32_t capacities[] = {2, 8, 32, 128, 512, 2048};
        static const uint8_t lengths[] = {1, 4, 8, 16, 32};
        size_t ci, li;
        for (ci = 0; ci < sizeof(capacities) / sizeof(capacities[0]); ++ci) {
            for (li = 0; li < sizeof(lengths) / sizeof(lengths[0]); ++li) {
                aa_config profile = {capacities[ci], lengths[li], 1, 0, 1};
                aa_context profiled;
                size_t profile_bytes;
                void *profile_arena = arena_make(&profile, &profile_bytes);
                uint8_t sample = 255;
                assert(aa_init(&profiled, profile_arena, profile_bytes, &profile) == AA_OK);
                assert(aa_train(&profiled, &sample, 1, AA_ACCEPT) == AA_OK);
                assert(aa_classify(&profiled, &sample, 1, &result) == AA_OK);
                assert(result.outcome == AA_PREDICT_ACCEPT);
                free(profile_arena);
            }
        }
    }
    {
        aa_config saturated = {2, 1, UINT16_MAX, 0, 1};
        aa_context saturated_context;
        size_t saturated_bytes;
        uint8_t sample = 255;
        void *saturated_arena = arena_make(&saturated, &saturated_bytes);
        assert(aa_init(&saturated_context, saturated_arena, saturated_bytes, &saturated) == AA_OK);
        assert(aa_train(&saturated_context, &sample, 1, AA_ACCEPT) == AA_OK);
        assert(aa_train(&saturated_context, &sample, 1, AA_ACCEPT) == AA_OK);
        assert(aa_classify(&saturated_context, &sample, 1, &result) == AA_OK);
        assert(result.accept_count == UINT16_MAX && result.outcome == AA_PREDICT_ACCEPT);
        free(saturated_arena);
    }
    {
        aa_config all_lengths = {40, 32, 1, 0, 1};
        aa_context length_context;
        uint8_t sample[32] = {0};
        size_t length_bytes, length;
        void *length_arena = arena_make(&all_lengths, &length_bytes);
        assert(aa_init(&length_context, length_arena, length_bytes, &all_lengths) == AA_OK);
        for (length = 0; length <= 32; ++length) {
            assert(aa_train(&length_context, sample, length, AA_ACCEPT) == AA_OK);
            assert(aa_classify(&length_context, sample, length, &result) == AA_OK);
            assert(result.outcome == AA_PREDICT_ACCEPT);
        }
        free(length_arena);
    }
    {
        aa_config tiny = {2, 4, 1, 0, 1};
        aa_context constrained;
        uint8_t impossible[] = {9, 8};
        size_t tiny_bytes;
        void *tiny_arena = arena_make(&tiny, &tiny_bytes);
        assert(aa_init(&constrained, tiny_arena, tiny_bytes, &tiny) == AA_OK);
        assert(aa_train(&constrained, impossible, sizeof(impossible), AA_ACCEPT) == AA_CAPACITY);
        assert(aa_classify(&constrained, impossible, sizeof(impossible), &result) == AA_OK);
        assert(result.outcome == AA_UNKNOWN);
        assert(aa_stats(&constrained, &stats) == AA_OK && stats.live_states == 1 && stats.capacity_failures == 1);
        free(tiny_arena);
    }
    {
        aa_config eviction = {3, 1, 1, 0, 1};
        aa_context eviction_context;
        uint8_t older = 2, younger = 1, inserted = 3;
        size_t eviction_bytes;
        void *eviction_arena = arena_make(&eviction, &eviction_bytes);
        assert(aa_init(&eviction_context, eviction_arena, eviction_bytes, &eviction) == AA_OK);
        assert(aa_train(&eviction_context, &older, 1, AA_ACCEPT) == AA_OK);
        assert(aa_train(&eviction_context, &younger, 1, AA_ACCEPT) == AA_OK);
        assert(aa_train(&eviction_context, &inserted, 1, AA_ACCEPT) == AA_OK);
        assert(aa_classify(&eviction_context, &older, 1, &result) == AA_OK && result.outcome == AA_UNKNOWN);
        assert(aa_classify(&eviction_context, &younger, 1, &result) == AA_OK && result.outcome == AA_PREDICT_ACCEPT);
        assert(aa_classify(&eviction_context, &inserted, 1, &result) == AA_OK && result.outcome == AA_PREDICT_ACCEPT);
        free(eviction_arena);
    }
    {
        aa_config decaying = {8, 4, 1, 2, 1};
        aa_context decay_context, decay_copy;
        uint8_t sample[] = {4};
        size_t decay_bytes, copy_bytes, snapshot_size, written;
        void *decay_arena = arena_make(&decaying, &decay_bytes);
        void *copy_arena = arena_make(&decaying, &copy_bytes);
        uint8_t *decay_snapshot;
        assert(aa_init(&decay_context, decay_arena, decay_bytes, &decaying) == AA_OK);
        assert(aa_init(&decay_copy, copy_arena, copy_bytes, &decaying) == AA_OK);
        assert(aa_train(&decay_context, sample, sizeof(sample), AA_ACCEPT) == AA_OK);
        assert(aa_export_size(&decay_context, &snapshot_size) == AA_OK);
        decay_snapshot = (uint8_t *)malloc(snapshot_size);
        assert(decay_snapshot != NULL);
        assert(aa_export(&decay_context, decay_snapshot, snapshot_size, &written) == AA_OK);
        assert(aa_import(&decay_copy, decay_snapshot, written) == AA_OK);
        assert(aa_train(&decay_copy, sample, sizeof(sample), AA_ACCEPT) == AA_OK);
        assert(aa_classify(&decay_copy, sample, sizeof(sample), &result) == AA_OK);
        assert(result.accept_count == 1 && result.outcome == AA_PREDICT_ACCEPT);
        assert(aa_stats(&decay_copy, &stats) == AA_OK && stats.decay_sweeps == 1);
        free(decay_snapshot);
        free(decay_arena);
        free(copy_arena);
    }
    free(arena);
    free(second_arena);
    puts("adaptive automata tests passed");
    return 0;
}
