// The AICA's sound generator and effects DSP (see aica_sound.h).
//
// Each channel reads its samples from sound RAM (or a noise generator), steps through them at a rate set by
// OCT/FNS and bent by the pitch LFO, interpolates between two neighbouring samples, runs a resonant low-pass
// filter driven by the filter envelope, and is attenuated by TL, the amplitude envelope and the amplitude LFO
// before it is sent to the left/right mix and to one of the DSP's 16 inputs (MIXS). The DSP then runs its
// 128-step program once per sample and its 16 outputs (EFREG) are mixed back in.
//
// The arithmetic is the reference's (Flycast) to the bit; where that differs from the real chip the spot is marked
// "Reference:".
#include "aica_sound.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#ifndef SLJIT_CONFIG_AUTO
#define SLJIT_CONFIG_AUTO 1
#endif
#include "../../third_party/sljit/sljitLir.h"
#ifdef AICA_SOUND_COVERAGE
#include <cstdio>
#include <cstdlib>
#endif

#ifdef AICA_SOUND_COVERAGE
// tools/sndcheck counts how often each path below is taken
#define AICA_COV_POINTS \
	X(key_on) X(key_off) X(pcm16) X(pcm8) X(adpcm) X(adpcm_stream) X(noise) X(adpcm_loop_save) \
	X(adpcm_loop_restore) X(adpcm_next_restore) X(loop_wrap) X(loop_end_stop) X(loop_lsa_above_lea) \
	X(loop_link_decay) X(aeg_attack_done) X(aeg_attack_link_hold) X(aeg_decay2) X(aeg_decay2_end) \
	X(aeg_release_end) X(feg_up) X(feg_down) X(feg_next) X(lpf) X(lpf_exp0) X(lpf_clamp) X(voff) \
	X(alfo_random) X(lfo_reset) X(lfo_tick) X(dsp_run) X(dsp_stopped) X(dsp_empty_step) X(dsp_mrd) X(dsp_mwt) \
	X(dsp_table) X(dsp_iwt) X(dsp_ewt) X(dsp_adrl) X(dsp_frcl) X(dsp_shift3) X(dsp_clamp) X(dsp_yrl) \
	X(dsp_in_mixs) X(dsp_in_exts) X(mono) X(dac18) X(clip) X(mon_eg_max) X(mon_ca_clamp) X(mon_lp_clear) \
	X(dsp_reg_byte_hi) X(unpack_denormal)
#define X(n) COV_##n,
enum { AICA_COV_POINTS COV_COUNT };
#undef X
#define X(n) #n,
static const char *const cov_names[] = { AICA_COV_POINTS };
#undef X
static uint64_t cov_hits[COV_COUNT];
#define COV(n) (cov_hits[COV_##n]++)
#else
#define COV(n) ((void)0)
#endif

