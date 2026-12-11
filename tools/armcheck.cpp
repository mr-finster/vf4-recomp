// armcheck: our ARM7 against the reference's, one random instruction at a time.
//   armcheck REF.bin [--show N] [--jit]
//   armcheck --smc: the compiled code against the interpreter on a loop that rewrites one of its own words
// REF.bin holds the reference's results for the cases of tools/armcase.h (made by a local harness around the
// reference's interpreter, docs/step2-core.md). For each case we set up the same state and memory, run the one
// instruction, and compare the whole register file, the mode and enables, the ticks and every memory write.
// --jit: each instruction through its compiled code (src/arm7/arm7_jit.cpp) instead of the interpreter.
#include "../src/arm7/arm7.h"
#include "armcase.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct TestBus : arm7::Bus
{
	armcase::Memory *m = nullptr;
	arm7::u32 fetch32(arm7::u32 a) override { return m->read<arm7::u32>(a); }
	arm7::u8 read8(arm7::u32 a) override { return m->read<arm7::u8>(a); }
	arm7::u16 read16(arm7::u32 a) override { return m->read<arm7::u16>(a); }
	arm7::u32 read32(arm7::u32 a) override { return m->read<arm7::u32>(a); }
	void write8(arm7::u32 a, arm7::u8 v) override { m->write<arm7::u8>(a, v); }
	void write16(arm7::u32 a, arm7::u16 v) override { m->write<arm7::u16>(a, v); }
	void write32(arm7::u32 a, arm7::u32 v) override { m->write<arm7::u32>(a, v); }
};

const char *field_name(int k)
{
	static const char *names[] = {"mode", "irq_enable", "fiq_enable", "running", "ticks", "writes"};
	static char buf[32];
	if (k < 50) { snprintf(buf, sizeof buf, "r[%d]", k); return buf; }
	if (k < 56) return names[k - 50];
	snprintf(buf, sizeof buf, "write %d %s", (k - 56) / 2, (k & 1) ? "value" : "addr");
	return buf;
}

// A loop that rewrites a word inside itself each pass (add r2, #1 / #2 in turn), 4,000 passes, then a branch to
// itself: run() through compiled code (a changed word goes out, is interpreted, its chunk compiled again) and
// through the interpreter, 512 ticks at a time as the sound chip runs it; the register files, ticks and RAM compared
struct RamBus : arm7::Bus
{
	std::vector<uint8_t> mem = std::vector<uint8_t>(0x10000);
	RamBus()
	{
		code = mem.data(), code_mask = 0xFFFC, ram = mem.data(), ram_size = 0x10000, ram_addr_mask = 0xFFFF;
	}
	arm7::u32 at(arm7::u32 a) { arm7::u32 v; memcpy(&v, &mem[a & 0xFFFC], 4); return v; }
	arm7::u32 fetch32(arm7::u32 a) override { return at(a); }
	arm7::u8 read8(arm7::u32 a) override { return mem[a & 0xFFFF]; }
	arm7::u16 read16(arm7::u32 a) override { return (arm7::u16)at(a); }
	arm7::u32 read32(arm7::u32 a) override { return at(a); }
	void write8(arm7::u32 a, arm7::u8 v) override { mem[a & 0xFFFF] = v; }
	void write16(arm7::u32 a, arm7::u16 v) override { memcpy(&mem[a & 0xFFFE], &v, 2); }
	void write32(arm7::u32 a, arm7::u32 v) override { memcpy(&mem[a & 0xFFFC], &v, 4); }
};

