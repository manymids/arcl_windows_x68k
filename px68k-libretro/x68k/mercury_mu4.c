#include "common.h"

#ifdef NO_MERCURY
#include "mercury_mu4.h"
void MercuryMU4_Init(void) {}
void MercuryMU4_Reset(void) {}
void MercuryMU4_WriteCommandHigh(uint8_t d) { (void)d; }
void MercuryMU4_WriteCommandLow(uint8_t d) { (void)d; }
uint8_t MercuryMU4_GetCommandHigh(void) { return 0; }
uint8_t MercuryMU4_GetCommandLow(void) { return 0; }
int MercuryMU4_GetEnablePclReq(void) { return 0; }
int MercuryMU4_SawHighByteWrite(void) { return 0; }
int MercuryMU4_GetDataRateHz(void) { return 0; }
int MercuryMU4_GetMode(void) { return 0; }
uint16_t MercuryMU4_DebugGetPortUpper(void) { return 0; }
uint16_t MercuryMU4_DebugGetPortCommand(void) { return 0; }
void MercuryMU4_AdvanceCpuCycles(uint32_t m68k_cycles) { (void)m68k_cycles; }
int MercuryMU4_GetCh2DmaWindow(void) { return 1; }
#else
/*
 * Mercury-Unit V4 register core ported from XEiJ MercuryUnit.java (subset).
 * Copyright on original Java: Makoto Kamada / XEiJ.
 *
 * Phase-1: mu4SetCommand merge + mu4EnablePclReq (M256|ACKIG).
 * Phase-2: mode / data oscillator / sampling rate / OUT sequence table selection.
 * Phase-3: OUT mu4SequenceTicker (subset): EXPCL/EXREQ port edges + CH2 DMA window;
 *          M256 line ticker / Hermite / HD63450 hooks not ported.
 */

#include "mercury_mu4.h"

#define MU4_MPU_FREQ 10000000ULL /* XEiJ.TMR_FREQ nominal for delay scaling */

#define MU4_MODE_M256 0
#define MU4_MODE_OUT  1
#define MU4_MODE_IN   2

#define MU4_FALL_EXPCL 0
#define MU4_RISE_EXPCL 1
#define MU4_FALL_EXREQ 2
#define MU4_RISE_EXREQ 3

#define MU4_U_RESERVED (7u << 13)
#define MU4_U12_TERR   (1u << 12)
#define MU4_U11_EXPCL  (1u << 11)
#define MU4_U10_EXREQ  (1u << 10)
#define MU4_U9_M256    (1u << 9)
#define MU4_U8_ACKIG   (1u << 8)
#define MU4_U7_CLKRATE (1u << 7)
#define MU4_U6_INSEL   (1u << 6)
#define MU4_U54_CLKSEL (3u << 4)
#define MU4_U54_32K    (1u << 4)
#define MU4_U54_48K    (3u << 4)

#define MU4_C3_RG      (1u << 3)
#define MU4_C2_LG      (1u << 2)
#define MU4_C1_STEREO  (1u << 1)
#define MU4_C0_OUT     (1u << 0)

#define MU4_BLOCK_RATE 25

/* M256 line sequences live in XEiJ mu4HsyncStart (TickerQueue); not used in phase-2. */

static const int mu4_out_low_mono[] = {
	0, MU4_FALL_EXPCL,
	379, MU4_FALL_EXREQ,
	384, MU4_RISE_EXPCL,
	667, MU4_RISE_EXREQ,
};
static const int mu4_out_low_stereo[] = {
	0, MU4_FALL_EXPCL,
	283, MU4_RISE_EXREQ,
	379, MU4_FALL_EXREQ,
	384, MU4_RISE_EXPCL,
	667, MU4_RISE_EXREQ,
	763, MU4_FALL_EXREQ,
};
static const int mu4_out_high_mono[] = {
	0, MU4_FALL_EXPCL,
	190, MU4_FALL_EXREQ,
	192, MU4_RISE_EXPCL,
	334, MU4_RISE_EXREQ,
};
static const int mu4_out_high_stereo[] = {
	0, MU4_FALL_EXPCL,
	142, MU4_RISE_EXREQ,
	190, MU4_FALL_EXREQ,
	192, MU4_RISE_EXPCL,
	334, MU4_RISE_EXREQ,
	382, MU4_FALL_EXREQ,
};

