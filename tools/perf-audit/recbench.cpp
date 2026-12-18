// recbench: the SH-4 recompiler timed on small hand-written SH-4 programs (no ROM): guest instructions a second on
// the interpreter and on the native code, and the native code's size. The programs are this file's own.
//   recbench [interp|rec] [workload] [million instructions]
#include "src/sh4/sh4.h"
#include "src/rec/sh4_rec.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace sh4;

namespace {

constexpr u32 BASE = 0x0C010000, DATA = 0x0C080000, STACK = 0x0C100000;

struct TestBus : Bus
{
	std::vector<u8> ram = std::vector<u8>(32 << 20);
	Cpu *cpu = nullptr;
	u64 slices = 0, stop_at = 0;
	u8 *p(u32 a) { return &ram[a & 0x1FFFFFF]; }
	u16 fetch16(u32 a) override { u16 v; memcpy(&v, p(a), 2); return v; }
	u8 read8(u32 a) override { return *p(a); }
	u16 read16(u32 a) override { u16 v; memcpy(&v, p(a), 2); return v; }
	u32 read32(u32 a) override { u32 v; memcpy(&v, p(a), 4); return v; }
	u64 read64(u32 a) override { u64 v; memcpy(&v, p(a), 8); return v; }
	void write8(u32 a, u8 v) override { *p(a) = v; }
	void write16(u32 a, u16 v) override { memcpy(p(a), &v, 2); }
	void write32(u32 a, u32 v) override { memcpy(p(a), &v, 4); }
	void write64(u32 a, u64 v) override { memcpy(p(a), &v, 8); }
	void storeQueue(u32, const u32[8]) override {}
	void sliceEnd() override { if (++slices >= stop_at) cpu->stop(); }
};

// A small assembler: labels, literal pools, the forms the workloads use
struct Asm
{
	std::vector<u16> code;
	u32 org;
	std::map<std::string, u32> labels;
	struct Fix { size_t at; std::string label; int kind; };   // 0: 8-bit branch, 1: 12-bit branch, 2: literal (label's address)
	std::vector<Fix> fixes;
	struct Lit { size_t at; u32 value; std::string label; };
	std::vector<Lit> lits;
	std::vector<u32> seeds;
	explicit Asm(u32 o) : org(o) {}
	u32 pc() const { return org + (u32)code.size() * 2; }
	void w(u16 v) { code.push_back(v); }
	void label(const std::string &n, bool seed = false) { labels[n] = pc(); if (seed) seeds.push_back(pc()); }
	// integer
	void movi(int n, int imm) { w(0xE000 | n << 8 | (imm & 0xFF)); }
	void mov(int m, int n) { w(0x6003 | n << 8 | m << 4); }
	void add(int m, int n) { w(0x300C | n << 8 | m << 4); }
	void addi(int imm, int n) { w(0x7000 | n << 8 | (imm & 0xFF)); }
	void sub(int m, int n) { w(0x3008 | n << 8 | m << 4); }
	void cmpeq(int m, int n) { w(0x3000 | n << 8 | m << 4); }
	void cmpgt(int m, int n) { w(0x3007 | n << 8 | m << 4); }
	void cmpge(int m, int n) { w(0x3003 | n << 8 | m << 4); }
	void cmphi(int m, int n) { w(0x3006 | n << 8 | m << 4); }
	void tst(int m, int n) { w(0x2008 | n << 8 | m << 4); }
	void and_(int m, int n) { w(0x2009 | n << 8 | m << 4); }
	void xor_(int m, int n) { w(0x200A | n << 8 | m << 4); }
	void or_(int m, int n) { w(0x200B | n << 8 | m << 4); }
	void dt(int n) { w(0x4010 | n << 8); }
	void shll2(int n) { w(0x4008 | n << 8); }
	void shlr2(int n) { w(0x4009 | n << 8); }
	void shll(int n) { w(0x4000 | n << 8); }
	void shlr(int n) { w(0x4001 | n << 8); }
	void extub(int m, int n) { w(0x600C | n << 8 | m << 4); }
	void extsw(int m, int n) { w(0x600F | n << 8 | m << 4); }
	void mull(int m, int n) { w(0x0007 | n << 8 | m << 4); }
	void stsmacl(int n) { w(0x001A | n << 8); }
	void nop() { w(0x0009); }
	// memory
	void ldl(int m, int d, int n) { w(0x5000 | n << 8 | m << 4 | (d / 4)); }   // mov.l @(d,Rm),Rn
	void stl(int m, int n, int d) { w(0x1000 | n << 8 | m << 4 | (d / 4)); }   // mov.l Rm,@(d,Rn)
	void ldl0(int m, int n) { w(0x6002 | n << 8 | m << 4); }
	void stl0(int m, int n) { w(0x2002 | n << 8 | m << 4); }
	void ldlp(int m, int n) { w(0x6006 | n << 8 | m << 4); }                   // mov.l @Rm+,Rn
	void push(int m) { w(0x2006 | 15 << 8 | m << 4); }                          // mov.l Rm,@-R15
	void pop(int n) { w(0x6006 | n << 8 | 15 << 4); }
	void ldbp(int m, int n) { w(0x6004 | n << 8 | m << 4); }                   // mov.b @Rm+,Rn
	void stb0(int m, int n) { w(0x2000 | n << 8 | m << 4); }
	void ldw0(int m, int n) { w(0x6001 | n << 8 | m << 4); }
	void stw0(int m, int n) { w(0x2001 | n << 8 | m << 4); }
	void pushpr() { w(0x4F22); }
	void poppr() { w(0x4F26); }
	// flow
	void bf(const std::string &l) { fixes.push_back({code.size(), l, 0}); w(0x8B00); }
	void bt(const std::string &l) { fixes.push_back({code.size(), l, 0}); w(0x8900); }
	void bfs(const std::string &l) { fixes.push_back({code.size(), l, 0}); w(0x8F00); }
	void bts(const std::string &l) { fixes.push_back({code.size(), l, 0}); w(0x8D00); }
	void bra(const std::string &l) { fixes.push_back({code.size(), l, 1}); w(0xA000); }
	void jsr(int n) { w(0x400B | n << 8); seeds.push_back(pc() + 2); }          // (its return: a seed, as the map has rts targets)
	void rts() { w(0x000B); }
	void jmp(int n) { w(0x402B | n << 8); }
	// literals: mov.l @(disp,PC),Rn with the value placed at the next pool()
	void lit(int n, u32 v) { lits.push_back({code.size(), v, ""}); w(0xD000 | n << 8); }
	void lita(int n, const std::string &l) { lits.push_back({code.size(), 0, l}); w(0xD000 | n << 8); }
	std::vector<std::pair<size_t, std::string>> pool_labels;
	void pool()
	{
		if (code.size() & 1) nop();
		for (Lit &l : lits)
		{
			const u32 at = org + (u32)l.at * 2, here = pc();
			const u32 d = (here - ((at & ~3u) + 4)) / 4;
			if (d > 255) { fprintf(stderr, "literal too far\n"); exit(1); }
			code[l.at] |= d;
			if (!l.label.empty()) pool_labels.push_back({code.size(), l.label});
			w(l.value & 0xFFFF); w(l.value >> 16);
		}
		lits.clear();
	}
	// FPU
	void fmov_ld(int m, int n) { w(0xF008 | n << 8 | m << 4); }     // fmov.s @Rm,FRn
	void fmov_ldp(int m, int n) { w(0xF009 | n << 8 | m << 4); }    // fmov.s @Rm+,FRn
	void fmov_st(int m, int n) { w(0xF00A | n << 8 | m << 4); }     // fmov.s FRm,@Rn
	void fmov(int m, int n) { w(0xF00C | n << 8 | m << 4); }
	void fadd(int m, int n) { w(0xF000 | n << 8 | m << 4); }
	void fsub(int m, int n) { w(0xF001 | n << 8 | m << 4); }
	void fmul(int m, int n) { w(0xF002 | n << 8 | m << 4); }
	void fdiv(int m, int n) { w(0xF003 | n << 8 | m << 4); }
	void fcmpgt(int m, int n) { w(0xF005 | n << 8 | m << 4); }
	void fmac(int m, int n) { w(0xF00E | n << 8 | m << 4); }
	void fipr(int vm, int vn) { w(0xF0ED | vn << 10 | vm << 8); }
	void ftrv(int vn) { w(0xF1FD | vn << 10); }
	void fsqrt(int n) { w(0xF06D | n << 8); }
	void fneg(int n) { w(0xF04D | n << 8); }
	void float_(int n) { w(0xF02D | n << 8); }
	void ftrc(int n) { w(0xF03D | n << 8); }
	void ldsfpul(int m) { w(0x405A | m << 8); }
	void stsfpul(int n) { w(0x005A | n << 8); }

