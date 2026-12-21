// The headless runner: boots the board from the player's zips and checks it against the reference.
//
//   vf4run --game ~/Downloads/vf4evoct.zip --trace REF/trace.bin [--io REF/io.bin] [--count N]
//
// With --trace it compares every instruction with the reference's trace (VF4TRACE, docs/step2-core.md): index,
// PC, opcode, cycle counter, scheduler countdown, SR and a hash of R0-R15. At the first difference it prints the
// last instructions, both records and the reference's device accesses around that point (VF4IOTRACE), then stops.
#include "../src/naomi2/board.h"
#include "../src/naomi2/state_io.h"
#include "../src/naomi2/romset.h"
#include "../src/naomi2/vf4_patch.h"
#include "../src/host/script.h"
#include "../src/rec/sh4_rec.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <algorithm>
#include <string>
#include <vector>

using namespace naomi2;

namespace {

// The same hash as the reference patch's lockHash
uint64_t lock_hash(const uint8_t *p, size_t n)
{
	uint64_t h = n;
	for (size_t i = 0; i + 8 <= n; i += 8)
	{
		uint64_t w;
		memcpy(&w, p + i, 8);
		h = (h ^ w) * 0xff51afd7ed558ccdull;
		h ^= h >> 32;
	}
	return h;
}

std::vector<uint32_t> read_words(const std::string &path)
{
	std::vector<uint32_t> v;
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return v;
	fseek(f, 0, SEEK_END);
	v.resize(ftell(f) / 4);
	fseek(f, 0, SEEK_SET);
	if (fread(v.data(), 4, v.size(), f) != v.size()) v.clear();
	fclose(f);
	return v;
}

struct Checker
{
	Board *board;
	std::vector<uint32_t> ref, io;
	uint64_t index = 0, count = 0;
	bool failed = false, done = false, ignore_sched = false, memops_in_sr = false;
	std::deque<std::string> recent;

	static void hook(void *ctx, const sh4::State &s, uint32_t pc, uint16_t op)
	{
		static_cast<Checker *>(ctx)->check(s, pc, op);
	}

	void check(const sh4::State &s, uint32_t pc, uint16_t op)
	{
		if (done)
			return;
		uint64_t i = index++;
		if (ref.empty() && !count)
			return;                     // the per-field check only needs the count
		if (!ref.empty() && i < (ref[0] | (uint64_t)ref[1] << 32))
			return;                     // not in the trace's window yet
		uint32_t mine[8] = {(uint32_t)i, (uint32_t)(i >> 32), pc, op, (uint32_t)s.cycle_counter, sched_next(),
		                    board->cpu.sr_full(), (uint32_t)lock_hash((const uint8_t *)s.r, 64)};
		if (memops_in_sr)
			mine[6] = (uint32_t)s.mem_ops;   // the reference traced with VF4TRACE_MEMOPS
		char line[200];
		snprintf(line, sizeof line, "%10llu pc %08x op %04x cc %5d sched %8d sr %08x r %08x",
		         (unsigned long long)i, pc, op, (int)mine[4], (int)mine[5], mine[6], mine[7]);
		recent.push_back(line);
		if (recent.size() > 12) recent.pop_front();
		if (ref.empty())
		{
			if (count && i + 1 >= count) done = true;
			return;
		}
		// the trace may start later than power-on: its first record gives its first index
		uint64_t base = ref[0] | (uint64_t)ref[1] << 32;
		if (i < base)
			return;
		if ((i - base) * 8 + 8 > ref.size() || (count && i + 1 >= count))
		{
			done = true;
			board->cpu.stop();
			return;
		}
		const uint32_t *r = &ref[(i - base) * 8];
		if (ignore_sched)
			mine[5] = r[5];   // --ignore-sched: while the device events are being built
		if (memcmp(mine, r, 32) == 0)
			return;
		failed = done = true;
		board->cpu.stop();
		printf("first difference at instruction %llu\n", (unsigned long long)i);
		for (auto &l : recent) printf("  ours %s\n", l.c_str());
		printf("  ref  %10u pc %08x op %04x cc %5d sched %8d sr %08x r %08x\n", r[0], r[2], r[3], (int)r[4],
		       (int)r[5], r[6], r[7]);
		static const char *what[8] = {"index", "index hi", "pc", "op", "cycle counter", "sched countdown", "sr", "r hash"};
		for (int k = 0; k < 8; k++)
			if (mine[k] != r[k]) printf("  differs: %s\n", what[k]);
		print_io(i);
	}

