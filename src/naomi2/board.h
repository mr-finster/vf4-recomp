// The NAOMI 2 board as VF4 Evolution uses it (docs/vf4-step0.md section 7): the SH-4's memory map, its on-chip
// modules, Holly, the PowerVR2 and Elan registers, Maple/JVS, the cart and the AICA. Built up in the order the boot
// touches them (docs/step2-core.md); anything not built yet is kept as plain storage and counted, so the
// lockstep trace shows where the next piece is needed.
#pragma once
#include "../sh4/sh4.h"
#include "aica.h"
#include "cart.h"
#include "holly.h"
#include "maple.h"
#include "onchip.h"
#include "sched.h"
#include "ta.h"
#include "x76f100.h"
#include "recolour.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace naomi2 {

using sh4::u8;
using sh4::u16;
using sh4::u32;
using sh4::u64;

class Board : public sh4::Bus
{
public:
	sh4::Cpu cpu;
	Scheduler sched;
	OnChip onchip{cpu, sched};
	Holly holly{cpu, sched};
	Cart cart;
	Maple maple{holly, sched};
	Ta ta{holly, sched};
	Aica aica{holly, sched};
	u8 eeprom_power_on[128] = {};   // the EEPROM's contents at power-on (main_eeprom.bin, 16-bit words swapped)
	X76F100 main_serial, rom_serial;   // the main board's and the cart's ID chips
	std::vector<u8> bios;           // 2 MB
	std::vector<u8> ram;            // 32 MB main RAM (area 3)
	std::vector<u8> aram;           // 8 MB sound RAM (area 0, 0x00800000)
	std::vector<u8> vram;           // 16 MB video RAM (area 1)
	VramPages vram_pages;           // pages written, for copies of video RAM (ta.h)
	std::vector<u8> eram;           // 32 MB Elan RAM (area 2)
	std::function<void()> on_field; // every vblank (line 0), before the lockstep stop
	TexRecolours recolours;   // (vf4_custom_patch's own hair and eye colours: the renderer's to apply, Renderer::recolours)
	std::map<u32, u32> colour_saved;   // (vf4_custom_patch's own colours: the colour table's words as they were, to put back)

	// Registers not modelled yet: plain storage, with a count of every access, so a run lists what is missing
	std::map<u32, u32> regs;
	std::map<u32, u64> unknown_reads, unknown_writes;
	std::map<u32, u64> unmapped_reads, unmapped_writes;   // pages with nothing mapped (fine if the reference agrees)
	u8 ocr[8192] = {};              // the SH-4's on-chip RAM
	u8 sram[32768] = {};            // NAOMI's battery-backed RAM (area 0, 0x00200000), blank at power-on
	u64 yuv_writes = 0;             // 32-byte blocks sent to the YUV converter (not yet processed)
	u32 printer_status = 0xF;       // NAOMI G2 printer port
	// The Elan's registers (area 2, page 0x08); its command port (page 0x09) and status are in ta
	u32 elan_reg10 = 0, elan_reg30 = 0x31;
	u32 elan_read(u32 addr);
	static u32 vram_map32(u32 addr);
	void vram_write32(u32 addr, u32 v);
	void elan_write(u32 addr, u32 v);

	Board(std::vector<u8> bios_rom, const std::vector<u8> &serial_contents, const std::vector<u8> &eeprom_file);
	u8 *ram_ptr(u32 addr, u32 size);   // main RAM behind an address, or null
	// (a patch's write to sound RAM, the page marked for save states as a write of the game's is)
	void aram_set32(u32 off, u32 v)
	{
		if (off + 4 > aram.size()) return;
		memcpy(aram.data() + off, &v, 4);
		aram_gen[off >> 12] = snap_gen;
	}
	void reset();

	// Save states (state_io.h), for netplay's rollback: everything the run depends on, the devices and all four
	// memories but the ROMs (about 88 MB). save_state reuses the buffer's memory; load_state restores one this build
	// saved, false (the board then half restored: reset it) if it isn't one. Loaded, the recompiler hears of every
	// page of compiled code that changed, and the player's copies of video RAM are told every page changed.
	void save_state(std::vector<u8> &out);
	bool load_state(const u8 *p, size_t n);
	// Video or Elan RAM written from outside the game (the preview's colours, vf4_preview.cpp), each page marked as
	// the game's writes mark it: the next save copies it, the player's copies of video RAM hear of it
	void poke_vram(u32 off, const u8 *p, size_t n);
	void poke_eram(u32 off, const u8 *p, size_t n);
	static constexpr u32 STATE_MAGIC = 0x53344656, STATE_VERSION = 1;   // "VF4S"
	// A state's first bytes are this board's alone (which board, since which reset, which save): two boards in the
	// same state have the same bytes after them, and only those are compared or hashed
	static constexpr size_t STATE_HEADER = 24;
	// When video and Elan RAM's pages were last written, for a board looked at from outside: mark(), then later a page's
	// number over it says it was written since (the saves' own numbers: a mark is as a save that copied nothing)
	u32 mark() { return snap_gen++; }
	u32 vram_page_at(u32 off) const { return vram_gen[off >> 12]; }
	u32 eram_page_at(u32 off) const { return eram_gen[off >> 12]; }
	size_t fixed_state_size() const { return STATE_HEADER + ram.size() + aram.size() + vram.size() + eram.size(); }
	// Saves copy the memories by the 4 KB pages written since the buffer's last save (each page's save generation
	// when last written); main RAM through the recompiler's watch (sh4::Recompiler::arm_watch), whole without one

	// sh4::Bus
	u16 fetch16(u32 addr) override;
	u8 read8(u32 addr) override;
	u16 read16(u32 addr) override;
	u32 read32(u32 addr) override;
	u64 read64(u32 addr) override;
	void write8(u32 addr, u8 v) override;
	void write16(u32 addr, u16 v) override;
	void write32(u32 addr, u32 v) override;
	void write64(u32 addr, u64 v) override;
	void storeQueue(u32 addr, const u32 data[8]) override;
	void sliceEnd() override;
	bool timer_at(u32 addr, int32_t cycle_counter, u32 &v) override { return onchip.timer_at(addr, cycle_counter, v); }
	static_assert(Scheduler::SLICE == sh4::SLICE, "the scheduler's slice is the CPU's");
	int32_t slices_free() override { return sched.next >= 0 ? sched.next / Scheduler::SLICE : 0; }   // (Scheduler::slice_end ticks once next < 0)
	void slices_pass(int32_t n) override { sched.next -= n * Scheduler::SLICE; }

private:
	template <class IO> void state_io(IO &io);
	u32 snap_gen = 1, snap_id = 0, snap_epoch = 0;
	u32 ram_valid_from = ~0u;    // the save the RAM watch has run unbroken since (~0: never armed)
	u64 seen_lost = 0;           // the recompiler's watch_lost at the last save
	std::vector<u32> ram_gen, aram_gen, vram_gen, eram_gen;
	void power_on_events();
	int naomi_dma();
	template <class T> T read(u32 addr);
	template <class T> T area0_read(u32 addr);
	template <class T> T ocr_read(u32 addr);
	template <class T> void ocr_write(u32 addr, T v);
	template <class T> void area0_write(u32 addr, T v);
	template <class T> void write(u32 addr, T v);
	u32 reg_read(u32 addr, int size);
	void reg_write(u32 addr, u32 v, int size);
};

} // namespace naomi2
