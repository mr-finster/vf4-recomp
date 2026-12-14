// The game board. VF4 Evolution's cart: an M1-type NAOMI ROM board (176 MB), its registers at 0x005F7000-0x005F70FF (a ROM
// read port, a DMA address and count) and its DMA stream, which is compressed with the M1 scheme when the DMA
// address has bit 29 clear. The ROM is assembled at run time from the player's vf4evoct.zip. Or VF4's own cart
// (vf4cart.zip): an M2-type board (184 MB) whose 315-5881 decrypts and decompresses what the game asks it for through
// the PIO port (sega5881.h), with 4 MB or 8 MB ROM addressing. Or a GD-ROM set's DIMM board (vf4tuned and the
// others, gdrom.h): the disc's game, decrypted at load, read like a plain ROM board.
#pragma once
#include "rom_image.h"
#include "sega5881.h"
#include "x76f100.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace naomi2 {

class Cart
{
public:
	RomImage rom;
	bool gdrom = false;              // a GD-ROM DIMM board serving the decrypted game (gdrom.h), not the M1 cart
	bool m2 = false;                 // an M2 cart (vf4cart) with its 315-5881, not the M1 cart
	X76F100 *serial = nullptr;       // the cart's game-ID chip
	std::string error;
	bool load(const std::string &game_zip);
	void reset();

	uint32_t read(uint32_t addr, int size);
	void write(uint32_t addr, uint32_t v, int size);

	// The DMA side (the board's G1 DMA reads through these)
	const uint8_t *dma_ptr(uint32_t &size);
	void dma_advance(uint32_t size);

	// The DIMM board's side of a GD-ROM set (cart.cpp, "The DIMM board"); the board fills these in
	std::function<void(bool)> ext_irq;                    // raise (true) or clear Holly's external PCI interrupt
	std::function<bool()> ext_irq_pending;
	std::function<uint32_t(uint32_t)> mem_read32;          // the SH-4's address space
	std::function<void(uint32_t, uint32_t)> mem_write32;
	std::function<void(int)> dimm_timer;                  // ask for dimm_tick() in this many cycles (-1: never)
	int dimm_tick();                                      // returns the cycles to the next tick
	template <class IO> void state_io(IO &io)             // save states (state_io.h): all but the ROM
	{
		io.pod(pio_offset); io.pod(dma_offset); io.pod(dma_count); io.pod(pio_autoinc);
		io.pod(dimm_command); io.pod(dimm_offsetl); io.pod(dimm_paraml); io.pod(dimm_paramh);
		crypt.state_io(io);
		io.vec(m2_ram);
		io.pod(encryption); io.pod(stream_ended); io.pod(has_history); io.pod(buffer); io.pod(dict); io.pod(hist);
		io.pod(avail_val); io.pod(rom_cur); io.pod(buffer_size); io.pod(avail_bits);
	}

private:
	// A DIMM board's memory is RAM, and the game keeps its buffers in the top 16 MB (the network calls' too): that
	// part is this board's own, the rest read from the shared image. top_from: where it starts (0: no such part)
	std::vector<uint8_t> top;
	uint32_t top_from = 0;
	const uint8_t *at(uint32_t off) const { return top_from && off >= top_from ? &top[off - top_from] : rom.data() + off; }
	uint32_t pio_offset = 0, dma_offset = 0, dma_count = 0xFFFF;
	bool pio_autoinc = false;
	void dma_offset_changed();

	uint16_t dimm_command = 0, dimm_offsetl = 0, dimm_paraml = 0, dimm_paramh = 0;
	void dimm_process();
	void dimm_startup();
	void dimm_reply(bool failed, uint16_t offsetl, uint32_t param);
	void dimm_peek32(uint32_t addr);

	// The M2 board (after MAME's naomim2.cpp; see cart.cpp): the 315-5881 and its 64 KB of RAM
	Sega5881 crypt;
	std::vector<uint8_t> m2_ram;
	uint32_t m2_rom_offset(uint32_t addr, uint32_t &limit) const;
	static uint16_t m2_read_word(void *ctx, uint32_t addr);

	// M1 decompression (after MAME's naomim1.cpp; see cart.cpp)
	static constexpr uint32_t KEY = 0x1E5BB0CD;   // vf4evoct's cart key, as the reference's game list has it
	bool encryption = false, stream_ended = false, has_history = false;
	uint8_t buffer[1024] = {}, dict[111] = {}, hist[2] = {};
	uint64_t avail_val = 0;
	uint32_t rom_cur = 0, buffer_size = 0, avail_bits = 0;
	uint32_t get_decrypted_32b();
	uint32_t lookb(uint32_t bits);
	void skipb(uint32_t bits) { avail_bits -= bits; }
	uint32_t getb(uint32_t bits) { uint32_t r = lookb(bits); skipb(bits); return r; }
	void enc_reset();
	void enc_fill();
	void wb(uint8_t byte);
};

} // namespace naomi2
