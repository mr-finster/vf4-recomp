// gdinfo: lists a GD-ROM CHD's tracks and loads a GD-ROM set's game the way the DIMM board does, printing what it
// found (sizes and header text only; nothing from the disc is written anywhere).
//
//   gdinfo ~/Downloads/vf4-roms/vf4tuned.zip
#include "../src/naomi2/gdrom.h"

#include <cctype>
#include <cstdio>

using namespace naomi2;

int main(int argc, char **argv)
{
	if (argc < 2) { fprintf(stderr, "usage: gdinfo SET.zip\n"); return 2; }
	std::string err;
	std::vector<uint8_t> g = gdrom_load_game(argv[1], err);
	if (g.empty()) { fprintf(stderr, "gdinfo: %s\n", err.c_str()); return 3; }
	printf("game image: %zu bytes (%.1f MB)\nheader: ", g.size(), g.size() / 1048576.0);
	for (int i = 0; i < 48; i++) putchar(isprint(g[i]) ? g[i] : '.');
	printf("\ntitle:  ");
	for (int i = 0x30; i < 0x50; i++) putchar(isprint(g[i]) ? g[i] : '.');
	printf("\n");
	return 0;
}