namespace naomi2 {

namespace {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;

enum { PCM16, PCM8, ADPCM, ADPCM_STREAM, NOISE };
enum { ATTACK, DECAY1, DECAY2, RELEASE };
enum { SAW, SQUARE, TRIANGLE, RANDOM };

// Envelope times in milliseconds for rates 0-63 (attack, and decay/sustain/release); -1 never moves.
const double attack_ms[64] = {
	-1, -1, 8100.0, 6900.0, 6000.0, 4800.0, 4000.0, 3400.0, 3000.0, 2400.0, 2000.0, 1700.0, 1500.0,
	1200.0, 1000.0, 860.0, 760.0, 600.0, 500.0, 430.0, 380.0, 300.0, 250.0, 220.0, 190.0, 150.0, 130.0, 110.0, 95.0,
	76.0, 63.0, 55.0, 47.0, 38.0, 31.0, 27.0, 24.0, 19.0, 15.0, 13.0, 12.0, 9.4, 7.9, 6.8, 6.0, 4.7, 3.8, 3.4, 3.0, 2.4,
	2.0, 1.8, 1.6, 1.3, 1.1, 0.93, 0.85, 0.65, 0.53, 0.44, 0.40, 0.35, 0.0, 0.0,
};
const double decay_ms[64] = {
	-1, -1, 118200.0, 101300.0, 88600.0, 70900.0, 59100.0, 50700.0, 44300.0, 35500.0, 29600.0, 25300.0, 22200.0,
	17700.0, 14800.0, 12700.0, 11100.0, 8900.0, 7400.0, 6300.0, 5500.0, 4400.0, 3700.0, 3200.0, 2800.0, 2200.0, 1800.0,
	1600.0, 1400.0, 1100.0, 920.0, 790.0, 690.0, 550.0, 460.0, 390.0, 340.0, 270.0, 230.0, 200.0, 170.0, 140.0, 110.0,
	98.0, 85.0, 68.0, 57.0, 49.0, 43.0, 34.0, 28.0, 25.0, 22.0, 18.0, 14.0, 12.0, 11.0, 8.5, 7.1, 6.1, 5.4, 4.3, 3.6, 3.1,
};
// Pitch LFO depth in cents for PLFOS 0-7
const float plfo_cents[8] = {0.f, 3.61f, 7.22f, 14.44f, 28.88f, 57.75f, 115.5f, 231.f};
// Send levels (DISDL, IMXL, pan) as attenuation in 3/8 dB steps; 0 is off
const u32 send_att[16] = {255, 14 << 3, 13 << 3, 12 << 3, 11 << 3, 10 << 3, 9 << 3, 8 << 3,
                          7 << 3, 6 << 3, 5 << 3, 4 << 3, 3 << 3, 2 << 3, 1 << 3, 0};
// Yamaha ADPCM: step size multipliers (x.8) and magnitudes (x.3) for the 3 magnitude bits
const s32 adpcm_step[8] = {0x0e6, 0x0e6, 0x0e6, 0x0e6, 0x133, 0x199, 0x200, 0x266};
const s32 adpcm_mag[8] = {1, 3, 5, 7, 9, 11, 13, 15};
// Filter resonance for Q 0-31
const s32 filter_q[32] = {
	2048, 1536, 1024, 512, 0, -256, -512, -768, -1024, -1280, -1536, -1792, -2048, -2176, -2304, -2432,
	-2560, -2688, -2816, -2944, -3072, -3136, -3200, -3264, -3328, -3392, -3456, -3520, -3584, -3648, -3712, -3776,
};
// The noise generator and the random LFO wave are this linear congruential generator
constexpr u32 LCG_MUL = 0x41c64e6d, LCG_ADD = 0x3039;

s32 volume_lut[16];        // 4-bit volumes (MVOL, EFSDL, pan) as 1.15 factors, 3 dB a step
s32 att_lut[256 + 768];    // attenuation 0-255 as 1.15 factors, 3/8 dB a step; 256 and up are silent
u32 attack_steps[64];      // per rate: attack divisor (x.16)
u32 decay_steps[64];       // per rate: envelope steps per sample (10.16)
int plfo_lut[8][256];      // per PLFOS and LFO value: the pitch factor (x.10)

// Steps per sample for an envelope that crosses its whole range (1024 levels of 2^16) in t ms
u32 eg_steps(float t)
{
	const double all = 1024 * (1 << 16) - 1;
	if (t < 0)
		return 0;
	if (t == 0)
		return (u32)all;
	double samples = 44.1 * t;
	double steps = all / samples;
	return (u32)lround(steps);
}

// The attack is exponential: each sample takes away level/divisor + 1. The divisor makes 0x280 fall to 1 in
// t ms.
u32 eg_attack_steps(float t)
{
	if (t < 0)
		return 0;
	if (t == 0)
		return 1 << 16;
	double samples = 44.1 * t;
	double divisor = (1.0 / (1.0 - 1.0 / pow(0x280, 1.0 / samples))) * (1 << 16);
	return (u32)lround(divisor);
}

// The DSP keeps sound RAM words as 4-bit exponent, sign and 11-bit mantissa ("float" format)
u16 to_float(s32 v)
{
	u32 sign = ((u32)v >> 23) & 1;
	// The exponent is the number of leading bits equal to the sign (after it), at most 12
	u32 t = ((u32)v ^ ((u32)v << 1)) & 0xFFFFFF;
	u32 e = t ? std::min(12u, (u32)__builtin_clz(t) - 8) : 12;
	u32 m = (u32)v << (e < 12 ? e : 11);
	return (u16)(((m >> 11) & 0x7FF) | sign << 15 | e << 11);
}

s32 from_float(u16 v)
{
	u32 sign = (v >> 15) & 1;
	u32 e = (v >> 11) & 0xF;
	u32 r = (u32)(v & 0x7FF) << 11 | sign << 22;
	if (e > 11)
	{
		e = 11;            // denormals
		COV(unpack_denormal);
	}
	else
		r ^= 1 << 22;      // the hidden bit
	r |= sign << 23;
	return ((s32)(r << 8) >> 8) >> e;
}

// One 4-bit ADPCM code: the new sample from the previous one, and the step size for the next
s32 adpcm_decode(u32 code, s32 prev, s32 &q)
{
	s32 sign = (code & 8) ? -1 : 1;
	u32 d = code & 7;
	s32 v = (q * adpcm_mag[d]) >> 3;
	if (v > 0x7FFF)
		v = 0x7FFF;
	v = sign * v + prev;
	q = (q * adpcm_step[d]) >> 8;
	q = std::clamp(q, 127, 24576);
	return std::clamp(v, -32768, 32767);
}

// Volume and pan for the DSP outputs (and the external inputs): the panned side is attenuated further
void volume_pan(s32 v, u32 vol, u32 pan, s32 &l, s32 &r)
{
	s32 a = (v * volume_lut[vol]) >> 15;
	s32 b = (a * volume_lut[0xF - (pan & 0xF)]) >> 15;
	if (pan & 0x10)
	{
		l += a;
		r += b;
	}
	else
	{
		l += b;
		r += a;
	}
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Set-up

// The compiled DSP programs: each with what it was compiled from (the decoded program and the ring buffer), so a
// program seen again (a state loaded) finds its code
struct AicaSound::DspJit
{
	struct Entry
	{
		std::vector<DspStep> prog;
		u32 len, trailing, loads, rbp, rbl;
		void *code;
		u64 used;
	};
	std::vector<Entry> cache;
	void (*run)(s32 *temp, u32 ct) = nullptr;   // the current program's code, or null: interpreted
	bool lookup = true;                         // (run null) look in the cache first
	u32 passes = 0;                             // passes run interpreted since the program last changed
	bool failed = false;                        // its compiling failed (no executable memory): not tried again till it changes
	u64 clock = 0;
	~DspJit()
	{
		for (Entry &e : cache)
			sljit_free_code(e.code, nullptr);
	}
	Entry *find(const Dsp &d)
	{
		for (Entry &e : cache)
			if (e.len == d.prog_len && e.trailing == d.trailing_empty && e.loads == d.loads && e.rbp == d.rbp &&
			    e.rbl == d.rbl && memcmp(e.prog.data(), d.prog, d.prog_len * sizeof(DspStep)) == 0)
				return &e;
		return nullptr;
	}
};

AicaSound::AicaSound() : jit(new DspJit) {}
AicaSound::~AicaSound() = default;

void AicaSound::init()
{
	if (getenv("VF4_DSP_NOJIT"))
		dsp_jit_after = -1;
	// The tables as numbers (aica_tables.inc), the same on every platform: made from the formulas below on one, so a
	// maths library rounding a value across an integer (Windows' UCRT, say) can't make one player's sound chip differ
	// from another's online (an independent performance audit's question, 18 Dec)
	// (once for the program: the game's board, Customize's preview and its swatches' each init on their own threads, and each
	// wrote these shared tables again, the same bytes but at the same time: the code review's, 19 Dec)
	static std::once_flag tables_once;
	std::call_once(tables_once, [] {
	#include "aica_tables.inc"
	memcpy(volume_lut, VOLUME_LUT, sizeof VOLUME_LUT);
	memcpy(att_lut, ATT_LUT, sizeof ATT_LUT);
	memcpy(attack_steps, ATTACK_STEPS, sizeof ATTACK_STEPS);
	memcpy(decay_steps, DECAY_STEPS, sizeof DECAY_STEPS);
	for (int s = 0; s < 8; s++) memcpy(plfo_lut[s], PLFO_LUT + s * 256, sizeof plfo_lut[s]);
	// (VF4_TABLE_CHECK=1: the formulas, the reference's way, in double (float for the pitch LFO), run here and compared)
	if (getenv("VF4_TABLE_CHECK"))
	{
		int differ = 0;
		for (int i = 1; i < 16; i++) differ += volume_lut[i] != (s32)((1 << 15) / pow(2.0, (15 - i) / 2.0));
		for (int i = 0; i < 256; i++) differ += att_lut[i] != (s32)((1 << 15) / pow(2.0, i / 16.0));
		for (int i = 0; i < 64; i++)
			differ += (attack_steps[i] != eg_attack_steps((float)attack_ms[i])) + (decay_steps[i] != eg_steps((float)decay_ms[i]));
		for (int s = 0; s < 8; s++)
			for (int i = -128; i < 128; i++)
				differ += plfo_lut[s][i + 128] != (int)(1024.f * powf(2.f, plfo_cents[s] * i / 128.f / 1200.f));
		fprintf(stderr, "table check: the sound chip's tables by formula here: %d of 2447 values differ from the kept ones\n", differ);
	}
	});
}

uint64_t AicaSound::table_hash() const
{
	u64 h = 1469598103934665603ull;
	auto add = [&](u32 v) { h = (h ^ v) * 1099511628211ull; };
	for (s32 v : volume_lut) add((u32)v);
	for (int i = 0; i < 256; i++) add((u32)att_lut[i]);
	for (u32 v : attack_steps) add(v);
	for (u32 v : decay_steps) add(v);
	for (auto &row : plfo_lut)
		for (int v : row) add((u32)v);
	return h;
}

void AicaSound::reset()
{
	ram = aram->data();
	ram_mask = (u32)aram->size() - 1;
	for (Channel &c : ch)
		c = Channel{};
	enabled_mask = 0;
	dsp = Dsp{};
	dsp.rbl = 0x8000 - 1;
	dsp.mdec_ct = 1;
	dsp.dirty = true;
	dsp_program_changed();
	// Every channel takes in its (cleared) registers, then is stopped
	for (int n = 0; n < 64; n++)
	{
		for (u32 r = 0; r < 0x80; r += 2)
			channel_write(n, r, 2);
		disable(n);
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Register file helpers

uint32_t AicaSound::reg32(uint32_t addr) const
{
	u32 v;
	memcpy(&v, &regs[addr], 4);
	return v;
}

void AicaSound::set_reg32(uint32_t addr, uint32_t v)
{
	memcpy(&regs[addr], &v, 4);
}

uint16_t AicaSound::ram16(uint32_t addr) const
{
	addr &= ram_mask & ~1u;
	return (u16)(ram[addr] | ram[addr + 1] << 8);
}

// ---------------------------------------------------------------------------------------------------------------
// Channel registers: what each write takes in

// An envelope rate scaled by key (KRS with the octave and FNS's top bit), 0-63
uint32_t AicaSound::eg_rate(int n, uint32_t rate) const
{
	u32 krs = (creg(n, 0x14) >> 10) & 0xF;
	u32 r = rate * 2;
	if (krs < 0xF)
	{
		u32 fns = creg(n, 0x18) & 0x3FF;
		int oct = (int)((creg(n, 0x18) >> 11) & 0xF);
		r += (fns >> 9) & 1;
		r += std::max(0, ((int)krs + (oct ^ 8) - 8) * 2);
	}
	return std::min(r, 0x3Fu);
}

void AicaSound::latch_format(int n)
{
	Channel &c = ch[n];
	u32 w = creg(n, 0);
	c.format = (w & 0x400) ? NOISE : (w >> 7) & 3;
	c.loop_on = (w >> 9) & 1;
	c.loop_link = (creg(n, 0x14) >> 14) & 1;
}

void AicaSound::latch_sa(int n)
{
	u32 w = creg(n, 0);
	u32 sa = (w & 0x7F) << 16 | creg(n, 4);
	if (((w >> 7) & 3) == PCM16)
		sa &= ~1u;
	ch[n].sa = sa;
}

void AicaSound::latch_loop(int n)
{
	Channel &c = ch[n];
	c.lsa = creg(n, 8);
	c.lea = creg(n, 0xC);
	c.lea4 = (c.lea + 3) & ~3u;   // ADPCM streams end on a 4-sample boundary
}

void AicaSound::latch_aeg(int n)
{
	Channel &c = ch[n];
	u32 w = creg(n, 0x10);
	c.aeg_attack = attack_steps[eg_rate(n, w & 0x1F)];
	c.aeg_decay1 = decay_steps[eg_rate(n, (w >> 6) & 0x1F)];
	c.aeg_decay2 = decay_steps[eg_rate(n, (w >> 11) & 0x1F)];
	u32 w2 = creg(n, 0x14);
	c.aeg_level2 = ((w2 >> 5) & 0x1F) << 5;
	c.aeg_release = decay_steps[eg_rate(n, w2 & 0x1F)];
}

void AicaSound::latch_pitch(int n)
{
	u32 w = creg(n, 0x18);
	u32 oct = (w >> 11) & 0xF;
	u32 p = 1024 | (w & 0x3FF);
	if (oct & 8)
		p >>= 16 - oct;      // octaves -8 to -1
	else
		p <<= oct;
	ch[n].pitch = p;
}

// The LFO's two outputs for its current position
void AicaSound::lfo_wave(Channel &c)
{
	auto wave = [&](u32 type) -> u32 {
		switch (type)
		{
		case SAW: return c.lfo_pos;
		case SQUARE: return (c.lfo_pos & 0x80) ? 0xFF : 0;
		case TRIANGLE: return ((c.lfo_pos & 0x7F) ^ ((c.lfo_pos & 0x80) ? 0x7F : 0)) << 1;
		default: return (c.lfo_pos * LCG_MUL + LCG_ADD) & 0xFF;
		}
	};
	c.alfo = (u8)(wave(c.alfo_wave) >> c.alfo_shift);
	c.plfo_step = (u32)plfo_lut[c.plfo_depth][(u8)wave(c.plfo_wave)];
}

void AicaSound::latch_lfo(int n)
{
	Channel &c = ch[n];
	u32 w = creg(n, 0x1C);
	c.alfo_wave = (w >> 3) & 3;
	c.plfo_wave = (w >> 8) & 3;
	if (c.alfo_wave == RANDOM && c.plfo_wave == RANDOM)
	{
		// Reference: with both waves random the frequency is ignored and the LFO moves every sample
		c.lfo_reload = c.lfo_count = 1;
	}
	else
	{
		// LFOF: 4 steps per octave, the period of one LFO position in samples
		int f = (w >> 10) & 0x1F;
		int g = 128 >> (f >> 2);
		int period = ((g - 1) << 2) + g * (((~f) & 3) + 1);
		c.lfo_reload = c.lfo_count = (u32)period;
	}
	c.alfo_shift = (u8)(8 - (w & 7));
	c.plfo_depth = (w >> 5) & 7;
	if (w & 0x8000)
	{
		COV(lfo_reset);
		c.lfo_pos = 0;           // LFORE: restart the wave
		c.lfo_count = c.lfo_reload;
	}
	lfo_wave(c);
}

void AicaSound::latch_atts(int n)
{
	Channel &c = ch[n];
	u32 w28 = creg(n, 0x28), w24 = creg(n, 0x24), w20 = creg(n, 0x20);
	u32 tl = (w28 & 0x40) ? 0 : w28 >> 8;           // VOFF bypasses TL
	u32 full = tl + send_att[(w24 >> 8) & 0xF];
	u32 panned = full + send_att[(~w24) & 0xF];
	if (w24 & 0x10)
	{
		c.att_left = full;
		c.att_right = panned;
	}
	else
	{
		c.att_left = panned;
		c.att_right = full;
	}
	c.att_dsp = tl + send_att[(w20 >> 4) & 0xF];
}

void AicaSound::latch_feg(int n)
{
	Channel &c = ch[n];
	u32 w28 = creg(n, 0x28);
	u32 q = w28 & 0x1F;
	bool any_low = false;
	for (u32 r = 0x2C; r <= 0x3C; r += 4)
		any_low |= (creg(n, r) & 0x1FFF) < 0x1FF8;
	// The filter is off when LPOFF is set, or when it is wide open all the way with Q 4 (no resonance)
	c.feg_on = !(w28 & 0x20) && (any_low || q != 4);
	if (!c.feg_on)
		return;              // the rates and Q keep their old values
	c.lpf_q = filter_q[q];
	u32 w40 = creg(n, 0x40), w44 = creg(n, 0x44);
	// Reference: the filter envelope uses the amplitude envelope's decay table for every phase
	c.feg_rate[ATTACK] = decay_steps[eg_rate(n, (w40 >> 8) & 0x1F)];
	c.feg_rate[DECAY1] = decay_steps[eg_rate(n, w40 & 0x1F)];
	c.feg_rate[DECAY2] = decay_steps[eg_rate(n, (w44 >> 8) & 0x1F)];
	c.feg_rate[RELEASE] = decay_steps[eg_rate(n, w44 & 0x1F)];
}

void AicaSound::channel_write(uint32_t n, uint32_t reg, int size)
{
	switch (reg)
	{
	case 0x00:
	case 0x01:
		latch_format(n);
		// Reference: a byte write to 0x01 can change PCMS without SA being re-aligned
		if (reg == 0 || size == 2)
			latch_sa(n);
		// KYONEX (bit 15) keys every channel on or off at once, from its KYONB. It is never stored.
		// Reference: only a 16-bit write or a byte write to 0x01 takes effect (not a 32-bit one)
		if ((reg == 1 || size == 2) && (creg(n, 0) & 0x8000))
		{
			regs[n * 0x80 + 1] &= 0x7F;
			for (int i = 0; i < 64; i++)
			{
				if (creg(i, 0) & 0x4000)
					key_on(i);
				else
					key_off(i);
			}
		}
		break;
	case 0x04:
	case 0x05:
		latch_sa(n);
		break;
	case 0x08:
	case 0x09:
	case 0x0C:
	case 0x0D:
		latch_loop(n);
		break;
	case 0x10:
	case 0x11:
		latch_aeg(n);
		break;
	case 0x14:
	case 0x15:
		latch_format(n);
		latch_aeg(n);
		break;
	case 0x18:
	case 0x19:
		latch_pitch(n);
		latch_aeg(n);
		latch_feg(n);
		break;
	case 0x1C:
	case 0x1D:
		latch_lfo(n);
		break;
	case 0x20:
		ch[n].mix_slot = creg(n, 0x20) & 0xF;
		latch_atts(n);
		break;
	case 0x24:
	case 0x25:
		latch_atts(n);
		break;
	case 0x28:
	case 0x29:
		if (size == 2 || reg == 0x28)
			latch_feg(n);
		latch_atts(n);
		break;
	case 0x2C: case 0x2D: case 0x30: case 0x31: case 0x34: case 0x35: case 0x38: case 0x39: case 0x3C: case 0x3D:
	case 0x40: case 0x41: case 0x44: case 0x45:
		latch_feg(n);
		break;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Keying and envelopes

void AicaSound::set_aeg_state(int n, int s)
{
	ch[n].aeg_state = (u8)s;
	if (s == RELEASE)
		regs[n * 0x80 + 1] &= ~0x40;   // releasing clears KYONB
}

void AicaSound::set_feg_state(int n, int s)
{
	Channel &c = ch[n];
	c.feg_state = (u8)s;
	if (s == ATTACK)
	{
		c.feg = (creg(n, 0x2C) & 0x1FFF) << 16;
		c.lpf_prev1 = c.lpf_prev2 = c.lpf_frac = 0;
	}
}

void AicaSound::disable(int n)
{
	Channel &c = ch[n];
	c.enabled = false;
	enabled_mask &= ~(1ull << n);
	set_aeg_state(n, RELEASE);
	c.aeg = 0x3FF << 16;
	c.ca = 0;
}

void AicaSound::key_on(int n)
{
	Channel &c = ch[n];
	if (c.aeg_state != RELEASE)
		return;                 // already sounding
	COV(key_on);
	c.enabled = true;
	enabled_mask |= 1ull << n;
	set_aeg_state(n, ATTACK);
	c.aeg = 0x280 << 16;        // Reference: the attack starts from level 0x280, not from silence
	set_feg_state(n, ATTACK);
	c.ca = 0;
	c.step = 0;
	c.looped = false;
	c.quant = 127;
	c.loop_quant = 0;
	c.loop_prev = 0;
	c.in_loop = false;
	c.s0 = 0;
	decode(n, 0, true);
}

void AicaSound::key_off(int n)
{
	if (ch[n].aeg_state == RELEASE)
		return;
	COV(key_off);
	set_aeg_state(n, RELEASE);
	set_feg_state(n, RELEASE);
}

void AicaSound::step_aeg(int n)
{
	Channel &c = ch[n];
	switch (c.aeg_state)
	{
	case ATTACK:
		if (c.aeg_attack != 0)
		{
			u64 d = (((u64)(s64)c.aeg << 16) / c.aeg_attack) + 1;
			c.aeg = (s32)((u32)c.aeg - (u32)d);
			if ((c.aeg >> 16) <= 0)
			{
				// With LPSLNK the attack holds at full level until the loop start is reached
				if (!(creg(n, 0x14) & 0x4000))
				{
					COV(aeg_attack_done);
					set_aeg_state(n, DECAY1);
				}
				else
					COV(aeg_attack_link_hold);
				c.aeg = 0;
			}
		}
		break;
	case DECAY1:
		c.aeg = (s32)((u32)c.aeg + c.aeg_decay1);
		if ((u32)(c.aeg >> 16) >= c.aeg_level2)
		{
			COV(aeg_decay2);
			set_aeg_state(n, DECAY2);
		}
		break;
	case DECAY2:
		c.aeg = (s32)((u32)c.aeg + c.aeg_decay2);
		if ((c.aeg >> 16) >= 0x3FF)
		{
			// Reference: decay 2 ends in the release state, silent but still enabled until it steps again
			COV(aeg_decay2_end);
			c.aeg = 0x3FF << 16;
			set_aeg_state(n, RELEASE);
		}
		break;
	case RELEASE:
		c.aeg = (s32)((u32)c.aeg + c.aeg_release);
		if ((c.aeg >> 16) >= 0x3FF)
		{
			COV(aeg_release_end);
			disable(n);
		}
		break;
	}
}

// The filter envelope moves its cutoff linearly towards the next FLV level, then goes on to the next phase
// (but not past decay 2; release only follows a key off).
void AicaSound::step_feg(int n)
{
	Channel &c = ch[n];
	if (!c.feg_on)
		return;
	u32 delta = c.feg_rate[c.feg_state];
	u32 target = (creg(n, 0x30 + 4 * c.feg_state) & 0x1FFF) << 16;
	if (c.feg < target)
	{
		COV(feg_up);
		c.feg += std::min(delta, target - c.feg);
	}
	else if (c.feg > target)
	{
		COV(feg_down);
		c.feg -= std::min(delta, c.feg - target);
	}
	else if (c.feg_state < DECAY2)
	{
		COV(feg_next);
		set_feg_state(n, c.feg_state + 1);
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Sample generation

// Decode the samples at ca and the one after it (wrapping to the loop start) into s0/s1. ADPCM has to decode
// every sample it passes, the other formats only the last one of a step.
void AicaSound::decode(int n, uint32_t ca, bool last)
{
	Channel &c = ch[n];
	int fmt = c.format;
	if (!last && fmt != ADPCM && fmt != ADPCM_STREAM)
		return;
	u32 next = ca + 1;
	u32 lea = fmt == ADPCM_STREAM ? c.lea4 : c.lea;
	if (next >= lea && lea > c.lsa)
		next = c.lsa;

	s32 a, b;
	switch (fmt)
	{
	case NOISE:
		COV(noise);
		c.noise = c.noise * LCG_MUL + LCG_ADD;
		a = (s32)c.noise >> 16;
		c.noise = c.noise * LCG_MUL + LCG_ADD;
		b = (s32)c.noise >> 16;
		break;
	case PCM16:
		COV(pcm16);
		a = (s16)ram16(c.sa + ca * 2);
		b = (s16)ram16(c.sa + next * 2);
		break;
	case PCM8:
		COV(pcm8);
		a = (s32)(int8_t)ram[(c.sa + ca) & ram_mask] << 8;
		b = (s32)(int8_t)ram[(c.sa + next) & ram_mask] << 8;
		break;
	default:
	{
		if (fmt == ADPCM) COV(adpcm); else COV(adpcm_stream);
		u32 code_a = (ram[(c.sa + (ca >> 1)) & ram_mask] >> ((ca & 1) * 4)) & 0xF;
		u32 code_b = (ram[(c.sa + (next >> 1)) & ram_mask] >> ((next & 1) * 4)) & 0xF;
		s32 q = c.quant;
		if (ca == c.lsa)
		{
			// The first pass through the loop start saves the decoder's state; plain ADPCM restores it on
			// every later pass, so the loop decodes the same each time
			if (!c.in_loop)
			{
				COV(adpcm_loop_save);
				c.in_loop = true;
				c.loop_quant = q;
				c.loop_prev = c.s0;
			}
			else if (fmt == ADPCM)
			{
				COV(adpcm_loop_restore);
				q = c.loop_quant;
				c.s0 = c.loop_prev;
			}
		}
		a = adpcm_decode(code_a, c.s0, q);
		c.quant = q;
		if (last)
		{
			s32 prev = a;
			if (fmt == ADPCM && next == c.lsa && c.in_loop)
			{
				COV(adpcm_next_restore);
				q = c.loop_quant;
				prev = c.loop_prev;
			}
			b = adpcm_decode(code_b, prev, q);
		}
		else
			b = 0;
		break;
	}
	}
	c.s0 = a;
	c.s1 = b;
}

// Move the playing position on by this sample's phase increment, handling the loop end
void AicaSound::advance(int n)
{
	Channel &c = ch[n];
	c.step += (c.pitch * c.plfo_step) >> 10;
	u32 count = c.step >> 10;
	c.step &= 0x3FF;
	u32 lea = c.format == ADPCM_STREAM ? c.lea4 : c.lea;
	while (count > 0)
	{
		count--;
		u32 ca = c.ca + 1;
		if (c.loop_link && c.aeg_state == ATTACK && ca >= c.lsa)
		{
			COV(loop_link_decay);
			set_aeg_state(n, DECAY1);   // LPSLNK: the attack ends at the loop start
		}
		if (ca >= lea)
		{
			if (c.lsa > lea)
			{
				// Reference: with LSA above LEA the channel plays on to LSA, then stops even when looping
				if (ca >= c.lsa)
				{
					COV(loop_lsa_above_lea);
					c.looped = true;
					ca = 0;
					disable(n);
				}
			}
			else
			{
				c.looped = true;
				if (!c.loop_on)
				{
					COV(loop_end_stop);
					ca = 0;
					disable(n);
				}
				else
				{
					COV(loop_wrap);
					ca = c.lsa;
				}
			}
		}
		c.ca = ca;
		// Reference: a channel that just stopped still decodes the rest of this step
		decode(n, ca, count == 0);
	}
}

// The resonant low-pass filter (a two-pole IIR with its rounding error fed back)
int32_t AicaSound::filter(Channel &c, int32_t s)
{
	if (!c.feg_on)
		return s;
	COV(lpf);
	constexpr u32 BITS = 30;
	u32 fv = c.feg >> 16;
	u32 e = fv >> 9;
	u32 m = (fv & 0x1FF) | 0x200;
	u64 a0 = ((u64)m << 30) >> ((15 - e) * 2);
	a0 *= (m - 1) / 8;
	a0 >>= 47 - BITS;
	s64 f = ((s64)m << e) << (BITS - 25);
	f += (s64)c.lpf_q * f / 4096;
	u64 b1 = (u64)(128ll * 1024 * (1 << (BITS - 16))) - ((u64)f + a0);
	u64 b2 = (u64)(64ll * 1024 * (1 << (BITS - 16))) - (u64)f;
	if (e == 0)
	{
		COV(lpf_exp0);
		c.lpf_frac = 0;
	}
	// All in 64-bit two's complement, as the reference mixes signed and unsigned here
	u64 mac = (0 - a0) * (u64)(s64)s + b1 * (u64)(s64)c.lpf_prev1 - b2 * (u64)(s64)c.lpf_prev2
	          - (u64)(s64)c.lpf_frac;
	s32 out = (s32)((s64)mac >> BITS);
	c.lpf_frac = (s32)(((u64)(s64)out << BITS) - mac);
	c.lpf_prev2 = c.lpf_prev1;
	s32 clamped = std::clamp(out, -512 * 1024, 512 * 1024 - 1);
	if (clamped != out)
		COV(lpf_clamp);
	c.lpf_prev1 = clamped;
	return clamped;
}

void AicaSound::channel_sample(int n, int32_t &l, int32_t &r, int32_t &d)
{
	Channel &c = ch[n];
	if (!c.enabled)
	{
		l = r = d = 0;
		return;
	}
	s32 fp = (s32)(c.step & 0x3FF);
	s32 s = ((c.s0 * (1024 - fp)) >> 10) + ((c.s1 * fp) >> 10);
	s = filter(c, s << 4);

	// The envelope and amplitude LFO add to the send attenuations; 255 and above is silence
	u32 ofs;
	if (creg(n, 0x28) & 0x40)
	{
		COV(voff);
		ofs = 0;                // VOFF
	}
	else
		ofs = std::min(c.alfo + (u32)(c.aeg >> 16 >> 2), 255u);
	u32 room = 255 - ofs;
	const s32 *lut = att_lut + ofs;
	l = (s32)(((s64)s * lut[std::min(c.att_left, room)]) >> 19);
	r = (s32)(((s64)s * lut[std::min(c.att_right, room)]) >> 19);
	d = (s32)(((s64)s * lut[std::min(c.att_dsp, room)]) >> 15);

	step_aeg(n);
	if (c.enabled)
	{
		step_feg(n);
		advance(n);
		// The LFO moves one position every lfo_reload samples
		if (--c.lfo_count == 0)
		{
			COV(lfo_tick);
			c.lfo_pos++;
			c.lfo_count = c.lfo_reload;
			lfo_wave(c);
		}
		else if (c.alfo_wave == RANDOM)
			COV(alfo_random);  // Reference recomputes the random wave here, from the same position: no change
	}
}

void AicaSound::sample(int16_t &left, int16_t &right)
{
	s32 mixl = 0, mixr = 0, musl = 0, musr = 0;
	memset(dsp.mixs, 0, sizeof dsp.mixs);
	// Only the enabled channels: the others add 0 everywhere. (A channel can only disable itself in here.)
	for (u64 m = enabled_mask; m; m &= m - 1)
	{
		int n = __builtin_ctzll(m);
		s32 l, r, d;
		channel_sample(n, l, r, d);
		dsp.mixs[ch[n].mix_slot] += d;
		mixl += l;
		mixr += r;
		if (music_base && ch[n].sa >= music_base)
		{
			musl += l;
			musr += r;
		}
	}

	// The external inputs (EXTS): the CD audio on a Dreamcast. Reference: on the NAOMI the CD-DA sector is always
	// silent, so EXTS reads 0 and adds nothing to the mix.
	set_reg32(0x45C0, 0);
	set_reg32(0x45C4, 0);

	// The DSP, and its 16 outputs with their own volume and pan (0x2000-0x203C)
	if (dsp.dirty)
		decode_dsp();
	if (!dsp.stopped)
		run_dsp();
	else
		COV(dsp_stopped);
	for (int i = 0; i < 16; i++)
	{
		u32 vp = reg16(0x2000 + i * 4);
		volume_pan((s16)reg16(0x4580 + i * 4), (vp >> 8) & 0xF, vp & 0x1F, mixl, mixr);
	}

	u32 common = reg16(0x2800);
	if (common & 0x8000)
	{
		COV(mono);
		mixl = mixr = (mixl + mixr) >> 1;
	}
	s32 mvol = volume_lut[common & 0xF];
	mixl = (s32)(((s64)mixl * mvol) >> 15);
	mixr = (s32)(((s64)mixr * mvol) >> 15);
	if (common & 0x100)
	{
		COV(dac18);
		mixl >>= 2;            // DAC18B
		mixr >>= 2;
	}
	if (music_base)   // (the music's part, the same way; nothing reads it back)
	{
		if (common & 0x8000) musl = musr = (musl + musr) >> 1;
		musl = (s32)(((s64)musl * mvol) >> 15);
		musr = (s32)(((s64)musr * mvol) >> 15);
		if (common & 0x100) { musl >>= 2; musr >>= 2; }
		music_left = musl;
		music_right = musr;
	}
	wide_left = mixl, wide_right = mixr;
	if (mixl != (s16)mixl || mixr != (s16)mixr)
		COV(clip);
	left = (int16_t)std::clamp(mixl, -32768, 32767);
	right = (int16_t)std::clamp(mixr, -32768, 32767);
}

// ---------------------------------------------------------------------------------------------------------------
// Monitor registers

void AicaSound::common_read(uint32_t addr, bool byte)
{
	switch (addr)
	{
	case 0x2808:
	case 0x2809:
		// Reference: nothing feeds the MIDI input on this board, so its FIFO is always empty: MIEMP and MOEMP
		// set, MIFUL, MIOVF and MOFUL clear, MIBUF unchanged
		regs[0x2809] = (u8)((regs[0x2809] & ~0x1F) | 0x09);
		break;
	case 0x2810:
	case 0x2811:
	{
		// EG, SGC and LP of the channel MSLC selects. Reference: AFSEL (filter envelope monitor) is ignored.
		const Channel &c = ch[regs[0x280D] & 0x3F];
		s32 eg = c.aeg >> 16;
		u32 v;
		if (eg > 0x3BF)
		{
			COV(mon_eg_max);
			v = 0x1FFF;      // Reference: near silence reads as the maximum
		}
		else
			v = (u32)eg & 0x1FFF;
		v |= (u32)c.aeg_state << 13 | (u32)(c.looped & 1) << 15;
		regs[0x2810] = (u8)v;
		regs[0x2811] = (u8)(v >> 8);
		// LP clears when read (a byte read of the low half leaves it)
		if (!byte || addr == 0x2811)
		{
			if (ch[regs[0x280D] & 0x3F].looped)
				COV(mon_lp_clear);
			ch[regs[0x280D] & 0x3F].looped = false;
		}
		break;
	}
	case 0x2814:
	case 0x2815:
	{
		const Channel &c = ch[regs[0x280D] & 0x3F];
		u32 ca = c.ca & 0xFFFF;
		// Reference: CA never reads closer than 3 to LEA (a game-compatibility hack)
		if (c.lea > c.lsa && c.lea > 3 && ca > c.lea - 3)
		{
			COV(mon_ca_clamp);
			ca = c.lea - 3;
		}
		regs[0x2814] = (u8)ca;
		regs[0x2815] = (u8)(ca >> 8);
		break;
	}
	}
}

// ---------------------------------------------------------------------------------------------------------------
// The DSP

void AicaSound::ring_buffer_changed()
{
	u32 w = reg16(0x2804);
	dsp.rbl = (8192u << ((w >> 13) & 3)) - 1;   // ring buffer length - 1, in words
	dsp.rbp = ((w & 0xFFF) * 2048) & ram_mask;    // base, in bytes
	dsp.dirty = true;
}

void AicaSound::dsp_program_write(uint32_t addr)
{
	if (addr >= 0x3000 && addr < 0x3C00)   // COEF, MADRS, MPRO (decode_dsp keeps them)
		dsp.dirty = true;
}

// TEMP (0x4000), MEMS (0x4400) and MIXS (0x4500) as pairs of 32-bit slots: the low bits (8 for TEMP and MEMS,
// 4 for MIXS) and then the next 16
uint32_t AicaSound::dsp_reg_read(uint32_t addr, int size)
{
	if (addr & 2)
		return 0;
	u32 v;
	if (addr < 0x4500)
	{
		v = (u32)(addr < 0x4400 ? dsp.temp[(addr - 0x4000) / 8] : dsp.mems[(addr - 0x4400) / 8]);
		v = (addr & 4) ? (v >> 8) & 0xFFFF : v & 0xFF;
	}
	else
	{
		v = (u32)dsp.mixs[(addr - 0x4500) / 8];
		v = (addr & 4) ? (v >> 4) & 0xFFFF : v & 0xF;
	}
	if (size == 1)
		v = (addr & 1) ? v >> 8 : v & 0xFF;
	return v;
}

void AicaSound::dsp_reg_write(uint32_t addr, uint32_t data, int size)
{
	if (addr & 2)
		return;
	// The 16-bit halves are sign-extended into the top of the register
	if (addr < 0x4500)
	{
		s32 &v = addr < 0x4400 ? dsp.temp[(addr - 0x4000) / 8] : dsp.mems[(addr - 0x4400) / 8];
		if (addr & 4)
		{
			if (size == 1)
			{
				if (addr & 1)
				{
					COV(dsp_reg_byte_hi);
					v = (s32)(((u32)v & 0x0000FFFF) | (u32)((s32)(data << 24) >> 8));
				}
				else
					v = (s32)(((u32)v & 0xFFFF00FF) | (data & 0xFF) << 8);
			}
			else
				v = (s32)(((u32)v & 0xFF) | (u32)((s32)(data << 16) >> 8));
		}
		else if (size != 1 || !(addr & 1))
			v = (s32)(((u32)v & ~0xFFu) | (data & 0xFF));
	}
	else
	{
		s32 &v = dsp.mixs[(addr - 0x4500) / 8];
		if (addr & 4)
		{
			if (size == 1)
			{
				if (addr & 1)
					v = (s32)(((u32)v & 0x00000FFF) | (u32)((s32)(data << 24) >> 12));
				else
					v = (s32)(((u32)v & 0xFFFFF00F) | (data & 0xFF) << 4);
			}
			else
				v = (s32)(((u32)v & 0xF) | (u32)((s32)(data << 16) >> 12));
		}
		else if (size != 1 || !(addr & 1))
			v = (s32)(((u32)v & ~0xFu) | (data & 0xF));
	}
}

// Decode the 128-step program (MPRO, 0x3400, 4 words a step, with COEF 0x3000 and MADRS 0x3200) into dsp.prog.
// The DSP is stopped when every MPRO word is 0.
//
// Beyond the fields, the decoding works out which results a step makes are used, as the program is the same
// every pass: the accumulator a step makes is only read by the next step (its shifter, or its B input), and an
// all-zero step overwrites it without reading it; the shifter's output only goes to TWT, FRCL, MWT, ADRL and
// EWT; the input only to X, YRL and ADRL. FRC and Y start every pass at 0, so until a step loads them they are
// known, as is COEF. (Under AICA_SOUND_COVERAGE, run_dsp also computes everything the plain way and checks.)
void AicaSound::decode_dsp()
{
	dsp_program_changed();
	dsp.dirty = false;
	dsp.prog_len = 0;
	dsp.trailing_empty = 0;
	u32 empty_run = 0;
	bool any = false, frc_loaded = false, y_loaded = false;
	for (u32 st = 0; st < 128; st++)
	{
		u32 i0 = reg32(0x3400 + st * 16), i1 = reg32(0x3404 + st * 16);
		u32 i2 = reg32(0x3408 + st * 16), i3 = reg32(0x340C + st * 16);
		if (i0 == 0 && i1 == 0 && i2 == 0 && i3 == 0)
		{
			empty_run++;
			continue;
		}
		any = true;
		if (empty_run)
		{
			DspStep &e = dsp.prog[dsp.prog_len++];
			e = DspStep{};
			e.st = (u8)(st - empty_run);
			e.empty = (u8)empty_run;
			if (!frc_loaded)
				e.flags = DSP_FRC_ZERO;
			empty_run = 0;
		}
		DspStep &p = dsp.prog[dsp.prog_len++];
		p = DspStep{};
		p.st = (u8)st;
		p.tra = (i0 >> 9) & 0x7F;
		p.twa = (i0 >> 1) & 0x7F;
		p.iwa = (i1 >> 1) & 0x1F;
		p.ysel = (i1 >> 13) & 3;
		p.shift = (i2 >> 4) & 3;
		p.shl = p.shift == 1 || p.shift == 2;
		p.saturate = p.shift < 2;
		p.ewa = (i2 >> 8) & 0xF;
		p.madrs = reg32(0x3200 + ((i3 >> 9) & 0x3F) * 4);
		u32 ira = (i1 >> 7) & 0x3F;
		if (ira <= 0x1F) { p.input = 0; p.input_index = (u8)ira; }
		else if (ira <= 0x2F) { p.input = 1; p.input_index = (u8)(ira - 0x20); }
		else if (ira <= 0x31) { p.input = 2; p.input_index = (u8)(ira - 0x30); }
		else p.input = 3;
		// Y: FRC, COEF (13 bits), Y's top 12 bits or its middle 12 (FRC and Y are 0 until loaded)
		switch (p.ysel)
		{
		case 0: p.ymode = frc_loaded ? 1 : 0; break;
		case 1: p.ymode = 0; p.y = (s32)(s16)reg16(0x3000 + st * 4) >> 3; break;
		default: p.ymode = y_loaded ? p.ysel : 0; break;
		}
		u32 f = 0;
		if (i0 & 0x100) f |= DSP_TWT;
		if (i1 & 0x40) f |= DSP_IWT;
		if (i1 & 0x8000) f |= DSP_XSEL;
		if (i2 & 2) f |= DSP_ZERO;
		if (i2 & 1) f |= DSP_BSEL;
		if (i2 & 4) f |= DSP_NEGB;
		if (i2 & 8) f |= DSP_YRL;
		if (i2 & 0x40) f |= DSP_FRCL;
		if ((st & 1) && (i2 & 0x6000)) f |= DSP_MEM;   // memory access, on odd steps only
		if (i2 & 0x2000) f |= DSP_MRD;
		if (i2 & 0x4000) f |= DSP_MWT;
		if (i2 & 0x8000) f |= DSP_TABLE;
		if (i3 & 0x100) f |= DSP_ADREB;
		if (i3 & 0x80) f |= DSP_NXADR;
		if (i2 & 0x80) f |= DSP_ADRL;
		if (i2 & 0x1000) f |= DSP_EWT;
		if ((f & (DSP_TWT | DSP_FRCL | DSP_EWT)) || ((f & DSP_MEM) && (f & DSP_MWT)) || ((f & DSP_ADRL) && p.shift == 3))
			f |= DSP_SHIFTED;
		if ((f & DSP_YRL) || ((f & DSP_ADRL) && p.shift != 3))
			f |= DSP_INPUTS;
		p.flags = f;
		frc_loaded |= (f & DSP_FRCL) != 0;      // (after this step's Y, which reads them first)
		y_loaded |= (f & DSP_YRL) != 0;
	}
	dsp.trailing_empty = empty_run;   // they only set the accumulator, which the pass then drops
	dsp.stopped = !any;
	dsp.loads = 0;
	for (u32 k = 0; k < dsp.prog_len; k++)
	{
		const u32 f = dsp.prog[k].flags;
		dsp.loads |= ((f & DSP_FRCL) ? 1 : 0) | ((f & DSP_YRL) ? 2 : 0) | ((f & DSP_ADRL) ? 4 : 0);
	}

	// Backwards: whose accumulator is read. The last step's is not (the pass ends).
	bool read = false;
	for (u32 k = dsp.prog_len; k-- > 0;)
	{
		DspStep &p = dsp.prog[k];
		if (read)
			p.flags |= DSP_ACC;
		if (p.empty)
			read = false;
		else
		{
			if ((p.flags & DSP_ACC) && (p.flags & DSP_XSEL))
				p.flags |= DSP_INPUTS;
			read = (p.flags & DSP_SHIFTED) ||
			       ((p.flags & DSP_ACC) && (p.flags & DSP_BSEL) && !(p.flags & DSP_ZERO));
		}
	}
}

// A memory write (MWT): the shifter's output in the DSP's float format
inline void AicaSound::dsp_write(uint32_t addr, int32_t shifted)
{
	u32 a = addr & ram_mask;
	u16 v = to_float(shifted);
	ram[a] = (u8)v;
	ram[a + 1] = (u8)(v >> 8);
	if (ram_gen) ram_gen[a >> 12] = *ram_gen_now;
#ifdef AICA_SOUND_RAM_WRITE_HOOK
	AICA_SOUND_RAM_WRITE_HOOK(a, v);
#endif
}

// One pass of the 128-step program (decoded by decode_dsp). Registers: EFREG 0x4580, EXTS 0x45C0.
void AicaSound::run_dsp()
{
	DspJit &j = *jit;
	if (j.run)
	{
		j.run(dsp.temp, dsp.mdec_ct);
		if (--dsp.mdec_ct == 0)
			dsp.mdec_ct = dsp.rbl + 1;
		return;
	}
	if (dsp_jit_after >= 0)
	{
		if (j.lookup)
		{
			j.lookup = false;
			if (DspJit::Entry *e = j.find(dsp))
			{
				e->used = ++j.clock;
				j.run = (void (*)(s32 *, u32))e->code;
				run_dsp();
				return;
			}
		}
		if (!j.failed && j.passes++ >= (u32)dsp_jit_after)
		{
			dsp_jit_tries++;
			if (void *code = dsp_jit_fail ? nullptr : dsp_compile())
			{
				j.run = (void (*)(s32 *, u32))code;
				run_dsp();
				return;
			}
			j.failed = true;
		}
	}
	// Specialised on whether the program loads FRC, Y and ADRS at all: if not, they stay 0 all pass
	switch (dsp.loads)
	{
	case 0: run_dsp_t<false, false, false>(); break;
	case 1: run_dsp_t<true, false, false>(); break;
	case 2: run_dsp_t<false, true, false>(); break;
	case 3: run_dsp_t<true, true, false>(); break;
	case 4: run_dsp_t<false, false, true>(); break;
	case 5: run_dsp_t<true, false, true>(); break;
	case 6: run_dsp_t<false, true, true>(); break;
	default: run_dsp_t<true, true, true>(); break;
	}
}

template <bool FRC, bool YREG, bool ADRS> void AicaSound::run_dsp_t()
{
	COV(dsp_run);
	s32 acc = 0, shifted = 0, inputs = 0;
	s32 memval[4] = {};
	s32 frc = 0, yreg = 0;
	u32 adrs = 0;
	const u32 ct = dsp.mdec_ct;
	s32 *const temp = dsp.temp;
	const DspStep *const prog = dsp.prog;
	const u32 len = dsp.prog_len;
#ifdef AICA_SOUND_COVERAGE
	s32 acc_all = 0;   // the accumulator as computed by every step, the plain way
	auto check = [](bool ok, const char *what, u32 st) {
		if (!ok)
		{
			fprintf(stderr, "run_dsp: %s differs at step %u\n", what, st);
			abort();
		}
	};
#endif

	for (u32 k = 0; k < len; k++)
	{
		const DspStep &p = prog[k];
		const u32 st = p.st, f = p.flags;
		if (p.empty)
		{
			// Reference: an all-zero step only updates the accumulator, from TEMP[MDEC_CT] and FRC (so a run of
			// them gives what one gives)
			if (f & DSP_ACC)
			{
				const s32 t = temp[ct & 0x7F];
				acc = (f & DSP_FRC_ZERO) ? t : (s32)((((s64)t * frc) >> 12) + t);
			}
#ifdef AICA_SOUND_COVERAGE
			cov_hits[COV_dsp_empty_step] += p.empty;
			{
				const s32 t = temp[ct & 0x7F];
				acc_all = (s32)((((s64)t * frc) >> 12) + t);
				check(!(f & DSP_ACC) || acc == acc_all, "an all-zero step's accumulator", st);
			}
#endif
			continue;
		}
		const u32 shift = p.shift;

		// Input: MEMS, MIXS (20 bits), or EXTS (16 bits), scaled to 24 bits
		auto input = [&]() -> s32 {
			if (p.input < 2)
			{
				const s32 *src = p.input ? dsp.mixs : dsp.mems;
				return (s32)((u32)src[p.input_index] << (p.input * 4));
			}
			if (p.input == 2)
				return (s32)(reg32(0x45C0 + p.input_index * 4) << 8);
			return 0;
		};
#ifdef AICA_SOUND_COVERAGE
		const s32 inputs_all = input();
		if (p.input == 1) COV(dsp_in_mixs);
		if (p.input == 2) COV(dsp_in_exts);
#endif
		if (f & DSP_INPUTS)
			inputs = input();

		if (f & DSP_IWT)
		{
			COV(dsp_iwt);
			dsp.mems[p.iwa] = memval[st & 3];          // what a memory read two steps ago fetched
		}

#ifdef AICA_SOUND_COVERAGE
		{
			// The plain way, before anything below changes TEMP, FRC or Y
			check(!(f & DSP_INPUTS) || inputs == inputs_all, "the input", st);
			s32 sh = (s32)((u32)acc_all << p.shl);
			s32 sat = std::clamp(sh, -0x800000, 0x7FFFFF);
			if (p.saturate && sat != sh)
				COV(dsp_clamp);
			const s32 tv = temp[(p.tra + ct) & 0x7F];
			s32 b = (f & DSP_ZERO) ? 0 : (f & DSP_BSEL) ? acc_all : tv;
			if (!(f & DSP_ZERO) && (f & DSP_NEGB)) b = -b;
			const s32 x = (f & DSP_XSEL) ? inputs_all : tv;
			const s32 y = p.ysel == 0 ? frc : p.ysel == 1 ? (s32)(s16)reg16(0x3000 + st * 4) >> 3
			            : p.ysel == 2 ? yreg >> 11 : (yreg >> 4) & 0xFFF;
			check(!(f & DSP_SHIFTED) || acc == acc_all, "the accumulator into the shifter", st);
			check(!(f & DSP_ACC) || !(f & DSP_BSEL) || (f & DSP_ZERO) || acc == acc_all, "the accumulator into B", st);
			acc_all = (s32)((((s64)x * y) >> 12) + b);
		}
#endif

		// The shifter sees the accumulator from the previous step (the adder's output is delayed by one)
		if (f & DSP_SHIFTED)
		{
			shifted = (s32)((u32)acc << p.shl);
			s32 sat = std::clamp(shifted, -0x800000, 0x7FFFFF);   // shifts 0 and 1 saturate
			shifted = p.saturate ? sat : shifted;
		}

		if (f & DSP_ACC)
		{
			const s32 tv = temp[(p.tra + ct) & 0x7F];
			s32 b;
			if (f & DSP_ZERO)
				b = 0;                                  // ZERO
			else
			{
				b = (f & DSP_BSEL) ? acc : tv;          // BSEL
				if (f & DSP_NEGB)
					b = -b;                             // NEGB
			}
			const s32 x = (f & DSP_XSEL) ? inputs : tv; // XSEL
			s32 y = p.y;                                // (ymode 0: all there is without FRC and Y loads)
			if constexpr (FRC || YREG)
			{
				const s32 yr = p.ymode == 2 ? yreg >> 11 : (yreg >> 4) & 0xFFF;
				const s32 y01 = p.ymode == 0 ? p.y : frc;
				y = p.ymode < 2 ? y01 : yr;
			}
			acc = (s32)((((s64)x * y) >> 12) + b);
#ifdef AICA_SOUND_COVERAGE
			check(acc == acc_all, "the accumulator", st);
#endif
		}
		if (f & DSP_YRL)
			COV(dsp_yrl);
		if constexpr (YREG)
			yreg = (f & DSP_YRL) ? inputs : yreg;       // YRL

		if (f & DSP_TWT)
			temp[(p.twa + ct) & 0x7F] = shifted;        // TWT
		if (f & DSP_FRCL)
		{
			COV(dsp_frcl);
			if (shift == 3) COV(dsp_shift3);
		}
		if constexpr (FRC)
		{
			s32 v = shift == 3 ? shifted & 0xFFF : shifted >> 11;
			frc = (f & DSP_FRCL) ? v : frc;             // FRCL
		}

		// Memory access, on odd steps only. Reference: NOFL (integer format) is ignored, and a write lands at once.
		if (f & DSP_MEM)
		{
			u32 addr = p.madrs;                         // MADRS[MASA]
			if constexpr (ADRS)
				if (f & DSP_ADREB)
					addr += adrs & 0xFFF;               // ADREB
			if (f & DSP_NXADR)
				addr++;                                 // NXADR
			if (!(f & DSP_TABLE))
			{
				addr += ct;                             // in the ring buffer
				addr &= dsp.rbl;
			}
			else
			{
				COV(dsp_table);
				addr &= 0xFFFF;                         // TABLE: no ring buffer offset
			}
			addr = (addr << 1) + dsp.rbp;
			if (f & DSP_MRD)
			{
				COV(dsp_mrd);
				memval[(st + 2) & 3] = from_float(ram16(addr));
			}
			if (f & DSP_MWT)
			{
				COV(dsp_mwt);
				dsp_write(addr, shifted);
			}
		}

		if (f & DSP_ADRL)
			COV(dsp_adrl);
		if constexpr (ADRS)
		{
			u32 v = shift == 3 ? (u32)(shifted >> 12) : (u32)(inputs >> 16);
			adrs = (f & DSP_ADRL) ? v : adrs;           // ADRL
		}
		if (f & DSP_EWT)
		{
			COV(dsp_ewt);
			set_reg32(0x4580 + p.ewa * 4, (u32)(shifted >> 8));   // EFREG
		}
	}
#ifdef AICA_SOUND_COVERAGE
	cov_hits[COV_dsp_empty_step] += dsp.trailing_empty;
#endif
	if (--dsp.mdec_ct == 0)
		dsp.mdec_ct = dsp.rbl + 1;
}

} // namespace naomi2

namespace naomi2 {

// ---------------------------------------------------------------------------------------------------------------
// The DSP compiled

void AicaSound::dsp_program_changed()
{
	jit->run = nullptr;
	jit->lookup = true;
	jit->passes = 0;
	jit->failed = false;
	dsp_changes++;
}

void AicaSound::dsp_jit_written([[maybe_unused]] AicaSound *s, [[maybe_unused]] uint32_t a)
{
#ifdef AICA_SOUND_RAM_WRITE_HOOK
	AICA_SOUND_RAM_WRITE_HOOK(a, s->ram16(a));
#endif
}

// The decoded program (dsp.prog) as straight-line native code: run_dsp_t's pass with every test on a step's flags
// made while compiling, the same operations in the same order. Called as run(temp, ct); MDEC_CT moves on after.
void *AicaSound::dsp_compile()
{
	sljit_compiler *C = sljit_create_compiler(nullptr);
	if (!C)
		return nullptr;
	const bool FRC = dsp.loads & 1, YREG = dsp.loads & 2, ADRS = dsp.loads & 4;
	// S0 TEMP (MEMS and MIXS after it), S1 MDEC_CT, S2 the accumulator, S3 the shifter's output, S4 the input.
	// On the stack: what the memory reads fetched (4), FRC, Y, ADRS.
	const sljit_s32 TEMP = SLJIT_S0, CT = SLJIT_S1, ACC = SLJIT_S2, SHIFTED = SLJIT_S3, INPUTS = SLJIT_S4;
	const sljit_sw MEMS = (sljit_sw)(offsetof(Dsp, mems) - offsetof(Dsp, temp)),
	               MIXS = (sljit_sw)(offsetof(Dsp, mixs) - offsetof(Dsp, temp));
	const sljit_sw L_MEMVAL = 0, L_FRC = 16, L_Y = 20, L_ADRS = 24;
	auto imm = [](u32 v) { return (sljit_sw)(s32)v; };
	auto op1 = [&](sljit_s32 op, sljit_s32 d, sljit_sw dw, sljit_s32 a, sljit_sw aw) { sljit_emit_op1(C, op, d, dw, a, aw); };
	auto op2 = [&](sljit_s32 op, sljit_s32 d, sljit_sw dw, sljit_s32 a, sljit_sw aw, sljit_s32 b, sljit_sw bw) {
		sljit_emit_op2(C, op, d, dw, a, aw, b, bw);
	};
	// R0 = TEMP[(index + MDEC_CT) & 0x7F]'s address index, zero-extended for addressing
	auto temp_index = [&](u32 index) {
		op2(SLJIT_ADD32, SLJIT_R0, 0, CT, 0, SLJIT_IMM, imm(index));
		op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0x7F);
		op1(SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
	};
	// dst (64 bits) = Y's value as a signed word
	auto load_y = [&](const DspStep &p, sljit_s32 dst) {
		switch (p.ymode)
		{
		case 1:
			op1(SLJIT_MOV_S32, dst, 0, SLJIT_MEM1(SLJIT_SP), L_FRC);
			break;
		case 2:
			op1(SLJIT_MOV_S32, dst, 0, SLJIT_MEM1(SLJIT_SP), L_Y);
			op2(SLJIT_ASHR, dst, 0, dst, 0, SLJIT_IMM, 11);
			break;
		default:
			op1(SLJIT_MOV_S32, dst, 0, SLJIT_MEM1(SLJIT_SP), L_Y);
			op2(SLJIT_ASHR, dst, 0, dst, 0, SLJIT_IMM, 4);
			op2(SLJIT_AND, dst, 0, dst, 0, SLJIT_IMM, 0xFFF);
			break;
		}
	};

	sljit_emit_enter(C, 0, SLJIT_ARGS2V(P, 32), 5, 5, 32);
	op1(SLJIT_MOV32, ACC, 0, SLJIT_IMM, 0);
	op1(SLJIT_MOV32, SHIFTED, 0, SLJIT_IMM, 0);
	op1(SLJIT_MOV32, INPUTS, 0, SLJIT_IMM, 0);
	for (sljit_sw o = 0; o < 28; o += 4)
		op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), o, SLJIT_IMM, 0);

	for (u32 k = 0; k < dsp.prog_len; k++)
	{
		const DspStep &p = dsp.prog[k];
		const u32 st = p.st, f = p.flags;
		if (p.empty)
		{
			// an all-zero run: the accumulator from TEMP[MDEC_CT] and FRC
			if (f & DSP_ACC)
			{
				op2(SLJIT_AND32, SLJIT_R0, 0, CT, 0, SLJIT_IMM, 0x7F);
				op1(SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
				if ((f & DSP_FRC_ZERO) || !FRC)
					op1(SLJIT_MOV32, ACC, 0, SLJIT_MEM2(TEMP, SLJIT_R0), 2);
				else
				{
					op1(SLJIT_MOV_S32, SLJIT_R3, 0, SLJIT_MEM2(TEMP, SLJIT_R0), 2);
					op1(SLJIT_MOV_S32, SLJIT_R1, 0, SLJIT_MEM1(SLJIT_SP), L_FRC);
					op2(SLJIT_MUL, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R3, 0);
					op2(SLJIT_ASHR, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 12);
					op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R1, 0);
					op1(SLJIT_MOV32, SLJIT_R3, 0, SLJIT_R3, 0);
					op2(SLJIT_ADD32, ACC, 0, SLJIT_R1, 0, SLJIT_R3, 0);
				}
			}
			continue;
		}
		const u32 shift = p.shift;

		if (f & DSP_INPUTS)
		{
			switch (p.input)
			{
			case 0:
				op1(SLJIT_MOV32, INPUTS, 0, SLJIT_MEM1(TEMP), MEMS + p.input_index * 4);
				break;
			case 1:
				op1(SLJIT_MOV32, INPUTS, 0, SLJIT_MEM1(TEMP), MIXS + p.input_index * 4);
				op2(SLJIT_SHL32, INPUTS, 0, INPUTS, 0, SLJIT_IMM, 4);
				break;
			case 2:
				op1(SLJIT_MOV32, INPUTS, 0, SLJIT_MEM0(), (sljit_sw)(regs + 0x45C0 + p.input_index * 4));
				op2(SLJIT_SHL32, INPUTS, 0, INPUTS, 0, SLJIT_IMM, 8);
				break;
			default:
				op1(SLJIT_MOV32, INPUTS, 0, SLJIT_IMM, 0);
				break;
			}
		}
		if (f & DSP_IWT)
		{
			op1(SLJIT_MOV32, SLJIT_R0, 0, SLJIT_MEM1(SLJIT_SP), L_MEMVAL + (st & 3) * 4);
			op1(SLJIT_MOV32, SLJIT_MEM1(TEMP), MEMS + p.iwa * 4, SLJIT_R0, 0);
		}
		if (f & DSP_SHIFTED)
		{
			if (p.shl)
				op2(SLJIT_SHL32, SHIFTED, 0, ACC, 0, SLJIT_IMM, 1);
			else
				op1(SLJIT_MOV32, SHIFTED, 0, ACC, 0);
			if (p.saturate)
			{
				sljit_jump *lo = sljit_emit_cmp(C, SLJIT_SIG_LESS_EQUAL | SLJIT_32, SHIFTED, 0, SLJIT_IMM, 0x7FFFFF);
				op1(SLJIT_MOV32, SHIFTED, 0, SLJIT_IMM, 0x7FFFFF);
				sljit_set_label(lo, sljit_emit_label(C));
				sljit_jump *hi = sljit_emit_cmp(C, SLJIT_SIG_GREATER_EQUAL | SLJIT_32, SHIFTED, 0, SLJIT_IMM, -0x800000);
				op1(SLJIT_MOV32, SHIFTED, 0, SLJIT_IMM, -0x800000);
				sljit_set_label(hi, sljit_emit_label(C));
			}
		}
		if (f & DSP_ACC)
		{
			// TEMP's value (R3, 64 bits) when B or X takes it
			const bool b_temp = !(f & DSP_ZERO) && !(f & DSP_BSEL), x_temp = !(f & DSP_XSEL);
			if (b_temp || x_temp)
			{
				temp_index(p.tra);
				op1(SLJIT_MOV_S32, SLJIT_R3, 0, SLJIT_MEM2(TEMP, SLJIT_R0), 2);
			}
			// B (R2, 32 bits)
			if (f & DSP_ZERO)
				op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_IMM, 0);
			else
			{
				op1(SLJIT_MOV32, SLJIT_R2, 0, (f & DSP_BSEL) ? ACC : SLJIT_R3, 0);
				if (f & DSP_NEGB)
					op2(SLJIT_SUB32, SLJIT_R2, 0, SLJIT_IMM, 0, SLJIT_R2, 0);
			}
			// X * Y (64 bits) >> 12, + B
			if (f & DSP_XSEL)
				op1(SLJIT_MOV_S32, SLJIT_R1, 0, INPUTS, 0);
			else
				op1(SLJIT_MOV, SLJIT_R1, 0, SLJIT_R3, 0);
			if (p.ymode == 0)
				op2(SLJIT_MUL, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)p.y);
			else
			{
				load_y(p, SLJIT_R0);
				op2(SLJIT_MUL, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R0, 0);
			}
			op2(SLJIT_ASHR, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 12);
			op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R1, 0);
			op2(SLJIT_ADD32, ACC, 0, SLJIT_R1, 0, SLJIT_R2, 0);
		}
		if (YREG && (f & DSP_YRL))
			op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_Y, INPUTS, 0);
		if (f & DSP_TWT)
		{
			temp_index(p.twa);
			op1(SLJIT_MOV32, SLJIT_MEM2(TEMP, SLJIT_R0), 2, SHIFTED, 0);
		}
		if (FRC && (f & DSP_FRCL))
		{
			if (shift == 3)
				op2(SLJIT_AND32, SLJIT_R0, 0, SHIFTED, 0, SLJIT_IMM, 0xFFF);
			else
				op2(SLJIT_ASHR32, SLJIT_R0, 0, SHIFTED, 0, SLJIT_IMM, 11);
			op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_FRC, SLJIT_R0, 0);
		}
		if (f & DSP_MEM)
		{
			op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, imm(p.madrs));
			if (ADRS && (f & DSP_ADREB))
			{
				op1(SLJIT_MOV32, SLJIT_R0, 0, SLJIT_MEM1(SLJIT_SP), L_ADRS);
				op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0xFFF);
				op2(SLJIT_ADD32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R0, 0);
			}
			if (f & DSP_NXADR)
				op2(SLJIT_ADD32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 1);
			if (!(f & DSP_TABLE))
			{
				op2(SLJIT_ADD32, SLJIT_R1, 0, SLJIT_R1, 0, CT, 0);
				op2(SLJIT_AND32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, imm(dsp.rbl));
			}
			else
				op2(SLJIT_AND32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 0xFFFF);
			op2(SLJIT_SHL32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 1);
			op2(SLJIT_ADD32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, imm(dsp.rbp));
			// (the address in R1: the read keeps it)
			if (f & DSP_MRD)
			{
				// from_float(ram16(address)) into the read-ahead slot
				op1(SLJIT_MOV_U32, SLJIT_R2, 0, SLJIT_R1, 0);
				op2(SLJIT_AND, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, (sljit_sw)(ram_mask & ~1u));
				op1(SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)ram);
				op1(SLJIT_MOV32_U16, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_R0, SLJIT_R2), 0);
				op2(SLJIT_LSHR32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_IMM, 11);
				op2(SLJIT_AND32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 0xF);            // exponent
				op2(SLJIT_AND32, SLJIT_R2, 0, SLJIT_R0, 0, SLJIT_IMM, 0x7FF);
				op2(SLJIT_SHL32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 11);
				op2(SLJIT_LSHR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 15);           // sign
				op2(SLJIT_SHL32, SLJIT_R4, 0, SLJIT_R0, 0, SLJIT_IMM, 22);
				op2(SLJIT_OR32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R4, 0);
				op2(SLJIT_SHL32, SLJIT_R4, 0, SLJIT_R0, 0, SLJIT_IMM, 23);
				op2(SLJIT_OR32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R4, 0);
				sljit_jump *denormal = sljit_emit_cmp(C, SLJIT_GREATER | SLJIT_32, SLJIT_R3, 0, SLJIT_IMM, 11);
				op2(SLJIT_XOR32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 1 << 22);       // the hidden bit
				sljit_jump *done = sljit_emit_jump(C, SLJIT_JUMP);
				sljit_set_label(denormal, sljit_emit_label(C));
				op1(SLJIT_MOV32, SLJIT_R3, 0, SLJIT_IMM, 11);
				sljit_set_label(done, sljit_emit_label(C));
				op2(SLJIT_SHL32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 8);
				op2(SLJIT_ASHR32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 8);
				op2(SLJIT_ASHR32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R3, 0);
				op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_MEMVAL + ((st + 2) & 3) * 4, SLJIT_R2, 0);
			}
			if (f & DSP_MWT)
			{
				// to_float(shifted): the exponent from the leading bits equal to the sign, at most 12
				op2(SLJIT_SHL32, SLJIT_R3, 0, SHIFTED, 0, SLJIT_IMM, 1);
				op2(SLJIT_XOR32, SLJIT_R3, 0, SLJIT_R3, 0, SHIFTED, 0);
				op2(SLJIT_AND32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 0xFFFFFF);
				op2(SLJIT_OR32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 1);              // (0 counts as 23: 12)
				op1(SLJIT_CLZ32, SLJIT_R3, 0, SLJIT_R3, 0);
				op2(SLJIT_SUB32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 8);
				sljit_emit_op2u(C, SLJIT_SUB32 | SLJIT_SET_SIG_GREATER, SLJIT_R3, 0, SLJIT_IMM, 12);
				sljit_emit_select(C, SLJIT_SIG_GREATER | SLJIT_32, SLJIT_R3, SLJIT_IMM, 12, SLJIT_R3);
				op1(SLJIT_MOV32, SLJIT_R4, 0, SLJIT_R3, 0);
				sljit_emit_op2u(C, SLJIT_SUB32 | SLJIT_SET_SIG_GREATER, SLJIT_R4, 0, SLJIT_IMM, 11);
				sljit_emit_select(C, SLJIT_SIG_GREATER | SLJIT_32, SLJIT_R4, SLJIT_IMM, 11, SLJIT_R4);
				op2(SLJIT_SHL32, SLJIT_R4, 0, SHIFTED, 0, SLJIT_R4, 0);
				op2(SLJIT_LSHR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 11);
				op2(SLJIT_AND32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 0x7FF);
				op2(SLJIT_LSHR32, SLJIT_R2, 0, SHIFTED, 0, SLJIT_IMM, 23);
				op2(SLJIT_AND32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 1);
				op2(SLJIT_SHL32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 15);
				op2(SLJIT_OR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R2, 0);
				op2(SLJIT_SHL32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 11);
				op2(SLJIT_OR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_R3, 0);
				// to sound RAM, its page marked for the next save
				op1(SLJIT_MOV_U32, SLJIT_R1, 0, SLJIT_R1, 0);
				op2(SLJIT_AND, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)ram_mask);
				op1(SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)ram);
				op1(SLJIT_MOV_U16, SLJIT_MEM2(SLJIT_R0, SLJIT_R1), 0, SLJIT_R4, 0);
				if (ram_gen)
				{
					op2(SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R1, 0, SLJIT_IMM, 12);
					op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_MEM0(), (sljit_sw)ram_gen_now);
					op1(SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)ram_gen);
					op1(SLJIT_MOV32, SLJIT_MEM2(SLJIT_R0, SLJIT_R3), 2, SLJIT_R2, 0);
				}
