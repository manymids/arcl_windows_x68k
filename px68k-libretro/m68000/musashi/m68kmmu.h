/*
    m68kmmu.h - PMMU implementation for 68851/68030/68040

    By R. Belmont

    Copyright Nicola Salmoria and the MAME Team.
    Visit http://mamedev.org for licensing and usage restrictions.

    68040 walker adapted from MAME src/devices/cpu/m68000/m68kmmu.h
    (transparent TT + fixed 4k/8k tables). Soft-fails on table faults
    (returns virtual address) rather than raising a full bus error yet.
*/

/* 68040 address translation (MAME-aligned subset). */
static uint pmmu_translate_addr_040(uint addr_in)
{
	uint addr_out = addr_in;
	uint tt0, tt1;
	uint fc = m68ki_cpu.mmu_tmp_fc;
	uint ptest = 0;

	/* Fast path: if neither TT0/1 nor PMMU are enabled, return immediately */
	if (!((m68ki_cpu.mmu_itt0 | m68ki_cpu.mmu_itt1 | m68ki_cpu.mmu_dtt0 | m68ki_cpu.mmu_dtt1) & M68K_MMU_TT_ENABLE) &&
	    !m68ki_cpu.pmmu_enabled)
		return addr_in;

	m68ki_cpu.mmu_tmp_sr = 0;

	if (fc & 1) {
		tt0 = m68ki_cpu.mmu_dtt0;
		tt1 = m68ki_cpu.mmu_dtt1;
	} else if (fc & 2) {
		tt0 = m68ki_cpu.mmu_itt0;
		tt1 = m68ki_cpu.mmu_itt1;
	} else {
		return addr_in;
	}

	if (tt0 & M68K_MMU_TT_ENABLE) {
		static const int fcmask[4] = { 4, 4, 0, 0 };
		static const int fcmatch[4] = { 0, 4, 0, 0 };
		uint mask = (tt0 >> 16) & 0xff;
		mask ^= 0xff;
		mask <<= 24;
		if ((addr_in & mask) == (tt0 & mask) &&
		    (fc & fcmask[(tt0 >> 13) & 3]) == (uint)fcmatch[(tt0 >> 13) & 3]) {
			if ((tt0 & 4) && !m68ki_cpu.mmu_tmp_rw && !ptest)
				return addr_in;
			return addr_in;
		}
	}

	if (tt1 & M68K_MMU_TT_ENABLE) {
		static const int fcmask[4] = { 4, 4, 0, 0 };
		static const int fcmatch[4] = { 0, 4, 0, 0 };
		uint mask = (tt1 >> 16) & 0xff;
		mask ^= 0xff;
		mask <<= 24;
		if ((addr_in & mask) == (tt1 & mask) &&
		    (fc & fcmask[(tt1 >> 13) & 3]) == (uint)fcmatch[(tt1 >> 13) & 3]) {
			if ((tt1 & 4) && !m68ki_cpu.mmu_tmp_rw && !ptest)
				return addr_in;
			return addr_in;
		}
	}

	if (!m68ki_cpu.pmmu_enabled)
		return addr_out;

	{
		uint root_idx = (addr_in >> 25) & 0x7f;
		uint ptr_idx = (addr_in >> 18) & 0x7f;
		uint page_idx, page;
		uint root_ptr, pointer_ptr, page_ptr;
		uint root_entry, pointer_entry, page_entry;

		if (fc & 4)
			root_ptr = m68ki_cpu.mmu_srp040_aptr + (root_idx << 2);
		else
			root_ptr = m68ki_cpu.mmu_urp_aptr + (root_idx << 2);

		root_entry = m68k_read_memory_32(root_ptr);
		if (!(root_entry & 2))
			return addr_in;

		if (!(root_entry & 0x8)) {
			root_entry |= 0x8;
			m68k_write_memory_32(root_ptr, root_entry);
		}

		pointer_ptr = (root_entry & ~0x1ffu) + (ptr_idx << 2);
		pointer_entry = m68k_read_memory_32(pointer_ptr);
		if (!(pointer_entry & 0x8)) {
			pointer_entry |= 0x8;
			m68k_write_memory_32(pointer_ptr, pointer_entry);
		}

		if ((((root_entry & 4) && !m68ki_cpu.mmu_tmp_rw) ||
		     ((pointer_entry & 4) && !m68ki_cpu.mmu_tmp_rw)))
			return addr_in;

		if (!(pointer_entry & 2))
			return addr_in;

		if (m68ki_cpu.mmu_tc & 0x4000) {
			page_idx = (addr_in >> 13) & 0x1f;
			page = addr_in & 0x1fff;
			pointer_entry &= ~0x7fu;
		} else {
			page_idx = (addr_in >> 12) & 0x3f;
			page = addr_in & 0xfff;
			pointer_entry &= ~0xffu;
		}

		page_ptr = pointer_entry + (page_idx << 2);
		page_entry = m68k_read_memory_32(page_ptr);

		if ((page_entry & 3) == 2) {
			page_ptr = page_entry & ~0x3u;
			page_entry = m68k_read_memory_32(page_ptr);
			if ((page_entry & 3) == 2)
				page_entry = 0;
		}

		if ((((page_entry & 4) && !m68ki_cpu.mmu_tmp_rw) ||
		     ((page_entry & 0x80) && !(fc & 4))))
			return addr_in;

		switch (page_entry & 3) {
		case 0:
			return addr_in;
		case 1:
		case 3:
			if (m68ki_cpu.mmu_tc & 0x4000)
				addr_out = (page_entry & ~0x1fffu) | page;
			else
				addr_out = (page_entry & ~0xfffu) | page;
			page_entry |= 0x8;
			if (!m68ki_cpu.mmu_tmp_rw)
				page_entry |= 0x10;
			m68k_write_memory_32(page_ptr, page_entry);
			break;
		default:
			return addr_in;
		}
	}

	return addr_out;
}

