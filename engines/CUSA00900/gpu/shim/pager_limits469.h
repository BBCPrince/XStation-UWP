/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <stdint.h>
#include <stdlib.h>
static uint64_t pager_env_limit469(const char *value) {
    if (!value || *value<'0' || *value>'9') return 0;
    char *end=NULL;
    const uint64_t mb=strtoull(value,&end,10);
    return !*end && mb>=2048 && mb<=16384 ? mb : 0;
}
static uint64_t pager_live_limit469(uint64_t used,uint64_t left) {
    if (left>UINT64_MAX-used) return 0;
    const uint64_t limit=used+left;
    return limit>=(UINT64_C(2)<<30) && limit<=(UINT64_C(16)<<30) ? limit : 0;
}
static int pager_thresholds469(uint64_t limit,long setting_mb,unsigned reserve_mb,
                              uint64_t *high,uint64_t *low) {
    const uint64_t gap=UINT64_C(256)<<20;
    const uint64_t reserve=(uint64_t)reserve_mb<<20;
    if (!reserve || limit<=reserve+gap) return 0;
    *high=setting_mb>256 && (uint64_t)setting_mb<(limit>>20)
        ? (uint64_t)setting_mb<<20 : limit-reserve;
    *low=*high-gap;
    return 1;
}
