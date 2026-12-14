// The SH-4 recompiler: VF4 Evolution's program, made into native code (ARM64 or x86-64, with SLJIT) when the game
// starts, from the player's own cart.
//
// The game program never changes after it is loaded (docs/vf4-step0.md, section 4), so it is compiled once, from
// RAM, once the code under the map has stopped changing: at the first map seed the CPU reaches after QUIET
// instructions with no change to the compiled code (or before any build). Should RAM under compiled code change
// later (test mode loads its own programs), the interpreter runs until it is quiet again, and the code is rebuilt
// from RAM as it then is; native code is always a translation of the bytes RAM holds. The code is found by walking RAM from the address map
// (src/rec/vf4_map.cpp: the targets of jsr, jmp, braf, bsrf and rts, the places rte returns to and the exception
// entries; addresses only), and every instruction found gets native code and a label, so it can be entered
// anywhere an interrupt returns to.
//
// The interpreter's order is kept exactly (sh4.h): every instruction takes its cycles off the count and the code
// leaves at the end of the slice where the interpreter's loop would; interrupts and device events stay in the
// interpreter's slice end. The native code runs only while every instruction it was made from is in RAM
// unchanged (the CPU, the bus and the DMA engines report writes to its pages); anything else (the BIOS, test mode,
// code the map lacks) runs on the interpreter. Checked in lockstep: docs/step3-recompiler.md.
#pragma once
#include <string>
#include "../sh4/sh4.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

namespace sh4rec {

using sh4::u8;
using sh4::u16;
using sh4::u32;
using sh4::u64;
using sh4::s32;
using sh4::s64;

// The address map this build ships with (src/rec/vf4_map.cpp, made by tools/recomp/mkmap.py from coverage runs)
struct Map
{
	u32 mirror;           // the top bits of the addresses the game runs at
	const u32 *seeds;     // addresses
	size_t count;
	const u32 *boot_seeds = nullptr;   // the boot's own RAM code: walked too for builds before boot_end instructions
	size_t boot_count = 0;
	u64 boot_end = 0;
};
// The boot (the BIOS loading the game) is done well before this many instructions (3.45 G with no input)
constexpr u64 BOOT_END = 3000000000ull;
extern const Map vf4_map;
// The other versions' maps (src/rec/disc_maps.cpp: vf4tuned, vf4evo, vf4, vf4cart); null for one without a map yet
const Map *disc_map(const std::string &set);
extern const Map vf4tuned_map, vf4evo_map, vf4disc_map, vf4cart_map;

// A wait loop: a short backward branch's target. At its head the native code lets spin() run one round on the
// interpreter, watching memory; a round that comes back changing nothing (same registers and flags, every store
// writing what was there, loads only from main RAM or the Maple DMA status) will repeat identically until the
// slice ends, since within a slice only the CPU changes anything: so the whole rounds that can't reach the end of
// the slice are skipped, their cycles, instructions and memory instructions counted.
//
// A passed check is kept as a proof: the state at the head and every value the round read and wrote. While the
// state at the head and those memory values are the same, the round must behave the same (each instruction has
// the same inputs), so later slices skip without running a round on the interpreter.
struct Spin
{
	u32 head;
	u8 disabled = 0;      // failed too often (8 more than 4 times its passes and proofs used): native code only
	u32 fails = 0, passes = 0;   // rounds that changed something, and that didn't
	u64 rounds = 0, skipped = 0, proofs_used = 0;
	// A timer wait (Final Tuned's, at its interrupt flag: see timer_wait in sh4_rec.cpp): the loop polls TCNT0 through a
	// routine of its own, so a round reads a value that changes; checked once, its code exactly as expected
	u8 kind = 0;                       // 0 not checked yet, 1 a plain wait loop, 2 a timer wait
	u32 timer_fn = 0, timer_start = 0, timer_scale = 0;   // the elapsed-time routine; its start time and scale's addresses
	// the proofs: two, as a loop can arrive at its head with either of two units (pairing alternates)
	struct Access { u32 addr; u32 size; u32 value; };
	struct Proof
	{
		bool proven = false, charged = false;   // charged: the memory-instruction count was below 3 (each costs 2 more)
		sh4::State at{};
		std::vector<Access> acc;
		s64 cyc = 0, mops = 0;
		u64 ins = 0;
		s64 read_at = -1;   // a timer wait's proof of one round: the cycles from the head to its TCNT0 read
	} proof[2];
	int next_slot = 0;
};

struct Stats
{
	size_t instructions = 0, native = 0, code_bytes = 0;
	double ms = 0;
};

// A table with an entry per halfword of the range compiled, held by pages of 512 entries: a page with nothing in it is
// the one shared page of zeros. (As flat arrays a build's four tables took 146 MB for a program of 250,000
// instructions whose first and last were 24 MB apart, the labels' alone 98 MB, and Customize's three machines kept
// some fifteen builds: over 2 GB of its 6, 13 Dec. A few MB a build as pages.) The top's address and the pages' don't
// change after assign, through a swap either: the native code's dispatcher holds the labels' top.
template <class T> struct Paged
{
	static constexpr unsigned BITS = 9, PAGE = 1u << BITS;
	std::vector<T *> top;                     // per page: its entries, or none's
	std::vector<std::unique_ptr<T[]>> own;
	std::unique_ptr<T[]> none;
	size_t n = 0;
	void assign(size_t count)
	{
		n = count;
		own.clear();
		if (!none) none.reset(new T[PAGE]());
		top.assign((count + PAGE - 1) >> BITS, none.get());
	}
	void clear() { n = 0; own.clear(); top.clear(); }
	size_t size() const { return n; }
	T get(size_t i) const { return top[i >> BITS][i & (PAGE - 1)]; }
	void set(size_t i, T v)
	{
		T *&pg = top[i >> BITS];
		if (pg == none.get())
		{
			if (!v) return;
			own.emplace_back(new T[PAGE]());
			pg = own.back().get();
		}
		pg[i & (PAGE - 1)] = v;
	}
	void set_any(size_t i, T v) { if (v || top[i >> BITS] != none.get()) { if (v) set(i, v); else top[i >> BITS][i & (PAGE - 1)] = T(); } }   // (zero too)
	void swap(Paged &o) { top.swap(o.top); own.swap(o.own); none.swap(o.none); std::swap(n, o.n); }
	// (every entry that isn't zero, in order: f(index, value); false from f ends it, and each returns false then)
	template <class F> bool each(F f) const
	{
		for (size_t pg = 0; pg < top.size(); pg++)
		{
			if (top[pg] == none.get()) continue;
			const T *e = top[pg];
			for (unsigned j = 0; j < PAGE; j++)
				if (e[j] && !f((pg << BITS) + j, e[j])) return false;
		}
		return true;
	}
};

class Rec : public sh4::Recompiler
{
public:
	explicit Rec(const Map &map);
	~Rec() override;
	bool run(sh4::Cpu &cpu) override;
	void code_written(u32 off, u32 len) override;
	void arm_watch() override;