/*
	pmmu_translate_addr: perform PMMU address translation
*/
#include "m68k030_tt.h"
static int m68ki_030_tt_match(uint32 tt, uint32 addr, unsigned fc, unsigned read)
{
	unsigned locked=0;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	locked=CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_lrmw_active;
#endif
	return m68k030_tt_match(tt,addr,fc,read,locked);
}

static uint32 m68ki_030_index(uint32 addr, unsigned consumed, unsigned bits)
{
	/* A zero TI field terminates the tree. Shifting a 32-bit C value by 32
	 * is undefined, even when the subsequent descriptor ends the walk. */
	if (!bits || consumed + bits > 32)
		return 0;
	return (addr >> (32 - consumed - bits)) & ((1u << bits) - 1u);
}

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
#include "m68k030_walk.h"
#include "m68k030_atc.h"
static m68k030_atc m68ki_030_test_atc;
m68k030_atc *m68ki_030_test_atc_state(void) { return &m68ki_030_test_atc; }
static m68k030_walk_bus m68ki_030_test_bus;
static jmp_buf m68ki_030_physical_trap;
static int m68ki_030_physical_active;
void m68ki_030_test_atc_flush(void) { m68k030_atc_flush(&m68ki_030_test_atc,1,0,0,0,0); }
void m68ki_030_test_set_bus(const m68k030_walk_bus *bus)
{
	if (bus) m68ki_030_test_bus=*bus;
	else memset(&m68ki_030_test_bus,0,sizeof(m68ki_030_test_bus));
}
/* Test-only bridge. These legacy callbacks cannot report physical descriptor
 * bus failures, and the existing 030 frame does not yet support full restart. */
