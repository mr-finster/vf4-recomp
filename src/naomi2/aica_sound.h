// The AICA's sound generator: 64 channels (16-bit and 8-bit PCM, Yamaha ADPCM, ADPCM streams, noise), their
// amplitude and filter envelopes, LFOs and low-pass filters, the mixer, and the effects DSP, which reads and writes
// its ring buffer in sound RAM. One call to sample() is one 44.1 kHz output sample.
//
// It shares the AICA's register file with src/naomi2/aica.cpp, which owns it: the control side writes the file
// and then calls the hook for the range written (channel registers, the ring buffer, the DSP program), and calls
// common_read() before 0x2800-0x2817 is read, so the monitor registers (EG, CA, LP of the channel MSLC names) are
// up to date.
//
// As everywhere in this port, the reference is Flycast as patched for lockstep (docs/step2-core.md): outputs, sound
// RAM writes and every value the CPUs can read back must come out the same, sample for sample.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace naomi2 {

class AicaSound
{
public:
	uint8_t *regs = nullptr;                  // the register file (0x8000 bytes), owned by Aica
	std::vector<uint8_t> *aram = nullptr;     // 8 MB sound RAM
	uint32_t *ram_gen = nullptr;              // (save states: each 4 KB page the DSP writes marked *ram_gen_now)
	const uint32_t *ram_gen_now = nullptr;

	AicaSound();
	~AicaSound();
	void init();                              // tables, once
	void reset();                             // power-on, after the register file has been cleared

	// Register-file hooks
	void channel_write(uint32_t channel, uint32_t reg, int size);   // 0x0000-0x1FFF, after the write
	void common_read(uint32_t addr, bool byte);                     // 0x2800-0x2817, before the read
	void ring_buffer_changed();                                     // 0x2804/0x2805 written (RBP, RBL)
	void dsp_program_write(uint32_t addr);                          // 0x3000-0x3FFF, per byte written
	uint32_t dsp_reg_read(uint32_t addr, int size);                 // 0x4000-0x457F: TEMP, MEMS, MIXS
	void dsp_reg_write(uint32_t addr, uint32_t v, int size);

	void sample(int16_t &left, int16_t &right);

	// Music on its own (Sound > Music and Effects): with music_base set, sample() also adds up the channels playing
	// from sound RAM at or above it (where the game keeps its music; vf4_music_base) and puts that part of the output,
	// after the same master volume, in music_left/right. The output itself is untouched, so this changes no state:
	// the player mixes effects (the output less the music) and music at their own volumes. The game's music sends
	// nothing to the effects DSP, so its part is exact.
	uint32_t music_base = 0;                  // 0: not added up
	int32_t music_left = 0, music_right = 0;
	// The mix before the DAC's 16 bits cut it off (sample() clamps as the chip does: left/right, what the checks
	// compare). The player's sound is made from this, lowered first (Aica::out_gain): VF4 mixes hot, a fight's
	// output over 16 bits in more than one sample in a hundred. Not read back: no state
	int32_t wide_left = 0, wide_right = 0;

	// The DSP's program compiled to native code (sljit) once it has run this many passes unchanged (interpreted
	// till then; the same results either way); -1 never (VF4_DSP_NOJIT=1). Compiled programs are kept, so a state
	// loaded (a rollback) finds its program's code again.
	int dsp_jit_after = 64;
	bool dsp_jit_fail = false;                // (tools/sndcheck --jit-fail: every compile fails, as with no executable memory)
	uint64_t dsp_jit_tries = 0, dsp_changes = 0;   // (tools/sndcheck: compiles tried; programs changed or loaded)

	uint64_t table_hash() const;              // fingerprint of the tables init() built (for tools/sndcheck)
	template <class IO> void state_io(IO &io)   // save states (state_io.h): the channels and the DSP as they are
	{
		io.bytes(ch, sizeof ch);
		io.pod(enabled_mask);
		io.bytes(&dsp, sizeof dsp);
		if constexpr (IO::loading)
			dsp_program_changed();
	}

	// (tests: a channel's start address, and whether it plays: vf4shot's VF4_KEYON)
	bool channel_on(int n, uint32_t &sa) const { sa = ch[n].sa; return ch[n].enabled; }
	uint32_t channel_reg(int n, uint32_t off) const { return creg(n, off); }   // (tests: what a channel's set to)

private:
	// One channel's working state. Some of it is copied from the registers when they are written and kept until
	// the next write (rates, loop points, the stream format); the rest is read live from the register file.
	struct Channel
	{
		bool enabled;
		uint8_t format;                       // 0-3 PCMS, 4 noise (SSCTL), latched with the loop modes below
		bool loop_on, loop_link;              // LPCTL, LPSLNK as latched
		uint32_t sa, ca, step, pitch;         // step: 22.10 phase; pitch: phase added per sample
		uint32_t lsa, lea, lea4;              // loop points; lea4 rounded up to 4 for ADPCM streams
		bool looped;
		int32_t s0, s1;                       // the two samples the output interpolates between
		int32_t quant, loop_quant, loop_prev; // ADPCM step size, and what it was at the loop start
		bool in_loop;
		uint32_t noise;

		uint32_t att_left, att_right, att_dsp;
		uint8_t mix_slot;                     // ISEL as latched