	void finish(u8 *ram)
	{
		pool();
		for (auto &[at, l] : pool_labels)
		{
			const u32 v = labels.at(l);
			code[at] = v & 0xFFFF; code[at + 1] = v >> 16;
		}
		for (Fix &f : fixes)
		{
			const u32 at = org + (u32)f.at * 2, to = labels.at(f.label);
			const int d = ((int)to - (int)(at + 4)) / 2;
			if (f.kind == 0) { if (d < -128 || d > 127) { fprintf(stderr, "branch too far: %s\n", f.label.c_str()); exit(1); } code[f.at] |= d & 0xFF; }
			else code[f.at] |= d & 0xFFF;
		}
		memcpy(ram + (org & 0x1FFFFFF), code.data(), code.size() * 2);
	}
};

// W1 "logic": game-logic shaped code: a loop over 16 records of 32 bytes, a call for each, fields loaded, compared,
// clamped and stored, registers pushed and popped, pointers from literal pools
void w_logic(Asm &a)
{
	a.label("start", true);
	a.lit(15, STACK);
	a.label("outer");
	a.lita(8, "update");
	a.lit(9, DATA);
	a.movi(10, 16);
	a.label("each");
	a.jsr(8);
	a.mov(9, 4);                 // (slot) r4 = the record
	a.addi(32, 9);
	a.dt(10);
	a.bf("each");
	a.bra("outer");
	a.nop();
	a.pool();
	// update(r4 = record): { pos += vel; if (pos > limit) { pos = limit; vel = -vel; flags |= 1 } ; timer--; if (!timer) { timer = 60; count++ } ; sum = helper(a, b) }
	a.label("update", true);
	a.push(14); a.push(13); a.push(12);
	a.pushpr();
	a.mov(4, 14);
	a.ldl(14, 0, 1);             // pos
	a.ldl(14, 4, 2);             // vel
	a.ldl(14, 8, 3);             // limit
	a.add(2, 1);
	a.cmpgt(3, 1);
	a.bf("in_range");
	a.mov(3, 1);
	a.movi(0, 0);
	a.sub(2, 0);
	a.stl(0, 14, 4);
	a.ldl(14, 12, 0);
	a.movi(5, 1);
	a.or_(5, 0);
	a.stl(0, 14, 12);
	a.label("in_range");
	a.stl(1, 14, 0);
	a.ldl(14, 16, 12);           // timer
	a.dt(12);
	a.bf("no_wrap");
	a.movi(12, 60);
	a.ldl(14, 20, 0);
	a.addi(1, 0);
	a.stl(0, 14, 20);
	a.label("no_wrap");
	a.stl(12, 14, 16);
	a.lita(13, "helper");
	a.ldl(14, 0, 4);
	a.jsr(13);
	a.ldl(14, 20, 5);            // (slot)
	a.stl(0, 14, 24);
	a.poppr();
	a.pop(12); a.pop(13);
	a.rts();
	a.pop(14);                   // (slot)
	a.pool();
	// helper(r4, r5): a few shifts, a table byte, a multiply
	a.label("helper", true);
	a.mov(4, 0);
	a.shlr2(0);
	a.xor_(5, 0);
	a.extub(0, 1);
	a.lit(2, DATA + 0x1000);
	a.add(1, 2);
	a.w(0x6000 | 3 << 8 | 2 << 4);   // mov.b @r2,r3
	a.mull(3, 0);
	a.stsmacl(0);
	a.tst(0, 0);
	a.bt("zero");
	a.addi(3, 0);
	a.label("zero");
	a.rts();
	a.add(4, 0);                 // (slot)
	a.pool();
}

// W2 "fpu": vector work: 64 points of 4 floats through a 3x4 matrix by hand (fmul, fadd, fmac), a dot product, a compare
void w_fpu(Asm &a)
{
	a.label("start", true);
	a.lit(15, STACK);
	a.label("outer");
	a.lit(4, DATA + 0x2000);     // points in
	a.lit(5, DATA + 0x4000);     // points out
	a.lit(6, DATA + 0x6000);     // the matrix: 12 floats
	a.movi(7, 64);
	a.label("point");
	a.fmov_ldp(4, 4);            // x y z w
	a.fmov_ldp(4, 5);
	a.fmov_ldp(4, 6);
	a.fmov_ldp(4, 7);
	a.mov(6, 1);
	for (int row = 0; row < 3; row++)
	{
		a.fmov_ldp(1, 0);        // m0
		a.fmov(4, 8 + row);
		a.fmul(0, 8 + row);      // x * m0
		a.fmov_ldp(1, 0);
		a.fmac(5, 8 + row);      // += m1 * y
		a.fmov_ldp(1, 0);
		a.fmac(6, 8 + row);
		a.fmov_ldp(1, 0);
		a.fadd(0, 8 + row);      // + m3
	}
	a.fmov(8, 0); a.fmov(9, 1); a.fmov(10, 2);
	a.fmul(0, 0); a.fmul(1, 1); a.fmul(2, 2);
	a.fadd(1, 0); a.fadd(2, 0);  // length squared in fr0
	a.fcmpgt(7, 0);              // > w ?
	a.bf("near");
	a.fneg(10);
	a.label("near");
	a.fmov_st(8, 5); a.addi(4, 5);
	a.fmov_st(9, 5); a.addi(4, 5);
	a.fmov_st(10, 5); a.addi(4, 5);
	a.fmov_st(0, 5); a.addi(4, 5);
	a.dt(7);
	a.bf("point");
	a.bra("outer");
	a.nop();
	a.pool();
}

// W3 "copy": a byte loop and a word loop (copy with a sum), the tightest kind of loop a game has
void w_copy(Asm &a)
{
	a.label("start", true);
	a.lit(15, STACK);
	a.label("outer");
	a.lit(4, DATA + 0x8000);
	a.lit(5, DATA + 0xA000);
	a.lit(6, 1024);
	a.movi(0, 0);
	a.label("bytes");
	a.ldbp(4, 1);
	a.add(1, 0);
	a.stb0(1, 5);
	a.addi(1, 5);
	a.dt(6);
	a.bf("bytes");
	a.lit(4, DATA + 0x8000);
	a.lit(5, DATA + 0xC000);
	a.lit(6, 256);
	a.label("words");
	a.ldlp(4, 1);
	a.add(1, 0);
	a.stl0(1, 5);
	a.addi(4, 5);
	a.dt(6);
	a.bf("words");
	a.lit(2, DATA + 0xE000);
	a.stl0(0, 2);
	a.bra("outer");
	a.nop();
	a.pool();
}

// W4 "big:K": W1's update and helper, K copies of each at their own addresses, called one after another: the same
// work with a hot code footprint K times as large (a game's: thousands of instructions a frame, not sixty)
void w_update(Asm &a, const std::string &k);
void w_big(Asm &a, int K, int R)
{
	a.label("start", true);
	a.lit(15, STACK);
	a.label("outer", true);
	for (int k = 0; k < K; k++)
	{
		// (R > 1: each copy called R times running, as a game's loops go round)
		if (R > 1) { a.lit(11, (u32)R); a.label("again" + std::to_string(k)); }
		a.lita(8, "update" + std::to_string(k));
		a.lit(4, DATA + (k % 16) * 32);
		a.jsr(8);
		a.nop();
		if (R > 1) { a.dt(11); a.bf("again" + std::to_string(k)); }
		if (k % 16 == 15) { a.bra("skip" + std::to_string(k)); a.nop(); a.pool(); a.label("skip" + std::to_string(k)); }
	}
	a.lita(0, "outer");
	a.jmp(0);
	a.nop();
	a.pool();
	for (int k = 0; k < K; k++) w_update(a, std::to_string(k));
}
void w_update(Asm &a, const std::string &k)
{
	a.label("update" + k, true);
	a.push(14); a.push(13); a.push(12);
	a.pushpr();
	a.mov(4, 14);
	a.ldl(14, 0, 1);
	a.ldl(14, 4, 2);
	a.ldl(14, 8, 3);
	a.add(2, 1);
	a.cmpgt(3, 1);
	a.bf("in_range" + k);
	a.mov(3, 1);
	a.movi(0, 0);
	a.sub(2, 0);
	a.stl(0, 14, 4);
	a.ldl(14, 12, 0);
	a.movi(5, 1);
	a.or_(5, 0);
	a.stl(0, 14, 12);
	a.label("in_range" + k);
	a.stl(1, 14, 0);
	a.ldl(14, 16, 12);
	a.dt(12);
	a.bf("no_wrap" + k);
	a.movi(12, 60);
	a.ldl(14, 20, 0);
	a.addi(1, 0);
	a.stl(0, 14, 20);
	a.label("no_wrap" + k);
	a.stl(12, 14, 16);
	a.lita(13, "helper" + k);
	a.ldl(14, 0, 4);
	a.jsr(13);
	a.ldl(14, 20, 5);
	a.stl(0, 14, 24);
	a.poppr();
	a.pop(12); a.pop(13);
	a.rts();
	a.pop(14);
	a.pool();
	a.label("helper" + k, true);
	a.mov(4, 0);
	a.shlr2(0);
	a.xor_(5, 0);
	a.extub(0, 1);
	a.lit(2, DATA + 0x1000);
	a.add(1, 2);
	a.w(0x6000 | 3 << 8 | 2 << 4);
	a.mull(3, 0);
	a.stsmacl(0);
	a.tst(0, 0);
	a.bt("zero" + k);
	a.addi(3, 0);
	a.label("zero" + k);
	a.rts();
	a.add(4, 0);
	a.pool();
}

} // namespace

