#include "m68k030_walk.h"

/* MC68030UM section 9; root pointer and long descriptors carry limit and S.
 * No caching is performed here: ATC and PTEST are separate CPU services. */
m68k030_walk_result m68k030_walk(const m68k030_walk_config *c,
    const m68k030_walk_request *q, const m68k030_walk_bus *bus)
{
    m68k030_walk_result r = {0, 0, M68K030_WALK_OK, 0, 0, 0, 0};
    uint32_t hi, lo, addr=0, previous_descriptor=0, type, idx, page_mask, unused;
    unsigned n=0, widths[4], count=0, used, ps, is, size=8, write_protected=0;
    int is_root=1, fcl, indirect=0, supervisor_violation=0;
    if (!c || !q || !bus || !bus->read32 || !bus->write32 || q->fc>7) {
        r.fault=M68K030_WALK_CONFIG; return r;
    }
    if (!(c->tc & 0x80000000u) || q->fc==7) { r.physical=q->logical; return r; }
    ps=(c->tc>>20)&15; is=(c->tc>>16)&15; used=is;
    for(n=0;n<4;n++) {
        unsigned b=(c->tc>>(12-4*n))&15;
        if (!b) break;
        widths[count++]=b; used+=b;
    }
    if(ps<8 || !count || used+ps!=32) { r.fault=M68K030_WALK_CONFIG; return r; }
    page_mask=(1u<<ps)-1u;
    used=is; n=0; fcl=!!(c->tc&0x01000000u);
    if ((c->tc&0x02000000u) && (q->fc&4)) { hi=c->srp_hi; lo=c->srp_lo; }
    else { hi=c->crp_hi; lo=c->crp_lo; }
    for (;;) {
        type=hi&3u;
        if (!type) { r.fault=M68K030_WALK_INVALID; return r; }
        /* The final table's indirect pointer counts as a PTEST level even
         * though it has no table-descriptor protection/history attributes. */
        if (!is_root && !fcl && n==count && type!=1 && !indirect &&
            q->probe_level && r.levels==q->probe_level) return r;
        if (!is_root && !(!fcl && n==count && type!=1 && !indirect)) {
            if(size==8 && (hi&0x100u) && !(q->fc&4)) {
                r.probe_status|=0x2000u;
                supervisor_violation=1;
            }
            if(hi&4u) { write_protected=1; r.probe_status|=0x0800u; }
            if(type==1 && (hi&16u)) r.probe_status|=0x0200u;
            if(q->probe_level && r.levels==q->probe_level) return r;
            if (!q->probe_level && !supervisor_violation && (!(hi&8u) || (type==1 && q->write && !write_protected && !(hi&16u)))) {
                uint32_t updated=hi|8u;
                if(type==1 && q->write && !write_protected) updated|=16u;
                if(!bus->write32(bus->opaque,addr,updated)) {
                    r.fault=M68K030_WALK_BUS; r.descriptor_address=addr; return r;
                }
                hi=updated;
            }
        }
        if (type==1) {
            /* For a long early termination descriptor, the limit applies to
             * the next table index; FCL root is the documented exception. */
            if(size==8 && n<count && !(is_root && fcl)) {
                unsigned b=widths[n];
                idx=(q->logical>>(32-used-b))&((1u<<b)-1u);
                if ((hi&0x80000000u) ? idx<((hi>>16)&0x7fff) : idx>((hi>>16)&0x7fff)) {
                    r.fault=M68K030_WALK_LIMIT; return r;
                }
            }
            r.write_protected=write_protected;
            r.modified=is_root || !!(hi&16u);
            unused = used==0 ? 0xffffffffu : ((1u<<(32-used))-1u);
            unused &= ~page_mask;
            r.physical=(((lo&0xffffff00u)+(q->logical&unused))&~page_mask)|(q->logical&page_mask);
            if(!q->probe_level && supervisor_violation) r.fault=M68K030_WALK_SUPERVISOR;
            else if(q->write && write_protected && !q->probe_level) r.fault=M68K030_WALK_WRITE_PROTECT;
            return r;
        }
        if(indirect) { r.fault=M68K030_WALK_INVALID; return r; }
        if(fcl) { idx=q->fc; fcl=0; }
        else if(n<count) {
            unsigned b=widths[n++];
            idx=(q->logical>>(32-used-b))&((1u<<b)-1u); used+=b;
            if(size==8) {
                unsigned limit=(hi>>16)&0x7fffu;
                if((hi&0x80000000u) ? idx<limit : idx>limit) {
                    r.fault=M68K030_WALK_LIMIT; return r;
                }
            }
        } else { idx=0; indirect=1; }
        addr=(lo & (indirect ? 0xfffffffcu : 0xfffffff0u)) + idx*(type==2 ? 4u : 8u);
        size=type==2 ? 4 : 8;
        previous_descriptor=r.descriptor_address;
        r.descriptor_address=addr; r.levels++;
        if(!bus->read32(bus->opaque,addr,&hi)) {
            if(q->probe_level) { r.levels--; r.descriptor_address=previous_descriptor; }
            r.fault=M68K030_WALK_BUS; return r;
        }
        if(size==8) {
            if(!bus->read32(bus->opaque,addr+4,&lo)) {
                if(q->probe_level) { r.levels--; r.descriptor_address=previous_descriptor; }
                r.fault=M68K030_WALK_BUS; return r;
            }
        } else lo=hi;
        is_root=0;
    }
}