		int32_t aeg;                          // 10.16
		uint8_t aeg_state;
		uint32_t aeg_attack, aeg_decay1, aeg_decay2, aeg_release, aeg_level2;

		uint32_t feg;                         // 13.16
		uint8_t feg_state;
		bool feg_on;
		uint32_t feg_rate[4];
		int32_t lpf_q, lpf_prev1, lpf_prev2, lpf_frac;

		uint32_t lfo_count, lfo_reload;
		uint8_t lfo_pos, alfo, alfo_shift, alfo_wave, plfo_wave, plfo_depth;
		uint32_t plfo_step;
	};

	// One step of the DSP program, decoded from the program registers (COEF, MADRS, MPRO: 0x3000-0x3BFF) when
	// they change. A run of all-zero steps becomes one entry (they all compute the same thing), and the all-zero
	// steps at the end, which change nothing that outlives the pass, are left out. The decoding also works out
	// what each step's results are used for, so a step leaves out what nothing reads (see decode_dsp).
	struct DspStep
	{
		uint32_t flags;                       // DSP_* below
		int32_t y;                            // Y when known when decoding (COEF, or 0: FRC or Y not yet loaded)
		uint32_t madrs;                       // MADRS[MASA]
		uint8_t st;                           // the step's index (odd/even, the read-ahead slots)
		uint8_t empty;                        // an all-zero run of this many steps, or 0
		uint8_t tra, twa, iwa, ewa, shift;
		uint8_t shl, saturate;                // the shifter: left by 0 or 1, then saturate to 24 bits or not
		uint8_t input;                        // IRA as a source: 0 MEMS, 1 MIXS, 2 EXTS, 3 nothing
		uint8_t input_index;
		uint8_t ysel;                         // YSEL as written
		uint8_t ymode;                        // Y: 0 the constant y, 1 FRC, 2 Y's top 12 bits, 3 Y's middle 12
	};
	enum : uint32_t
	{
		DSP_TWT = 1, DSP_IWT = 2, DSP_XSEL = 4, DSP_ZERO = 8, DSP_BSEL = 16, DSP_NEGB = 32, DSP_YRL = 64,
		DSP_FRCL = 128, DSP_MEM = 256, DSP_MRD = 512, DSP_MWT = 1024, DSP_TABLE = 2048, DSP_ADREB = 4096,
		DSP_NXADR = 8192, DSP_ADRL = 16384, DSP_EWT = 32768,
		DSP_ACC = 1 << 16,                    // the accumulator it makes is read (by the next step)
		DSP_SHIFTED = 1 << 17,                // the shifter's output is used (TWT, FRCL, MWT, ADRL, EWT)
		DSP_INPUTS = 1 << 18,                 // the input (IRA) is used (XSEL, YRL, ADRL)
		DSP_FRC_ZERO = 1 << 19,               // (an all-zero run) FRC is still 0 here
	};

	struct Dsp
	{
		int32_t temp[128], mems[32], mixs[16];
		uint32_t rbp, rbl, mdec_ct;
		bool stopped, dirty;
		DspStep prog[128];                    // the decoded program (valid while !dirty)
		uint32_t prog_len, trailing_empty;
		uint32_t loads;                       // the program loads FRC (1), Y (2), ADRS (4)
	};

	Channel ch[64] = {};
	uint64_t enabled_mask = 0;                // bit n: ch[n].enabled
	Dsp dsp = {};
	uint8_t *ram = nullptr;
	uint32_t ram_mask = 0;

	uint32_t creg(int n, uint32_t off) const { return regs[n * 0x80 + off] | regs[n * 0x80 + off + 1] << 8; }
	uint32_t reg16(uint32_t addr) const { return regs[addr] | regs[addr + 1] << 8; }
	uint32_t reg32(uint32_t addr) const;
	void set_reg32(uint32_t addr, uint32_t v);
	uint16_t ram16(uint32_t addr) const;

	uint32_t eg_rate(int n, uint32_t rate) const;
	void latch_format(int n);
	void latch_sa(int n);
	void latch_loop(int n);
	void latch_aeg(int n);
	void latch_pitch(int n);
	void latch_lfo(int n);
	void latch_atts(int n);
	void latch_feg(int n);
	void lfo_wave(Channel &c);
	void set_aeg_state(int n, int s);
	void set_feg_state(int n, int s);
	void disable(int n);
	void key_on(int n);
	void key_off(int n);
	void decode(int n, uint32_t ca, bool last);
	void advance(int n);
	void step_aeg(int n);
	void step_feg(int n);
	int32_t filter(Channel &c, int32_t s);
	void channel_sample(int n, int32_t &l, int32_t &r, int32_t &d);
	void decode_dsp();
	void run_dsp();
	template <bool FRC, bool YREG, bool ADRS> void run_dsp_t();
	void dsp_write(uint32_t addr, int32_t shifted);   // MWT
	struct DspJit;                            // the compiled programs (aica_sound.cpp)
	std::unique_ptr<DspJit> jit;
	void dsp_program_changed();               // the decoded program is another (or may be): its code looked up again
	void *dsp_compile();
	static void dsp_jit_written(AicaSound *s, uint32_t a);   // (tools/sndcheck)
};

} // namespace naomi2
