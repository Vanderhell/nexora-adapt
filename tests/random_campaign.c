#include "adaptive_automata.h"
#include "reference_trie.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPS_PER_SEED 100000u
#define N_SEEDS 10u

static uint32_t next_random(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

/* Independent dictionary oracle: every possible binary string has a slot. */
static size_t decode_sample(unsigned key, uint8_t out[8]) {
    unsigned length, i, value;
    if (key == 0) return 0;
    for (length = 1; length < 8 && key >= ((1u << (length + 1)) - 1u); ++length) { }
    value = key - ((1u << length) - 1u);
    for (i = 0; i < length; ++i) out[i] = (uint8_t)((value >> (length - i - 1)) & 1u);
    return length;
}

static void run_seed(uint32_t seed) {
    aa_config config = {512, 8, 1, 0, 1};
    aa_context context, replay;
    uint16_t accept[511] = {0}, reject[511] = {0};
    size_t bytes, alignment, i, replay_bytes, snapshot_size;
    void *arena, *replay_arena, *snapshot, *replay_snapshot;
    uint64_t trainings = 0, accepts = 0, rejects = 0;
    uint32_t rng = seed;
    assert(aa_memory_requirements(&config, &bytes, &alignment) == AA_OK);
    arena = malloc(bytes);
    assert(arena && (uintptr_t)arena % alignment == 0);
    replay_bytes = bytes;
    replay_arena = malloc(replay_bytes);
    assert(replay_arena && (uintptr_t)replay_arena % alignment == 0);
    assert(aa_init(&context, arena, bytes, &config) == AA_OK);
    assert(aa_init(&replay, replay_arena, replay_bytes, &config) == AA_OK);
    assert(aa_export_size(&context, &snapshot_size) == AA_OK);
    snapshot_size = 87u + (size_t)config.max_states * 17u;
    snapshot = malloc(snapshot_size);
    replay_snapshot = malloc(snapshot_size);
    assert(snapshot && replay_snapshot);
    for (i = 0; i < OPS_PER_SEED; ++i) {
        unsigned key = next_random(&rng) % 511u;
        uint8_t sample[8];
        size_t length = decode_sample(key, sample);
        if ((next_random(&rng) & 1u) != 0) {
            aa_label label = (next_random(&rng) & 1u) ? AA_ACCEPT : AA_REJECT;
            assert(aa_train(&context, sample, length, label) == AA_OK);
            assert(aa_train(&replay, sample, length, label) == AA_OK);
            ++trainings;
            if (label == AA_ACCEPT) ++accepts; else ++rejects;
            if (label == AA_ACCEPT && accept[key] != UINT16_MAX) ++accept[key];
            if (label == AA_REJECT && reject[key] != UINT16_MAX) ++reject[key];
        } else {
            aa_result actual;
            aa_outcome expected;
            assert(aa_classify(&context, sample, length, &actual) == AA_OK);
            assert(aa_classify(&replay, sample, length, &actual) == AA_OK);
            expected = accept[key] > reject[key] ? AA_PREDICT_ACCEPT :
                       reject[key] > accept[key] ? AA_PREDICT_REJECT : AA_UNKNOWN;
            assert(actual.outcome == expected);
            assert(actual.accept_count == accept[key]);
            assert(actual.reject_count == reject[key]);
        }
        if ((i + 1) % 10000u == 0) {
            size_t a_written, b_written;
            aa_stats_data stats;
            assert(aa_export(&context, snapshot, snapshot_size, &a_written) == AA_OK);
            assert(aa_export(&replay, replay_snapshot, snapshot_size, &b_written) == AA_OK);
            assert(a_written == b_written && memcmp(snapshot, replay_snapshot, a_written) == 0);
            assert(aa_stats(&context, &stats) == AA_OK);
            assert(stats.training_calls == trainings && stats.accept_updates == accepts && stats.reject_updates == rejects);
        }
    }
    free(snapshot);
    free(replay_snapshot);
    free(arena);
    free(replay_arena);
}

static void exhaustive_binary(void) {
    aa_config config = {512, 8, 1, 0, 1};
    aa_context context;
    uint16_t accept[511] = {0}, reject[511] = {0};
    size_t bytes, alignment;
    void *arena;
    unsigned key;
    aa_reference oracle;
    aa_reference_node *oracle_nodes = (aa_reference_node *)malloc(512u * sizeof(*oracle_nodes));
    assert(oracle_nodes != NULL);
    assert(aa_reference_init(&oracle, oracle_nodes, 512, 8));
    assert(aa_memory_requirements(&config, &bytes, &alignment) == AA_OK);
    arena = malloc(bytes);
    assert(arena && (uintptr_t)arena % alignment == 0);
    assert(aa_init(&context, arena, bytes, &config) == AA_OK);
    for (key = 0; key < 511; ++key) {
        uint8_t sample[8];
        size_t length = decode_sample(key, sample);
        aa_label label = (key & 1u) ? AA_ACCEPT : AA_REJECT;
        assert(aa_train(&context, sample, length, label) == AA_OK);
        assert(aa_reference_train(&oracle, sample, length, (uint8_t)(label == AA_REJECT)));
        if (label == AA_ACCEPT) accept[key] = 1; else reject[key] = 1;
    }
    for (key = 0; key < 511; ++key) {
        uint8_t sample[8];
        size_t length = decode_sample(key, sample);
        aa_result actual;
        uint8_t oracle_outcome;
        uint16_t oracle_accept, oracle_reject;
        assert(aa_classify(&context, sample, length, &actual) == AA_OK);
        assert(aa_reference_classify(&oracle, sample, length, &oracle_outcome, &oracle_accept, &oracle_reject));
        assert(actual.accept_count == accept[key] && actual.reject_count == reject[key]);
        assert(actual.outcome == (accept[key] ? AA_PREDICT_ACCEPT : AA_PREDICT_REJECT));
        assert(actual.outcome == oracle_outcome && actual.accept_count == oracle_accept && actual.reject_count == oracle_reject);
    }
    free(oracle_nodes);
    free(arena);
}

int main(void) {
    static const uint32_t seeds[N_SEEDS] = {1u, 7u, 19u, 42u, 73u, 101u, 313u, 997u, 2027u, 65537u};
    unsigned i;
    exhaustive_binary();
    for (i = 0; i < N_SEEDS; ++i) run_seed(seeds[i]);
    printf("random campaign passed: %u operations, seeds 1,7,19,42,73,101,313,997,2027,65537\n", OPS_PER_SEED * N_SEEDS);
    return 0;
}
