#include "adaptive_automata.h"
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

int main(void) {
    aa_context context;
    union { max_align_t align; unsigned char bytes[8192]; } arena;
    const aa_config config = {64u, 16u, 1u, 0u, 1u};
    const uint8_t sequence[] = {0x10u, 0x20u};
    aa_result result;
    size_t need, alignment;
    if (aa_memory_requirements(&config, &need, &alignment) != AA_OK ||
        need > sizeof arena.bytes || (uintptr_t)arena.bytes % alignment != 0u) return 1;
    if (aa_init(&context, arena.bytes, sizeof arena.bytes, &config) != AA_OK) return 2;
    if (aa_train(&context, sequence, sizeof sequence, AA_ACCEPT) != AA_OK) return 3;
    if (aa_classify(&context, sequence, sizeof sequence, &result) != AA_OK ||
        result.outcome != AA_PREDICT_ACCEPT) return 4;
    printf("sequence classification: %d\n", (int)result.outcome);
    return 0;
}
