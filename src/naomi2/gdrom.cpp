// The GD-ROM DIMM board's start-up load (gdrom.h).
//
// The file lookup on the disc, the PIC's layout (file name and key) and the DES routine follow MAME's naomigd.cpp:
// license:BSD-3-Clause
// copyright-holders:Olivier Galibert
#include "gdrom.h"
#include "romset.h"

extern "C" {
#include <libchdr/cdrom.h>
#include <libchdr/chd.h>
}

#include <bit>
#include <cstdio>
#include <cstring>
#include <memory>

namespace naomi2 {

namespace {

inline uint32_t u32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
inline uint64_t u64le(const uint8_t *p) { return (uint64_t)u32le(p) | (uint64_t)u32le(p + 4) << 32; }

// --- DES (MAME naomigd.cpp, BSD-3-Clause, Olivier Galibert) ---
const uint32_t DES_LEFTSWAP[] = {
	0x00000000, 0x00000001, 0x00000100, 0x00000101, 0x00010000, 0x00010001, 0x00010100, 0x00010101,
	0x01000000, 0x01000001, 0x01000100, 0x01000101, 0x01010000, 0x01010001, 0x01010100, 0x01010101};
const uint32_t DES_RIGHTSWAP[] = {
	0x00000000, 0x01000000, 0x00010000, 0x01010000, 0x00000100, 0x01000100, 0x00010100, 0x01010100,
	0x00000001, 0x01000001, 0x00010001, 0x01010001, 0x00000101, 0x01000101, 0x00010101, 0x01010101};
const uint32_t DES_SBOX1[] = {
	0x00808200, 0x00000000, 0x00008000, 0x00808202, 0x00808002, 0x00008202, 0x00000002, 0x00008000,
	0x00000200, 0x00808200, 0x00808202, 0x00000200, 0x00800202, 0x00808002, 0x00800000, 0x00000002,
	0x00000202, 0x00800200, 0x00800200, 0x00008200, 0x00008200, 0x00808000, 0x00808000, 0x00800202,
	0x00008002, 0x00800002, 0x00800002, 0x00008002, 0x00000000, 0x00000202, 0x00008202, 0x00800000,
	0x00008000, 0x00808202, 0x00000002, 0x00808000, 0x00808200, 0x00800000, 0x00800000, 0x00000200,
	0x00808002, 0x00008000, 0x00008200, 0x00800002, 0x00000200, 0x00000002, 0x00800202, 0x00008202,
	0x00808202, 0x00008002, 0x00808000, 0x00800202, 0x00800002, 0x00000202, 0x00008202, 0x00808200,
	0x00000202, 0x00800200, 0x00800200, 0x00000000, 0x00008002, 0x00008200, 0x00000000, 0x00808002};
const uint32_t DES_SBOX2[] = {
	0x40084010, 0x40004000, 0x00004000, 0x00084010, 0x00080000, 0x00000010, 0x40080010, 0x40004010,
	0x40000010, 0x40084010, 0x40084000, 0x40000000, 0x40004000, 0x00080000, 0x00000010, 0x40080010,
	0x00084000, 0x00080010, 0x40004010, 0x00000000, 0x40000000, 0x00004000, 0x00084010, 0x40080000,
	0x00080010, 0x40000010, 0x00000000, 0x00084000, 0x00004010, 0x40084000, 0x40080000, 0x00004010,
	0x00000000, 0x00084010, 0x40080010, 0x00080000, 0x40004010, 0x40080000, 0x40084000, 0x00004000,
	0x40080000, 0x40004000, 0x00000010, 0x40084010, 0x00084010, 0x00000010, 0x00004000, 0x40000000,
	0x00004010, 0x40084000, 0x00080000, 0x40000010, 0x00080010, 0x40004010, 0x40000010, 0x00080010,
	0x00084000, 0x00000000, 0x40004000, 0x00004010, 0x40000000, 0x40080010, 0x40084010, 0x00084000};
const uint32_t DES_SBOX3[] = {
	0x00000104, 0x04010100, 0x00000000, 0x04010004, 0x04000100, 0x00000000, 0x00010104, 0x04000100,
	0x00010004, 0x04000004, 0x04000004, 0x00010000, 0x04010104, 0x00010004, 0x04010000, 0x00000104,
	0x04000000, 0x00000004, 0x04010100, 0x00000100, 0x00010100, 0x04010000, 0x04010004, 0x00010104,
	0x04000104, 0x00010100, 0x00010000, 0x04000104, 0x00000004, 0x04010104, 0x00000100, 0x04000000,
	0x04010100, 0x04000000, 0x00010004, 0x00000104, 0x00010000, 0x04010100, 0x04000100, 0x00000000,
	0x00000100, 0x00010004, 0x04010104, 0x04000100, 0x04000004, 0x00000100, 0x00000000, 0x04010004,
	0x04000104, 0x00010000, 0x04000000, 0x04010104, 0x00000004, 0x00010104, 0x00010100, 0x04000004,
	0x04010000, 0x04000104, 0x00000104, 0x04010000, 0x00010104, 0x00000004, 0x04010004, 0x00010100};
const uint32_t DES_SBOX4[] = {
	0x80401000, 0x80001040, 0x80001040, 0x00000040, 0x00401040, 0x80400040, 0x80400000, 0x80001000,
	0x00000000, 0x00401000, 0x00401000, 0x80401040, 0x80000040, 0x00000000, 0x00400040, 0x80400000,
	0x80000000, 0x00001000, 0x00400000, 0x80401000, 0x00000040, 0x00400000, 0x80001000, 0x00001040,
	0x80400040, 0x80000000, 0x00001040, 0x00400040, 0x00001000, 0x00401040, 0x80401040, 0x80000040,
	0x00400040, 0x80400000, 0x00401000, 0x80401040, 0x80000040, 0x00000000, 0x00000000, 0x00401000,
	0x00001040, 0x00400040, 0x80400040, 0x80000000, 0x80401000, 0x80001040, 0x80001040, 0x00000040,
	0x80401040, 0x80000040, 0x80000000, 0x00001000, 0x80400000, 0x80001000, 0x00401040, 0x80400040,
	0x80001000, 0x00001040, 0x00400000, 0x80401000, 0x00000040, 0x00400000, 0x00001000, 0x00401040};
const uint32_t DES_SBOX5[] = {
	0x00000080, 0x01040080, 0x01040000, 0x21000080, 0x00040000, 0x00000080, 0x20000000, 0x01040000,
	0x20040080, 0x00040000, 0x01000080, 0x20040080, 0x21000080, 0x21040000, 0x00040080, 0x20000000,
	0x01000000, 0x20040000, 0x20040000, 0x00000000, 0x20000080, 0x21040080, 0x21040080, 0x01000080,
	0x21040000, 0x20000080, 0x00000000, 0x21000000, 0x01040080, 0x01000000, 0x21000000, 0x00040080,
	0x00040000, 0x21000080, 0x00000080, 0x01000000, 0x20000000, 0x01040000, 0x21000080, 0x20040080,
	0x01000080, 0x20000000, 0x21040000, 0x01040080, 0x20040080, 0x00000080, 0x01000000, 0x21040000,
	0x21040080, 0x00040080, 0x21000000, 0x21040080, 0x01040000, 0x00000000, 0x20040000, 0x21000000,
	0x00040080, 0x01000080, 0x20000080, 0x00040000, 0x00000000, 0x20040000, 0x01040080, 0x20000080};
const uint32_t DES_SBOX6[] = {
	0x10000008, 0x10200000, 0x00002000, 0x10202008, 0x10200000, 0x00000008, 0x10202008, 0x00200000,
	0x10002000, 0x00202008, 0x00200000, 0x10000008, 0x00200008, 0x10002000, 0x10000000, 0x00002008,
	0x00000000, 0x00200008, 0x10002008, 0x00002000, 0x00202000, 0x10002008, 0x00000008, 0x10200008,
	0x10200008, 0x00000000, 0x00202008, 0x10202000, 0x00002008, 0x00202000, 0x10202000, 0x10000000,
	0x10002000, 0x00000008, 0x10200008, 0x00202000, 0x10202008, 0x00200000, 0x00002008, 0x10000008,
	0x00200000, 0x10002000, 0x10000000, 0x00002008, 0x10000008, 0x10202008, 0x00202000, 0x10200000,
	0x00202008, 0x10202000, 0x00000000, 0x10200008, 0x00000008, 0x00002000, 0x10200000, 0x00202008,
	0x00002000, 0x00200008, 0x10002008, 0x00000000, 0x10202000, 0x10000000, 0x00200008, 0x10002008};
const uint32_t DES_SBOX7[] = {
	0x00100000, 0x02100001, 0x02000401, 0x00000000, 0x00000400, 0x02000401, 0x00100401, 0x02100400,
	0x02100401, 0x00100000, 0x00000000, 0x02000001, 0x00000001, 0x02000000, 0x02100001, 0x00000401,
	0x02000400, 0x00100401, 0x00100001, 0x02000400, 0x02000001, 0x02100000, 0x02100400, 0x00100001,
	0x02100000, 0x00000400, 0x00000401, 0x02100401, 0x00100400, 0x00000001, 0x02000000, 0x00100400,
	0x02000000, 0x00100400, 0x00100000, 0x02000401, 0x02000401, 0x02100001, 0x02100001, 0x00000001,
	0x00100001, 0x02000000, 0x02000400, 0x00100000, 0x02100400, 0x00000401, 0x00100401, 0x02100400,
	0x00000401, 0x02000001, 0x02100401, 0x02100000, 0x00100400, 0x00000000, 0x00000001, 0x02100401,
	0x00000000, 0x00100401, 0x02100000, 0x00000400, 0x02000001, 0x02000400, 0x00000400, 0x00100001};
const uint32_t DES_SBOX8[] = {
	0x08000820, 0x00000800, 0x00020000, 0x08020820, 0x08000000, 0x08000820, 0x00000020, 0x08000000,
	0x00020020, 0x08020000, 0x08020820, 0x00020800, 0x08020800, 0x00020820, 0x00000800, 0x00000020,
	0x08020000, 0x08000020, 0x08000800, 0x00000820, 0x00020800, 0x00020020, 0x08020020, 0x08020800,
	0x00000820, 0x00000000, 0x00000000, 0x08020020, 0x08000020, 0x08000800, 0x00020820, 0x00020000,
	0x00020820, 0x00020000, 0x08020800, 0x00000800, 0x00000020, 0x08020020, 0x00000800, 0x00020820,
	0x08000800, 0x00000020, 0x08000020, 0x08020000, 0x08020020, 0x08000000, 0x00020000, 0x08000820,
	0x00000000, 0x08020820, 0x00020020, 0x08000020, 0x08020000, 0x08000800, 0x08000820, 0x00000000,
	0x08020820, 0x00020800, 0x00020800, 0x00000820, 0x00000820, 0x00020020, 0x08000000, 0x08020800};
const uint32_t DES_MASK_TABLE[] = {
	0x24000000, 0x10000000, 0x08000000, 0x02080000, 0x01000000, 0x00200000, 0x00100000, 0x00040000, 0x00020000,
	0x00010000, 0x00002000, 0x00001000, 0x00000800, 0x00000400, 0x00000200, 0x00000100, 0x00000020, 0x00000010,
	0x00000008, 0x00000004, 0x00000002, 0x00000001, 0x20000000, 0x10000000, 0x08000000, 0x04000000, 0x02000000,
	0x01000000, 0x00200000, 0x00100000, 0x00080000, 0x00040000, 0x00020000, 0x00010000, 0x00002000, 0x00001000,
	0x00000808, 0x00000400, 0x00000200, 0x00000100, 0x00000020, 0x00000011, 0x00000004, 0x00000002};
const uint8_t DES_ROTATE_TABLE[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};

inline void permutate(uint32_t &a, uint32_t &b, uint32_t m, int shift)
{
	uint32_t temp = ((a >> shift) ^ b) & m;
	a ^= temp << shift;
	b ^= temp;
}

void des_generate_subkeys(const uint64_t key, uint32_t *subkeys)
{
	uint32_t l = key >> 32;
	uint32_t r = key;
	permutate(r, l, 0x0f0f0f0f, 4);
	permutate(r, l, 0x10101010, 0);
	l = (DES_LEFTSWAP[(l >> 0) & 0xf] << 3) | (DES_LEFTSWAP[(l >> 8) & 0xf] << 2) | (DES_LEFTSWAP[(l >> 16) & 0xf] << 1) |
		(DES_LEFTSWAP[(l >> 24) & 0xf] << 0) | (DES_LEFTSWAP[(l >> 5) & 0xf] << 7) | (DES_LEFTSWAP[(l >> 13) & 0xf] << 6) |
		(DES_LEFTSWAP[(l >> 21) & 0xf] << 5) | (DES_LEFTSWAP[(l >> 29) & 0xf] << 4);
	r = (DES_RIGHTSWAP[(r >> 1) & 0xf] << 3) | (DES_RIGHTSWAP[(r >> 9) & 0xf] << 2) | (DES_RIGHTSWAP[(r >> 17) & 0xf] << 1) |
		(DES_RIGHTSWAP[(r >> 25) & 0xf] << 0) | (DES_RIGHTSWAP[(r >> 4) & 0xf] << 7) | (DES_RIGHTSWAP[(r >> 12) & 0xf] << 6) |
		(DES_RIGHTSWAP[(r >> 20) & 0xf] << 5) | (DES_RIGHTSWAP[(r >> 28) & 0xf] << 4);
	l &= 0x0fffffff;
	r &= 0x0fffffff;
	for (int round = 0; round < 16; round++)
	{
		l = ((l << DES_ROTATE_TABLE[round]) | (l >> (28 - DES_ROTATE_TABLE[round]))) & 0x0fffffff;
		r = ((r << DES_ROTATE_TABLE[round]) | (r >> (28 - DES_ROTATE_TABLE[round]))) & 0x0fffffff;
		subkeys[round * 2] =
			((l << 4) & DES_MASK_TABLE[0]) | ((l << 28) & DES_MASK_TABLE[1]) | ((l << 14) & DES_MASK_TABLE[2]) |
			((l << 18) & DES_MASK_TABLE[3]) | ((l << 6) & DES_MASK_TABLE[4]) | ((l << 9) & DES_MASK_TABLE[5]) |
			((l >> 1) & DES_MASK_TABLE[6]) | ((l << 10) & DES_MASK_TABLE[7]) | ((l << 2) & DES_MASK_TABLE[8]) |
			((l >> 10) & DES_MASK_TABLE[9]) | ((r >> 13) & DES_MASK_TABLE[10]) | ((r >> 4) & DES_MASK_TABLE[11]) |
			((r << 6) & DES_MASK_TABLE[12]) | ((r >> 1) & DES_MASK_TABLE[13]) | ((r >> 14) & DES_MASK_TABLE[14]) |
			((r >> 0) & DES_MASK_TABLE[15]) | ((r >> 5) & DES_MASK_TABLE[16]) | ((r >> 10) & DES_MASK_TABLE[17]) |
			((r >> 3) & DES_MASK_TABLE[18]) | ((r >> 18) & DES_MASK_TABLE[19]) | ((r >> 26) & DES_MASK_TABLE[20]) |
			((r >> 24) & DES_MASK_TABLE[21]);
		subkeys[round * 2 + 1] =
			((l << 15) & DES_MASK_TABLE[22]) | ((l << 17) & DES_MASK_TABLE[23]) | ((l << 10) & DES_MASK_TABLE[24]) |
			((l << 22) & DES_MASK_TABLE[25]) | ((l >> 2) & DES_MASK_TABLE[26]) | ((l << 1) & DES_MASK_TABLE[27]) |
			((l << 16) & DES_MASK_TABLE[28]) | ((l << 11) & DES_MASK_TABLE[29]) | ((l << 3) & DES_MASK_TABLE[30]) |
			((l >> 6) & DES_MASK_TABLE[31]) | ((l << 15) & DES_MASK_TABLE[32]) | ((l >> 4) & DES_MASK_TABLE[33]) |
			((r >> 2) & DES_MASK_TABLE[34]) | ((r << 8) & DES_MASK_TABLE[35]) | ((r >> 14) & DES_MASK_TABLE[36]) |
			((r >> 9) & DES_MASK_TABLE[37]) | ((r >> 0) & DES_MASK_TABLE[38]) | ((r << 7) & DES_MASK_TABLE[39]) |
			((r >> 7) & DES_MASK_TABLE[40]) | ((r >> 3) & DES_MASK_TABLE[41]) | ((r << 2) & DES_MASK_TABLE[42]) |
			((r >> 21) & DES_MASK_TABLE[43]);
	}
}

uint64_t des_decrypt(uint64_t src, const uint32_t *k)
{
	uint32_t r = (uint32_t)src, l = (uint32_t)(src >> 32);
	permutate(l, r, 0x0f0f0f0f, 4);
	permutate(l, r, 0x0000ffff, 16);
	permutate(r, l, 0x33333333, 2);
	permutate(r, l, 0x00ff00ff, 8);
	permutate(l, r, 0x55555555, 1);
	int subkey = 30;
	for (int i = 0; i < 32; i += 4)
	{
		uint32_t temp = std::rotl(r, 1) ^ k[subkey];
		l ^= DES_SBOX8[(temp >> 0) & 0x3f] ^ DES_SBOX6[(temp >> 8) & 0x3f] ^ DES_SBOX4[(temp >> 16) & 0x3f] ^ DES_SBOX2[(temp >> 24) & 0x3f];
		subkey++;
		temp = std::rotr(r, 3) ^ k[subkey];
		l ^= DES_SBOX7[(temp >> 0) & 0x3f] ^ DES_SBOX5[(temp >> 8) & 0x3f] ^ DES_SBOX3[(temp >> 16) & 0x3f] ^ DES_SBOX1[(temp >> 24) & 0x3f];
		subkey++;
		subkey -= 4;
		temp = std::rotl(l, 1) ^ k[subkey];
		r ^= DES_SBOX8[(temp >> 0) & 0x3f] ^ DES_SBOX6[(temp >> 8) & 0x3f] ^ DES_SBOX4[(temp >> 16) & 0x3f] ^ DES_SBOX2[(temp >> 24) & 0x3f];
		subkey++;
		temp = std::rotr(l, 3) ^ k[subkey];
		r ^= DES_SBOX7[(temp >> 0) & 0x3f] ^ DES_SBOX5[(temp >> 8) & 0x3f] ^ DES_SBOX3[(temp >> 16) & 0x3f] ^ DES_SBOX1[(temp >> 24) & 0x3f];
		subkey++;
		subkey -= 4;
	}
	permutate(r, l, 0x55555555, 1);
	permutate(l, r, 0x00ff00ff, 8);
	permutate(l, r, 0x33333333, 2);
	permutate(r, l, 0x0000ffff, 16);
	permutate(r, l, 0x0f0f0f0f, 4);
	return (uint64_t(r) << 32) | uint64_t(l);
}

// A file in an ISO 9660 directory sector (MAME's find_file): name without the ";1" version
void find_file(const char *name, const uint8_t *dir, uint32_t &start, uint32_t &size)
{
	start = size = 0;
	const size_t want = strlen(name);
	for (uint32_t pos = 0; pos < 2048 && dir[pos];)
	{
		if (!(dir[pos + 25] & 2))
		{
			const uint32_t len = dir[pos + 32];
			const char *fn = (const char *)&dir[pos + 33];
			size_t n = 0;
			while (n < len && fn[n] != ';') n++;
			if (n == want && memcmp(fn, name, n) == 0)
			{
				start = u32le(&dir[pos + 2]);
				size = u32le(&dir[pos + 10]);
				return;
			}
		}
		pos += dir[pos];
	}
}

// The GD-ROM sets (MAME's names): the set, its disc and its PIC
struct GdSet { const char *set, *disc, *pic; };
const GdSet sets[] = {
	{"vf4tuned", "gds-0036f", "317-0387-com.pic"}, {"vf4tunedd", "gds-0036d", "317-0387-com.pic"},
	{"vf4tuneda", "gds-0036a", "317-0387-com.pic"}, {"vf4evo", "gds-0024c", "317-0338-jpn.pic"},
	{"vf4evob", "gds-0024b", "317-0338-jpn.pic"}, {"vf4evoa", "gds-0024a", "317-0338-jpn.pic"},
	{"vf4", "gds-0012c", "317-0314-com.pic"}, {"vf4b", "gds-0012b", "317-0314-com.pic"},
	{"vf4o", "gds-0012", "317-0314-com.pic"},
};
std::string set_name(const std::string &zip)
{
	size_t slash = zip.find_last_of("/\\");
	std::string set = zip.substr(slash == std::string::npos ? 0 : slash + 1);
	if (set.size() > 4 && set.compare(set.size() - 4, 4, ".zip") == 0) set.resize(set.size() - 4);
	return set;
}
const GdSet *find_set(const std::string &set)
{
	for (const GdSet &s : sets)
		if (set == s.set) return &s;
	return nullptr;
}

} // namespace

bool gdrom_is_set(const std::string &game_zip) { return find_set(set_name(game_zip)) != nullptr; }

std::string gdrom_disc_name(const std::string &game_zip)
{
	const GdSet *gs = find_set(set_name(game_zip));
	return gs ? std::string(gs->disc) + ".chd" : std::string();
}

std::string gdrom_disc_path(const std::string &game_zip)
{
	const GdSet *gs = find_set(set_name(game_zip));
	if (!gs) return {};
	size_t slash = game_zip.find_last_of("/\\");
	std::string dir = slash == std::string::npos ? std::string("./") : game_zip.substr(0, slash + 1);
	for (const std::string &p : {dir + set_name(game_zip) + "/" + gs->disc + ".chd", dir + gs->disc + ".chd"})
		if (FILE *f = fopen(p.c_str(), "rb")) { fclose(f); return p; }
	return {};
}

GdDisc::~GdDisc()
{
	if (chd) chd_close((chd_file *)chd);
}

bool GdDisc::open(const std::string &path)
{
	chd_file *f = nullptr;
	chd_error e = chd_open(path.c_str(), CHD_OPEN_READ, nullptr, &f);
	if (e != CHDERR_NONE)
	{
		error = "cannot open " + path + ": " + chd_error_string(e);
		return false;
	}
	chd = f;
	const chd_header *h = chd_get_header(f);
	hunk_bytes = h->hunkbytes;
	frames_per_hunk = hunk_bytes / CD_FRAME_SIZE;
	hunk.resize(hunk_bytes);
	// tracks: frames laid out one after another, each padded to a multiple of 4; the high-density area (track 3 on)
	// starts at logical sector 45000
	uint32_t chd_ofs = 0, lba = 0;
	for (uint32_t i = 0;; i++)
	{
		char meta[256] = {};
		uint32_t len = 0, tag = 0;
		uint8_t flags = 0;
		// (an older chdman's discs have the same list under another tag, CHGT for CHGD: only its CD audio's byte order
		// was another, which isn't read here. Not known till rc6: a good disc said to have no track list, GitHub issue 13)
		if (chd_get_metadata(f, GDROM_TRACK_METADATA_TAG, i, meta, sizeof meta - 1, &len, &tag, &flags) != CHDERR_NONE &&
		    chd_get_metadata(f, GDROM_OLD_METADATA_TAG, i, meta, sizeof meta - 1, &len, &tag, &flags) != CHDERR_NONE)
			break;
		Track t;
		char type[32] = {}, sub[32] = {}, pgtype[32] = {}, pgsub[32] = {};
		int num = 0, frames = 0, pad = 0, pregap = 0, postgap = 0;
		if (sscanf(meta, GDROM_TRACK_METADATA_FORMAT, &num, type, sub, &frames, &pad, &pregap, pgtype, pgsub, &postgap) < 4)
			break;
		t.number = num;
		t.type = type;
		t.frames = (uint32_t)frames;
		t.pregap = (uint32_t)pregap;
		t.postgap = (uint32_t)postgap;
		t.chd_start = chd_ofs;
		if (num == 3) lba = 45000;
		t.lba = lba;
		tracks.push_back(t);
		lba += t.frames;
		chd_ofs += t.frames + ((CD_TRACK_PADDING - t.frames % CD_TRACK_PADDING) % CD_TRACK_PADDING);
	}
	if (tracks.empty())
	{
		error = path + ": not a GD-ROM image (no GD-ROM track list)";
		return false;
	}
	return true;
}

bool GdDisc::read(uint32_t lba, uint8_t *out)
{
	for (const Track &t : tracks)
	{
		if (lba < t.lba || lba >= t.lba + t.frames)
			continue;
		const uint32_t frame = t.chd_start + (lba - t.lba);
		const uint32_t hn = frame / frames_per_hunk;
		if (hn != cached_hunk)
		{
			if (chd_read((chd_file *)chd, hn, hunk.data()) != CHDERR_NONE)
				return false;
			cached_hunk = hn;
		}
		const uint8_t *s = hunk.data() + (size_t)(frame % frames_per_hunk) * CD_FRAME_SIZE;
		// a raw 2352-byte sector has its data after a 16-byte header; a cooked one starts with it
		const bool raw = t.type.find("RAW") != std::string::npos;
		memcpy(out, s + (raw ? 16 : 0), 2048);
		return true;
	}
	return false;
}

std::vector<uint8_t> gdrom_load_game(const std::string &game_zip, std::string &err)
{
	std::vector<uint8_t> image;
	// the set's name and folder
	size_t slash = game_zip.find_last_of("/\\");
	std::string dir = slash == std::string::npos ? std::string("./") : game_zip.substr(0, slash + 1);
	std::string set = game_zip.substr(slash == std::string::npos ? 0 : slash + 1);
	if (set.size() > 4 && set.compare(set.size() - 4, 4, ".zip") == 0) set.resize(set.size() - 4);

	const GdSet *gs = find_set(set);
	if (!gs)
	{
		err = set + " is not a GD-ROM set this build knows";
		return image;
	}
	std::vector<uint8_t> pic = zip_read(game_zip, gs->pic, err);
	if (pic.size() < 0x4000)
	{
		err = std::string(gs->pic) + " not found in " + game_zip + (err.empty() ? "" : ": " + err);
		return {};
	}
	// the PIC: the game's file name (14 characters) and the DES key
	char name[16] = {};
	for (int i = 0; i < 7; i++) name[i] = (char)pic[0x7c0 + i * 2];
	for (int i = 0; i < 7; i++) name[i + 7] = (char)pic[0x7e0 + i * 2];
	uint64_t key = 0;
	for (int i = 0; i < 7; i++) key |= uint64_t(pic[0x780 + i * 2]) << (56 - i * 8);
	key |= pic[0x7a0];
	const bool netpic = pic[0x6ee] != 0;

	GdDisc disc;
	std::string chd1 = dir + set + "/" + gs->disc + ".chd", chd2 = dir + gs->disc + ".chd";
	// (14 Dec, a GitHub report: "was not found" said of a file that was there, in both places, the reader's own reason
	// dropped. A file that's there and can't be read says so, with why and its size: cut short, or not a GD-ROM's CHD)
	std::string why1, why2;
	if (!disc.open(chd1))
	{
		why1 = disc.error;
		if (!disc.open(chd2)) why2 = disc.error;
	}
	if (disc.tracks.empty())
	{
		auto there = [](const std::string &path) -> long long {   // (its size; -1 when it can't be opened at all)
			FILE *f = fopen(path.c_str(), "rb");
			if (!f) return -1;
			long long n = -1;
#ifdef _WIN32
			if (_fseeki64(f, 0, SEEK_END) == 0) n = _ftelli64(f);
#else
			if (fseeko(f, 0, SEEK_END) == 0) n = (long long)ftello(f);
#endif
			fclose(f);
			return n;
		};
		const long long n1 = there(chd1), n2 = n1 < 0 ? there(chd2) : -1;
		// (the reader's reason without the path it starts with: "cannot open PATH: REASON", "PATH: REASON")
		auto reason = [](const std::string &w) { const size_t c = w.rfind(": "); return c == std::string::npos ? w : w.substr(c + 2); };
		if (n1 >= 0 || n2 >= 0)
			err = "the disc image " + (n1 >= 0 ? chd1 : chd2) + " is there but can't be read as this game's disc (" + reason(n1 >= 0 ? why1 : why2) +
			      "; the file is " + std::to_string((n1 >= 0 ? n1 : n2) / 1000000) + " MB). It may be an incomplete copy, or not a GD-ROM's CHD";
		else
			err = "the disc image " + std::string(gs->disc) + ".chd was not found in " + dir + set + "/ or " + dir;
		return {};
	}
	uint8_t buf[2048], dirsec[2048] = {};
	if (!disc.read((netpic ? 0 : 45000) + 16, buf))
	{
		err = "cannot read the disc's volume descriptor";
		return {};
	}
	if (memcmp(buf + 1, "CD001", 5) != 0)
	{
		err = "the disc's volume descriptor is not where expected";
		return {};
	}
	uint32_t path_table = u32le(&buf[0x8c]);
	disc.read(path_table, buf);
	uint32_t start = 0, size = 0;
	if (!netpic)
	{
		disc.read(u32le(&buf[2]), dirsec);
		find_file(name, dirsec, start, size);
		if (start && size == 0x100)
		{
			uint8_t f[2048];
			disc.read(start, f);
			memset(name, 0, sizeof name);
			memcpy(name, f + 0xc0, 15);
			name[15] = 0;
		}
	}
	else
	{
		for (uint32_t i = 0; i < 2048 && buf[i];)
		{
			if (buf[i] == 3 && buf[i + 8] == 'R' && buf[i + 9] == 'O' && buf[i + 10] == 'M')
			{
				disc.read(u32le(&buf[i + 2]), dirsec);
				strcpy(name, "ROM.BIN");
				break;
			}
			i += buf[i] + 8 + (buf[i] & 1);
		}
	}
	find_file(name, dirsec, start, size);
	if (!start)
	{
		err = std::string("the game's file ") + name + " was not found on the disc";
		return {};
	}
	const uint32_t rounded = (size + 2047) & ~2047u;
	uint32_t total = 4096;
	while (total < rounded) total <<= 1;
	image.assign(total, 0);
	for (uint32_t s = 0; s < rounded / 2048; s++)
		if (!disc.read(start + s, &image[(size_t)s * 2048]))
		{
			err = "cannot read sector " + std::to_string(start + s) + " of the disc";
			return {};
		}
	uint32_t sub[32];
	des_generate_subkeys(__builtin_bswap64(key), sub);
	for (uint32_t i = 0; i < rounded; i += 8)
	{
		uint64_t v = des_decrypt(u64le(&image[i]), sub);
		for (int b = 0; b < 8; b++) image[i + b] = (uint8_t)(v >> (8 * b));
	}
	return image;
}

} // namespace naomi2