	// The scheduler countdown as the reference keeps it: cycles to the next device event
	uint32_t sched_next() const { return (uint32_t)board->sched.next; }

	// --state: the per-field record (the reference patch's vf4state::field layout), compared at every vblank
	std::vector<uint32_t> ref_state;
	uint32_t field = 0;
	bool field_failed = false;
	void field_check()
	{
		if (ref_state.empty() || field_failed)
			return;
		const sh4::State &s = board->cpu.s;
		uint32_t w[128] = {};
		memcpy(&w[0], s.r, 64);
		memcpy(&w[16], s.r_bank, 32);
		memcpy(&w[24], s.fr, 64);
		memcpy(&w[40], s.xf, 64);
		w[56] = s.pc; w[57] = board->cpu.sr_full(); w[58] = s.gbr; w[59] = s.vbr;
		w[60] = s.ssr; w[61] = s.spc; w[62] = s.sgr; w[63] = s.dbr;
		w[64] = s.mach; w[65] = s.macl; w[66] = s.pr; w[67] = s.fpscr; w[68] = s.fpul;
		auto put64 = [&](int i, uint64_t v) { w[i] = (uint32_t)v; w[i + 1] = (uint32_t)(v >> 32); };
		put64(69, board->sched.now64());
		w[71] = (uint32_t)s.cycle_counter; w[72] = (uint32_t)board->sched.next; w[73] = s.interrupt_pend;
		put64(74, lock_hash(board->ram.data(), board->ram.size()));
		put64(76, lock_hash(board->aram.data(), board->aram.size()));
		put64(78, lock_hash(board->eram.data(), board->eram.size()));
		put64(80, lock_hash(board->vram.data(), board->vram.size()));
		w[82] = field;
		put64(83, s.instructions);
		w[85] = (uint32_t)s.mem_ops;
		if ((size_t)(field + 1) * 128 > ref_state.size())
		{
			done = true;
			board->cpu.stop();
			return;
		}
		const uint32_t *r = &ref_state[field * 128];
		static const char *names[] = {"pc", "sr", "gbr", "vbr", "ssr", "spc", "sgr", "dbr", "mach", "macl", "pr",
		                              "fpscr", "fpul", "clock lo", "clock hi", "cycle counter", "sched countdown",
		                              "interrupt pend", "main RAM hash lo", "main RAM hash hi", "sound RAM hash lo",
		                              "sound RAM hash hi", "Elan RAM hash lo", "Elan RAM hash hi", "video RAM hash lo",
		                              "video RAM hash hi", "field", "instructions lo", "instructions hi"};
		bool bad = false;
		for (int k = 0; k < 85; k++)
			if (w[k] != r[k])
			{
				if (!bad)
					printf("field %u differs (instructions %llu):\n", field, (unsigned long long)s.instructions);
				bad = true;
				const char *nm = k < 16 ? "r" : k < 24 ? "r_bank" : k < 40 ? "fr" : k < 56 ? "xf" : names[k - 56];
				printf("  word %3d %-18s ref %08x ours %08x\n", k, nm, r[k], w[k]);
			}
		if (r[85] != 0 && w[85] != r[85])   // the memory-instruction count (newer dumps only)
		{
			if (!bad)
				printf("field %u differs (instructions %llu):\n", field, (unsigned long long)s.instructions);
			bad = true;
			printf("  word  85 memory ops         ref %08x ours %08x\n", r[85], w[85]);
		}
		if (bad)
		{
			field_failed = failed = done = true;
			board->cpu.stop();
			return;
		}
		field++;
	}

	void print_io(uint64_t at)
	{
		if (io.empty()) return;
		printf("  reference device accesses near it (ROM fetches left out):\n");
		for (size_t k = 0; k + 6 <= io.size(); k += 6)
		{
			uint64_t idx = io[k] | (uint64_t)io[k + 1] << 32;
			if (idx + 40 < at || idx > at + 2) continue;
			uint32_t addr = io[k + 2];
			if ((addr & 0x1FFFFFFF) < 0x200000 && addr < 0xE0000000) continue;
			printf("    instr %10llu %s %08x size %u value %08x%08x\n", (unsigned long long)idx,
			       (io[k + 3] & 0x100) ? "W" : "R", addr, io[k + 3] & 0xFF, io[k + 5], io[k + 4]);
		}
	}
};

} // namespace

