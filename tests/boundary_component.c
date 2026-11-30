#include "aa_generalization.h"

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
    aa_gen_context ctx;
    size_t bytes, alignment;
    void *allocation, *arena;
    uint8_t positive[] = { 1u, 7u, 9u, 3u };
    uint8_t negative[] = { 2u, 7u, 9u, 4u };
    aa_result result;
    uint32_t states, features;
    assert(aa_gen_memory_requirements(AA_GEN_BIDIRECTIONAL_CONFIDENCE, 64u,
                                      &bytes, &alignment) == AA_OK);
    arena = aligned_buffer(bytes, alignment, &allocation);
    assert(aa_gen_init(&ctx, arena, bytes, AA_GEN_BIDIRECTIONAL_CONFIDENCE,
                       64u, 32u) == AA_OK);
    for (unsigned i = 0u; i < 8u; ++i)
        assert(aa_gen_train(&ctx, positive, sizeof(positive), AA_ACCEPT) == AA_OK);
    assert(aa_gen_classify(&ctx, positive, sizeof(positive), &result) == AA_OK);
    assert(result.outcome == AA_PREDICT_ACCEPT && result.accept_count == 8u);
    assert(aa_gen_classify(&ctx, negative, sizeof(negative), &result) == AA_OK);
    assert(result.outcome == AA_UNKNOWN);
    assert(aa_gen_train(&ctx, NULL, 1u, AA_ACCEPT) == AA_INVALID_ARGUMENT);
    assert(aa_gen_train(&ctx, positive, sizeof(positive), (aa_label)0) == AA_INVALID_ARGUMENT);
    assert(aa_gen_classify(&ctx, positive, 33u, &result) == AA_INVALID_ARGUMENT);
    assert(aa_gen_stats(&ctx, &states, &features) == AA_OK && states == features && features == 2u);
    free(allocation);

    assert(aa_gen_memory_requirements(AA_GEN_BIDIRECTIONAL_CONFIDENCE, 2u,
                                      &bytes, &alignment) == AA_OK);
    arena = aligned_buffer(bytes, alignment, &allocation);
    assert(aa_gen_init(&ctx, arena, bytes, AA_GEN_BIDIRECTIONAL_CONFIDENCE,
                       2u, 32u) == AA_OK);
    assert(aa_gen_train(&ctx, positive, sizeof(positive), AA_ACCEPT) == AA_OK);
    assert(aa_gen_train(&ctx, negative, sizeof(negative), AA_REJECT) == AA_CAPACITY);
    assert(aa_gen_stats(&ctx, &states, &features) == AA_OK && features == 2u);
    assert(aa_gen_classify(&ctx, positive, sizeof(positive), &result) == AA_OK);
    assert(result.outcome == AA_UNKNOWN); /* Eight supporting observations required. */
    free(allocation);
    puts("boundary_component PASS support=8 confidence=90 capacity_atomicity=PASS invalid_inputs=PASS");
    return 0;
}