int smc_test()
{
	static const uint32_t prog[] = {
		0xE3A00EFA,   // 00 mov r0, #4000
		0xE59F3074,   // 04 ldr r3, [pc, #0x74]    (0x80: add r2, r2, #1)
		0xE59F4074,   // 08 ldr r4, [pc, #0x74]    (0x84: add r2, r2, #2)
		0xE2822001,   // 0C add r2, r2, #1         (rewritten)
		0xE3100001,   // 10 tst r0, #1
		0x050F3010,   // 14 streq r3, [pc, #-0x10] (to 0x0C)
		0x150F4014,   // 18 strne r4, [pc, #-0x14]
		0xE2500001,   // 1C subs r0, r0, #1
		0x1AFFFFF9,   // 20 bne 0x0C
		0xEAFFFFFE,   // 24 b 0x24
	};
	RamBus bus[2];
	arm7::Cpu cpu[2];
	for (int k = 0; k < 2; k++)
	{
		memcpy(bus[k].mem.data(), prog, sizeof prog);
		const uint32_t a = 0xE2822001, b = 0xE2822002;
		memcpy(&bus[k].mem[0x80], &a, 4);
		memcpy(&bus[k].mem[0x84], &b, 4);
		cpu[k].bus = &bus[k];
		cpu[k].jit_on = k == 0;
		cpu[k].reset();
		cpu[k].enabled = true;
	}
	for (int i = 0; i < 4000; i++)
		for (int k = 0; k < 2; k++)
			cpu[k].run(512);
	bool same = cpu[0].ticks == cpu[1].ticks && bus[0].mem == bus[1].mem && cpu[0].r[2] == 5999;   // (1, then 1 and 2 in turn)
	for (int k = 0; k < arm7::R_COUNT; k++)
		same = same && cpu[0].r[k] == cpu[1].r[k];
	printf("smc: r2 %u / %u, pc %08x / %08x: %s\n", cpu[0].r[2], cpu[1].r[2], cpu[0].r[arm7::R_NEXT_PC], cpu[1].r[arm7::R_NEXT_PC],
	       same ? "the same" : "DIFFER");
	return same ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
	if (argc == 2 && std::string(argv[1]) == "--smc") return smc_test();
	if (argc < 2) { fprintf(stderr, "usage: armcheck REF.bin [--show N] [--jit] | --smc\n"); return 2; }
	int show = 10;
	bool jit = false;
	for (int i = 2; i < argc; i++)
	{
		if (std::string(argv[i]) == "--show" && i + 1 < argc) show = atoi(argv[++i]);
		else if (std::string(argv[i]) == "--jit") jit = true;
	}
	FILE *f = fopen(argv[1], "rb");
	if (!f) { perror(argv[1]); return 2; }
	std::vector<uint32_t> ref(armcase::REC_WORDS), mine(armcase::REC_WORDS);
	TestBus bus;
	arm7::Cpu cpu;
	cpu.bus = &bus;
	std::map<uint32_t, uint64_t> bad_by_form;   // (bits 20-27 << 4 | bits 4-7) -> count
	uint64_t n = 0, bad = 0;
	armcase::Case c;
	while (fread(ref.data(), 4, ref.size(), f) == ref.size())
	{
		armcase::make(n, c);
		armcase::Memory mem;
		mem.seed = c.mem_seed;
		bus.m = &mem;
		for (int k = 0; k < 50; k++) cpu.r[k] = c.r[k];
		cpu.mode = c.mode;
		cpu.irq_enable = c.irq;
		cpu.fiq_enable = c.fiq;
		cpu.fiq_line = c.line;
		cpu.enabled = true;
		cpu.ticks = 0;
		cpu.r[arm7::R_NEXT_PC] += 4;
		if (!jit)
			cpu.execute(c.op);
		else if (!cpu.jit_test(c.op))
		{
			fprintf(stderr, "armcheck: case %llu not compiled\n", (unsigned long long)n);
			return 2;
		}
		for (int k = 0; k < 50; k++) mine[k] = cpu.r[k];
		mine[50] = cpu.mode; mine[51] = cpu.irq_enable; mine[52] = cpu.fiq_enable; mine[53] = cpu.enabled;
		mine[54] = (uint32_t)cpu.ticks; mine[55] = mem.nwrites;
		for (int k = 0; k < armcase::MAX_WRITES * 2; k++) mine[56 + k] = mem.log[k];
		bool differs = false;
		for (int k = 0; k < armcase::REC_WORDS; k++)
		{
			if (k == 15 || k == 48 || k == 49) continue;   // the PC slot is rebuilt before every instruction
			if (ref[k] != mine[k]) { differs = true; break; }
		}
		if (differs)
		{
			bad++;
			bad_by_form[((c.op >> 16) & 0xFF0) | ((c.op >> 4) & 0xF)]++;
			if (show-- > 0)
			{
				printf("case %llu: op %08x mode %02x pc %08x\n", (unsigned long long)n, c.op, c.mode, c.r[46]);
				for (int k = 0; k < armcase::REC_WORDS; k++)
					if (k != 15 && k != 48 && k != 49 && ref[k] != mine[k])
						printf("  %-14s ref %08x ours %08x\n", field_name(k), ref[k], mine[k]);
			}
		}
		n++;
	}
	printf("%llu cases, %llu differ\n", (unsigned long long)n, (unsigned long long)bad);
	int shown = 0;
	for (auto &kv : bad_by_form)
		if (shown++ < 40)
			printf("  form %03x: %llu\n", kv.first, (unsigned long long)kv.second);
	return bad ? 1 : 0;
}
