// Small latency histogram: 50 us buckets up to 6.4 ms, plus count, average and max.
// One writer task per histogram; readers may see a slightly torn snapshot, which
// is fine for statistics.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAT_BUCKETS 128
#define LAT_BUCKET_US 50

typedef struct {
    uint32_t count;
    uint64_t sum_us;
    uint32_t max_us;
    uint32_t hist[LAT_BUCKETS];   // last bucket also holds everything above the range
} latency_t;

void latency_reset(latency_t *l);
void latency_add(latency_t *l, uint32_t us);
uint32_t latency_avg(const latency_t *l);
uint32_t latency_percentile(const latency_t *l, int pct);   // upper edge of the bucket, in us

#ifdef __cplusplus
}
#endif