	// Compiles the program as RAM holds it now (run() does this when RAM under the map is quiet)
	bool build(sh4::Cpu &cpu);
	// The board reset (an online match's power-on, Reset): as a recompiler made afresh, the boot walked and built as
	// its own, but the game's builds kept, taken back once the boot's put their program in RAM as it was (Kept builds,
	// below) rather than run on the interpreter for QUIET twice and compiled again. Native code runs exactly as the
	// interpreter, so the board's state is the same either way (tools/vf4net --rejoin)
	void restart();
	// The game's entry reached; or, after restart, a state from past it loaded (an online match's boot kept,
	// vf4net::Adapter): the game's program running, its kept builds to be taken back
	void resume_game();
	// A change of program known to be coming (an online match's start: the state from before its patches put back, the
	// patches in again a field on): for the next two QUIETs the kept builds are looked for every QUIET / 40
	// instructions, a quarter of a field, not every field or (after the boot's failed walks) every ten
	// The build running is of the program RAM holds now (every instruction it compiled still there)
	bool same_as_ram(const sh4::Cpu &c) const;
	// The program RAM holds now made the one running, at once: nothing to do if it is; a kept build of it taken back;
	// else compiled (an online match's start, its patches just put in)
	bool ensure(sh4::Cpu &c);
	// (a walk that finds another program waits twice as long for the next, as outside a hurry: a program with a kept
	// build's code all there and more besides was walked four times a field otherwise)
	void hurry(const sh4::Cpu &c, u64 quiets = 2) { hurry_until = c.s.instructions + quiets * QUIET; hurry_gap = QUIET / 40; last_recall = 0; }
	u64 hurry_until = 0, hurry_gap = QUIET / 40;
	static constexpr u64 QUIET = 30000000;   // instructions (about ten fields of the game)
	u64 builds = 0;
	bool built() const { return built_; }
	bool enabled() const { return built_ && mismatched == 0; }
	// The game's entry point (its ROM header's, the address as the BIOS jumps to it: 0xAC020000), if the host knows it: until the CPU first
	// gets there only the boot's seeds are walked (before then the game's addresses hold the BIOS's data, which
	// changes all the time and kept the program from staying compiled through a disc set's boot); then the game's.
	u32 game_entry = 0;
	const Map &map() const { return map_; }
	const size_t &mismatch_count() const { return mismatched; }   // (read by the native code after stores)
	Stats stats;

