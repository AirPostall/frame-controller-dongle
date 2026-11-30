#include "util/latency.h"

#include <string.h>

void latency_reset(latency_t *l)
{
    memset(l, 0, sizeof(*l));
}

void latency_add(latency_t *l, uint32_t us)
{
    uint32_t b = us / LAT_BUCKET_US;
    if (b >= LAT_BUCKETS) {
        b = LAT_BUCKETS - 1;
    }
    l->hist[b]++;
    l->count++;
    l->sum_us += us;
    if (us > l->max_us) {
        l->max_us = us;
    }
}

uint32_t latency_avg(const latency_t *l)
{
    return l->count ? (uint32_t)(l->sum_us / l->count) : 0;
}

uint32_t latency_percentile(const latency_t *l, int pct)
{
    if (!l->count) {
        return 0;
    }
    const uint64_t want = ((uint64_t)l->count * (uint64_t)pct + 99) / 100;
    uint64_t seen = 0;
    for (int i = 0; i < LAT_BUCKETS; i++) {
        seen += l->hist[i];
        if (seen >= want) {
            return (uint32_t)(i + 1) * LAT_BUCKET_US;
        }
    }
    return l->max_us;
}