#ifdef AICA_SOUND_RAM_WRITE_HOOK
				// (tools/sndcheck: the write as stored, recorded)
				op1(SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)this);
				op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R1, 0);
				sljit_emit_icall(C, SLJIT_CALL, SLJIT_ARGS2V(P, 32), SLJIT_IMM, SLJIT_FUNC_ADDR(dsp_jit_written));
#endif
			}
		}
		if (ADRS && (f & DSP_ADRL))
		{
			op2(SLJIT_ASHR32, SLJIT_R0, 0, shift == 3 ? SHIFTED : INPUTS, 0, SLJIT_IMM, shift == 3 ? 12 : 16);
			op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_ADRS, SLJIT_R0, 0);
		}
		if (f & DSP_EWT)
		{
			op2(SLJIT_ASHR32, SLJIT_R0, 0, SHIFTED, 0, SLJIT_IMM, 8);
			op1(SLJIT_MOV32, SLJIT_MEM0(), (sljit_sw)(regs + 0x4580 + p.ewa * 4), SLJIT_R0, 0);
		}
	}
	sljit_emit_return_void(C);
	void *code = sljit_generate_code(C, 0, nullptr);
	sljit_free_compiler(C);
	if (!code)
		return nullptr;

	// kept for when the program comes back; the least recently used dropped past 16
	DspJit &j = *jit;
	if (j.cache.size() >= 16)
	{
		auto old = std::min_element(j.cache.begin(), j.cache.end(),
		                            [](const DspJit::Entry &a, const DspJit::Entry &b) { return a.used < b.used; });
		sljit_free_code(old->code, nullptr);
		j.cache.erase(old);
	}
	j.cache.push_back({std::vector<DspStep>(dsp.prog, dsp.prog + dsp.prog_len), dsp.prog_len, dsp.trailing_empty,
	                   dsp.loads, dsp.rbp, dsp.rbl, code, ++j.clock});
	return code;
}

} // namespace naomi2
