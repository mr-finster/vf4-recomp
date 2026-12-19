#include "cart.h"
#include <mutex>
#include <map>
#include "gdrom.h"
#include "romset.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace naomi2 {

namespace {

// The carts' ROM layouts: file names, where each goes and how (the sets as MAME and the reference define them)
enum Kind { NORMAL, INTERLEAVED_WORD };
struct Part { const char *name; uint32_t offset, length; Kind kind; };
// vf4evoct (M1)
const Part parts[] = {
	{"epr-23934.ic11", 0x0000000, 0x400000, NORMAL},
	{"mpr-23912.ic17s", 0x1000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23913.ic18", 0x1000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23914.ic19s", 0x2000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23915.ic20", 0x2000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23916.ic21s", 0x3000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23917.ic22", 0x3000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23918.ic23s", 0x4000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23919.ic24", 0x4000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23920.ic25s", 0x5000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23921.ic26", 0x5000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23922.ic27s", 0x6000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23923.ic28", 0x6000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23924.ic29", 0x7000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23925.ic30s", 0x7000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23926.ic31", 0x8000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23927.ic32s", 0x8000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23928.ic33", 0x9000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23929.ic34s", 0x9000002, 0x800000, INTERLEAVED_WORD},
	{"mpr-23930.ic35", 0xA000000, 0x800000, INTERLEAVED_WORD}, {"mpr-23931.ic36s", 0xA000002, 0x800000, INTERLEAVED_WORD},
};
constexpr uint32_t ROM_SIZE = 0xB000000;

// vf4cart (M2): MAME's ROM_START( vf4cart ): the 4 MB boot ROM at IC22, then ten 16 MB mask ROMs from 8 MB (the
// region is 0xFF where nothing is fitted). 840-0080, security chip 317-0324-COM.
const Part vf4cart_parts[] = {
	{"epr-23785.ic22", 0x0000000, 0x0400000, NORMAL},
	{"mpr-23774.ic1", 0x0800000, 0x1000000, NORMAL}, {"mpr-23775.ic2", 0x1800000, 0x1000000, NORMAL},
	{"mpr-23776.ic3", 0x2800000, 0x1000000, NORMAL}, {"mpr-23777.ic4", 0x3800000, 0x1000000, NORMAL},
	{"mpr-23778.ic5", 0x4800000, 0x1000000, NORMAL}, {"mpr-23779.ic6", 0x5800000, 0x1000000, NORMAL},
	{"mpr-23780.ic7", 0x6800000, 0x1000000, NORMAL}, {"mpr-23781.ic8", 0x7800000, 0x1000000, NORMAL},
	{"mpr-23782.ic9", 0x8800000, 0x1000000, NORMAL}, {"mpr-23783.ic10", 0x9800000, 0x1000000, NORMAL},
	{"mpr-23784.ic11", 0xA800000, 0x1000000, NORMAL},
};
constexpr uint32_t VF4CART_SIZE = 0xB800000;
constexpr uint32_t VF4CART_KEY = 0x2EEF2F96;   // MAME's ROM_PARAMETER( ":rom_board:segam2crypt:key", "2eef2f96" )
constexpr uint32_t M2_RAM_SIZE = 0x10000;

bool load_parts(std::vector<uint8_t> &rom, const std::string &zip, const Part *ps, size_t n, std::string &error)
{
	for (size_t k = 0; k < n; k++)
	{
		const Part &p = ps[k];
		std::vector<uint8_t> data = zip_read(zip, p.name, error);
		if (data.size() != p.length)
		{
			if (error.empty()) error = std::string(p.name) + " has the wrong size";
			return false;
		}
		if (p.kind == NORMAL)
			memcpy(&rom[p.offset], data.data(), p.length);
		else
			for (uint32_t i = 0; i < p.length; i += 2)   // every other 16-bit word
				memcpy(&rom[p.offset + i * 2], &data[i], 2);
	}
	return true;
}
constexpr uint32_t BOOT_ID_SIZE = 0x500;   // the NAOMI ROM header

// Register addresses (area 0)
enum : uint32_t
{
	ROM_OFFSETH = 0x5F7000, ROM_OFFSETL = 0x5F7004, ROM_DATA = 0x5F7008, DMA_OFFSETH = 0x5F700C,
	DMA_OFFSETL = 0x5F7010, DMA_COUNT = 0x5F7014, DIMM_COMMAND = 0x5F703C, DIMM_OFFSETL = 0x5F7040,
	DIMM_PARAMETERL = 0x5F7044, DIMM_PARAMETERH = 0x5F7048, DIMM_STATUS = 0x5F704C, MBOARD_OFFSET = 0x5F7050,
	MBOARD_DATA = 0x5F7054, LED = 0x5F7068, BOARDID_WRITE = 0x5F7078, BOARDID_READ = 0x5F707C,
};

} // namespace

// (the images loaded and still held by some board, by their zip: the next board of the same game shares it)
static std::mutex images_m;
static std::map<std::string, std::weak_ptr<std::vector<uint8_t>>> images;

bool Cart::load(const std::string &game_zip)
{
	// (the zip read for the set let go once it's loaded, however it went: a cart's zip is 141 MB, kept whole for the rest of
	// the session as the last zip read. Customize's and the wide view's boards read it again for their own load, from the
	// system's file cache: an independent performance audit, 18 Dec)
	struct Forget { ~Forget() { zip_forget(); } } forget;
	gdrom = gdrom_is_set(game_zip);
	m2 = false;
	top.clear();
	top_from = 0;
	std::lock_guard<std::mutex> lk(images_m);   // (held through a load: a second board waits and shares)
	auto share = [&](std::vector<uint8_t> &&made) {
		auto sp = std::make_shared<std::vector<uint8_t>>(std::move(made));
		images[game_zip] = sp;
		rom.p = sp;
	};
	if (auto have = images[game_zip].lock())
	{
		rom.p = have;
		std::string probe;
		if (!gdrom) m2 = !zip_read(game_zip, vf4cart_parts[0].name, probe).empty();
		if (m2) crypt.key = VF4CART_KEY;
	}
	if (gdrom)
	{
		if (rom.empty())
		{
			std::vector<uint8_t> made = gdrom_load_game(game_zip, error);
			if (made.empty())
				return false;
			share(std::move(made));
		}
		if (rom.size() > 0x1000000)
		{
			top_from = uint32_t(rom.size()) - 0x1000000;
			top.assign(rom.data() + top_from, rom.data() + rom.size());
		}
		reset();
		return true;
	}
	if (!rom.empty())
	{
		reset();
		return true;
	}
	// VF4's own cart, if the zip has its boot ROM
	{
		std::string probe;
		m2 = !zip_read(game_zip, vf4cart_parts[0].name, probe).empty();
	}
	if (m2)
	{
		std::vector<uint8_t> made(VF4CART_SIZE, 0xFF);
		if (!load_parts(made, game_zip, vf4cart_parts, std::size(vf4cart_parts), error))
			return false;
		share(std::move(made));
		crypt.key = VF4CART_KEY;
		reset();
		return true;
	}
	std::vector<uint8_t> made(ROM_SIZE, 0xFF);
	if (!load_parts(made, game_zip, parts, std::size(parts), error))
		return false;
	// The set also mirrors 12 MB from 0x1000000 to 0x400000
	memcpy(&made[0x400000], &made[0x1000000], 0xC00000);
	share(std::move(made));
	reset();
	return true;
}

void Cart::reset()
{
	pio_offset = 0;
	pio_autoinc = false;
	dma_count = 0xFFFF;
	encryption = stream_ended = has_history = false;
	rom_cur = buffer_size = avail_bits = 0;
	avail_val = 0;
	memset(buffer, 0, sizeof buffer);   // (a save state holds it: what an earlier run left in it would make two boards' differ)
	memset(dict, 0, sizeof dict);
	memset(hist, 0, sizeof hist);
	// Reference: at load it reads the 0x500-byte ROM header through the DMA path (to set up the EEPROM), which
	// leaves the DMA offset just past it
	dma_offset = BOOT_ID_SIZE;
	dimm_command = dimm_offsetl = dimm_paraml = dimm_paramh = 0;
	if (dimm_timer)
		dimm_timer(-1);
	if (m2)
	{
		m2_ram.assign(M2_RAM_SIZE, 0);
		crypt.reset();
		crypt.read = m2_read_word;
		crypt.ctx = this;
	}
}

uint32_t Cart::read(uint32_t addr, int size)
{
	switch (addr)
	{
	case DIMM_COMMAND: return gdrom ? dimm_command : 0xFFFF;
	case DIMM_OFFSETL: return gdrom ? dimm_offsetl : 0xFFFF;
	case DIMM_PARAMETERL: return gdrom ? dimm_paraml : 0xFFFF;
	case DIMM_PARAMETERH: return gdrom ? dimm_paramh : 0xFFFF;
	case DIMM_STATUS:
		// Bits 0, 4 and 8 set when idle; bit 8 reads 0 while the board's interrupt to the NAOMI is pending
		if (!gdrom)
			return 0x7FFF;
		return 0x111 & ~((ext_irq_pending && ext_irq_pending()) ? 0x100u : 0u);
	case ROM_OFFSETH:
		return pio_offset >> 16 | (pio_autoinc ? 0x8000 : 0);
	case ROM_OFFSETL:
		return pio_offset & 0xFFFF;
	case ROM_DATA:
	{
		uint32_t v = 0;
		if (m2)
		{
			if (pio_offset & 0x40000000)
			{
				// The 315-5881's output port; anything else in its space reads nothing (MAME stops there)
				if (pio_offset == 0x4001FFFE)
				{
					const uint8_t *b;
					crypt.do_decrypt(b);
					return b[0] | (uint32_t)b[1] << 8;
				}
				return 0xFFFF;
			}
			uint32_t limit;
			uint32_t off = m2_rom_offset(pio_offset, limit);
			v = limit >= 2 ? rom[off] | (uint32_t)rom[off + 1] << 8 : 0xFFFF;
			if (pio_autoinc)
				pio_offset += 2;
			return v;
		}
		uint32_t off = pio_offset & 0x1FFFFFFF;
		if (gdrom)
			off &= (uint32_t)rom.size() - 1;   // the DIMM's memory repeats
		if (off + 2 <= rom.size())
			memcpy(&v, at(off), 2);
		else
			v = 0xFFFF;
		if (pio_autoinc)
			pio_offset += 2;
		return v;
	}
	case DMA_COUNT:
		if (m2)
			return dma_count & 0xFFFF;   // as the reference reads it back (MAME: unmapped)
		return 0;   // Reference: M1 boards answer their Actel ID here, never set (fixed at 0 in the reference patch)
	case BOARDID_READ:
		return serial ? (uint32_t)serial->read_sda() << 15 : 0;
	case DMA_OFFSETH:
		return dma_offset >> 16;
	case DMA_OFFSETL:
		return dma_offset & 0xFFFF;
	case BOARDID_WRITE:
		return 1;
	}
	if (addr == MBOARD_DATA || addr == MBOARD_OFFSET)
		return 1;
	(void)size;
	return 0xFFFF;
}

void Cart::write(uint32_t addr, uint32_t v, int size)
{
	switch (addr)
	{
	case ROM_OFFSETH:
		pio_autoinc = (v & 0x8000) != 0;
		pio_offset = (pio_offset & 0xFFFF) | ((v << 16) & 0x7FFF0000);
		return;
	case ROM_OFFSETL:
		pio_offset = (pio_offset & 0xFFFF0000) | v;
		return;
	case ROM_DATA:
		if (m2 && (pio_offset & 0x40000000))         // the 315-5881: its RAM, its address and its sub-key
		{
			if (pio_offset & 0x00020000)
			{
				uint32_t off = pio_offset & (M2_RAM_SIZE - 1);
				m2_ram[off] = (uint8_t)v;
				m2_ram[(off + 1) & (M2_RAM_SIZE - 1)] = (uint8_t)(v >> 8);
			}
			else
			{
				static bool m2log = getenv("VF4M2LOG") != nullptr;
				if (m2log)
					fprintf(stderr, "M2 %05x <- %04x\n", pio_offset & 0x1FFFF, v & 0xFFFF);
				switch (pio_offset & 0x1FFFF)
				{
				case 0x1FFF8: crypt.set_addr_low((uint16_t)v); break;
				case 0x1FFFA: crypt.set_addr_high((uint16_t)v); break;
				case 0x1FFFC: crypt.set_subkey((uint16_t)v); break;
				}
			}
		}
		if (gdrom)                                    // the DIMM's memory is RAM: the game keeps buffers there
		{
			uint32_t off = pio_offset & ((uint32_t)rom.size() - 1);
			{   // (VF4_TEST_DIMM_WRITES=1: where the game writes in the DIMM's memory, each new megabyte once)
				static const bool said = getenv("VF4_TEST_DIMM_WRITES") != nullptr;
				static uint8_t seen[4096];
				if (said && (off >> 20) < 4096 && !seen[off >> 20]) { seen[off >> 20] = 1; fprintf(stderr, "dimm: a write at %08X (megabyte %u of %zu)\n", off, off >> 20, rom.size() >> 20); }
			}
			// (its own top 16 MB alone: a write below it, into the game's image, has never been seen and is left out)
			if (top_from && off >= top_from) memcpy(&top[off - top_from], &v, std::min<uint32_t>((uint32_t)size, (uint32_t)rom.size() - off));
		}
		if (pio_autoinc)
			pio_offset += 2;                          // writes to a cart's ROM do nothing else
		return;
	case DIMM_COMMAND: dimm_command = (uint16_t)v; return;
	case DIMM_OFFSETL: dimm_offsetl = (uint16_t)v; return;
	case DIMM_PARAMETERL: dimm_paraml = (uint16_t)v; return;
	case DIMM_PARAMETERH: dimm_paramh = (uint16_t)v; return;
	case DIMM_STATUS:
		if (!gdrom)
			return;
		if ((v & 0x100) && ext_irq)
			ext_irq(false);                           // the NAOMI acknowledges the board's interrupt
		if (!(v & 1))
			dimm_process();                           // the NAOMI interrupts the board: a command is ready
		return;
	case DMA_OFFSETH:
		dma_offset = (dma_offset & 0xFFFF) | ((v & 0x7FFF) << 16);
		dma_offset_changed();
		return;
	case DMA_OFFSETL:
		dma_offset = (dma_offset & 0xFFFF0000) | v;
		dma_offset_changed();
		return;
	case DMA_COUNT:
		dma_count = v;
		return;
	case BOARDID_WRITE:
		if (serial)
		{
			serial->write_cs(v & 4);
			serial->write_rst(v & 8);
			serial->write_scl(v & 2);
			serial->write_sda(v & 1);
		}
		return;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// The DIMM board (GD-ROM sets), as the hardware behaves (described by MAME's naomigd.cpp and the reference):
//  - the NAOMI writes a command word and its parameters, then clears bit 0 of the status register to interrupt
//    the board;
//  - the board answers through the same registers and raises Holly's external PCI interrupt, which the NAOMI
//    acknowledges by writing bit 8 of the status;
//  - command word: bits 13-14 the group (0 system, 1 network), bits 9-12 the command, bits 0-7 a socket;
//  - an answer keeps the command's bits 9-14, adds 0x400, and sets the low byte to 4 (done) or 0xFF (failed);
//  - the board can also ask the NAOMI for a word of its memory (a "peek": bit 15 set, the size in bits 9-11, the
//    address's bits 16-24 in bits 0-8 and its low half in the offset register).
// Startup (system command 15) fills a block of main RAM at 0x0C01FC00 with the board's setup; Final Tuned refuses
// to run unless the firmware version there is at least 3.17. After that the board looks once a second at a word
// the game uses to ask for tests (the BIOS DIMM test, network settings). There is no network: every network command
// fails, as on a board with no cable.

namespace {
constexpr uint32_t DIMM_INFO = 0x0C01FC00;            // the board's setup block in main RAM
constexpr int DIMM_SECOND = 200000000;                // the board's poll: one second of the SH-4's clock
constexpr uint32_t FW_VERSION = 0x03170264;           // firmware 3.17
constexpr uint32_t be32(uint32_t v) { return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24; }
} // namespace

void Cart::dimm_reply(bool failed, uint16_t offsetl, uint32_t param)
{
	dimm_command = (uint16_t)(((dimm_command & 0x7E00) + 0x400) | (failed ? 0xFF : 0x04));
	dimm_offsetl = offsetl;
	dimm_paramh = (uint16_t)(param >> 16);
	dimm_paraml = (uint16_t)param;
	if (ext_irq)
		ext_irq(true);
}

void Cart::dimm_peek32(uint32_t addr)
{
	dimm_command = (uint16_t)(((addr >> 16) & 0x1FF) | (6 << 9) | 0x8000);
	dimm_offsetl = (uint16_t)addr;
	dimm_paraml = dimm_paramh = 0;
}

void Cart::dimm_process()
{
	int group = (dimm_command >> 13) & 3;
	int cmd = (dimm_command >> 9) & 0xF;
	static bool dlog = getenv("VF4DIMMLOG") != nullptr;
	if (dlog)
	{
		uint32_t base = (uint32_t)rom.size() - 0x1000000 + 0x800000 + 0x1000 * (dimm_command & 0xFF);
		uint32_t w[6] = {};
		if (group == 1) memcpy(w, at(base), sizeof w);
		fprintf(stderr, "DIMM cmd %04x off %04x par %04x%04x | %x %x %x %x %x %x\n", dimm_command, dimm_offsetl,
		        dimm_paramh, dimm_paraml, w[0], w[1], w[2], w[3], w[4], w[5]);
	}
	if (group == 0)
	{
		if (cmd == 0xF)
			dimm_startup();
		// The rest (nop, set base address, peeks and pokes) are the NAOMI's answers to the board: nothing to do
		return;
	}
	if (group == 1)
	{
		// A network call: its arguments are in the board's memory, in the socket's 4 KB slot of the buffers that
		// sit 16 MB from the top. Word 0 is the call, word 1 the socket for the calls that take one.
		uint32_t base = (uint32_t)rom.size() - 0x1000000 + 0x800000 + 0x1000 * (dimm_command & 0xFF);
		uint32_t call = 0, sock = 0;
		if (base + 8 <= rom.size())
		{
			memcpy(&call, at(base), 4);
			memcpy(&sock, at(base + 4), 4);
		}
		bool takes_socket = call == 1 || call == 2 || call == 3 || call == 4 || (call >= 7 && call <= 10) ||
		                    (call >= 12 && call <= 17) || call == 22 || call == 23;
		dimm_reply(true, takes_socket ? (uint16_t)sock : 0, 0xFFFFFFFF);
		return;
	}
	dimm_reply(true, 0, 0xFFFFFFFF);
}

void Cart::dimm_startup()
{
	if (!mem_write32)
		return;
	// Memory: one module of the image's size (128, 256 or 512 MB), network fitted, buffers 16 MB from the top
	uint32_t size_code = rom.size() >= 0x20000000 ? 3 : rom.size() >= 0x10000000 ? 2 : 1;
	uint32_t buffers = (uint32_t)rom.size() - 0x1000000;
	mem_write32(DIMM_INFO + 0x04, size_code << 16 | 0x70000000 | buffers >> 20);
	mem_write32(DIMM_INFO + 0x0C, FW_VERSION);
	mem_write32(DIMM_INFO + 0x10, 0);
	mem_write32(DIMM_INFO + 0x14, 1);
	const uint32_t fw317[] = {0x78000, 0x3E000A, 0x18077F, 0x10014};   // firmware 3.17's extra settings
	for (int i = 0; i < 4; i++)
		mem_write32(DIMM_INFO + 0x20 + i * 4, fw317[i]);
	// The board's serial number: the cart ID chip's data, bytes 0x20-0x2F
	if (serial)
		for (int i = 0; i < 4; i++)
		{
			uint32_t w;
			memcpy(&w, serial->protected_data() + 0x20 + i * 4, 4);
			mem_write32(DIMM_INFO + 0x40 + i * 4, w);
		}
	mem_write32(DIMM_INFO + 0x18, 0x10002);                 // network mode: LAN, DHCP
	mem_write32(DIMM_INFO + 0x60, be32(0xC0A80101));        // address 192.168.1.1 (network byte order)
	mem_write32(DIMM_INFO + 0x64, be32(0xFFFFFF00));        // netmask
	mem_write32(DIMM_INFO + 0x68, be32(0xC0A801FE));        // gateway 192.168.1.254
	mem_write32(DIMM_INFO + 0x6C, be32(0xC0A801FE));        // DNS 1
	mem_write32(DIMM_INFO + 0x70, be32(0x08080808));        // DNS 2
	for (uint32_t a = 0x74; a <= 0x94; a += 4)
		mem_write32(DIMM_INFO + a, 0);
	// Then it tells the NAOMI where main RAM is (set base address 0x0C000000) and starts its poll
	dimm_command = 0x8600;
	dimm_offsetl = 0;
	dimm_paraml = 0;
	dimm_paramh = 0x0C00;
	if (ext_irq)
		ext_irq(true);
	if (dimm_timer)
		dimm_timer(DIMM_SECOND);
}

int Cart::dimm_tick()
{
	if (!mem_read32 || !mem_write32)
		return 0;
	if (ext_irq_pending && ext_irq_pending())
		return DIMM_SECOND;                                  // the NAOMI hasn't taken the last one yet
	const uint32_t TEST = DIMM_INFO + 0x08;
	dimm_peek32(TEST);
	if (ext_irq)
		ext_irq(true);
	auto text = [this](uint32_t addr, const char *s) {       // a C string into main RAM, its 0 included
		size_t n = strlen(s) + 1;
		for (size_t i = 0; i < n; i += 4)
		{
			uint32_t w = mem_read32(addr + (uint32_t)i);
			for (size_t b = 0; b < 4 && i + b < n; b++)
				w = (w & ~(0xFFu << (b * 8))) | (uint32_t)(uint8_t)s[i + b] << (b * 8);
			mem_write32(addr + (uint32_t)i, w);
		}
	};
	uint32_t req = mem_read32(TEST);
	if (req & 1)                                             // the BIOS's DIMM test
	{
		mem_write32(TEST, req & ~1u);
		text(DIMM_INFO + 0x100, "CHECKING DIMM BD");
		text(DIMM_INFO + 0x110, "DIMM0 - GOOD");
		text(DIMM_INFO + 0x120, "DIMM1 - GOOD");
		text(DIMM_INFO + 0x130, "--- COMPLETED---");
		mem_write32(DIMM_INFO + 0x0C, 0x0317A264);
	}
	else if (req & 0x40)                                     // the game's test mode: the address
	{
		mem_write32(TEST, req & ~0x40u);
		mem_write32(DIMM_INFO + 0x60, be32(0xC0A80101));
		mem_write32(DIMM_INFO + 0x0C, FW_VERSION);
	}
	else if (req & 0x400)                                    // the game's test mode: DNS
	{
		mem_write32(TEST, req & ~0x400u);
		mem_write32(DIMM_INFO + 0x70, be32(0x08080808));
		mem_write32(DIMM_INFO + 0x0C, FW_VERSION);
	}
	else if (req & 0x10000)                                  // the BIOS's network settings
	{
		mem_write32(TEST, req & ~0x10000u);
		mem_write32(DIMM_INFO + 0x0C, FW_VERSION);
	}
	else if (req & 0x20000)                                  // the BIOS's network test
	{
		mem_write32(TEST, req & ~0x20000u);
		text(DIMM_INFO + 0x100, "CHECKING NETWORK");
		text(DIMM_INFO + 0x110, "NO NETWORK");
		text(DIMM_INFO + 0x120, "--- COMPLETED---");
		mem_write32(DIMM_INFO + 0x0C, FW_VERSION);
	}
	else if (req != 0)
	{
		mem_write32(TEST, 0);
		mem_write32(DIMM_INFO + 0x0C, 0x03170100);
	}
	return DIMM_SECOND;
}

// ---------------------------------------------------------------------------------------------------------------
// The M2 board (vf4cart). Ported from MAME's src/mame/sega/naomim2.cpp:
//   license:BSD-3-Clause
//   copyright-holders:Olivier Galibert
// What an address in the cart's space reads, as MAME's naomim2.cpp maps it:
//  - bit 30 set: the 315-5881. Writes set its address (0x1FFF8 low, 0x1FFFA high, in 16-bit words), its sub-key
//    (0x1FFFC) or, with bit 17 set, a word of its 64 KB of RAM; a read at 0x4001FFFE takes the next decrypted word.
//  - bit 29 of the PIO offset picks the ROM addressing for PIO and DMA alike: set, 8 MB mode, the address as it is;
//    clear, 4 MB mode, where address bits 22-26 step through the ROM in 8 MB slots, 4 MB of each.
//  - bit 28 selects a stacked second board (none here: it reads all ones, as does anywhere no ROM is fitted).
// The 315-5881 reads the ROM, or its RAM when the word address is 0x0100xxxx, high byte first.

uint32_t Cart::m2_rom_offset(uint32_t addr, uint32_t &limit) const
{
	uint32_t size = (uint32_t)rom.size();
	if (pio_offset & 0x20000000)
	{
		uint32_t off = addr & 0x1FFFFFFF;
		limit = off < size ? size - off : 0;
		return off;
	}
	uint32_t off = (addr & 0x103FFFFF) | ((addr & 0x07C00000) << 1);
	limit = off < size ? std::min(size - off, 0x00400000 - (off & 0x003FFFFF)) : 0;
	return off;
}

uint16_t Cart::m2_read_word(void *ctx, uint32_t addr)
{
	const Cart *c = (const Cart *)ctx;
	if ((addr & 0xFFFF0000) == 0x01000000)
	{
		uint32_t base = 2 * (addr & 0x7FFF);
		return (uint16_t)(c->m2_ram[base + 1] | c->m2_ram[base] << 8);
	}
	uint64_t off = 2 * (uint64_t)addr;
	if (off + 1 >= c->rom.size())
		return 0xFFFF;
	return (uint16_t)(c->rom[off + 1] | c->rom[off] << 8);
}

// ---------------------------------------------------------------------------------------------------------------
// DMA and the M1 decompression.
//
// The decompression is ported from MAME's src/mame/sega/naomim1.cpp:
//   license:BSD-3-Clause
//   copyright-holders:Olivier Galibert
// The buffer is refilled when the DMA asks for data rather than when it advances (as the reference does); the
// stream of bytes is the same either way.

void Cart::dma_offset_changed()
{
	rom_cur = dma_offset & 0x1FFFFFFF;
	encryption = !gdrom && !m2 && !(dma_offset & 0x20000000) && rom_cur < rom.size();
	if (encryption)
		enc_reset();
}

const uint8_t *Cart::dma_ptr(uint32_t &size)
{
	if (encryption)
	{
		enc_fill();
		size = std::min<uint32_t>(size, sizeof buffer);
		return buffer;
	}
	if (m2)
	{
		uint32_t limit;
		uint32_t off = m2_rom_offset(dma_offset, limit);
		if (limit == 0)
		{
			static const std::vector<uint8_t> ff(1024, 0xFF);   // no ROM fitted there: the bus reads all ones
			size = std::min<uint32_t>(size, (uint32_t)ff.size());
			return ff.data();
		}
		size = std::min(size, limit);
		return &rom[off];
	}
	uint32_t off = dma_offset & 0x1FFFFFFF;
	if (gdrom)
		off &= (uint32_t)rom.size() - 1;
	if (off >= rom.size())
	{
		size = 0;
		return nullptr;
	}
	size = std::min<uint32_t>(size, (uint32_t)rom.size() - off);
	if (top_from && off < top_from) size = std::min<uint32_t>(size, top_from - off);   // (up to the board's own part: the next block from there)
	return at(off);
}

void Cart::dma_advance(uint32_t size)
{
	if (!encryption)
	{
		dma_offset += size;
		return;
	}
	if (size < buffer_size)
	{
		memmove(buffer, buffer + size, buffer_size - size);
		buffer_size -= size;
	}
	else
	{
		hist[0] = buffer[buffer_size - 2];
		hist[1] = buffer[buffer_size - 1];
		has_history = true;
		buffer_size = 0;
	}
}

uint32_t Cart::get_decrypted_32b()
{
	const uint8_t *base = &rom[rom_cur];
	uint8_t a = base[0], b = base[1], c = base[2], d = base[3];
	rom_cur += 4;
	// The reference's game list holds the key byte-swapped from MAME's
	uint32_t key = (KEY >> 24) | ((KEY >> 8) & 0xFF00) | ((KEY << 8) & 0xFF0000) | (KEY << 24);
	return key ^ (((uint32_t)(b ^ d) << 24) | ((uint32_t)(a ^ c) << 16) | ((uint32_t)b << 8) | a);
}

uint32_t Cart::lookb(uint32_t bits)
{
	if (bits > avail_bits)
	{
		avail_val = (avail_val << 32) | get_decrypted_32b();
		avail_bits += 32;
	}
	return (uint32_t)(avail_val >> (avail_bits - bits)) & ((1u << bits) - 1);
}

void Cart::enc_reset()
{
	avail_val = 0;
	avail_bits = 0;
	stream_ended = false;
	has_history = false;
	buffer_size = 0;
	for (uint8_t &e : dict)
		e = (uint8_t)getb(8);
}

void Cart::wb(uint8_t byte)
{
	if (dict[0] & 64)
	{
		if (buffer_size < 2)
			buffer[buffer_size] = has_history ? hist[buffer_size] - byte : byte;
		else
			buffer[buffer_size] = buffer[buffer_size - 2] - byte;
	}
	else
		buffer[buffer_size] = byte;
	buffer_size++;
}

void Cart::enc_fill()
{
	while (buffer_size < sizeof buffer && !stream_ended)
	{
		switch (lookb(3))
		{
		case 0: case 1:
		{
			skipb(2);
			uint32_t addr = getb(2);
			wb(addr ? dict[addr] : (uint8_t)getb(8));
			break;
		}
		case 2:
			skipb(3);
			wb(dict[getb(2) + 4]);
			break;
		case 3:
			skipb(3);
			wb(dict[getb(3) + 8]);
			break;
		case 4: case 5:
			skipb(2);
			wb(dict[getb(5) + 16]);
			break;
		case 6: case 7:
		{
			skipb(2);
			uint32_t addr = getb(6) + 48;
			if (addr == 111)
				stream_ended = true;
			else
				wb(dict[addr]);
			break;
		}
		}
	}
	while (buffer_size < sizeof buffer)
		buffer[buffer_size++] = 0;
}

} // namespace naomi2
