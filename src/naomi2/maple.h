// Maple: the serial bus to the NAOMI's I/O. The host walks a command list in main RAM, each device answers, and
// after the transfer time (2 Mb/s out, 740 kb/s back, as the reference counts it) the answers land in RAM and the
// Maple-DMA interrupt is raised.
//
// What hangs on the bus is what the reference connects for this game ("VF4 EVOLUTION JAPAN" in the ROM header):
//   bus 0: the MIE, the Maple-to-JVS bridge, with one JVS I/O board (837-13551) and the main board's EEPROM;
//   bus 1, 2: the card reader/writers (838-14245-92 converter + RFID reader), with no card inserted.
// The MIE is answered at the level the reference answers it (its replies, not its Z80 firmware).
#pragma once
#include "holly.h"
#include "sched.h"

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace naomi2 {

// NAOMI input bits (as the JVS board reports them)
enum : u32
{
	NAOMI_START = 1u << 15, NAOMI_SERVICE = 1u << 14, NAOMI_UP = 1u << 13, NAOMI_DOWN = 1u << 12,
	NAOMI_LEFT = 1u << 11, NAOMI_RIGHT = 1u << 10, NAOMI_BTN0 = 1u << 9, NAOMI_BTN1 = 1u << 8, NAOMI_BTN2 = 1u << 7,
	NAOMI_TEST = 1u << 18, NAOMI_COIN = 1u << 19,
};

class Maple
{
public:
	Maple(Holly &holly, Scheduler &sched) : holly(holly), sched(sched) {}
	void init();
	void reset();
	void vblank_out();                               // the SPG's vblank-out line

	// The board's memory, as the DMA sees it
	std::function<u32(u32 addr)> read32;
	std::function<u8 *(u32 addr, u32 size)> ram_ptr;   // null outside main RAM
	std::function<void(u32 addr, u32 size)> ram_written;   // after a write through ram_ptr (the recompiler hears)

	u8 eeprom[128] = {};                             // the main board's EEPROM (behind the MIE)
	u32 buttons[4] = {};                             // pressed NAOMI keys per player, from the input script
	// The card reader/writers (bus 1 player 1, bus 2 player 2; the Japan versions' VF.NET cards): a 128-byte chip
	// card each, in the reader or not. The game reads it, writes it in 4-byte words and counts its counters down;
	// locked while it plays, and taking the lock off sends it out of the reader. written(player) after a change.
	struct Card { u8 data[128]; bool inserted, locked; };
	Card card[2] = {};
	std::function<void(int player)> card_written;
	template <class IO> void state_io(IO &io)       // save states (state_io.h)
	{
		io.pod(eeprom); io.pod(buttons); io.pod(pending_reset); io.pod(sdckb_occupied);
		uint64_t n = out.size();
		io.pod(n);
		if constexpr (IO::loading) { if (!io.check(n <= 64)) return; out.resize(size_t(n)); }
		for (auto &o : out) { io.pod(o.first); io.vec(o.second); }
		io.vec(reply);
		io.pod(crazy_mode); io.pod(repeat_request); io.pod(receive_buffer); io.pod(receive_length);
		io.pod(coin_count); io.pod(old_coin_chute); io.pod(dig_output); io.pod(d4_seen);
		io.pod(card);
	}

private:
	Holly &holly;
	Scheduler &sched;
	bool pending_reset = false, sdckb_occupied = false;
	std::vector<std::pair<u32, std::vector<u32>>> out;
	void dma();
	int done();

	// Device replies: a byte stream like the reference's w8/w32 helpers
	std::vector<u8> reply;
	const u8 *in = nullptr;
	u32 in_len = 0;
	void w8(u8 v) { reply.push_back(v); }
	void w16(u16 v) { w8((u8)v); w8((u8)(v >> 8)); }
	void w32(u32 v) { for (int i = 0; i < 4; i++) w8((u8)(v >> (i * 8))); }
	void wptr(const void *p, u32 n) { for (u32 i = 0; i < n; i++) w8(((const u8 *)p)[i]); }
	void wstr(const char *s, u32 n);
	void head(u8 code, u8 words) { w8(code); w8(0); w8(0x20); w8(words); }
	u32 device(int bus, const u32 *frame, u32 len, u32 *outbuf);
	u32 mie_dma(const u32 *frame, u32 len, u32 *outbuf);
	u32 rfid_dma(int bus, const u32 *frame, u32 len, u32 *outbuf);
	int base_dma(u32 cmd);

	// MIE state
	bool crazy_mode = false;
	u8 repeat_request[32][256] = {};
	u8 receive_buffer[32][258] = {};
	u32 receive_length[32] = {};
	void mie_86();
	void send_jvs(u32 node, u32 channel, bool use_repeat, u32 len, const u8 *data, bool repeat_first);
	void send_jvs_one(u32 node, u32 channel, u32 len, const u8 *data);
	bool receive_jvs(u32 channel);
	u8 sense_line(u32 node) const { return node == 1 ? 0x8E : 0x8F; }

	// The JVS board (837-13551, node 1)
	int coin_count[4] = {};
	bool old_coin_chute[4] = {};
	u32 dig_output = 0;
	u32 jvs_message(const u8 *in, u32 len, u8 *out);

	// The card readers (bus 1, 2)
	bool d4_seen[2] = {};
	u32 card_status(int p) const { return (card[p].inserted ? 0u : 1u) | (card[p].locked ? 0x40u : 0u); }
};

} // namespace naomi2