// The ARM7's trace (VF4ARMTRACE): index, PC, opcode, tick counter, a hash of R0-R15, flags word, mode
struct ArmChecker
{
	Board *board = nullptr;
	std::vector<uint32_t> ref;
	uint64_t index = 0, first = 0, compared = 0;
	bool failed = false;
	bool *done = nullptr;
	std::deque<std::string> recent;

	void check(uint32_t pc, uint32_t op)
	{
		if (failed || ref.empty()) { index++; return; }
		if (index == 0)
			first = ref[0] | (uint64_t)ref[1] << 32;
		if (index >= first && index - first < ref.size() / 8)
		{
			const uint32_t *r = &ref[(index - first) * 8];
			const arm7::Cpu &a = board->aica.arm;
			uint32_t h = 0x811C9DC5;
			for (int i = 0; i < 16; i++)
				h = (h ^ a.r[i]) * 0x01000193;
			uint32_t mine[8] = {(uint32_t)index, (uint32_t)(index >> 32), pc, op, (uint32_t)a.ticks, h,
				a.r[arm7::R_FLAGS], (uint32_t)a.mode};
			char line[160];
			snprintf(line, sizeof line, "  arm %llu pc %08x op %08x ticks %d flags %08x mode %02x",
			         (unsigned long long)index, pc, op, a.ticks, a.r[arm7::R_FLAGS], a.mode);
			recent.push_back(line);
			if (recent.size() > 12) recent.pop_front();
			if (memcmp(mine, r, sizeof mine) != 0)
			{
				printf("ARM instruction %llu differs:\n", (unsigned long long)index);
				for (auto &s : recent) printf("%s\n", s.c_str());
				static const char *names[8] = {"index lo", "index hi", "pc", "op", "ticks", "r hash", "flags", "mode"};
				for (int k = 0; k < 8; k++)
					if (mine[k] != r[k]) printf("  %-8s ref %08x ours %08x\n", names[k], r[k], mine[k]);
				printf("  r0-r15:");
				for (int i = 0; i < 16; i++) printf(" %08x", a.r[i]);
				printf("\n");
				failed = true;
				*done = true;
			}
			compared++;
		}
		index++;
	}
};

