// sndcheck: our AICA sound generator and DSP against the reference's, scenario by scenario.
//   sndcheck REF.bin [--show N] [--quiet] [--jit N] [--jit-fail]
// REF.bin holds the reference's word streams for the scenarios of tools/sndcase.h (made by a local harness around
// the reference's sound code, docs/step2-core.md). For each scenario we fill sound RAM the same way, run the same
// register writes, reads and samples, and compare every output sample, every value read back, the sound RAM
// writes and the register file.
#define AICA_SOUND_COVERAGE
#include "sndcase.h"
static sndcase::Recorder *g_rec;
#define AICA_SOUND_RAM_WRITE_HOOK(a, v) ::g_rec->ram_write(a, v)
#include "../src/naomi2/aica_sound.cpp"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

using sndcase::u8;
using sndcase::u16;
using sndcase::u32;
using sndcase::u64;

// The register file routing, as the AICA does it (src/naomi2/aica.cpp, which also owns the timers and
// interrupts left out here)
struct Bus
{
	naomi2::AicaSound &snd;
	u8 *regs;

	u32 read(u32 addr, u32 size)
	{
		if (addr >= 0x2800 && addr < 0x2818)
			snd.common_read(addr, size == 1);
		else if (addr >= 0x4000 && addr < 0x4580)
			return snd.dsp_reg_read(addr, size);
		u32 a = addr & ~(size - 1);
		return size == 1 ? regs[a] : (u32)(regs[a] | regs[a + 1] << 8);
	}
	void write(u32 addr, u32 size, u32 v)
	{
		u32 a = addr & ~(size - 1);
		auto store = [&] {
			regs[a] = (u8)v;
			if (size == 2) regs[a + 1] = (u8)(v >> 8);
		};
		if (addr < 0x2000)
		{
			store();
			snd.channel_write(addr >> 7, addr & 0x7F, size);
		}
		else if (addr < 0x2800)
			store();
		else if (addr < 0x2818)
		{
			for (u32 i = 0; i < size; i++)
			{
				regs[addr + i] = (u8)(v >> (8 * i));
				if (addr + i == 0x2804 || addr + i == 0x2805)
					snd.ring_buffer_changed();
			}
		}
		else if (addr >= 0x3000)
		{
			if (addr & 2)
				return;
			if (addr >= 0x4000 && addr < 0x4580)
			{
				snd.dsp_reg_write(addr, v, size);
				return;
			}
			store();
			snd.dsp_program_write(addr);
			if (size == 2)
				snd.dsp_program_write(addr + 1);
		}
	}
};

