// The tile accelerator (TA) and the Elan's command processor, as far as the CPU can see them: which interrupts
// they raise and when, what they write to video RAM, and the Elan's status bits. Drawing itself comes later
// (step 4); here the polygon data is only walked, to know where each list ends and where each command starts.
//
// Two ways in, as on the board:
//  - store queues to area 4 send 32-byte blocks to the TA; a small state machine follows the lists and raises
//    the list-end interrupts (the reference's ta.cpp);
//  - NAOMI 2's Elan reads commands from its command port and from Elan RAM: matrices, lights, models, texture
//    DMAs, links, "register waits" that raise the list-end interrupts, and plain TA data in between, which it
//    hands to the TA's polygon parser (the reference's elan.cpp and ta_vtx.cpp).
#pragma once
#include "holly.h"
#include "sched.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace naomi2 {

// Which 4 KB pages of video RAM were written since a copy of it was taken (the player copies only those for its
// drawing thread): each write marks its page with the current epoch; a copy taken at epoch E then needs the pages
// marked after E. Bookkeeping only: nothing the machine does depends on it.
struct VramPages
{
	// (one per tracker ever made: a copy's page marks only mean anything beside others from the same one)
	uint64_t id = [] { static std::atomic<uint64_t> n{0}; return ++n; }();
	uint32_t epoch = 1;
	std::vector<uint32_t> gen = std::vector<uint32_t>(4096, 1);
	// (and the save states', Board::save_state: each page's save generation when last written)
	uint32_t *snap = nullptr;
	const uint32_t *snap_now = nullptr;
	void touch(uint32_t off)
	{
		gen[(off >> 12) & 4095] = epoch;
		if (snap) snap[(off >> 12) & 4095] = *snap_now;
	}
	void touch(uint32_t off, uint32_t len)
	{
		for (uint32_t p = off >> 12; p <= ((off + len - 1) >> 12) && p < 4096; p++)
		{
			gen[p] = epoch;
			if (snap) snap[p] = *snap_now;
		}
	}
};

class Ta
{
public:
	Ta(Holly &holly, Scheduler &sched) : holly(holly), sched(sched) {}
	void init();
	void reset();

	// The board's memories
	std::vector<u8> *vram = nullptr, *eram = nullptr, *ram = nullptr;
	VramPages *vpages = nullptr;
	std::function<u32()> dmac_sar2;      // the SH-4 DMAC's channel 2 source address (Elan texture DMA)

	// PowerVR registers with side effects; true when the write is handled here (and not stored)
	bool pvr_write(u32 off, u32 v);
	void sq_block(const u32 data[8]);    // a 32-byte block to the TA (store queue or DMA)

	// The Elan
	u32 reg74 = 0;                       // status: 1 texture DMA done, 2 command done, 0x10 error
	u32 cmd[8] = {};
	void cmd_write(u32 word, u32 v);     // the command port; word 7 runs the command

	// What a frame is drawn from, for the renderer: everything sent to the context rendered since its TA_LIST_INIT
	struct Frame
	{
		u32 pvr[0x2000];                 // the video core's registers at STARTRENDER
		std::vector<u8> ta;              // 32-byte blocks the store queues sent to the TA
		std::vector<u8> elan;            // the Elan's stream as run: records (kind, length, bytes), see ElanRecord
	};
	enum ElanRecord : u8 { E_TA = 0, E_COMMAND = 1, E_MODEL_BEGIN = 2, E_MODEL_END = 3, E_FROM_PORT = 0x80 };  // kind | flag
	std::function<void(const Frame &)> on_render;   // called at STARTRENDER when a context was found
	bool capture = false;                            // keep the streams (off for the lockstep checks)

	// Counts, for the runner's report
	u64 blocks = 0, blocks_ignored = 0, elan_cmds = 0, elan_errors = 0, renders = 0;

	// Save states (state_io.h): the list machine, the parser and the contexts (where each is and when it was built).
	// The captured streams are the renderer's alone and aren't kept: a loaded state's are cleared, and the frames
	// run after it build them again.
	template <class IO> void state_io(IO &io)
	{
		io.pod(reg74); io.pod(cmd);
		uint64_t n = contexts.size();
		io.pod(n);
		if constexpr (IO::loading) { if (!io.check(n <= 64)) return; contexts.resize(size_t(n)); }
		for (Context &c : contexts)
		{
			io.pod(c.addr); io.pod(c.last_frame);
			if constexpr (IO::loading) { c.ta.clear(); c.elan.clear(); c.lost = true; }
		}
		if constexpr (IO::loading) { frame.ta.clear(); frame.elan.clear(); }
		io.pod(current); io.pod(frame_count); io.pod(render_pass);
		io.pod(fsm); io.pod(fsm_cl); io.pod(ta_cmd); io.pod(vtx_fn); io.pod(cur_list);
	}

private:
	Holly &holly;
	Scheduler &sched;
	u32 &P(u32 off) { return holly.pvr[(off & 0x7FFF) / 4]; }
	u32 vram_read32(u32 addr);
	void vram_write32(u32 addr, u32 v);

	// TA contexts, as the reference keeps them (one per object-list base); the current one takes the blocks
	// A context: an object-list buffer the game built since its TA_LIST_INIT, and (capture on) the streams that built
	// it. The game builds two before rendering either (the harbour's reflection and the screen), so each keeps its own.
	// lost: a loaded state's, its streams not kept: nothing to draw it from
	struct Context { u32 addr; u32 last_frame; std::vector<u8> ta, elan; bool lost = false; };
	std::vector<u8> &cap_ta() { return current >= 0 ? contexts[current].ta : frame.ta; }
	std::vector<u8> &cap_elan() { return current >= 0 ? contexts[current].elan : frame.elan; }
	std::vector<Context> contexts;
	std::vector<std::vector<u8>> spare;              // emptied stream buffers kept for new contexts (no regrowing)
	int current = -1;
	u32 frame_count = 1, render_pass = 0;
	void list_init(bool continuation);
	void mark_object_list_blocks(int pass);
	void region_tile(u32 &addr, u32 &size);
	int context_addresses(u32 *addrs);
	void start_render();

	// The store-queue path's list state machine
	u8 fsm[2049] = {};
	u32 fsm_cl = 7;
	u8 &fsm_state() { return fsm[2048]; }
	void fill_fsm();
	void fill_fsm(int st, int pt, int obj, int next, u32 proc);
	void handle_cmd(u32 trans, u32 pcw);

	// The polygon parser that the Elan hands plain TA data to: only how much it takes, and its state
	enum TaCmd { CMD_MAIN, CMD_SECOND_HALF };
	enum VtxFn { VTX_NULL, VTX_POLY32, VTX_POLY64, VTX_MODVOL, VTX_SPRITE };
	TaCmd ta_cmd = CMD_MAIN;
	VtxFn vtx_fn = VTX_NULL;
	int cur_list = -1;
	void parse_reset();
	int parse(const u8 *data, int size);   // bytes taken; throws on a bad parameter
	bool start_list(u32 list);
	void end_list();

	void execute(const u8 *data, int size);
	Frame frame;
	void log(u8 kind, const u8 *p, u32 n);
};

} // namespace naomi2
