#include "m68k030_atc.h"

static void touch(m68k030_atc *a,unsigned n)
{
    unsigned i;
    a->entry[n].history=1;
    for(i=0;i<M68K030_ATC_ENTRIES;i++) if(!a->entry[i].history) return;
    for(i=0;i<M68K030_ATC_ENTRIES;i++) a->entry[i].history=0;
    a->entry[n].history=1;
}
unsigned m68k030_atc_lookup(m68k030_atc *a,uint32_t logical,unsigned fc,
                            unsigned ps,unsigned write,uint32_t *physical)
{
    unsigned i; uint32_t mask;
    if(ps<8 || ps>15 || fc>7) return M68K030_ATC_MISS;
    mask=(1u<<ps)-1u;
    for(i=0;i<M68K030_ATC_ENTRIES;i++) {
        m68k030_atc_entry *e=&a->entry[i];
        if(!e->valid || e->fc!=fc || e->logical_page!=(logical&~mask)) continue;
        touch(a,i);
        if(e->fault) return M68K030_ATC_FAULT;
        if(write && e->write_protected) return M68K030_ATC_WRITE_PROTECT;
        if(write && !e->modified) return M68K030_ATC_REWALK;
        *physical=e->physical_page|(logical&mask);
        return M68K030_ATC_HIT;
    }
    return M68K030_ATC_MISS;
}
void m68k030_atc_insert(m68k030_atc *a,uint32_t logical,uint32_t physical,
                        unsigned fc,unsigned ps,unsigned wp,unsigned modified)
{
    unsigned i,chosen=M68K030_ATC_ENTRIES; uint32_t mask;
    if(ps<8 || ps>15 || fc>7) return;
    mask=(1u<<ps)-1u;
    for(i=0;i<M68K030_ATC_ENTRIES;i++) {
        m68k030_atc_entry *e=&a->entry[i];
        if(e->valid && e->fc==fc && e->logical_page==(logical&~mask)) { chosen=i; break; }
        if(!e->valid && chosen==M68K030_ATC_ENTRIES) chosen=i;
    }
    if(chosen==M68K030_ATC_ENTRIES) {
        for(i=0;i<M68K030_ATC_ENTRIES;i++) if(!a->entry[i].history) { chosen=i; break; }
        if(chosen==M68K030_ATC_ENTRIES) chosen=0;
    }
    a->entry[chosen].logical_page=logical&~mask;
    a->entry[chosen].physical_page=physical&~mask;
    a->entry[chosen].fc=(uint8_t)fc; a->entry[chosen].valid=1;
    a->entry[chosen].write_protected=(uint8_t)!!wp;
    a->entry[chosen].modified=(uint8_t)!!modified;
    a->entry[chosen].fault=0;
    touch(a,chosen);
}
void m68k030_atc_insert_fault(m68k030_atc *a,uint32_t logical,unsigned fc,unsigned ps,unsigned fault)
{
    unsigned i; uint32_t mask;
    if(ps<8 || ps>15 || fc>7) return;
    m68k030_atc_insert(a,logical,0,fc,ps,0,0);
    mask=(1u<<ps)-1u;
    for(i=0;i<M68K030_ATC_ENTRIES;i++) {
        m68k030_atc_entry *e=&a->entry[i];
        if(e->valid && e->fc==fc && e->logical_page==(logical&~mask)) { e->fault=(uint8_t)fault; return; }
    }
}
/* mode: 0 page+FC, 1 all, 2 FC only. Mask bits of one are compared. */
void m68k030_atc_flush(m68k030_atc *a,int all,uint32_t logical,unsigned ps,
                       unsigned fc,unsigned fc_mask)
{
    unsigned i; uint32_t mask;
    if(all==0 && (ps<8 || ps>15)) return;
    mask=all ? 0 : (1u<<ps)-1u;
    for(i=0;i<M68K030_ATC_ENTRIES;i++) {
        m68k030_atc_entry *e=&a->entry[i];
        if(e->valid && (all==1 || ((all==2 || e->logical_page==(logical&~mask)) && !((e->fc^fc)&fc_mask))))
            e->valid=0;
    }
}