static uint16_t mu4_port_upper;
static uint16_t mu4_port_command;
static int      mu4_enable_pcl_req;
static uint8_t mu4_reg_hi;
static uint8_t mu4_reg_lo;
static int     mu4_saw_hi_write;

static int mu4_mode;
static int mu4_data_frequency;
static int mu4_data_cycles;
static int mu4_data_rate_hz;
static int mu4_data_channels;
static int mu4_data_frames;
static const int *mu4_sequence_array; /* phase-3: EXPCL/EXREQ sequence ticker */

static int32_t mu4_data_array[2 * (1920 + 4)];

static uint64_t mu4_emu_clock;
static uint64_t mu4_next_event_at;
static int mu4_seq_index;
static int mu4_seq_len;
static int mu4_frame_number;
static int mu4_lr_counter;
static int mu4_exreq_dma_ready;
static int mu4_write_pointer;

static int mu4_seq_length_for(const int *p)
{
	if (p == mu4_out_low_mono) return (int)(sizeof(mu4_out_low_mono) / sizeof(mu4_out_low_mono[0]));
	if (p == mu4_out_low_stereo) return (int)(sizeof(mu4_out_low_stereo) / sizeof(mu4_out_low_stereo[0]));
	if (p == mu4_out_high_mono) return (int)(sizeof(mu4_out_high_mono) / sizeof(mu4_out_high_mono[0]));
	if (p == mu4_out_high_stereo) return (int)(sizeof(mu4_out_high_stereo) / sizeof(mu4_out_high_stereo[0]));
	return 0;
}

static void mu4_arm_out_after_command_change(void)
{
	mu4_seq_len = mu4_seq_length_for(mu4_sequence_array);
	mu4_frame_number = 0;
	mu4_lr_counter = 0;
	mu4_exreq_dma_ready = 0;
	mu4_write_pointer = -1;
	mu4_seq_index = 1;
	if (!mu4_sequence_array || mu4_seq_len < 2 || mu4_data_frequency <= 0) {
		mu4_next_event_at = UINT64_MAX;
		return;
	}
	{
		uint64_t t = mu4_emu_clock
			+ (((uint64_t)mu4_data_cycles * (uint64_t)mu4_frame_number + (uint64_t)mu4_sequence_array[0])
				* MU4_MPU_FREQ / (uint64_t)mu4_data_frequency);
		if (t <= mu4_emu_clock)
			t = mu4_emu_clock + 1;
		mu4_next_event_at = t;
	}
}

static void mu4_disarm_sequence(void)
{
	mu4_sequence_array = NULL;
	mu4_seq_len = 0;
	mu4_seq_index = 0;
	mu4_next_event_at = UINT64_MAX;
	mu4_exreq_dma_ready = 0;
}