static int m68ki_030_walk_read(void *unused, uint32 a, uint32 *v)
{
	(void)unused;
	if (setjmp(m68ki_030_physical_trap)) { m68ki_030_physical_active=0; return 0; }
	m68ki_030_physical_active=1;
	*v=m68k_read_memory_32(ADDRESS_68K(a));
	m68ki_030_physical_active=0;
	return 1;
}
static int m68ki_030_walk_write(void *unused, uint32 a, uint32 v)
{
	(void)unused;
	if (setjmp(m68ki_030_physical_trap)) { m68ki_030_physical_active=0; return 0; }
	m68ki_030_physical_active=1;
	m68k_write_memory_32(ADDRESS_68K(a),v);
	m68ki_030_physical_active=0;
	return 1;
}
static uint32 m68ki_030_walk_translate(uint32 logical)
{
	m68k030_walk_config c={m68ki_cpu.mmu_tc,m68ki_cpu.mmu_crp_limit,
		m68ki_cpu.mmu_crp_aptr,m68ki_cpu.mmu_srp_limit,m68ki_cpu.mmu_srp_aptr};
	m68k030_walk_request q={logical,m68ki_cpu.mmu_tmp_fc,!m68ki_cpu.mmu_tmp_rw || m68ki_cpu.mmu030_lrmw_active};
	m68k030_walk_bus b={NULL,m68ki_030_walk_read,m68ki_030_walk_write};
	uint32 physical=0;
	unsigned ps=(c.tc>>20)&15;
	unsigned hit=m68k030_atc_lookup(&m68ki_030_test_atc,logical,q.fc,ps,q.write,&physical);
	m68k030_walk_result r;
	if (hit==M68K030_ATC_HIT) return physical;
	if (hit==M68K030_ATC_WRITE_PROTECT || hit==M68K030_ATC_FAULT) {
		memset(&r,0,sizeof(r)); r.fault=hit==M68K030_ATC_FAULT ? M68K030_WALK_INVALID : M68K030_WALK_WRITE_PROTECT;
	} else {
		if (m68ki_030_test_bus.read32 && m68ki_030_test_bus.write32) b=m68ki_030_test_bus;
		r=m68k030_walk(&c,&q,&b);
		if (!r.fault) m68k030_atc_insert(&m68ki_030_test_atc,logical,r.physical,q.fc,ps,r.write_protected,r.modified);
		else if (r.fault==M68K030_WALK_WRITE_PROTECT)
			m68k030_atc_insert(&m68ki_030_test_atc,logical,r.physical,q.fc,ps,1,r.modified);
		else if (r.fault!=M68K030_WALK_CONFIG && r.fault!=M68K030_WALK_WRITE_PROTECT)
			m68k030_atc_insert_fault(&m68ki_030_test_atc,logical,q.fc,ps,r.fault);
	}
	if (r.fault) {
		m68ki_cpu.mmu030_fault_reason=(uint8)r.fault;
		m68ki_cpu.mmu030_fault_size=m68ki_cpu.mmu030_access_size;
		m68ki_cpu.mmu030_fault_frame=1;
		m68ki_cpu.mmu030_fault_fetch=m68ki_cpu.mmu030_fetch_active;
		m68ki_cpu.mmu030_fault_lrmw=m68ki_cpu.mmu030_lrmw_active;
		m68ki_cpu.mmu030_fault_write_value=m68ki_cpu.mmu030_write_value;
		m68ki_aerr_address=logical;
		m68ki_aerr_fc=q.fc;
		m68ki_aerr_write_mode=m68ki_cpu.mmu_tmp_rw ? MODE_READ : MODE_WRITE;
		CPU_INSTR_MODE=INSTRUCTION_YES;
		m68ki_exception_bus_error();
	}
	return r.physical;
}
static int m68ki_030_pflush_fc(uint16 modes, unsigned *fc)
{
	switch (modes & 0x18) {
	case 0x10: *fc=modes&7; return 1;
	case 0x08: *fc=REG_D[modes&7]&7; return 1;
	case 0x00:
		if ((modes&7)>1) return 0;
		*fc=(modes&1) ? REG_DFC : REG_SFC; *fc &= 7; return 1;
	default: return 0;
	}
}
static int m68ki_030_pflush_ea(unsigned ea, uint32 *address)
{
	unsigned mode=(ea>>3)&7, reg=ea&7;
	switch (mode) {
	case 2: *address=REG_A[reg]; return 1;
	case 5: *address=EA_AY_DI_32(); return 1;
	case 6: *address=EA_AY_IX_32(); return 1;
	case 7:
		switch (reg) {
		case 0: *address=(uint32)MAKE_INT_16(OPER_I_16()); return 1;
		case 1: *address=OPER_I_32(); return 1;
		/* 68030 PTEST/PLOAD/PFLUSH require control-alterable EA. */
		}
	}
	return 0;
}
static void m68ki_030_ptest(uint16 modes, unsigned ea)
{
	unsigned fc, level=(modes>>10)&7, write=!(modes&0x200), i;
	uint32 logical, status=0, descriptor=0;
	if ((!level && (modes&0x100)) || (!(modes&0x100) && (modes&0xe0)) ||
	    !m68ki_030_pflush_fc(modes,&fc) ||
	    !m68ki_030_pflush_ea(ea,&logical)) {
		m68ki_exception_1111(); return;
	}
	if (!level) {
		unsigned ps=(m68ki_cpu.mmu_tc>>20)&15;
		uint32 mask=ps>=8 && ps<=15 ? (1u<<ps)-1u : 0xffu;
		if (m68ki_030_tt_match(m68ki_cpu.mmu030_tt0,logical,fc,!write) ||
		    m68ki_030_tt_match(m68ki_cpu.mmu030_tt1,logical,fc,!write)) status=0x0040;
		else {
			status=0x0400;
			for (i=0;i<M68K030_ATC_ENTRIES;i++) {
				m68k030_atc_entry *e=&m68ki_030_test_atc.entry[i];
				if (e->valid && e->fc==fc && e->logical_page==(logical&~mask)) {
					status=e->fault ? 0x8400u : (e->write_protected ? 0x0800u : 0) | (e->modified ? 0x0200u : 0);
					break;
				}
			}
		}
	} else {
		m68k030_walk_config c={m68ki_cpu.mmu_tc|0x80000000u,m68ki_cpu.mmu_crp_limit,
			m68ki_cpu.mmu_crp_aptr,m68ki_cpu.mmu_srp_limit,m68ki_cpu.mmu_srp_aptr};
		m68k030_walk_request q={logical,fc,write,level};
		m68k030_walk_bus b={NULL,m68ki_030_walk_read,m68ki_030_walk_write};
		m68k030_walk_result r;
		if (m68ki_030_test_bus.read32 && m68ki_030_test_bus.write32) b=m68ki_030_test_bus;
		r=m68k030_walk(&c,&q,&b);
		status=r.probe_status|(r.levels&7);
		if (r.fault==M68K030_WALK_BUS) status|=0x8400;
		else if (r.fault==M68K030_WALK_LIMIT) status|=0x4400;
		else if (r.fault) status|=0x0400;
		descriptor=r.levels ? r.descriptor_address : 0;
	}
	m68ki_cpu.mmu_sr=(uint16)status;
	if (modes&0x100) REG_A[(modes>>5)&7]=descriptor;
}
static void m68ki_030_pload(uint16 modes, unsigned ea)
{
	unsigned fc, ps=(m68ki_cpu.mmu_tc>>20)&15;
	uint32 logical;
	m68k030_walk_config c={m68ki_cpu.mmu_tc|0x80000000u,m68ki_cpu.mmu_crp_limit,
		m68ki_cpu.mmu_crp_aptr,m68ki_cpu.mmu_srp_limit,m68ki_cpu.mmu_srp_aptr};
	m68k030_walk_bus b={NULL,m68ki_030_walk_read,m68ki_030_walk_write};
	m68k030_walk_request q;
	m68k030_walk_result r;
	if (!m68ki_030_pflush_fc(modes,&fc) || !m68ki_030_pflush_ea(ea,&logical)) {
		m68ki_exception_1111(); return;
	}
	q.logical=logical; q.fc=fc; q.write=!(modes&0x200); q.probe_level=0;
	m68k030_atc_flush(&m68ki_030_test_atc,0,logical,ps,0,0);
	if (m68ki_030_test_bus.read32 && m68ki_030_test_bus.write32) b=m68ki_030_test_bus;
	r=m68k030_walk(&c,&q,&b);
	if (!r.fault) m68k030_atc_insert(&m68ki_030_test_atc,logical,r.physical,fc,ps,r.write_protected,r.modified);
	else if (r.fault==M68K030_WALK_WRITE_PROTECT)
		m68k030_atc_insert(&m68ki_030_test_atc,logical,r.physical,fc,ps,1,r.modified);
	else if (r.fault!=M68K030_WALK_CONFIG && r.fault!=M68K030_WALK_WRITE_PROTECT)
		m68k030_atc_insert_fault(&m68ki_030_test_atc,logical,fc,ps,r.fault);
}
#endif