	// What ran where: entries into the native code, and what the interpreter ran instead (before the build, while
	// RAM differed from the compiled program, outside it, or at an address the map lacked)
	u64 entries = 0, interp_unbuilt = 0, interp_disabled = 0, interp_outside = 0, interp_unmapped = 0;
	std::vector<u32> unmapped;   // the first few addresses of the last kind
	u8 *collect = nullptr;       // if set (one byte per RAM halfword): every unmapped game instruction the interpreter runs

	// for the native code's helpers
	sh4::Cpu *cpu = nullptr;
	std::vector<std::unique_ptr<Spin>> spins;
	bool spin(Spin &sp);              // one round on the interpreter, then any rounds that can be skipped
	u32 lo = 0, hi = 0;               // the RAM offsets compiled: [lo, hi)
	Paged<uintptr_t> label;           // per halfword from lo: its native code, or 0
	// The builds before, kept (the game swaps code in and out of RAM: Final Tuned's loading and its fight run
	// different programs at the same addresses, every look the Customize preview loads going from one to the other):
	// at a walk, a program the same as one of theirs is taken back at once, not compiled again after QUIET more
	u64 recalls = 0;

private:
	const Map &map_;
	bool built_ = false;
	void *code = nullptr;
	void (*entry)(sh4::State *, uintptr_t) = nullptr;
	Paged<u16> compiled;              // per halfword from lo: the instruction compiled there
	Paged<u8> is_code, bad;           // per halfword from lo: compiled; compiled and RAM now differs
	std::vector<u8> pages;            // per 4 KB page of RAM: compiled code there (Recompiler::code_pages)
	size_t mismatched = 0;
	u64 program = 0;                  // the walked program's hash (program_hash) the code was made from
	struct Kept
	{
		void *code = nullptr;
		u32 lo = 0, hi = 0;
		u64 program = 0;
		Paged<uintptr_t> label;
		Paged<u16> compiled;
		Paged<u8> is_code;
		std::vector<std::unique_ptr<Spin>> spins;
		Stats stats;
	};
	std::vector<Kept> kept;           // (most recent last)
	std::vector<Kept> parked;         // (restart's: the game's builds, kept once the boot's done, at the game's entry)
	static constexpr size_t KEEP = 3;   // (three: an online match goes through three programs (the game as loaded, as its boot leaves it, with the match's patches); with two, one was compiled again in every match's boot. About 52 MB each)
	void keep();                      // the build now into kept, none left running
	bool recall(u64 h);               // the kept build of program h made the one running
	bool in_ram(const Kept &k) const; // every instruction it was made from in RAM as it was
	u64 last_change = 0;              // the instruction count when RAM under compiled code last changed
	u64 failed_program = 0;   // (a program whose build failed: not built again, it would only fail again)
	u64 last_check = 0, pending_hash = 0, last_recall = 0;   // while off: when the program was last walked, and what it held then
	u64 recall_gap = QUIET / 10;      // (instructions between walks for a kept build: doubled each time one finds none)
	u64 walks = 0;
	bool game_started = false;
	std::vector<u8> seed_bits;        // per RAM halfword (bit): a map seed
	std::vector<u8> boot_bits;        // per RAM halfword (bit): a boot seed
	std::vector<u32> seed_list(const sh4::Cpu &c) const;   // the seeds a build walks now
	bool is_seed(u32 pc) const
	{
		if (!sh4::Cpu::in_ram(pc) || (pc & 0xFE000000) != map_.mirror) return false;
		const u32 h = (pc & 0x1FFFFFF) >> 1;
		return ((seed_bits[h >> 3] | boot_bits[h >> 3]) >> (h & 7)) & 1;
	}
};

// Which halfwords are instructions: walked from the seeds through the direct flow, within RAM offsets [lo, hi).
// ram: main RAM (32 MB); seeds: full addresses at the map's mirror.
// VF4_REC_PROFILE=1: prints what the native code left to the interpreter's handler, most first
void print_profile(FILE *f);

std::vector<u32> analyse(const u8 *ram, u32 mirror, const std::vector<u32> &seeds);

} // namespace sh4rec