static void mu4_run_one_out_tick(void)
{
	int cmd;
	if (!mu4_sequence_array || mu4_mode != MU4_MODE_OUT || mu4_seq_len <= 0)
		return;
	if (mu4_seq_index >= mu4_seq_len)
		return;
	cmd = mu4_sequence_array[mu4_seq_index++];
	switch (cmd) {
	case MU4_FALL_EXPCL:
		if ((mu4_port_upper & MU4_U11_EXPCL) != 0)
			mu4_port_upper &= (uint16_t)~MU4_U11_EXPCL;
		break;
	case MU4_RISE_EXPCL:
		if ((mu4_port_upper & MU4_U11_EXPCL) == 0)
			mu4_port_upper |= MU4_U11_EXPCL;
		break;
	case MU4_FALL_EXREQ:
		mu4_write_pointer = 2 * (mu4_frame_number + 3) + mu4_lr_counter;
		mu4_lr_counter ^= 1;
		if (mu4_write_pointer >= 2 && mu4_write_pointer < (int)(sizeof(mu4_data_array) / sizeof(mu4_data_array[0])))
			mu4_data_array[mu4_write_pointer] = (int32_t)((int64_t)mu4_data_array[mu4_write_pointer - 2] * 97 / 100);
		if ((mu4_port_upper & MU4_U10_EXREQ) != 0)
			mu4_port_upper &= (uint16_t)~MU4_U10_EXREQ;
		mu4_exreq_dma_ready = 1;
		break;
	case MU4_RISE_EXREQ:
		mu4_exreq_dma_ready = 0;
		if ((mu4_port_upper & MU4_U10_EXREQ) == 0)
			mu4_port_upper |= MU4_U10_EXREQ;
		break;
	default:
		break;
	}
	if (mu4_seq_len <= mu4_seq_index) {
		mu4_frame_number++;
		mu4_seq_index = 0;
		mu4_lr_counter = 0;
	}
	if (!mu4_sequence_array || mu4_mode != MU4_MODE_OUT || mu4_data_frequency <= 0) {
		mu4_next_event_at = UINT64_MAX;
		return;
	}
	if (mu4_seq_index >= mu4_seq_len) {
		mu4_next_event_at = UINT64_MAX;
		return;
	}
	{
		uint64_t osc = (uint64_t)mu4_data_cycles * (uint64_t)mu4_frame_number
			+ (uint64_t)mu4_sequence_array[mu4_seq_index++];
		uint64_t t = mu4_emu_clock + osc * MU4_MPU_FREQ / (uint64_t)mu4_data_frequency;
		if (t <= mu4_emu_clock)
			t = mu4_emu_clock + 1;
		mu4_next_event_at = t;
	}
}

static void mu4_apply_packed(uint16_t d)
{
	int prev_mode = mu4_mode;
	int prev_rate = mu4_data_rate_hz;
	int prev_ch = mu4_data_channels;

	uint16_t prev_upper = mu4_port_upper;
	uint16_t prev_cmd = mu4_port_command;

	mu4_port_upper = (uint16_t)((mu4_port_upper & (MU4_U_RESERVED | MU4_U12_TERR | MU4_U11_EXPCL | MU4_U10_EXREQ))
		| (d & (MU4_U9_M256 | MU4_U8_ACKIG | MU4_U7_CLKRATE | MU4_U6_INSEL | MU4_U54_CLKSEL)));
	mu4_port_command = (uint16_t)(d & (MU4_C3_RG | MU4_C2_LG | MU4_C1_STEREO | MU4_C0_OUT));

	mu4_enable_pcl_req = (mu4_port_upper & (MU4_U9_M256 | MU4_U8_ACKIG)) != 0;

	if ((((mu4_port_upper | mu4_port_command) ^ (prev_upper | prev_cmd)) & 0xffu) == 0)
		return;

	if ((mu4_port_upper & MU4_U9_M256) == 0)
		mu4_mode = MU4_MODE_M256;
	else if ((mu4_port_command & MU4_C0_OUT) != 0)
		mu4_mode = MU4_MODE_OUT;
	else
		mu4_mode = MU4_MODE_IN;

	if ((mu4_port_upper & MU4_U54_CLKSEL) == MU4_U54_32K)
		mu4_data_frequency = 12288000;
	else if ((mu4_port_upper & MU4_U54_CLKSEL) != MU4_U54_48K)
		mu4_data_frequency = 16934400;
	else
		mu4_data_frequency = 18432000;

	mu4_data_cycles = ((mu4_port_upper & MU4_U7_CLKRATE) == 0) ? 768 : 384;
	mu4_data_rate_hz = mu4_data_frequency / mu4_data_cycles;
	mu4_data_channels = ((mu4_port_command & MU4_C1_STEREO) == 0) ? 1 : 2;

	if (mu4_mode == prev_mode && mu4_data_rate_hz == prev_rate && mu4_data_channels == prev_ch)
		return;

	if (mu4_mode == MU4_MODE_M256) {
		mu4_disarm_sequence();
	} else if (mu4_mode == MU4_MODE_OUT) {
		mu4_data_frames = mu4_data_rate_hz / MU4_BLOCK_RATE;
		if (mu4_data_channels == 1)
			mu4_sequence_array = (mu4_data_rate_hz < 32000) ? mu4_out_low_mono : mu4_out_high_mono;
		else
			mu4_sequence_array = (mu4_data_rate_hz < 32000) ? mu4_out_low_stereo : mu4_out_high_stereo;
		if (mu4_data_rate_hz != prev_rate || mu4_data_channels != prev_ch) {
			size_t n = (size_t)(2 * (mu4_data_frames + 4));
			if (n > sizeof(mu4_data_array) / sizeof(mu4_data_array[0]))
				n = sizeof(mu4_data_array) / sizeof(mu4_data_array[0]);
			memset(mu4_data_array, 0, n * sizeof(mu4_data_array[0]));
		}
		mu4_arm_out_after_command_change();
	} else {
		mu4_disarm_sequence();
	}
}