int main(int argc, char **argv)
{
	const std::string mode = argc > 1 ? argv[1] : "rec", wl = argc > 2 ? argv[2] : "logic";
	const double millions = argc > 3 ? atof(argv[3]) : 300;
	TestBus bus;
	Cpu cpu;
	cpu.bus = &bus;
	cpu.ram = bus.ram.data();
	bus.cpu = &cpu;
	cpu.reset();
	// data: records, a byte table, points, a matrix, bytes
	u32 seed = 12345;
	auto rnd = [&] { seed = seed * 1664525 + 1013904223; return seed >> 8; };
	for (int i = 0; i < 16; i++)
	{
		u32 rec[8] = {rnd() % 1000, rnd() % 7 + 1, 2000 + rnd() % 500, 0, rnd() % 50 + 1, 0, 0, 0};
		memcpy(bus.p(DATA + i * 32), rec, 32);
	}
	for (int i = 0; i < 256; i++) *bus.p(DATA + 0x1000 + i) = (u8)(rnd() | 1);
	for (int i = 0; i < 64 * 4; i++) { float f = (float)(rnd() % 2000) / 100.f - 10.f; memcpy(bus.p(DATA + 0x2000 + i * 4), &f, 4); }
	for (int i = 0; i < 12; i++) { float f = (float)(rnd() % 200) / 100.f - 1.f; memcpy(bus.p(DATA + 0x6000 + i * 4), &f, 4); }
	for (int i = 0; i < 1024; i++) *bus.p(DATA + 0x8000 + i) = (u8)rnd();

	Asm a(BASE);
	if (wl == "logic") w_logic(a);
	else if (wl == "fpu") w_fpu(a);
	else if (wl == "copy") w_copy(a);
	else if (wl.rfind("big:", 0) == 0) w_big(a, atoi(wl.c_str() + 4), strchr(wl.c_str() + 4, ':') ? atoi(strchr(wl.c_str() + 4, ':') + 1) : 1);
	else { fprintf(stderr, "workload: logic, fpu, copy or big:K\n"); return 2; }
	a.finish(bus.ram.data());
	cpu.s.pc = BASE;
	cpu.set_fpscr(0x00040001);

	sh4rec::Map map{0x0C000000, a.seeds.data(), a.seeds.size()};
	sh4rec::Rec rec(map);
	if (mode == "rec")
	{
		if (!rec.build(cpu)) { fprintf(stderr, "build failed\n"); return 1; }
		cpu.rec = &rec;
		if (getenv("RECBENCH_DUMP"))
		{
			// the native code, for a disassembler: the bytes, and each instruction's offset
			uintptr_t first = ~(uintptr_t)0;
			rec.label.each([&](size_t, uintptr_t l) { if (l < first) first = l; return true; });
			FILE *f = fopen(getenv("RECBENCH_DUMP"), "wb");
			fwrite((void *)first, 1, rec.stats.code_bytes, f);
			fclose(f);
			rec.label.each([&](size_t i, uintptr_t l) {
				u16 op; memcpy(&op, bus.p(BASE + (u32)i * 2 + (rec.lo - (BASE & 0x1FFFFFF))), 2);
				printf("label %08X op %04X at +0x%zx\n", 0x0C000000 | (rec.lo + (u32)i * 2), op, (size_t)(l - first));
				return true;
			});
		}
	}
	// warm up, then time
	const u64 slices = (u64)(millions * 1e6 / 300);   // (a slice: some 300-450 instructions)
	bus.stop_at = bus.slices + slices / 10;
	cpu.run();
	const u64 i0 = cpu.s.instructions;
	bus.stop_at = bus.slices + slices;
	auto t0 = std::chrono::steady_clock::now();
	cpu.run();
	const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	const u64 n = cpu.s.instructions - i0;
	// a hash of what the program left, so two builds can be seen to have run the same
	u64 h = 1469598103934665603ull;
	for (u32 i = 0; i < 0x10000; i++) h = (h ^ *bus.p(DATA + i)) * 1099511628211ull;
	for (u32 r : cpu.s.r) h = (h ^ r) * 1099511628211ull;
	h = (h ^ cpu.s.pc ^ (u64)cpu.s.cycle_counter << 32) * 1099511628211ull;
	h = (h ^ cpu.s.instructions) * 1099511628211ull;
	printf("%-6s %-8s %7.1f M instructions, %6.3f s, %6.2f ns each, %7.1f MIPS  state %016llX", mode.c_str(), wl.c_str(), n / 1e6, s,
	       s * 1e9 / n, n / s / 1e6, (unsigned long long)h);
	if (mode == "rec")
		printf("  [%zu instr, %zu native, %zu bytes: %.0f a instr; entries %llu, handler-run %llu]", rec.stats.instructions,
		       rec.stats.native, rec.stats.code_bytes, (double)rec.stats.code_bytes / rec.stats.instructions,
		       (unsigned long long)rec.entries, (unsigned long long)(rec.interp_outside + rec.interp_unmapped));
	printf("\n");
	return 0;
}
