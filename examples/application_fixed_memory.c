/* Synthetic protocol-event sequence; exact path matching only. */
#include "adaptive_automata.h"
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

int main(void) {
    aa_context context;
    union { max_align_t align; unsigned char bytes[8192]; } arena;
    const aa_config config = {96u, 16u, 1u, 512u, 1u};
    const uint8_t allowed[] = {1u, 4u, 7u};
    const uint8_t observed[] = {1u, 4u, 7u};
    aa_result result;
    size_t need, alignment;
    if (aa_memory_requirements(&config, &need, &alignment) != AA_OK ||
        need > sizeof arena.bytes || (uintptr_t)arena.bytes % alignment != 0u) return 1;
    if (aa_init(&context, arena.bytes, sizeof arena.bytes, &config) != AA_OK) return 2;
    if (aa_train(&context, allowed, sizeof allowed, AA_ACCEPT) != AA_OK) return 3;
    if (aa_classify(&context, observed, sizeof observed, &result) != AA_OK) return 4;
    printf("synthetic sequence outcome=%d; unseen paths remain UNKNOWN\n", (int)result.outcome);
    return 0;
}
