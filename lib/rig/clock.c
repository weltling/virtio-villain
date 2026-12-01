/* SPDX-License-Identifier: Apache-2.0 */
#include <unistd.h>
#include <errno.h>
#include "rig/clock.h"

int rig_tsc_calibrate(uint64_t *hz)
{
    *hz = 0;
#if defined(__x86_64__) || defined(__i386__)
    uint32_t eax, ebx, ecx, edx;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(0x80000000), "c"(0));
    if (eax < 0x80000001)
        return -1;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(0x80000001), "c"(0));
    if (!(edx & (1U << 27)))
        return -1;
    struct timespec start_time, end_time;
    uint32_t start_aux, end_aux;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &start_time) < 0)
        return -1;
    uint64_t start_tsc = rig_rdtscp(&start_aux);
    usleep(20000);
    uint64_t end_tsc = rig_rdtscp(&end_aux);
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &end_time) < 0)
        return -1;
    uint64_t duration_ns = rig_elapsed_ns(&start_time, &end_time);
    if (start_aux != end_aux || end_tsc <= start_tsc || duration_ns == 0)
        return -1;
    *hz = (uint64_t)(((__uint128_t)(end_tsc - start_tsc) *
                       1000000000ULL) / duration_ns);
    return *hz ? 0 : -1;
#else
    return -1;
#endif
}

int rig_latency_init(struct rig_latency *latency, unsigned sample_every,
                     uint64_t *samples, unsigned capacity)
{
    if (!sample_every || !samples || !capacity) {
        errno = EINVAL;
        return -1;
    }
    if (rig_tsc_calibrate(&latency->tsc_hz) < 0)
        return -1;
    latency->sample_every = sample_every;
    latency->samples = samples;
    latency->sample_count = 0;
    latency->sample_capacity = capacity;
    return 0;
}

void rig_latency_start(struct rig_latency *latency, struct rig_latency_slot *slots,
                        unsigned count, unsigned operation)
{
#if defined(__x86_64__) || defined(__i386__)
    bool selected = false;
    for (unsigned i = 0; i < count; i++) {
        slots[i].selected = (operation + i) % latency->sample_every == 0;
        selected |= slots[i].selected;
    }
    if (!selected)
        return;
    uint32_t cpu;
    uint64_t start = rig_rdtscp(&cpu);
    for (unsigned i = 0; i < count; i++) {
        if (slots[i].selected) {
            slots[i].start = start;
            slots[i].cpu = cpu;
        }
    }
#else
    (void)latency;
    (void)slots;
    (void)count;
    (void)operation;
#endif
}

int rig_latency_record(struct rig_latency *latency, struct rig_latency_slot *slot,
                        uint64_t end, uint32_t cpu)
{
    if (!slot->selected)
        return 0;
    if (!latency->tsc_hz || cpu != slot->cpu || end <= slot->start ||
        latency->sample_count >= latency->sample_capacity)
        return -1;
    latency->samples[latency->sample_count++] =
        (uint64_t)(((__uint128_t)(end - slot->start) * 1000000000ULL) / latency->tsc_hz);
    slot->selected = false;
    return 0;
}

int rig_latency_complete(struct rig_latency *latency, struct rig_latency_slot *slot)
{
    if (!slot->selected)
        return 0;
#if defined(__x86_64__) || defined(__i386__)
    uint32_t cpu;
    uint64_t end = rig_rdtscp(&cpu);
    return rig_latency_record(latency, slot, end, cpu);
#else
    (void)latency;
    return -1;
#endif
}
