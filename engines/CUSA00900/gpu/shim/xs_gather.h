// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uintptr_t addr; uint8_t *dest; uint64_t size; } XsRead;
unsigned xs_read_clipped(const XsRead* list,unsigned count);
unsigned xs_read_span(const XsRead* list, unsigned count);
unsigned xs_read_parallel(const XsRead* list, unsigned count);
void xs_read_batch(const XsRead *list, unsigned count);
#ifdef __cplusplus
}
#endif
