// The device-event scheduler, as the reference keeps it (Flycast's sh4_sched), so that every event fires at the
// same slice end and in the same order:
//  - one countdown to the next event, held by the CPU's slice ends (`next`, the reference's sh4_sched_next) and a
//    64-bit base (`ffb`); "now" is ffb - next, and device clocks are its low 32 bits;
//  - events in a fixed list; the earliest due goes first, and on a tie the one earlier in the list;
//  - an event runs at the first slice end at or after it is due; its callback is told how late it ran ("jitter")
//    and the next request is shortened by that much.
// The list holds the reference's 17 slots in its order (Slot below), unused ones included, so ties go the same way.
#pragma once
#include <cstdint>
#include <functional>

namespace naomi2 {

enum Slot
{
	S_DISC_SWAP, S_RENDER_END, S_SPG, S_ELAN, S_RTC_SECOND, S_AICA, S_GDROM, S_NAOMI_DMA, S_MAPLE, S_AICA_DMA,
	S_MODEM, S_SCIF, S_SCIF_BREAK, S_TMU0, S_TMU1, S_TMU2, S_SLOT16,
	S_DIMM,   // the GD-ROM DIMM board's timer: registered when the cart is made, after the 17 above
	S_COUNT
};

class Scheduler
{
public:
	// callback(remain, jitter) returns the cycles to the next run, or 0 for none
	using Callback = std::function<int(int remain, int jitter)>;

	static constexpr int SLICE = 448;   // cycles a CPU slice (sh4.cpp's, the reference's SH4_TIMESLICE)
	int32_t next = 0;      // cycles to the next event (the CPU counts it down by 448 each slice)
	uint64_t ffb = 0;

	void reset();
	void set_callback(Slot s, Callback cb) { ev[s].cb = std::move(cb); }
	void request(Slot s, int cycles);          // -1 cancels
	bool scheduled(Slot s) const { return ev[s].end != -1; }
	uint32_t now32() const { return (uint32_t)(ffb - (int64_t)next); }
	uint64_t now64() const { return ffb - (int64_t)next; }
	// A slice has ended: the countdown moves on by 448, and due events run
	void slice_end();
	// Save states: the countdown and each slot's times (the callbacks are the board's, set once)
	template <class IO> void state_io(IO &io)
	{
		io.pod(next);
		io.pod(ffb);
		for (Event &e : ev) { io.pod(e.start); io.pod(e.end); }
	}

private:
	struct Event { Callback cb; int32_t start = -1, end = -1; };
	Event ev[S_COUNT];
	void ffts();
	void tick(int cycles);
};

} // namespace naomi2
