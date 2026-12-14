#include "aica.h"

#include <algorithm>
#include <cstring>
#include <ctime>

namespace naomi2 {

namespace {

enum : u32
{
	DMEA_HI = 0x2880, DMEA_LO = 0x2884, DRGA = 0x2888, DLG = 0x288C,
	TIMER_A = 0x2890, SCIEB = 0x289C, SCIPD = 0x28A0, SCIRE = 0x28A4,
	SCILV0 = 0x28A8, SCILV1 = 0x28AC, SCILV2 = 0x28B0,
	MCIEB = 0x28B4, MCIPD = 0x28B8, MCIRE = 0x28BC,
	REG_L = 0x2D00, REG_M = 0x2D04,
	ARAM_MASK = 0x7FFFFF, ARAM_SIZE = 0x800000,
};
// Interrupt bits (SCIPD, MCIPD)
enum : u32 { I_DMA_END = 1 << 4, I_SCPU = 1 << 5, I_TIMER_A = 1 << 6, I_SAMPLE_DONE = 1 << 10 };

constexpr int SAMPLE_CYCLES = 4535;      // 200 MHz / 44.1 kHz
constexpr int ARM_TICKS = 512;           // the ARM's clock (22.5792 MHz) / 44.1 kHz

} // namespace

u32 Aica::local_now()
{
	// the local date and time read as if they were UTC: seconds since 1970 of the wall clock, then from 1950
	const time_t now = time(nullptr);
	struct tm t;
#ifdef _WIN32
	localtime_s(&t, &now);
	const time_t wall = _mkgmtime(&t);
#else
	localtime_r(&now, &t);
	const time_t wall = timegm(&t);
#endif
	return wall < 0 ? RTC_FIXED : RTC_FIXED + (u32)wall;
}

void Aica::init()
{
	sound.regs = regs;
	sound.aram = aram;
	sound.init();
	arm.bus = this;
}

void Aica::reset()
{
	memset(regs, 0, sizeof regs);
	sound.reset();
	for (Timer &t : timers)
		t = Timer{};                 // the timer words are 0: one sample per count
	rtc = rtc_start;
	rtc_en = 0;
	vreg = armrst = 0;
	interrupt = false;
	level = latched_level = reg_m = 0;
	arm.reset();
	arm.ticks = 0;
	code = aram->data();                 // what fetch32 reads, without the call
	code_mask = ARAM_MASK & ~3u;
	ram = aram->data();                  // and what the data accesses below sound RAM do (ram_read, ram_write)
	ram_size = ARAM_SIZE;
	ram_addr_mask = 0xFFFFFF;
	samples = 0;
	out_l = out_r = 0;
}

// ---------------------------------------------------------------------------------------------------------------
// The register file

template <class T> T Aica::reg_read(u32 addr)
{
	addr &= 0x7FFF;
	if (addr >= 0x2800 && addr < 0x2818)
		sound.common_read(addr, sizeof(T) == 1);
	else if (addr >= 0x4000 && addr < 0x4580)
		return (T)sound.dsp_reg_read(addr, sizeof(T));
	T v;
	memcpy(&v, &regs[addr & ~(u32)(sizeof(T) - 1)], sizeof(T));
	return v;
}

template <class T> void Aica::reg_write(u32 addr, T v)
{
	addr &= 0x7FFF;
	u32 a = addr & ~(u32)(sizeof(T) - 1);
	if (addr < 0x2000)
	{
		memcpy(&regs[a], &v, sizeof(T));
		sound.channel_write(addr >> 7, addr & 0x7F, sizeof(T));
		return;
	}
	if (addr < 0x2800)
	{
		memcpy(&regs[a], &v, sizeof(T));
		return;
	}
	if (addr < 0x2818)
	{
		// Common registers, a byte at a time
		for (u32 i = 0; i < sizeof(T); i++)
		{
			regs[addr + i] = (u8)(v >> (8 * i));
			if (addr + i == 0x2804 || addr + i == 0x2805)
				sound.ring_buffer_changed();
		}
		return;
	}
	if (addr >= 0x3000)
	{
		if (addr & 2)
			return;                  // Reference: the upper halves of the DSP's 32-bit slots are dropped
		if (addr >= 0x4000 && addr < 0x4580)
		{
			sound.dsp_reg_write(addr, (u32)v, sizeof(T));
			return;
		}
		memcpy(&regs[a], &v, sizeof(T));
		sound.dsp_program_write(addr);
		if (sizeof(T) == 2)
			sound.dsp_program_write(addr + 1);
		return;
	}
	control_write(addr, v);
}

// Timers, interrupt controllers, DMA (0x2818-0x2FFF)
template <class T> void Aica::control_write(u32 addr, T v)
{
	switch (addr)
	{
	case SCIEB:
		word(SCIEB) = v & 0x7FF;
		update_arm_interrupts();
		return;
	case SCIPD:
		if (v & I_SCPU)              // only the CPU-to-CPU bit can be set
		{
			word(SCIPD) |= I_SCPU;
			update_arm_interrupts();
		}
		return;
	case SCIRE:
		word(SCIPD) &= ~(u32)v;
		update_arm_interrupts();
		return;
	case MCIEB:
		word(MCIEB) = v & 0x7FF;
		if (update_sh4_interrupts())
			arm.ticks = std::min(arm.ticks, -50);   // Reference: lets the ARM finish what it was doing
		return;
	case MCIPD:
		if (v & I_SCPU)
		{
			word(MCIPD) |= I_SCPU;
			if (update_sh4_interrupts())
				arm.ticks = std::min(arm.ticks, -50);
		}
		return;
	case MCIRE:
		word(MCIPD) &= ~(u32)v;
		update_sh4_interrupts();
		return;
	case TIMER_A: case TIMER_A + 4: case TIMER_A + 8:
		memcpy(&regs[addr], &v, sizeof(T));
		timer_write((addr - TIMER_A) / 4);
		return;
	case DLG:
		memcpy(&regs[addr], &v, sizeof(T));
		internal_dma();
		return;
	}
	memcpy(&regs[addr & ~(u32)(sizeof(T) - 1)], &v, sizeof(T));
}

// ---------------------------------------------------------------------------------------------------------------
// The SH-4's side

template <class T> T Aica::sh4_read(u32 addr)
{
	addr &= 0x7FFF;
	if (sizeof(T) == 1)
	{
		if (addr == 0x2C00) return (T)armrst;
		if (addr == 0x2C01) return (T)vreg;
	}
	else if (addr == 0x2C00)
		return (T)((vreg << 8) | armrst);
	if (sizeof(T) == 4)
		return reg_read<u16>(addr);
	return (T)reg_read<T>(addr);
}

template <class T> void Aica::sh4_write(u32 addr, T v)
{
	addr &= 0x7FFF;
	if (sizeof(T) == 1)
	{
		if (addr == 0x2C00)
		{
			armrst = (u8)v & 1;
			arm_enable(armrst == 0);
			return;
		}
		if (addr == 0x2C01)
		{
			vreg = (u8)v;
			return;
		}
	}
	else if (addr == 0x2C00)
	{
		vreg = (v >> 8) & 0xFF;
		armrst = v & 1;
		arm_enable(armrst == 0);
		return;
	}
	if (sizeof(T) == 4)
		reg_write<u16>(addr, (u16)v);
	else
		reg_write<T>(addr, v);
}

template u8 Aica::sh4_read<u8>(u32);
template u16 Aica::sh4_read<u16>(u32);
template u32 Aica::sh4_read<u32>(u32);
template void Aica::sh4_write<u8>(u32, u8);
template void Aica::sh4_write<u16>(u32, u16);
template void Aica::sh4_write<u32>(u32, u32);

u32 Aica::rtc_read(u32 addr)
{
	switch (addr & 0xFF)
	{
	case 0: return rtc >> 16;
	case 4: return rtc & 0xFFFF;
	}
	return 0;
}

void Aica::rtc_write(u32 addr, u32 v)
{
	switch (addr & 0xFF)
	{
	case 0:
		if (rtc_en)
		{
			rtc = (rtc & 0xFFFF) | ((v & 0xFFFF) << 16);
			rtc_en = 0;
		}
		break;
	case 4:
		if (rtc_en)
			rtc = (rtc & 0xFFFF0000) | (v & 0xFFFF);
		break;
	case 8:
		rtc_en = v & 1;
		break;
	}
}

// Leaving reset resets the ARM and its interrupt encoder
void Aica::arm_enable(bool on)
{
	if (!arm.enabled && on)
	{
		arm.reset();
		interrupt = false;
		level = latched_level = reg_m = 0;
	}
	arm.enabled = on;
}

// ---------------------------------------------------------------------------------------------------------------
// The ARM's side: sound RAM below 0x800000, the register file above

template <class T> T Aica::ram_read(u32 addr)
{
	u32 a = addr & (ARAM_MASK - (sizeof(T) - 1));
	T v;
	memcpy(&v, &(*aram)[a], sizeof(T));
	if (sizeof(T) == 4 && (addr & 3))
	{
		u32 sf = (addr & 3) * 8;
		u32 w = (u32)v;
		return (T)((w >> sf) | (w << (32 - sf)));   // an unaligned word load rotates
	}
	return v;
}

template <class T> void Aica::ram_write(u32 addr, T v)
{
	const u32 a = addr & (ARAM_MASK - (sizeof(T) - 1));
	memcpy(&(*aram)[a], &v, sizeof(T));
	if (ram_gen) ram_gen[a >> 12] = *ram_gen_now;
}

template <class T> T Aica::arm_reg_read(u32 addr)
{
	addr &= 0x7FFF;
	if (addr == REG_L) return (T)latched_level;
	if (addr == REG_M) return (T)reg_m;
	if (sizeof(T) == 4) return reg_read<u16>(addr);
	return (T)reg_read<T>(addr);
}

template <class T> void Aica::arm_reg_write(u32 addr, T v)
{
	addr &= 0x7FFF;
	if (addr == REG_L)
		return;
	if (addr == REG_M)
	{
		if (v & 1)                   // the ARM accepts the interrupt
		{
			arm.fiq_line = false;
			update_fiq();
		}
		return;
	}
	if (sizeof(T) == 4)
		reg_write<u16>(addr, (u16)v);
	else
		reg_write<T>(addr, v);
}

u32 Aica::fetch32(u32 addr)
{
	u32 v;
	memcpy(&v, &(*aram)[addr & ARAM_MASK & ~3u], 4);   // instructions are word-aligned in practice
	return v;
}
u8 Aica::read8(u32 a) { a &= 0xFFFFFF; return a < ARAM_SIZE ? ram_read<u8>(a) : arm_reg_read<u8>(a); }
u16 Aica::read16(u32 a) { a &= 0xFFFFFF; return a < ARAM_SIZE ? ram_read<u16>(a) : arm_reg_read<u16>(a); }
u32 Aica::read32(u32 a) { a &= 0xFFFFFF; return a < ARAM_SIZE ? ram_read<u32>(a) : arm_reg_read<u32>(a); }
void Aica::write8(u32 a, u8 v) { a &= 0xFFFFFF; if (a < ARAM_SIZE) ram_write(a, v); else arm_reg_write(a, v); }
void Aica::write16(u32 a, u16 v) { a &= 0xFFFFFF; if (a < ARAM_SIZE) ram_write(a, v); else arm_reg_write(a, v); }
void Aica::write32(u32 a, u32 v) { a &= 0xFFFFFF; if (a < ARAM_SIZE) ram_write(a, v); else arm_reg_write(a, v); }

// ---------------------------------------------------------------------------------------------------------------
// Interrupts

// The ARM side: the lowest pending enabled source picks a 3-bit level from SCILV0-2 (sources 7-10 share bit 7);
// the encoder latches it and raises FIQ until the ARM acknowledges through REG_M
void Aica::update_arm_interrupts()
{
	u32 pending = word(SCIEB) & word(SCIPD);
	u32 l = 0;
	for (u32 i = 0; i < 11; i++)
		if (pending & (1u << i))
		{
			u32 bit = 1u << std::min(i, 7u);
			l = ((regs[SCILV0] & bit) ? 1 : 0) | ((regs[SCILV1] & bit) ? 2 : 0) | ((regs[SCILV2] & bit) ? 4 : 0);
			break;
		}
	interrupt = pending != 0;
	if (interrupt)
		level = l;
	update_fiq();
}

void Aica::update_fiq()
{
	if (!arm.fiq_line && interrupt)
	{
		arm.fiq_line = true;
		latched_level = level;
	}
	arm.update_intc();
}

bool Aica::update_sh4_interrupts()
{
	bool raised = (holly.istext >> 1) & 1;
	if (word(MCIEB) & word(MCIPD))
	{
		if (!raised)
			holly.raise(H_SPU_IRQ);
		return true;
	}
	if (raised)
		holly.cancel(H_SPU_IRQ);
	return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Timers, the sample step, DMA

void Aica::timer_write(int i)
{
	u32 m = 1u << ((regs[TIMER_A + 4 * i + 1]) & 7);
	if (m != timers[i].m_step)
	{
		timers[i].m_step = m;
		timers[i].c_step = (int32_t)m;
	}
}

void Aica::time_step()
{
	for (int i = 0; i < 3; i++)
	{
		Timer &t = timers[i];
		if (--t.c_step == 0)
		{
			t.c_step = (int32_t)t.m_step;
			if (++regs[TIMER_A + 4 * i] == 0)
			{
				word(SCIPD) |= I_TIMER_A << i;
				word(MCIPD) |= I_TIMER_A << i;
			}
		}
	}
	word(SCIPD) |= I_SAMPLE_DONE;
	word(MCIPD) |= I_SAMPLE_DONE;
	sound.sample(out_l, out_r);
	samples++;
	if (audio)
	{
		if (out_gain == 256 && ((music_gain == 256 && effects_gain == 256) || !sound.music_base))
		{
			audio->push_back(out_l);
			audio->push_back(out_r);
		}
		else   // effects (output less music) and music, each at its own gain; lowered (out_gain), from the mix before the clamp
		{
			const bool parts = sound.music_base && !(music_gain == 256 && effects_gain == 256);
			auto mix = [&](int32_t out, int32_t wide, int32_t mus) {
				const int64_t from = out_gain == 256 ? out : wide;
				const int64_t v = parts ? ((from - mus) * effects_gain + (int64_t)mus * music_gain) >> 8 : from;
				return (int16_t)std::clamp<int64_t>((v * out_gain) >> 8, -32768, 32767);
			};
			audio->push_back(mix(out_l, sound.wide_left, sound.music_left));
			audio->push_back(mix(out_r, sound.wide_right, sound.music_right));
		}
	}
	update_arm_interrupts();
	update_sh4_interrupts();
}

int Aica::tick()
{
	arm.run(ARM_TICKS);
	time_step();
	return SAMPLE_CYCLES;
}

// The internal DMA between sound RAM and the register file (or clearing either)
void Aica::internal_dma()
{
	if (!(regs[DLG] & 1))
		return;
	u32 dlg = (word(DLG) >> 2) & 0x1FFF;
	bool ddir = (word(DLG) >> 15) & 1, dgate = (word(DRGA) >> 15) & 1;
	u32 ram_addr = ((((word(DMEA_HI) >> 9) & 0x7F) << 16) | (((word(DMEA_LO) >> 2) & 0x3FFF) << 2)) & ARAM_MASK;
	u32 reg_addr = ((word(DRGA) >> 2) & 0x1FFF) << 2;
	u32 len = std::min(dlg, ARAM_SIZE - ram_addr);   // Reference: a word count against a byte count
	if (dgate)
	{
		if (ddir)
		{
			const u32 n = std::min<u32>(len * 4, ARAM_SIZE - ram_addr);
			memset(&(*aram)[ram_addr], 0, n);
			if (ram_gen && n)
				for (u32 p = ram_addr >> 12; p <= (ram_addr + n - 1) >> 12; p++) ram_gen[p] = *ram_gen_now;
		}
		else
			for (u32 i = 0; i < dlg; i++, reg_addr += 4)
				sh4_write<u32>(reg_addr, 0);
	}
	else
	{
		for (u32 i = 0; i < len && ram_addr + 4 <= ARAM_SIZE; i++, ram_addr += 4, reg_addr += 4)
		{
			if (ddir)
			{
				u32 v = sh4_read<u32>(reg_addr);
				memcpy(&(*aram)[ram_addr], &v, 4);
				if (ram_gen) ram_gen[ram_addr >> 12] = *ram_gen_now;
			}
			else
			{
				u32 v;
				memcpy(&v, &(*aram)[ram_addr], 4);
				sh4_write<u32>(reg_addr, v);
			}
		}
	}
	regs[DLG] &= ~1;
	word(MCIPD) |= I_DMA_END;
	update_sh4_interrupts();
	word(SCIPD) |= I_DMA_END;
	update_arm_interrupts();
}

} // namespace naomi2