uint pmmu_translate_addr(uint addr_in)
{
	uint32 addr_out, tbl_entry = 0, tbl_entry2, tamode = 0, tbmode = 0, tcmode = 0;
	uint root_aptr, root_limit, tofs, is, abits, bbits, cbits;
	uint resolved, tptr, shift;
	int fallback = 0;

	if (CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
		return pmmu_translate_addr_040(addr_in);
	if (m68ki_cpu.mmu_tmp_fc == 7 ||
	    m68ki_030_tt_match(m68ki_cpu.mmu030_tt0, addr_in, m68ki_cpu.mmu_tmp_fc, m68ki_cpu.mmu_tmp_rw) ||
	    m68ki_030_tt_match(m68ki_cpu.mmu030_tt1, addr_in, m68ki_cpu.mmu_tmp_fc, m68ki_cpu.mmu_tmp_rw))
		return addr_in;

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (CPU_TYPE == CPU_TYPE_030)
		return m68ki_030_walk_translate(addr_in);
#endif

	resolved = 0;
	addr_out = addr_in;

	/* SRP selection follows the access function code, not the current SR:
	 * MOVES can access user space while the processor is in supervisor mode. */
	if ((m68ki_cpu.mmu_tc & 0x02000000) && (m68ki_cpu.mmu_tmp_fc & 4))
	{
		root_aptr = m68ki_cpu.mmu_srp_aptr;
		root_limit = m68ki_cpu.mmu_srp_limit;
	}
	else	/* else use the CRP */
	{
		root_aptr = m68ki_cpu.mmu_crp_aptr;
		root_limit = m68ki_cpu.mmu_crp_limit;
	}

	/* get initial shift (# of top bits to ignore) */
	is = (m68ki_cpu.mmu_tc>>16) & 0xf;
	abits = (m68ki_cpu.mmu_tc>>12)&0xf;
	bbits = (m68ki_cpu.mmu_tc>>8)&0xf;
	cbits = (m68ki_cpu.mmu_tc>>4)&0xf;

	/* get table A offset */
	tofs = m68ki_030_index(addr_in, is, abits);

	/* find out what format table A is */
	switch (root_limit & 3)
	{
		case 0:	/* invalid, should cause MMU exception */
		case 1:	/* page descriptor, should cause direct mapping */
			fallback = 1;
			break;

		case 2:	/* valid 4 byte descriptors */
			tofs *= 4;
			tbl_entry = m68k_read_memory_32( tofs + (root_aptr & 0xfffffffc));
			tamode = tbl_entry & 3;
			break;

		case 3: // valid 8 byte descriptors
			tofs *= 8;
			tbl_entry2 = m68k_read_memory_32( tofs + (root_aptr & 0xfffffffc));
			tbl_entry = m68k_read_memory_32( tofs + (root_aptr & 0xfffffffc)+4);
			tamode = tbl_entry2 & 3;
			break;
	}
	if (fallback)
	{
		m68ki_cpu.pmmu_enabled = 0;
		return addr_in;
	}

	// get table B offset and pointer
	tofs = m68ki_030_index(addr_in, is+abits, bbits);
	tptr = tbl_entry & 0xfffffff0;

	// find out what format table B is, if any
	switch (tamode)
	{
		case 0: // invalid, should cause MMU exception
			fallback = 1;
			break;

		case 2: // 4-byte table B descriptor
			tofs *= 4;
			tbl_entry = m68k_read_memory_32( tofs + tptr);
			tbmode = tbl_entry & 3;
			break;

		case 3: // 8-byte table B descriptor
			tofs *= 8;
			tbl_entry2 = m68k_read_memory_32( tofs + tptr);
			tbl_entry = m68k_read_memory_32( tofs + tptr + 4);
			tbmode = tbl_entry2 & 3;
			break;

		case 1:	// early termination descriptor
			tbl_entry &= 0xffffff00;

			shift = is+abits;
			addr_out = ((addr_in<<shift)>>shift) + tbl_entry;
			resolved = 1;
			break;
	}
	if (fallback)
	{
		m68ki_cpu.pmmu_enabled = 0;
		return addr_in;
	}

	// if table A wasn't early-out, continue to process table B
	if (!resolved)
	{
		// get table C offset and pointer
		tofs = m68ki_030_index(addr_in, is+abits+bbits, cbits);
		tptr = tbl_entry & 0xfffffff0;

		switch (tbmode)
		{
			case 0:	// invalid, should cause MMU exception
				fallback = 1;
				break;

			case 2: // 4-byte table C descriptor
				tofs *= 4;
				tbl_entry = m68k_read_memory_32(tofs + tptr);
				tcmode = tbl_entry & 3;
				break;

			case 3: // 8-byte table C descriptor
				tofs *= 8;
				tbl_entry2 = m68k_read_memory_32(tofs + tptr);
				tbl_entry = m68k_read_memory_32(tofs + tptr + 4);
				tcmode = tbl_entry2 & 3;
				break;

			case 1: // termination descriptor
				tbl_entry &= 0xffffff00;

				shift = is+abits+bbits;
				addr_out = ((addr_in<<shift)>>shift) + tbl_entry;
				resolved = 1;
				break;
		}
		if (fallback)
		{
			m68ki_cpu.pmmu_enabled = 0;
			return addr_in;
		}
	}

	if (!resolved)
	{
		switch (tcmode)
		{
			case 0:	// invalid, should cause MMU exception
			case 2: // 4-byte ??? descriptor
			case 3: // 8-byte ??? descriptor
				fallback = 1;
				break;

			case 1: // termination descriptor
				tbl_entry &= 0xffffff00;

				shift = is+abits+bbits+cbits;
				addr_out = ((addr_in<<shift)>>shift) + tbl_entry;
				resolved = 1;
				break;
		}
		if (fallback)
		{
			m68ki_cpu.pmmu_enabled = 0;
			return addr_in;
		}
	}

	return addr_out;
}

/*

	m68881_mmu_ops: COP 0 MMU opcode handling

*/

/* TC field validation is performed only when translation is enabled. */
static int m68ki_030_tc_valid(uint32 tc)
{
	unsigned ps = (tc >> 20) & 15, total = ps + ((tc >> 16) & 15);
	int shift;
	if (ps < 8)
		return 0;
	for (shift = 12; shift >= 0; shift -= 4)
	{
		unsigned bits = (tc >> shift) & 15;
		if (!bits) break;
		total += bits;
	}
	return total == 32;
}

/* The shared FPU helpers do not implement absolute .W/.L for 64-bit EA.
 * PMOVE CRP/SRP uses them in ordinary 68030 software. */
static uint64 m68ki_030_pmove_read64(uint ea)
{
	if ((ea & 0x3f) == 0x38 || (ea & 0x3f) == 0x39) {
		uint32 addr=(ea & 1) ? OPER_I_32() : (uint32)MAKE_INT_16(OPER_I_16());
		uint32 hi=m68ki_read_32(addr), lo=m68ki_read_32(addr+4);
		return ((uint64)hi << 32) | lo;
	}
	return READ_EA_64(ea);
}
static void m68ki_030_pmove_write64(uint ea, uint64 value)
{
	if ((ea & 0x3f) == 0x38 || (ea & 0x3f) == 0x39) {
		uint32 addr=(ea & 1) ? OPER_I_32() : (uint32)MAKE_INT_16(OPER_I_16());
		m68ki_write_32(addr,(uint32)(value>>32));
		m68ki_write_32(addr+4,(uint32)value);
		return;
	}
	WRITE_EA_64(ea,value);
}

void m68881_mmu_ops(void)
{
	uint16 modes;
	uint32 ea = m68ki_cpu.ir & 0x3f;
	uint64 temp64;

	/* MC68030 PMMU operations are supervisor instructions. Check before
	 * fetching the extension word or accessing the effective address. */
	if (!FLAG_S)
	{
		m68ki_exception_privilege_violation();
		return;
	}

	// catch the 2 "weird" encodings up front (PBcc)
	if ((m68ki_cpu.ir & 0xffc0) == 0xf0c0)
	{
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		if(CPU_TYPE==CPU_TYPE_030) m68ki_exception_1111();
#endif
		return;
	}
	else if ((m68ki_cpu.ir & 0xffc0) == 0xf080)
	{
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		if(CPU_TYPE==CPU_TYPE_030) m68ki_exception_1111();
#endif
		return;
	}
	else	// the rest are 1111000xxxXXXXXX where xxx is the instruction family
	{
		switch ((m68ki_cpu.ir>>9) & 0x7)
		{
			case 0:
				modes = OPER_I_16();

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
				if(CPU_TYPE==CPU_TYPE_030 && modes==0xa000) {
					m68ki_exception_1111(); return; /* MC68851 PFLUSHR */
				}
				if (CPU_TYPE == CPU_TYPE_030 && (modes & 0xe000) == 0x8000) {
					m68ki_030_ptest(modes,ea); return;
				}
				if (CPU_TYPE == CPU_TYPE_030 && (modes & 0xfde0) == 0x2000) {
					m68ki_030_pload(modes,ea); return;
				}
				if (CPU_TYPE == CPU_TYPE_030 && (modes & 0xe200) == 0x2000) {
					unsigned pmode=(modes>>8)&31, fc=0, mask=(modes>>5)&7;
					uint32 logical=0;
					if (pmode==4 && !(modes&0x7f)) {
						m68ki_030_test_atc_flush(); return;
					}
					if (pmode==16 && m68ki_030_pflush_fc(modes,&fc)) {
						m68k030_atc_flush(&m68ki_030_test_atc,2,0,0,fc,mask); return;
					}
					if (pmode==24 && m68ki_030_pflush_fc(modes,&fc) && m68ki_030_pflush_ea(ea,&logical)) {
						m68k030_atc_flush(&m68ki_030_test_atc,0,logical,(m68ki_cpu.mmu_tc>>20)&15,fc,mask); return;
					}
					if (pmode!=0 && pmode!=2) { m68ki_exception_1111(); return; }
				}
				if(CPU_TYPE==CPU_TYPE_030 && ((modes>>13)==0 || (modes>>13)==2 || (modes>>13)==3)) {
					unsigned preg=(modes>>10)&31, emode=(ea>>3)&7, ereg=ea&7;
					if((modes&0xff) || (modes&0x300)==0x300 || (preg==0x18 && (modes&0x100)) ||
					   !(preg==2 || preg==3 || preg==0x10 || preg==0x12 || preg==0x13 || preg==0x18) ||
					   !(emode==2 || emode==5 || emode==6 || (emode==7 && ereg<=1))) {
						m68ki_exception_1111(); return;
					}
				}
#endif

				if ((modes & 0xfde0) == 0x2000)	// PLOAD
					return;
				else if ((modes & 0xe200) == 0x2000)	// PFLUSH
					return;
				else if (modes == 0xa000)	// PFLUSHR
					return;
				else if (modes == 0x2800)	// PVALID (FORMAT 1)
					return;
				else if ((modes & 0xfff8) == 0x2c00)	// PVALID (FORMAT 2)
					return;
				else if ((modes & 0xe000) == 0x8000)	// PTEST
					return;
				else
				{
					switch ((modes>>13) & 0x7)
					{
						case 0:	// MC68030/040 form with FD bit
						case 2:	// MC68881 form, FD never set
							if ((modes & 0xe000) == 0) {
								unsigned which = (modes >> 10) & 7;
								uint *tt = which == 2 ? &m68ki_cpu.mmu030_tt0 :
								           which == 3 ? &m68ki_cpu.mmu030_tt1 : NULL;
								if (tt) {
									if (modes & 0x200) WRITE_EA_32(ea, *tt);
									else {
										*tt = READ_EA_32(ea);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
										if (!(modes & 0x100)) m68ki_030_test_atc_flush();
#endif
									}
								}
								break;
							}
							if (modes & 0x200)
							{
							 	switch ((modes>>10) & 7)
								{
									case 0:	// translation control register
										WRITE_EA_32(ea, m68ki_cpu.mmu_tc);
										break;

									case 2: // supervisor root pointer
										m68ki_030_pmove_write64(ea, (uint64)m68ki_cpu.mmu_srp_limit<<32 | (uint64)m68ki_cpu.mmu_srp_aptr);
										break;

									case 3: // CPU root pointer
										m68ki_030_pmove_write64(ea, (uint64)m68ki_cpu.mmu_crp_limit<<32 | (uint64)m68ki_cpu.mmu_crp_aptr);
										break;

									default:
										break;
								}
							}
							else
							{
							 	switch ((modes>>10) & 7)
								{
									case 0:	// translation control register
										m68ki_cpu.mmu_tc = READ_EA_32(ea);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
										if (!(modes & 0x100)) m68ki_030_test_atc_flush();
#endif

										if (m68ki_cpu.mmu_tc & 0x80000000)
										{
											if (!m68ki_030_tc_valid(m68ki_cpu.mmu_tc))
											{
												m68ki_cpu.mmu_tc &= 0x7fffffffu;
												m68ki_cpu.pmmu_enabled = 0;
												m68ki_exception_trap(56);
												return;
											}
											m68ki_cpu.pmmu_enabled = 1;
										}
										else
										{
											m68ki_cpu.pmmu_enabled = 0;
										}
										break;

									case 2:	// supervisor root pointer
										temp64 = m68ki_030_pmove_read64(ea);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
										if (!(modes & 0x100)) m68ki_030_test_atc_flush();
#endif
										m68ki_cpu.mmu_srp_limit = (temp64>>32) & 0xffffffff;
										m68ki_cpu.mmu_srp_aptr = temp64 & 0xffffffff;
										if (!(m68ki_cpu.mmu_srp_limit & 3)) {
											m68ki_exception_trap(56);
											return;
										}
										break;

									case 3:	// CPU root pointer
										temp64 = m68ki_030_pmove_read64(ea);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
										if (!(modes & 0x100)) m68ki_030_test_atc_flush();
#endif
										m68ki_cpu.mmu_crp_limit = (temp64>>32) & 0xffffffff;
										m68ki_cpu.mmu_crp_aptr = temp64 & 0xffffffff;
										if (!(m68ki_cpu.mmu_crp_limit & 3)) {
											m68ki_exception_trap(56);
											return;
										}
										break;

									default:
										break;
								}
							}
							break;

						case 3:	// MC68030 to/from status reg
							if (modes & 0x200)
							{
								WRITE_EA_16(ea, m68ki_cpu.mmu_sr);
							}
							else
							{
								m68ki_cpu.mmu_sr = READ_EA_16(ea);
							}
							break;

						default:
							break;
					}
				}
				break;

			default:
				break;
		}
	}
}