struct Where { u32 op; u32 sample; const char *what; };

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2) { fprintf(stderr, "usage: sndcheck REF.bin [--show N] [--quiet] [--jit N] [--jit-fail]\n"); return 2; }
	int show = 5;
	bool quiet = false;
	int jit_after = 64;
	bool jit_fail = false;
	for (int i = 2; i < argc; i++)
	{
		std::string a = argv[i];
		if (a == "--show" && i + 1 < argc) show = atoi(argv[++i]);
		else if (a == "--quiet") quiet = true;
		else if (a == "--jit" && i + 1 < argc) jit_after = atoi(argv[++i]);   // the DSP compiled after N passes (-1 never)
		else if (a == "--jit-fail") jit_fail = true;   // every compile failing: tried once a program, then interpreted
	}
	FILE *f = fopen(argv[1], "rb");
	if (!f) { perror(argv[1]); return 2; }

	static u8 regs[0x8000];
	std::vector<u8> aram(sndcase::SOUND_RAM_SIZE);
	naomi2::AicaSound snd;
	snd.regs = regs;
	snd.aram = &aram;
	snd.init();
	if (!getenv("VF4_DSP_NOJIT"))
		snd.dsp_jit_after = jit_after;
	snd.dsp_jit_fail = jit_fail;

	u32 head[3];
	if (fread(head, 4, 3, f) != 3 || head[0] != 0x31444E53)
	{
		fprintf(stderr, "%s: not a reference file\n", argv[1]);
		return 2;
	}
	u64 ref_tables = head[1] | (u64)head[2] << 32;
	if (ref_tables != snd.table_hash())
	{
		printf("tables differ: ref %016llx ours %016llx\n", (unsigned long long)ref_tables,
		       (unsigned long long)snd.table_hash());
		return 1;
	}

	u64 scenarios = 0, bad = 0, total_samples = 0, total_reads = 0, total_words = 0;
	std::vector<sndcase::Op> ops;
	std::vector<u32> ref;
	std::vector<Where> where;
	u32 rec_head[2];
	while (fread(rec_head, 4, 2, f) == 2)
	{
		u32 index = rec_head[0];
		ref.resize(rec_head[1]);
		if (fread(ref.data(), 4, ref.size(), f) != ref.size()) { fprintf(stderr, "truncated\n"); return 2; }

		sndcase::make(index, ops);
		sndcase::fill_ram(index, aram.data());
		memset(regs, 0, sizeof regs);
		snd.reset();
		sndcase::Recorder rec;
		g_rec = &rec;
		Bus bus{snd, regs};
		where.clear();
		u32 nsamples = 0;
		for (u32 k = 0; k < ops.size(); k++)
		{
			const sndcase::Op &op = ops[k];
			switch (op.kind)
			{
			case sndcase::WRITE:
				bus.write(op.addr, op.size, op.value);
				break;
			case sndcase::READ:
				rec.read(bus.read(op.addr, op.size));
				where.push_back({k, nsamples, "read"});
				total_reads++;
				break;
			case sndcase::SAMPLES:
				for (u32 i = 0; i < op.value; i++)
				{
					int16_t l, r;
					snd.sample(l, r);
					size_t before = rec.words.size();
					rec.sample(l, r, regs);
					where.push_back({k, nsamples, "sample L|R"});
					where.push_back({k, nsamples, "sound RAM writes"});
					if (rec.words.size() - before == 3) where.push_back({k, nsamples, "register file"});
					nsamples++;
				}
				break;
			}
		}
		rec.end(aram.data(), regs);
		where.push_back({(u32)ops.size(), nsamples, "sound RAM at end"});
		where.push_back({(u32)ops.size(), nsamples, "register file at end"});
		total_samples += nsamples;
		total_words += rec.words.size();

		size_t n = std::min(rec.words.size(), ref.size());
		size_t first = n;
		for (size_t i = 0; i < n; i++)
			if (rec.words[i] != ref[i]) { first = i; break; }
		if (first < n || rec.words.size() != ref.size())
		{
			bad++;
			if (show-- > 0)
			{
				if (first < n)
				{
					const Where &w = where[first];
					printf("scenario %u: first difference at word %zu (%s, op %u, sample %u): ref %08x ours %08x\n",
					       index, first, w.what, w.op, w.sample, ref[first], rec.words[first]);
					for (u32 k = w.op > 6 ? w.op - 6 : 0; k <= w.op && k < ops.size(); k++)
						printf("    op %u: %s size %u addr %04x value %x\n", k,
						       ops[k].kind == sndcase::WRITE ? "write" : ops[k].kind == sndcase::READ ? "read" : "samples",
						       ops[k].size, ops[k].addr, ops[k].value);
				}
				else
					printf("scenario %u: %zu words, reference has %zu\n", index, rec.words.size(), ref.size());
			}
		}
		scenarios++;
	}
	if (jit_fail)
	{
		// each program tried once at most, then interpreted (not tried again every pass)
		printf("compiles tried %llu, programs %llu\n", (unsigned long long)snd.dsp_jit_tries, (unsigned long long)snd.dsp_changes);
		if (snd.dsp_jit_tries > snd.dsp_changes) bad++;
	}
	printf("%llu scenarios, %llu samples, %llu reads, %llu words compared: %llu scenarios differ\n",
	       (unsigned long long)scenarios, (unsigned long long)total_samples, (unsigned long long)total_reads,
	       (unsigned long long)total_words, (unsigned long long)bad);
	if (!quiet)
	{
		printf("path coverage:\n");
		int missing = 0;
		for (int i = 0; i < COV_COUNT; i++)
		{
			printf("  %-22s %12llu%s\n", cov_names[i], (unsigned long long)cov_hits[i], cov_hits[i] ? "" : "   <- never");
			missing += cov_hits[i] == 0;
		}
		printf("%d of %d paths never taken\n", missing, (int)COV_COUNT);
	}
	return bad ? 1 : 0;
}
