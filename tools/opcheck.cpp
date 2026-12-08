// Compares our decoder's timing facts (src/sh4/sh4_decode.cpp) with the reference's for every opcode.
// The reference's facts come from the patched reference build: VF4OPS=FILE (docs/step2-core.md). The file is
// kept outside the repo. Prints each instruction form whose facts differ, with how many opcodes.
//   build/bin/opcheck optiming.txt
#include "../src/sh4/sh4.h"

#include <cstdio>
#include <map>
#include <string>

int main(int argc, char **argv)
{
	if (argc < 2) { fprintf(stderr, "usage: opcheck optiming.txt\n"); return 2; }
	FILE *f = fopen(argv[1], "r");
	if (!f) { perror(argv[1]); return 2; }
	char line[256];
	std::map<std::string, int> bad;
	std::map<std::string, std::string> example;
	int n = 0, wrong = 0;
	while (fgets(line, sizeof line, f))
	{
		unsigned op, issue; int unit, mem, fp; char form[200] = "";
		if (sscanf(line, "%x %u %d %d %d %199[^\n]", &op, &issue, &unit, &mem, &fp, form) < 5)
			continue;
		const sh4::OpInfo &i = sh4::info((sh4::u16)op);
		bool refMissing = std::string(form) == "missing";
		bool ourMissing = std::string(i.name) == "missing";
		n++;
		// The reference's HLE-BIOS trap runs only with its own BIOS; ours has no such opcode (sh4_decode.cpp)
		if ((refMissing && ourMissing) || std::string(form) == "reios_trap")
			continue;
		if (refMissing != ourMissing || i.issue != issue || i.unit != unit || i.memop != mem || i.fp != fp)
		{
			wrong++;
			char buf[300];
			snprintf(buf, sizeof buf, "ours %s: %u %d %d %d | ref %s: %u %d %d %d", i.name, i.issue, i.unit, i.memop,
			         i.fp, form, issue, unit, mem, fp);
			std::string key = std::string(i.name) + " / " + form;
			if (!bad[key]++)
				example[key] = buf;
		}
	}
	for (auto &kv : bad)
		printf("%6d  %s\n", kv.second, example[kv.first].c_str());
	printf("%d opcodes, %d differ (units: 0 MT 1 EX 2 BR 3 LS 4 FE 5 CO)\n", n, wrong);
	return wrong ? 1 : 0;
}
