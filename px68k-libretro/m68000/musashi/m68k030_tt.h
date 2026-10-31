#ifndef M68K030_TT_H
#define M68K030_TT_H
#include <stdint.h>

static inline int m68k030_tt_match(uint32_t tt,uint32_t addr,unsigned fc,unsigned read,unsigned locked)
{
    uint32_t addr_mask=~(((tt&0x00ff0000u)<<8)|0x00ffffffu);
    unsigned fc_mask=~(tt&7u)&7u;
    if(!(tt&0x8000u) || ((addr^tt)&addr_mask) || ((fc^(tt>>4))&fc_mask)) return 0;
    if(locked && !(tt&0x100u)) return 0;
    return (tt&0x100u) || (read==!!(tt&0x200u));
}
#endif
