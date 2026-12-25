#include "romset.h"

#include <cstdlib>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <zlib.h>

namespace naomi2 {

namespace {
uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
} // namespace

namespace {
std::mutex zip_mutex;
std::string zip_cached_name;
std::vector<uint8_t> zip_cached;
}

void zip_forget()
{
	std::lock_guard<std::mutex> g(zip_mutex);
	zip_cached_name.clear();
	std::vector<uint8_t>().swap(zip_cached);   // (its memory given back, not only emptied)
}

std::vector<uint8_t> zip_read(const std::string &zip, const std::string &name, std::string &err)
{
	std::vector<uint8_t> out;
	// The last zip read is kept, since a set is read file by file (one read at a time: Customize's preview and its
	// swatches' board may load at once, on threads of their own, and one's read would otherwise swap the other's zip)
	std::lock_guard<std::mutex> g(zip_mutex);
	std::string &cached_name = zip_cached_name;
	std::vector<uint8_t> &z = zip_cached;
	if (cached_name != zip)
	{
		cached_name.clear();
		z.clear();
		FILE *f = fopen(zip.c_str(), "rb");
		if (!f) { err = "can't open " + zip; return out; }
		fseek(f, 0, SEEK_END);
		z.resize(ftell(f));
		fseek(f, 0, SEEK_SET);
		if (fread(z.data(), 1, z.size(), f) != z.size()) { fclose(f); z.clear(); err = "can't read " + zip; return out; }
		fclose(f);
		cached_name = zip;
	}
	// The end-of-central-directory record is in the last 64 KB + 22 bytes
	size_t eocd = std::string::npos;
	for (size_t i = z.size() >= 22 ? z.size() - 22 : 0; i + 22 <= z.size(); i--)
	{
		if (le32(&z[i]) == 0x06054b50) { eocd = i; break; }
		if (i == 0 || z.size() - i > 65557) break;
	}
	if (eocd == std::string::npos) { err = zip + " is not a zip"; return out; }
	const uint32_t count = le16(&z[eocd + 10]);
	size_t p = le32(&z[eocd + 16]);   // (size_t: a Zip64 archive's 0xFFFFFFFF doesn't wrap into the file)
	for (uint32_t k = 0; k < count && p + 46 <= z.size(); k++)
	{
		if (le32(&z[p]) != 0x02014b50) break;
		const uint32_t method = le16(&z[p + 10]), crc = le32(&z[p + 16]), csize = le32(&z[p + 20]), usize = le32(&z[p + 24]);
		const uint32_t nlen = le16(&z[p + 28]), xlen = le16(&z[p + 30]), clen = le16(&z[p + 32]);
		const size_t lho = le32(&z[p + 42]);
		if (p + 46 + nlen > z.size()) break;
		std::string fn((const char *)&z[p + 46], nlen);
		p += 46 + nlen + xlen + clen;
		if (fn != name)
			continue;
		const size_t data = lho + 30 <= z.size() ? lho + 30 + le16(&z[lho + 26]) + le16(&z[lho + 28]) : z.size() + 1;
		if (data + csize > z.size() || (method == 0 && usize != csize) || usize > (3u << 30)) { err = name + ": truncated"; return out; }
		out.resize(usize);
		if (method == 0)
			memcpy(out.data(), &z[data], usize);
		else if (method == 8)
		{
			z_stream s{};
			inflateInit2(&s, -MAX_WBITS);
			s.next_in = &z[data];
			s.avail_in = csize;
			s.next_out = out.data();
			s.avail_out = usize;
			int r = inflate(&s, Z_FINISH);
			inflateEnd(&s);
			if (r != Z_STREAM_END) { err = name + " in " + zip + " is damaged: copy or download the zip again"; out.clear(); return out; }
		}
		else { err = name + ": unknown compression"; out.clear(); return out; }
		// (the zip's own check of what's in it, said in the log only: a bad download or disk can be wrong graphics, a hang or a
		// crash, but one that has played till now isn't refused for it)
		if (uint32_t(crc32(0, out.data(), uInt(usize))) != crc) fprintf(stderr, "roms: %s in %s is damaged (its own check doesn't match): copy or download the zip again\n", name.c_str(), zip.substr(zip.find_last_of("/\\") + 1).c_str());
		return out;
	}
	err = name + " not found in " + zip;
	return out;
}

bool RomSet::load(const std::string &game_zip)
{
	std::string dir = game_zip.substr(0, game_zip.find_last_of("/\\") + 1);
	bios_zip = dir + "naomi2.zip";
	bios = zip_read(bios_zip, "epr-23608c.ic27", error);
	if (bios.size() != 0x200000) { if (error.empty()) error = "BIOS has the wrong size"; return false; }
	serial = zip_read(dir + "naomi2.zip", "x76f100_eeprom.bin", error);
	if (serial.size() != 132) { if (error.empty()) error = "x76f100_eeprom.bin has the wrong size"; return false; }
	eeprom = zip_read(dir + "naomi2.zip", "main_eeprom.bin", error);
	if (eeprom.size() != 128) { if (error.empty()) error = "main_eeprom.bin has the wrong size"; return false; }
	return true;
}

const char *region_name(int region)
{
	static const char *const N[RomSet::REGIONS] = {"japan", "usa", "export"};
	return region >= 0 && region < RomSet::REGIONS ? N[region] : "export";
}

bool RomSet::set_region(RomImage &game, int r)
{
	static const char *const BIOS[REGIONS] = {"epr-23605c.ic27", "epr-23607b.ic27", "epr-23608c.ic27"};
	if (r < 0 || r >= REGIONS) r = EXPORT;
	std::string err;
	std::vector<uint8_t> b = zip_read(bios_zip, BIOS[r], err);
	if (b.size() != 0x200000) return false;
	bios = std::move(b);
	region = r;
	// (header bit: 0 Japan, 1 USA, 2 export; written only if it isn't set: the image is other boards' too, rom_image.h)
	if (game.size() >= 0x500 && !(game[0x428] & (1u << r))) game.mine()[0x428] = uint8_t(game[0x428] | (1u << r));
	return true;
}

bool RomSet::fit_region(RomImage &game)
{
	if (game.size() < 0x500)
		return false;
	uint8_t country = game[0x428];
	if (country & 4)
		return false;
	if (!getenv("VF4_JAPAN_BIOS"))
	{
		game.mine()[0x428] = uint8_t(country | 4);
		return false;
	}
	const char *name = (country & 1) ? "epr-23605c.ic27" : (country & 2) ? "epr-23607b.ic27" : nullptr;
	if (!name)
		return false;
	std::string err;
	std::vector<uint8_t> b = zip_read(bios_zip, name, err);
	if (b.size() != 0x200000)
		return false;
	bios = std::move(b);
	return true;
}

} // namespace naomi2
