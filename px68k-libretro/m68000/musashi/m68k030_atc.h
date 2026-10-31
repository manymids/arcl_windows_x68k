#ifndef M68K030_ATC_H
#define M68K030_ATC_H
#include <stdint.h>
#define M68K030_ATC_ENTRIES 22
typedef struct {
    uint32_t logical_page, physical_page;
    uint8_t fc, valid, write_protected, modified, history, fault;
} m68k030_atc_entry;
typedef struct { m68k030_atc_entry entry[M68K030_ATC_ENTRIES]; } m68k030_atc;
enum { M68K030_ATC_MISS, M68K030_ATC_HIT, M68K030_ATC_WRITE_PROTECT, M68K030_ATC_REWALK, M68K030_ATC_FAULT };
unsigned m68k030_atc_lookup(m68k030_atc *,uint32_t,unsigned,unsigned,unsigned,uint32_t *);
void m68k030_atc_insert(m68k030_atc *,uint32_t,uint32_t,unsigned,unsigned,unsigned,unsigned);
void m68k030_atc_insert_fault(m68k030_atc *,uint32_t,unsigned,unsigned,unsigned);
void m68k030_atc_flush(m68k030_atc *,int,uint32_t,unsigned,unsigned,unsigned);
#endif