int main(int argc, char **argv)
{
	std::string game, trace, io, state, armtrace, mapfile, unmapped_file, sram_file;
	uint32_t savetest = 0, savetest_fields = 120;
	bool net_patch = false;
	uint32_t fields = 0;   // just run this many fields (for timing)
	std::string script_path;
	uint64_t count = 0;
	bool ignore = false, memops = false, use_rec = false, board_capture = false;
	for (int i = 1; i < argc; i++)
	{
		std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--game") game = next();
		else if (a == "--trace") trace = next();
		else if (a == "--io") io = next();
		else if (a == "--state") state = next();
		else if (a == "--armtrace") armtrace = next();
		else if (a == "--fields") fields = strtoul(next().c_str(), nullptr, 10);
		else if (a == "--script") script_path = next();
		else if (a == "--count") count = strtoull(next().c_str(), nullptr, 10);
		else if (a == "--ignore-sched") ignore = true;
		else if (a == "--memops") memops = true;
		else if (a == "--map") mapfile = next();
		else if (a == "--net-patch") net_patch = true;
		else if (a == "--sram") sram_file = next();   // the battery RAM to start from (as the reference's save/reicast/GAME.zip.nvmem)   // the disc sets' no-network patch, as the player runs (not for lockstep)
		else if (a == "--rec") use_rec = true;
		else if (a == "--unmapped") unmapped_file = next();   // with --rec: unmapped game code run after field 1,100, as map seeds
		else if (a == "--capture") board_capture = true;
		else if (a == "--savetest") savetest = strtoul(next().c_str(), nullptr, 10);   // save at field N, run, load, run again
		else if (a == "--savetest-fields") savetest_fields = strtoul(next().c_str(), nullptr, 10);   // keep the TA and Elan streams, as the renderer needs
		else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
	}
	if (game.empty()) { fprintf(stderr, "usage: vf4run --game vf4evoct.zip [--trace trace.bin] [--io io.bin]\n"); return 2; }
	// fsca's hardware table, where a local copy exists (outside the repo; see sh4.h)
	if (const char *t = getenv("VF4_FSCA"))
		if (!sh4::load_fsca_table(t))
			fprintf(stderr, "vf4run: could not read %s\n", t);
	RomSet roms;
	if (!roms.load(game)) { fprintf(stderr, "vf4run: %s\n", roms.error.c_str()); return 3; }
	Board board(roms.bios, roms.serial, roms.eeprom);
	if (!board.cart.load(game)) { fprintf(stderr, "vf4run: %s\n", board.cart.error.c_str()); return 3; }
	if (roms.fit_region(board.cart.rom))
		board.bios = roms.bios;
	board.reset();
	if (!sram_file.empty())
	{
		FILE *f = fopen(sram_file.c_str(), "rb");
		if (!f || fread(board.sram, 1, sizeof board.sram, f) != sizeof board.sram) { fprintf(stderr, "vf4run: can't read %s\n", sram_file.c_str()); return 3; }
		fclose(f);
	}

	// --map FILE: the recompiler's raw address map from this run (addresses only): every instruction run, and
	// the places reached other than by falling through or a direct branch (seeds), with the field each was first
	// seen. tools/recomp/mkmap.py merges runs into src/rec/vf4_map.cpp.
	struct MapCollector
	{
		Board *board;
		uint32_t field = 0;
		std::vector<uint32_t> ram_first;                          // per RAM halfword: (first field + 1) << 16 | order, or 0
		uint32_t new_in_field = 0;                                // instructions first run in this field so far
		std::set<uint32_t> mirrors;                               // the top bits of RAM addresses run from
		std::unordered_map<uint32_t, uint32_t> other;             // outside RAM (the BIOS in ROM): first field
		std::unordered_map<uint32_t, std::pair<char, uint32_t>> seeds;  // outside RAM: address -> kind, last field
		std::vector<uint32_t> seed_last;                          // per RAM halfword: last field + 1 seen as a seed
		std::vector<char> seed_kind;
		void seed(uint32_t pc, char k)
		{
			if (sh4::Cpu::in_ram(pc) && (pc & 0xFE000000) == 0x0C000000)
			{
				const uint32_t h = (pc & 0x1FFFFFF) >> 1;
				seed_last[h] = field + 1;
				seed_kind[h] = k;
			}
			else
				seeds[pc] = {k, field};
		}
		int pending = 0;          // 2: an indirect branch ran, its slot comes next; 1: the slot ran, the target next
		char kind = 0;
		static void hook(void *ctx, uint32_t pc, uint16_t op)
		{
			auto &m = *(MapCollector *)ctx;
			if (sh4::Cpu::in_ram(pc))
			{
				uint32_t &f = m.ram_first[(pc & 0x1FFFFFF) >> 1];
				if (!f)
				{
					f = (m.field + 1) << 16 | std::min<uint32_t>(m.new_in_field++, 0xFFFF);
					m.mirrors.insert(pc & 0xFE000000);
				}
			}
			else
				m.other.emplace(pc, m.field);
			const uint32_t v = m.board->cpu.s.vbr;
			if (pc == v + 0x100 || pc == v + 0x400 || pc == v + 0x600)
				m.seed(pc, 'x'), m.pending = 0;
			else if (m.pending == 1)
				m.seed(pc, m.kind), m.pending = 0;
			else if (m.pending == 2)
				m.pending = 1;
			char k = 0;
			if ((op & 0xF0FF) == 0x400B) k = 's';        // jsr
			else if ((op & 0xF0FF) == 0x402B) k = 'j';   // jmp
			else if ((op & 0xF0FF) == 0x0023) k = 'b';   // braf
			else if ((op & 0xF0FF) == 0x0003) k = 'f';   // bsrf
			else if (op == 0x000B) k = 'r';              // rts
			else if (op == 0x002B) k = 'e';              // rte
			if (k) { m.kind = k; m.pending = 2; }
		}
	} mapc{&board};
	if (!mapfile.empty())
	{
		mapc.ram_first.assign(0x1000000, 0);
		mapc.seed_last.assign(0x1000000, 0);
		mapc.seed_kind.assign(0x1000000, 0);
	}
	if (!mapfile.empty())
	{
		board.cpu.on_exec = MapCollector::hook;
		board.cpu.on_exec_ctx = &mapc;
	}

	// --rec: the recompiled code (step 3) where it has some, the interpreter elsewhere
	board.ta.capture = board_capture;
	// the recompiler's map for this version (a disc's, else the Evolution cart's)
	const sh4rec::Map *rec_map = sh4rec::disc_map(game.substr(game.find_last_of("/\\") + 1, game.size() - game.find_last_of("/\\") - 5));
	sh4rec::Rec rec(rec_map ? *rec_map : sh4rec::vf4_map);
	if (board.cart.rom.size() >= 0x424) { u32 e; memcpy(&e, &board.cart.rom[0x420], 4); rec.game_entry = e; }   // (the header's entry point)
	if (use_rec)
		board.cpu.rec = &rec;

	Checker chk;
	chk.board = &board;
	chk.count = count;
	chk.ignore_sched = ignore;
	chk.memops_in_sr = memops;
	if (count)
	{
		board.cpu.trace = Checker::hook;
		board.cpu.trace_ctx = &chk;
	}
	if (!state.empty())
	{
		chk.ref_state = read_words(state);
		board.on_field = [&chk] { chk.field_check(); };
		printf("reference fields: %zu\n", chk.ref_state.size() / 128);
	}
	if (!mapfile.empty())
		board.on_field = [&mapc, inner = board.on_field] { mapc.field++; mapc.new_in_field = 0; if (inner) inner(); };
	if (net_patch)
		board.on_field = [&board, inner = board.on_field] { vf4_network_patch(board); if (inner) inner(); };
	if (getenv("VF4_PCLOG"))   // (finding when the game takes over from the BIOS: the PC at each field's end)
		board.on_field = [&board, inner = board.on_field, n = 0]() mutable { fprintf(stderr, "pc %d %08X\n", ++n, board.cpu.s.pc); if (inner) inner(); };
	// VF4_STAGE=N: the fight's stage written each field from the pick (VF4_STAGE_FROM, else 946) on, as vf4shot's (a
	// map's coverage run on each stage: code only some stages run)
	if (const char *st = getenv("VF4_STAGE"))
		board.on_field = [&board, inner = board.on_field, v = (int32_t)atoi(st),
		                  from = getenv("VF4_STAGE_FROM") ? (uint32_t)atoi(getenv("VF4_STAGE_FROM")) : 946u, n = 0u]() mutable {
			if (++n >= from)
				if (const uint32_t at = vf4_stage_at(board)) memcpy(&board.ram[at], &v, 4);
			if (inner) inner();
		};
	// VF4_POKE8=OFF=VALUE,...: a byte of main RAM written each field from 1,100 on, as vf4shot's (a map's coverage of a
	// whole arcade run: the opponents' health kept at 1, so a script of punches wins through to the last one)
	if (const char *pk = getenv("VF4_POKE8"))
	{
		std::vector<std::pair<uint32_t, uint8_t>> pokes;
		for (const char *q = pk; *q;)
		{
			char *e;
			const uint32_t off = (uint32_t)strtoul(q, &e, 16);
			if (*e != '=') break;
			pokes.push_back({off % (uint32_t)board.ram.size(), (uint8_t)strtoul(e + 1, &e, 16)});
			q = *e == ',' ? e + 1 : e;
		}
		board.on_field = [&board, inner = board.on_field, pokes, n = 0u]() mutable {
			if (++n >= 1100)
				for (const auto &pk : pokes) board.ram[pk.first] = pk.second;
			if (inner) inner();
		};
	}
	uint32_t field_count = 0;
	if (fields)   // stop after N fields (keeping the state check, if any)
		board.on_field = [&, inner = board.on_field] {
			if (inner) inner();
			// VF4RUN_DUMP=FIELD:FILE: main RAM written as that field ends (to look at the game's code and data)
			if (static const char *d = getenv("VF4RUN_DUMP"); d && strchr(d, ':') && field_count + 1 == strtoul(d, nullptr, 10))
				if (FILE *f = fopen(strchr(d, ':') + 1, "wb")) { fwrite(board.ram.data(), 1, board.ram.size(), f); fclose(f); }
			if (++field_count >= fields) { chk.done = true; board.cpu.stop(); }
		};
	// VF4RUN_WATCH=DIR: the fight's phase word printed as it changes, and main RAM's 0x0C100000-0x0C400000 written to
	// DIR/NNNNNN.bin (the field) at each change, and every VF4RUN_WATCH_EVERY fields if set (finding what a round's and a
	// match's end change); VF4RUN_WATCH_RANGE=FROM:TO another part of main RAM (offsets in hex, the first VF4 keeping
	// its fight's data higher up: 400000:600000)
	unsigned watch_from = 0x100000, watch_to = 0x400000;
	if (const char *r = getenv("VF4RUN_WATCH_RANGE"); r && strchr(r, ':'))
		watch_from = (unsigned)strtoul(r, nullptr, 16), watch_to = (unsigned)strtoul(strchr(r, ':') + 1, nullptr, 16);
	if (watch_to > board.ram.size() || watch_from >= watch_to) watch_from = 0x100000, watch_to = 0x400000;
	if (const char *wd = getenv("VF4RUN_WATCH"))
		board.on_field = [&board, inner = board.on_field, dir = std::string(wd), known = vf4_fight_phase_known(board), was = ~0u, n = 0u,
		                  every = getenv("VF4RUN_WATCH_EVERY") ? (unsigned)atoi(getenv("VF4RUN_WATCH_EVERY")) : 0u, watch_from, watch_to]() mutable {
			if (inner) inner();
			n++;
			const uint32_t v = known ? vf4_fight_phase(board) : 0;   // (Evolution's numbers, the first VF4's too)
			if (v != was) printf("watch %u phase %u\n", n, v);
			if (v != was || (every && n % every == 0))
				if (FILE *f = fopen((dir + "/" + std::to_string(1000000 + n).substr(1) + ".bin").c_str(), "wb")) { fwrite(board.ram.data() + watch_from, 1, watch_to - watch_from, f); fclose(f); }
			was = v;
		};
	if (!trace.empty())
	{
		chk.ref = read_words(trace);
		chk.io = read_words(io);
		board.cpu.trace = Checker::hook;
		board.cpu.trace_ctx = &chk;
		printf("reference trace: %zu instructions\n", chk.ref.size() / 8);
	}
	// --unmapped FILE: game code the recompiler had no label for, run after field 1,100 (the game program is in place
	// by then), written as map seeds (tools/recomp/mkmap.py reads them with the coverage runs; addresses only)
	std::vector<sh4::u8> unmapped_seen;
	uint32_t ufield = 0;
	if (!unmapped_file.empty() && use_rec)
	{
		unmapped_seen.assign(0x1000000, 0);
		board.on_field = [&, inner = board.on_field] {
			if (++ufield == 1100) rec.collect = unmapped_seen.data();
			if (inner) inner();
		};
	}
	// VF4RUN_FIELDLOG=N (with --rec): every N fields a line, "fieldlog FIELD MS_A_FIELD UNMAPPED_RUN NEW_UNMAPPED": the
	// time a field took, the unmapped instructions the interpreter ran in them, and with --unmapped how many game
	// addresses (outside the RAM the BIOS copies code into) were seen for the first time (where in a run a map's gap is)
	if (const char *fl = getenv("VF4RUN_FIELDLOG"); fl && use_rec && atoi(fl) > 0)
		board.on_field = [&, inner = board.on_field, every = (uint32_t)atoi(fl), n = 0u, was = std::chrono::steady_clock::now(),
		                  ran = 0ull, seen = size_t(0)]() mutable {
			if (++n % every == 0)
			{
				const auto now = std::chrono::steady_clock::now();
				size_t count = 0;
				for (uint32_t i = 0; i < unmapped_seen.size(); i++)
					if (unmapped_seen[i] && !(i * 2 >= 0x18000 && i * 2 < 0x1A000) && !(i * 2 >= 0x1E000 && i * 2 < 0x1F000)) count++;
				printf("fieldlog %u %.2f %llu %zu\n", n, std::chrono::duration<double>(now - was).count() * 1000 / every,
				       (unsigned long long)(rec.interp_unmapped - ran), count - seen);
				was = now, ran = rec.interp_unmapped, seen = count;
			}
			if (inner) inner();
		};
	Script script;
	long script_field = 0;   // (the script's field: a save test's load winds it back)
	if (!script_path.empty())
	{
		if (!script.load(script_path)) { fprintf(stderr, "vf4run: cannot read %s\n", script_path.c_str()); return 2; }
		script.apply(0, board);
		auto inner = board.on_field;
		board.on_field = [&board, &script, inner, &script_field]() mutable {
			if (inner) inner();
			script.apply(++script_field, board);
		};
		printf("script: %zu spans\n", script.spans.size());
	}
	ArmChecker arm;
	arm.board = &board;
	arm.done = &chk.done;
	if (!armtrace.empty())
	{
		arm.ref = read_words(armtrace);
		board.aica.arm.on_exec = [&arm](uint32_t pc, uint32_t op) { arm.check(pc, op); };
		printf("reference ARM trace: %zu instructions\n", arm.ref.size() / 8);
	}
	// --savetest N: a save state at field N, then --savetest-fields fields run with the state hashed after each; the
	// state loaded and the same fields run again: every hash must be the same (a section that differs is named)
	if (savetest)
	{
		uint32_t f = 0;
		board.on_field = [&, inner = board.on_field] { if (inner) inner(); f++; board.cpu.stop(); };
		while (f < savetest) board.cpu.run();
		std::vector<sh4::u8> s0, tmp;
		using clk = std::chrono::steady_clock;
		auto t0 = clk::now();
		board.save_state(s0);
		double save_ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
		const long script0 = script_field;
		std::vector<uint64_t> h[2];
		double load_ms = 0, run_ms[2] = {}, resave_ms = 0;
		for (int pass = 0; pass < 2; pass++)
		{
			if (pass)
			{
				auto t1 = clk::now();
				if (!board.load_state(s0.data(), s0.size())) { printf("savetest: the state didn't load\n"); return 1; }
				load_ms = std::chrono::duration<double, std::milli>(clk::now() - t1).count();
				f = savetest;
				script_field = script0;
			}
			for (uint32_t i = 0; i < savetest_fields; i++)
			{
				auto t2 = clk::now();
				board.cpu.run();
				run_ms[pass] += std::chrono::duration<double, std::milli>(clk::now() - t2).count();
				auto t3 = clk::now();
				board.save_state(tmp);
				resave_ms += std::chrono::duration<double, std::milli>(clk::now() - t3).count();
				// (VF4_SAVETEST_VERIFY: the paged save against a whole one, a page missed named)
				if (getenv("VF4_SAVETEST_VERIFY"))
				{
					std::vector<sh4::u8> whole;
					board.save_state(whole);
					for (size_t at = naomi2::Board::STATE_HEADER; at < whole.size(); at += 4096)
					{
						const size_t len = std::min<size_t>(4096, whole.size() - at);
						if (memcmp(&whole[at], &tmp[at], len) != 0)
						{
							printf("savetest: field %u: the paged save missed the page at state byte %zu\n", f, at);
							return 1;
						}
					}
				}
				h[pass].push_back(naomi2::state_hash(tmp.data() + naomi2::Board::STATE_HEADER, tmp.size() - naomi2::Board::STATE_HEADER));
				if (pass && h[1].back() != h[0][i])
				{
					printf("savetest: field %u differs after the load\n", savetest + i + 1);
					return 1;
				}
			}
		}
		printf("savetest: %u fields identical after the load; state %.1f MB, save %.1f ms, load %.1f ms, fields %.2f / %.2f ms each, saves %.2f ms each\n",
		       savetest_fields, s0.size() / 1048576.0, save_ms, load_ms, run_ms[0] / savetest_fields, run_ms[1] / savetest_fields, resave_ms / (2 * savetest_fields));
		return 0;
	}
	while (!chk.done)
	{
		board.cpu.run();
		if (!arm.ref.empty() && !arm.failed && arm.compared == arm.ref.size() / 8)
		{
			printf("%llu ARM instructions identical\n", (unsigned long long)arm.compared);
			chk.done = true;
		}
	}
	if (!chk.failed)
	{
		if (!chk.ref.empty())
			printf("%llu instructions identical\n", (unsigned long long)chk.index);
		if (!chk.ref_state.empty())
			printf("%u fields identical\n", chk.field);
	}
	if (!unmapped_file.empty())
	{
		FILE *f = fopen(unmapped_file.c_str(), "w");
		size_t n = 0;
		for (uint32_t i = 0; f && i < unmapped_seen.size(); i++)
			if (unmapped_seen[i])
				fprintf(f, "seed %08X unmapped %u\n", sh4rec::vf4_map.mirror | (i * 2), ufield), n++;
		if (f) fclose(f);
		printf("unmapped: %zu instructions written to %s\n", n, unmapped_file.c_str());
	}
	if (!mapfile.empty())
	{
		FILE *f = fopen(mapfile.c_str(), "w");
		if (f)
		{
			size_t n = 0;
			for (uint32_t m : mapc.mirrors) fprintf(f, "mirror %08X\n", m);
			for (uint32_t i = 0; i < mapc.ram_first.size(); i++)
				if (mapc.ram_first[i])
				{
					fprintf(f, "ran %08X %u %u\n", i * 2, (mapc.ram_first[i] >> 16) - 1, mapc.ram_first[i] & 0xFFFF);
					n++;
				}
			std::vector<std::pair<uint32_t, uint32_t>> v(mapc.other.begin(), mapc.other.end());
			std::sort(v.begin(), v.end());
			for (auto &e : v) fprintf(f, "rom %08X %u\n", e.first, e.second);
			n += v.size();
			for (uint32_t h = 0; h < mapc.seed_last.size(); h++)
				if (mapc.seed_last[h])
					mapc.seeds[0x0C000000 | h * 2] = {mapc.seed_kind[h], mapc.seed_last[h] - 1};
			std::vector<std::pair<uint32_t, std::pair<char, uint32_t>>> sv(mapc.seeds.begin(), mapc.seeds.end());
			std::sort(sv.begin(), sv.end());
			for (auto &e : sv) fprintf(f, "seed %08X %c %u\n", e.first, e.second.first, e.second.second);
			fclose(f);
			printf("map: %zu instructions run, %zu seeds\n", n, sv.size());
		}
	}
	if (use_rec)
	{
		printf("rec: %llu builds, %s, %zu instructions compiled in %.1f ms (%zu KB of code); entries %llu; interpreter: before the "
		       "first build %llu, waiting for quiet RAM %llu, outside %llu, unmapped %llu\n",
		       (unsigned long long)rec.builds, rec.enabled() ? "on" : "off", rec.stats.instructions, rec.stats.ms, rec.stats.code_bytes / 1024,
		       (unsigned long long)rec.entries, (unsigned long long)rec.interp_unbuilt,
		       (unsigned long long)rec.interp_disabled, (unsigned long long)rec.interp_outside,
		       (unsigned long long)rec.interp_unmapped);
		{
			sh4::u64 rounds = 0, skipped = 0, used = 0;
			size_t on = 0;
			for (auto &sp : rec.spins) { rounds += sp->rounds; skipped += sp->skipped; used += sp->proofs_used; on += !sp->disabled; }
			if (getenv("VF4_REC_SPINS"))
				for (auto &sp : rec.spins)
					if (sp->rounds > 1000 || sp->skipped || (sp->head & 0xFFFFF0) == 0x0E87B0)
						printf("  loop %08X: rounds %llu passes %u fails %u proofs %llu skipped %llu%s\n", sp->head,
						       (unsigned long long)sp->rounds, sp->passes, sp->fails, (unsigned long long)sp->proofs_used,
						       (unsigned long long)sp->skipped, sp->disabled ? " (off)" : "");
			printf("rec: %zu wait loops (%zu still tried); %llu rounds checked, %llu proofs reused, %llu rounds skipped\n",
			       rec.spins.size(), on, (unsigned long long)rounds, (unsigned long long)used, (unsigned long long)skipped);
		}
		sh4rec::print_profile(stdout);
		for (sh4::u32 a : rec.unmapped) printf("  unmapped %08X\n", a);
		// the code before the first unmapped address, as RAM holds it now, and whether each was compiled
		if (!rec.unmapped.empty() && rec.built())
		{
			const sh4::u32 u = rec.unmapped[0] & 0x1FFFFFF;
			for (sh4::u32 a = u - 24; a <= u + 4; a += 2)
			{
				sh4::u16 op;
				memcpy(&op, board.cpu.ram + a, 2);
				const bool lab = a >= rec.lo && a < rec.hi && rec.label.get((a - rec.lo) >> 1);
				printf("  %08X %04X %-28s %s\n", 0x0C000000 | a, op, sh4::info(op).name, lab ? "compiled" : "");
			}
		}
	}
	printf("registers not modelled yet (reads, writes):\n");
	std::map<u32, std::pair<u64, u64>> all;
	for (auto &kv : board.unknown_reads) all[kv.first].first = kv.second;
	for (auto &kv : board.unknown_writes) all[kv.first].second = kv.second;
	int shown = 0;
	for (auto &kv : all)
		if (shown++ < 40)
			printf("  %08x %llu %llu\n", kv.first, (unsigned long long)kv.second.first, (unsigned long long)kv.second.second);
	if (all.size() > 40) printf("  ... %zu in all\n", all.size());
	return chk.failed || arm.failed ? 1 : 0;
}
