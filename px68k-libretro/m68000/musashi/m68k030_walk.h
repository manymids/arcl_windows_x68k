#ifndef M68K030_WALK_H
#define M68K030_WALK_H
#include <stdint.h>

/* Stateless table-search foundation. It does not perform ATC, TT, exceptions,
 * CPU restart, or physical bus access itself. Callers must provide physical
 * supervisor descriptor accesses and decide how to deliver faults. */
typedef struct {
    uint32_t tc, crp_hi, crp_lo, srp_hi, srp_lo;
} m68k030_walk_config;
typedef struct {
    uint32_t logical;
    unsigned fc, write, probe_level;
} m68k030_walk_request;
typedef struct {
    void *opaque;
    int (*read32)(void *, uint32_t, uint32_t *);
    int (*write32)(void *, uint32_t, uint32_t);
} m68k030_walk_bus;
enum { M68K030_WALK_OK, M68K030_WALK_INVALID, M68K030_WALK_LIMIT,
       M68K030_WALK_SUPERVISOR, M68K030_WALK_WRITE_PROTECT,
       M68K030_WALK_BUS, M68K030_WALK_CONFIG };
typedef struct {
    uint32_t physical, descriptor_address;
    unsigned fault, levels, write_protected, modified, probe_status;
} m68k030_walk_result;
m68k030_walk_result m68k030_walk(const m68k030_walk_config *,
    const m68k030_walk_request *, const m68k030_walk_bus *);
#endif
