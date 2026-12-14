// The AICA, the sound chip, from the control side: its register file (0x00700000 from the SH-4, 0x00800000 from
// the ARM), the ARM7's reset line and bus, the three timers, the two interrupt controllers (one to the ARM's FIQ
// through the "68K-style" level encoder, one to Holly's SPU interrupt), its internal DMA and the real-time clock.
// The channels, mixer and DSP are AicaSound (aica_sound.h).
//
// Timing as in the reference: every 4,535 SH-4 cycles (one 44.1 kHz sample) the ARM runs 512 ticks, then the
// timers step, the sample-done bits are set, one sample is made, and both interrupt controllers are re-evaluated.
#pragma once
#include "../arm7/arm7.h"
#include "aica_sound.h"
#include "holly.h"
#include "sched.h"

#include <vector>

namespace naomi2 {

class Aica : public arm7::Bus
{
public:
	Aica(Holly &holly, Scheduler &sched) : holly(holly), sched(sched) {}
	void init();
	void reset();

	arm7::Cpu arm;
	AicaSound sound;
	std::vector<u8> *aram = nullptr;   // 8 MB sound RAM (the board's; its pages written marked as arm7::Bus::ram_gen)
	u8 regs[0x8000] = {};
	u32 rtc = 0;                       // seconds since 1950
	// The clock at power-on (reset), seconds since 1950: the reference's fixed 1970-01-01 00:00 unless set. The player
	// sets this computer's local time (as VF1-VF3 Recomp's board reads it), and online the host's; the one-player game
	// takes its opponents and stages by the day of the month. Not part of the state: what the next reset starts from.
	static const u32 RTC_FIXED = (20 * 365 + 5) * 24 * 60 * 60;
	u32 rtc_start = RTC_FIXED;
	static u32 local_now();            // this computer's local date and time, seconds since 1950

	// The SH-4's side (0x00700000-0x00707FFF and the clock at 0x00710000)
	template <class T> T sh4_read(u32 addr);
	template <class T> void sh4_write(u32 addr, T v);
	u32 rtc_read(u32 addr);
	void rtc_write(u32 addr, u32 v);

	int tick();                        // one sample; returns the cycles to the next

	u64 samples = 0;
	int16_t out_l = 0, out_r = 0;      // the last sample made
	std::vector<int16_t> *audio = nullptr;   // if set, every sample is appended (left, right)
	// Sound > Music and Effects: what's appended to audio is the effects (the output less the music) at effects_gain
	// plus the music at music_gain (256 is as made). Only the samples handed out change: out_l/out_r, and so the
	// state, stay as made. The music's own part needs sound.music_base (vf4_music_base).
	int music_gain = 256, effects_gain = 256;
	// The player's output level (256 as the chip makes it, clamped at 16 bits there): under 256 the sound is made
	// from the mix before that clamp, so what was cut off at full level has room (sound.wide_left/right)
	int out_gain = 256;
	template <class IO> void state_io(IO &io)   // save states (state_io.h); sound RAM is the board's
	{
		arm.state_io(io);
		sound.state_io(io);
		io.pod(regs); io.pod(rtc); io.pod(samples); io.pod(out_l); io.pod(out_r);
		io.pod(vreg); io.pod(armrst); io.pod(rtc_en);
		for (Timer &t : timers) { io.pod(t.c_step); io.pod(t.m_step); }
		io.pod(interrupt); io.pod(level); io.pod(latched_level); io.pod(reg_m);
	}

	// arm7::Bus
	u32 fetch32(u32 addr) override;
	u8 read8(u32 addr) override;
	u16 read16(u32 addr) override;
	u32 read32(u32 addr) override;
	void write8(u32 addr, u8 v) override;
	void write16(u32 addr, u16 v) override;
	void write32(u32 addr, u32 v) override;

private:
	Holly &holly;
	[[maybe_unused]] Scheduler &sched;   // for the G2 AICA DMA, next
	u32 vreg = 0, armrst = 0, rtc_en = 0;
	struct Timer { int32_t c_step = 1; u32 m_step = 1; } timers[3];
	bool interrupt = false;            // an enabled ARM-side interrupt is pending
	u32 level = 0, latched_level = 0, reg_m = 0;

	u32 &word(u32 addr) { return *(u32 *)&regs[addr]; }
	template <class T> T reg_read(u32 addr);           // the reference's readRegInternal
	template <class T> void reg_write(u32 addr, T v);  // writeRegInternal
	template <class T> void control_write(u32 addr, T v);
	template <class T> T arm_reg_read(u32 addr);
	template <class T> void arm_reg_write(u32 addr, T v);
	template <class T> T ram_read(u32 addr);
	template <class T> void ram_write(u32 addr, T v);
	void arm_enable(bool on);
	void timer_write(int i);
	void time_step();
	void update_arm_interrupts();
	bool update_sh4_interrupts();
	void update_fiq();
	void internal_dma();
};

} // namespace naomi2
