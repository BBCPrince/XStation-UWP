/* SPDX-License-Identifier: GPL-2.0-or-later
 * Some chunks carry per-page write watches. Restoring them is synchronous,
 * since a writable preloaded view would expose memory before it is protected.
 * Keep scanning ordinary chunks first while the app has headroom. Only the
 * normal background hand can request this preference. The emergency/forced
 * scanner never passes true. No changes to protections or the backing file.
 */
#pragma once
static inline int xs_soft_pressure(uint64_t usage,uint64_t limit,int urgent){
    return urgent && usage && usage<limit && limit-usage>=(UINT64_C(576)<<20);
}
static inline int xs_hold_for_scan(const uint8_t *prot,unsigned initial,int urgent,
                                   int critical,int forced,int prefer) {
    return xs_hold_watches(prot,initial,urgent && !prefer,critical,forced);
}
