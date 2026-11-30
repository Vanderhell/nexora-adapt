#include "aa_stream_relation.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *aligned_buffer(size_t bytes, size_t alignment, void **allocation)
{
    uintptr_t p;
    *allocation = malloc(bytes + alignment - 1u);
    assert(*allocation != NULL);
    p = ((uintptr_t)*allocation + alignment - 1u) & ~(uintptr_t)(alignment - 1u);
    return (void *)p;
}

int main(void)
{
    aa_stream_context ctx;
    size_t bytes, alignment;
    void *allocation, *arena;
    uint8_t up[] = { 1u, 3u, 5u, 7u, 9u };
    uint8_t down[] = { 9u, 7u, 5u, 3u, 1u };
    uint8_t repeated[] = { 9u, 9u };
    aa_result result;
    uint32_t features, calls;
    int incomplete;
    assert(aa_stream_memory_requirements(32u, &bytes, &alignment) == AA_OK);
    arena = aligned_buffer(bytes, alignment, &allocation);
    assert(aa_stream_init(&ctx, arena, bytes, 32u, 32u, 2u, 2u, 80u) == AA_OK);
    for (unsigned i = 0u; i < 4u; ++i)
        assert(aa_stream_train(&ctx, up, sizeof(up), AA_ACCEPT) == AA_OK);
    assert(aa_stream_classify(&ctx, up, sizeof(up), &result) == AA_OK);
    assert(result.outcome == AA_PREDICT_ACCEPT);
    assert(aa_stream_classify(&ctx, down, sizeof(down), &result) == AA_OK);
    assert(result.outcome == AA_UNKNOWN);
    assert(aa_stream_train(&ctx, NULL, 1u, AA_ACCEPT) == AA_INVALID_ARGUMENT);
    assert(aa_stream_train(&ctx, up, sizeof(up), (aa_label)0) == AA_INVALID_ARGUMENT);
    assert(aa_stream_classify(&ctx, up, 33u, &result) == AA_INVALID_ARGUMENT);
    assert(aa_stream_stats(&ctx, &features, &calls, &incomplete) == AA_OK);
    assert(features != 0u && calls == 4u && incomplete == 0);
    free(allocation);

    assert(aa_stream_memory_requirements(1u, &bytes, &alignment) == AA_OK);
    arena = aligned_buffer(bytes, alignment, &allocation);
    assert(aa_stream_init(&ctx, arena, bytes, 1u, 32u, 1u, 1u, 50u) == AA_OK);
    assert(aa_stream_train(&ctx, repeated, sizeof(repeated), AA_ACCEPT) == AA_CAPACITY);
    assert(aa_stream_stats(&ctx, &features, &calls, &incomplete) == AA_OK);
    assert(features == 0u && calls == 0u && incomplete == 1);
    assert(aa_stream_classify(&ctx, repeated, sizeof(repeated), &result) == AA_OK && result.outcome == AA_UNKNOWN);
    assert(aa_stream_train(&ctx, repeated, sizeof(repeated), AA_ACCEPT) == AA_CAPACITY);
    free(allocation);

    {
        union { long double align; uint8_t bytes[1024]; } shared;
        uint8_t before[sizeof(shared.bytes)];
        memset(&shared, 0xA5, sizeof(shared));
        memcpy(before, shared.bytes, sizeof(before));
        assert(aa_stream_memory_requirements(32u, &bytes, &alignment) == AA_OK);
        assert(aa_stream_init((aa_stream_context *)(void *)shared.bytes, shared.bytes,
                              sizeof(shared.bytes), 32u, 32u, 2u, 2u, 80u) == AA_INVALID_ARGUMENT);
        assert(memcmp(before, shared.bytes, sizeof(before)) == 0);
    }
    puts("stream_component PASS deterministic_features=PASS capacity_abstention=PASS invalid_inputs=PASS overlap_atomicity=PASS");
    return 0;
}