void MercuryMU4_Init(void)
{
	mu4_port_upper = 0;
	mu4_port_command = 0;
	mu4_enable_pcl_req = 0;
	mu4_reg_hi = 0;
	mu4_reg_lo = 0;
	mu4_saw_hi_write = 0;
	mu4_mode = MU4_MODE_M256;
	mu4_data_frequency = 0;
	mu4_data_cycles = 768;
	mu4_data_rate_hz = 0;
	mu4_data_channels = 1;
	mu4_data_frames = 0;
	mu4_disarm_sequence();
	mu4_emu_clock = 0;
	memset(mu4_data_array, 0, sizeof(mu4_data_array));
}

void MercuryMU4_Reset(void)
{
	uint16_t r = (uint16_t)(MU4_U_RESERVED | MU4_U12_TERR | MU4_U11_EXPCL | MU4_U10_EXREQ | MU4_U6_INSEL);
	mu4_reg_hi = (uint8_t)(r >> 8);
	mu4_reg_lo = (uint8_t)(r & 0xff);
	mu4_saw_hi_write = 0;
	mu4_apply_packed(r);
}

void MercuryMU4_WriteCommandHigh(uint8_t d)
{
	mu4_saw_hi_write = 1;
	mu4_reg_hi = d;
	mu4_apply_packed((uint16_t)(((uint16_t)mu4_reg_hi << 8) | mu4_reg_lo));
}

void MercuryMU4_WriteCommandLow(uint8_t d)
{
	mu4_reg_lo = d;
	mu4_apply_packed((uint16_t)(((uint16_t)mu4_reg_hi << 8) | mu4_reg_lo));
}

uint8_t MercuryMU4_GetCommandHigh(void)
{
	return mu4_reg_hi;
}

uint8_t MercuryMU4_GetCommandLow(void)
{
	return mu4_reg_lo;
}

int MercuryMU4_GetEnablePclReq(void)
{
	return mu4_enable_pcl_req;
}

int MercuryMU4_SawHighByteWrite(void)
{
	return mu4_saw_hi_write;
}

int MercuryMU4_GetDataRateHz(void)
{
	return mu4_data_rate_hz;
}

int MercuryMU4_GetMode(void)
{
	return mu4_mode;
}

uint16_t MercuryMU4_DebugGetPortUpper(void)
{
	return mu4_port_upper;
}

uint16_t MercuryMU4_DebugGetPortCommand(void)
{
	return mu4_port_command;
}

void MercuryMU4_AdvanceCpuCycles(uint32_t m68k_cycles)
{
	int guard = 64;
	if (m68k_cycles == 0)
		return;
	mu4_emu_clock += m68k_cycles;
	while (mu4_mode == MU4_MODE_OUT && mu4_sequence_array && mu4_seq_len > 0
		&& mu4_emu_clock >= mu4_next_event_at && guard-- > 0)
		mu4_run_one_out_tick();
}

int MercuryMU4_GetCh2DmaWindow(void)
{
	return mu4_exreq_dma_ready;
}

#endif /* NO_MERCURY */
