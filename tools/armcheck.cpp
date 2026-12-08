// armcheck: our ARM7 against the reference's, one random instruction at a time.
//   armcheck REF.bin [--show N]
// REF.bin holds the reference's results for the cases of tools/armcase.h (made by a local harness around the
// reference's interpreter, docs/step2-core.md). For each case we set up the same state and memory, run the one
// instruction, and compare the whole register file, the mode and enables, the ticks and every memory write.
#include "../src/arm7/arm7.h"
#include "armcase.h"

#include <cstdio>
#include <cstdlib>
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

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2) { fprintf(stderr, "usage: armcheck REF.bin [--show N]\n"); return 2; }
	int show = 10;
	for (int i = 2; i < argc; i++)
		if (std::string(argv[i]) == "--show" && i + 1 < argc) show = atoi(argv[++i]);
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
		cpu.execute(c.op);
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
