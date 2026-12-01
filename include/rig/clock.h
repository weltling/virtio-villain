/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_CLOCK_H
#define RIG_CLOCK_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>

static inline uint64_t rig_elapsed_ns(const struct timespec *start,
                                      const struct timespec *end)
{
    int64_t seconds = end->tv_sec - start->tv_sec;
    int64_t nanoseconds = end->tv_nsec - start->tv_nsec;

    return (uint64_t)(seconds * 1000000000LL + nanoseconds);
}

#if defined(__x86_64__) || defined(__i386__)
static inline uint64_t rig_rdtscp(uint32_t *aux)
{
    uint32_t low, high;
    __asm__ volatile("rdtscp" : "=a"(low), "=d"(high), "=c"(*aux)
                     : : "memory");
    __asm__ volatile("lfence" : : : "memory");
    return ((uint64_t)high << 32) | low;
}
#endif

/* Returns -1 if RDTSCP is unavailable or calibration crosses CPUs. */
int rig_tsc_calibrate(uint64_t *hz);

struct rig_latency_slot {
    uint64_t start;
    uint32_t cpu;
    bool selected;
};

struct rig_latency {
    uint64_t tsc_hz;
    unsigned sample_every;
    uint64_t *samples;
    unsigned sample_count;
    unsigned sample_capacity;
};

int rig_latency_init(struct rig_latency *latency, unsigned sample_every,
                     uint64_t *samples, unsigned capacity);
void rig_latency_start(struct rig_latency *latency, struct rig_latency_slot *slots,
                        unsigned count, unsigned operation);
int rig_latency_record(struct rig_latency *latency, struct rig_latency_slot *slot,
                        uint64_t end, uint32_t cpu);
int rig_latency_complete(struct rig_latency *latency, struct rig_latency_slot *slot);

#endif
