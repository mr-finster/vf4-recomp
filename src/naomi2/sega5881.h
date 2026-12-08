// The Sega 315-5881: the decryption and decompression chip on M2-type NAOMI ROM boards (VF4's own cart, vf4cart).
// The NAOMI gives it a word address (in the board's ROM or its 64 KB of RAM) and a 16-bit sub-key, then reads the
// plaintext two bytes at a time from one port. Ported from MAME (see sega5881.cpp).
#pragma once
#include <cstdint>

namespace naomi2 {

class Sega5881
{
public:
	uint32_t key = 0;                                  // the game's key (MAME's ROM_PARAMETER for the set)
	uint16_t (*read)(void *ctx, uint32_t addr) = nullptr;   // a 16-bit word of the board, by word address
	void *ctx = nullptr;

	void reset();
	uint16_t do_decrypt(const uint8_t *&base);         // the next word; base points at its two bytes (low first)
	void set_addr_low(uint16_t data);
	void set_addr_high(uint16_t data);
	void set_subkey(uint16_t data);
	template <class IO> void state_io(IO &io)   // save states (state_io.h)
	{
		io.pod(buffer); io.pod(lines); io.pod(cur_line); io.pod(prot_cur_address); io.pod(subkey); io.pod(dec_hist);
		io.pod(dec_header); io.pod(enc_ready); io.pod(buffer_pos); io.pod(line_buffer_pos); io.pod(line_buffer_size);
		io.pod(buffer_bit); io.pod(buffer_bit2); io.pod(buffer2); io.pod(buffer2a); io.pod(block_size); io.pod(block_pos);
		io.pod(block_numlines); io.pod(done_compression);
	}

private:
	static constexpr int BUFFER_SIZE = 2, LINE_SIZE = 512;
	static constexpr uint32_t FLAG_COMPRESSED = 0x20000;

	uint8_t buffer[BUFFER_SIZE] = {};
	uint8_t lines[2][LINE_SIZE] = {};
	int cur_line = 0;                                  // which of lines[] is the current line (the other: previous)
	uint32_t prot_cur_address = 0;
	uint16_t subkey = 0, dec_hist = 0;
	uint32_t dec_header = 0;
	bool enc_ready = false;
	int buffer_pos = 0, line_buffer_pos = 0, line_buffer_size = 0, buffer_bit = 0, buffer_bit2 = 0;
	uint8_t buffer2[2] = {};
	uint16_t buffer2a = 0;
	int block_size = 0, block_pos = 0, block_numlines = 0, done_compression = 0;

	uint16_t block_decrypt(uint32_t game_key, uint16_t sequence_key, uint16_t counter, uint16_t data);
	uint16_t get_decrypted_16();
	int get_compressed_bit();
	void enc_start();
	void enc_fill();
	void line_fill();
};

} // namespace naomi2
