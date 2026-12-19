#include "board.h"
#include "state_io.h"

#include <atomic>
#include <random>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace naomi2 {

Board::Board(std::vector<u8> bios_rom, const std::vector<u8> &serial_contents, const std::vector<u8> &eeprom_file)
	: bios(std::move(bios_rom)), ram(32 << 20), aram(8 << 20), vram(16 << 20), eram(32 << 20)
{
	cpu.bus = this;
	cpu.ram = ram.data();
	// The EEPROM file holds big-endian 16-bit words (as MAME loads it); the reference swaps each pair
	if (eeprom_file.size() == 128)
		for (int i = 0; i < 128; i += 2)
		{
			eeprom_power_on[i] = eeprom_file[i + 1];
			eeprom_power_on[i + 1] = eeprom_file[i];
		}
	maple.read32 = [this](u32 a) { return read32(a); };
	maple.ram_ptr = [this](u32 a, u32 n) { return ram_ptr(a, n); };
	maple.ram_written = [this](u32 a, u32 n) { cpu.ram_written(a, n); };
	maple.init();
	holly.on_vblank_out = [this] { maple.vblank_out(); };
	if (serial_contents.size() == 132)
	{
		main_serial.set_data(serial_contents.data());
		rom_serial.set_data(serial_contents.data());
	}
	cart.serial = &rom_serial;
	// The DIMM board (GD-ROM sets): its interrupt, its view of the SH-4's memory, its once-a-second poll
	cart.ext_irq = [this](bool on) { if (on) holly.raise(H_EXT_PCI); else holly.cancel(H_EXT_PCI); };
	cart.ext_irq_pending = [this] { return (holly.istext >> 3) & 1; };
	cart.mem_read32 = [this](u32 a) { return read32(a); };
	cart.mem_write32 = [this](u32 a, u32 v) { write32(a, v); };
	cart.dimm_timer = [this](int cycles) { sched.request(S_DIMM, cycles); };
	sched.set_callback(S_DIMM, [this](int, int) { return cart.dimm_tick(); });
	// PDTRA bit 5 chip select, 4 reset, 2 clock, 3 data; reads give the data on bit 3, and bit 0 set (the BIOS
	// takes that to mean an X76F100 rather than an AT93C46)
	onchip.pdtra_read = [this] { return (u32)(main_serial.read_sda() << 3) | 1; };
	onchip.pdtra_write = [this](u32 v) {
		main_serial.write_cs(v & 0x20);
		main_serial.write_rst(v & 0x10);
		main_serial.write_scl(v & 4);
		main_serial.write_sda(v & 8);
	};
	onchip.init();
	holly.init();
	ta.vram = &vram;
	ta.vpages = &vram_pages;
	ta.eram = &eram;
	// save states' page generations (state_io.h): each memory's writers mark the pages they write
	ram_gen.assign(ram.size() / 4096, 0);
	aram_gen.assign(aram.size() / 4096, 0);
	vram_gen.assign(vram.size() / 4096, 0);
	eram_gen.assign(eram.size() / 4096, 0);
	cpu.eram = eram.data();
	cpu.eram_gen = eram_gen.data();
	cpu.eram_gen_now = &snap_gen;
	vram_pages.snap = vram_gen.data();
	vram_pages.snap_now = &snap_gen;
	aica.ram_gen = aram_gen.data();
	aica.ram_gen_now = &snap_gen;
	aica.sound.ram_gen = aram_gen.data();
	aica.sound.ram_gen_now = &snap_gen;
	// (which board a state is from: a number of its own each. By its address, till 17 Dec: a board made where one had been
	// let go took that one's states for its own, only the pages written since put back. From a number of this start of the
	// program's: one sent by another computer is never this one's)
	static std::atomic<u32> boards{std::random_device{}()};
	do snap_id = ++boards; while (!snap_id);   // (0: no board's, a state kept in a file)
	ta.ram = &ram;
	ta.dmac_sar2 = [this] { return onchip.dmac.at(0x20); };
	ta.init();
	aica.aram = &aram;
	aica.init();
	holly.on_pvr_write = [this](u32 off, u32 v) { return ta.pvr_write(off, v); };
	// NAOMI DMA (G1): the cart's DMA port to memory, 1 KB at a time, 10 cycles a byte (the reference's 20 MB/s)
	holly.rw(0x005F7414).write = [this](u32, u32 v) {     // GDEN
		holly.sbv(0x005F7414) = v & 1;
		if (!(v & 1) && holly.sbv(0x005F7418) == 1)
		{
			holly.sbv(0x005F7418) = 0;
			sched.request(S_NAOMI_DMA, -1);
		}
	};
	holly.rw(0x005F7418).write = [this](u32, u32 v) {     // GDST
		if (!(v & 1) || holly.sbv(0x005F7418) == 1 || holly.sbv(0x005F7414) == 0)
			return;
		holly.sbv(0x005F7418) = 1;
		holly.sbv(0x005F74F4) = holly.sbv(0x005F7404) & 0x1FFFFFE0;   // GDSTARD
		holly.sbv(0x005F74F8) = 0;                                    // GDLEND
		sched.request(S_NAOMI_DMA, (int)std::min<u32>(holly.sbv(0x005F7408), 1024) * 10);
	};
	sched.set_callback(S_NAOMI_DMA, [this](int, int) { return naomi_dma(); });
	holly.on_vblank = [this] {
		if (on_field)
			on_field();
		// Reference (lockstep, vblank pacing): the frontend stops the CPU at every vblank, which ends the
		// current slice after the instruction running and makes the next one a single instruction
		cpu.stop();
	};
}

void Board::reset()
{
	snap_epoch++;   // (save states from before: whole, not by pages)
	std::fill(ram.begin(), ram.end(), 0);
	std::fill(aram.begin(), aram.end(), 0);
	std::fill(vram.begin(), vram.end(), 0);
	vram_pages.touch(0, (u32)vram.size());
	std::fill(eram.begin(), eram.end(), 0);
	regs.clear();
	printer_status = 0xF;
	memset(sram, 0, sizeof sram);
	yuv_writes = 0;
	elan_reg10 = 0;
	elan_reg30 = 0x31;
	std::fill(std::begin(ocr), std::end(ocr), 0);
	sched.reset();
	cpu.reset();
	onchip.reset();
	holly.reset();
	maple.reset();
	ta.reset();
	aica.reset();
	memcpy(maple.eeprom, eeprom_power_on, 128);
	cart.reset();
	main_serial.reset();
	rom_serial.reset();
	power_on_events();
}

// The events pending at power-on, as in the reference (its scheduler log at the first instruction)
void Board::power_on_events()
{
	// AICA: one sound sample every 4,535 cycles (44.1 kHz). The ARM7 is held in reset at power-on.
	sched.set_callback(S_AICA, [this](int, int) { return aica.tick(); });
	sched.request(S_AICA, 4535);
	// The AICA's real-time clock: a second. Reference (lockstep runs): it starts at 1970-01-01 00:00.
	sched.set_callback(S_RTC_SECOND, [this](int, int) { aica.rtc++; return 200000000; });
	sched.request(S_RTC_SECOND, 200000000);
	// SCIF: its frame timer was started by its reset (OnChip::reset, scif_baud)
	// SPG: the first video line
	sched.set_callback(S_SPG, [this](int remain, int jitter) { return holly.spg_line(remain, jitter); });
	holly.spg_sync();
}

// The SH-4's address space, page by page on the address's top byte, as the reference maps it (sh4_mem.cpp,
// mem_map_default): below 0xE0 the 32 pages 0x00-0x1F repeat eight times; 0x7C-0x7F are the on-chip RAM; 0xE0-0xE3
// the store queues; 0xFF the on-chip registers. A page with nothing mapped reads 0 and drops writes.
template <class T> T Board::read(u32 addr)
{
	u32 page = addr >> 24;
	if (page >= 0xE0)
	{
		if (page == 0xFF)
			return (T)onchip.read(addr, sizeof(T));
		if (page <= 0xE3)
		{
			T v;
			memcpy(&v, (const u8 *)cpu.s.sq + (addr & 63 & ~(sizeof(T) - 1)), sizeof(T));
			return v;
		}
		return (T)reg_read(addr, sizeof(T));              // 0xF0-0xF7 cache and TLB arrays: not yet
	}
	if (page >= 0x7C && page <= 0x7F)
		return ocr_read<T>(addr);
	switch (page & 0x1F)
	{
	case 0x00: case 0x01: case 0x02: case 0x03:
		return area0_read<T>(addr & 0x1FFFFFFF);
	case 0x0C: case 0x0D: case 0x0E: case 0x0F:
	{
		T v;
		memcpy(&v, &ram[addr & 0x1FFFFFF], sizeof(T));
		return v;
	}
	case 0x08:                                      // the Elan's registers: 32-bit only
		return sizeof(T) == 4 ? (T)elan_read(addr) : 0;
	case 0x09:                                      // the Elan's command port: write only
		return 0;
	case 0x0A: case 0x0B:                           // Elan RAM (32 MB, mirrored)
	{
		T v;
		memcpy(&v, &eram[addr & 0x1FFFFFF], sizeof(T));
		return v;
	}
	case 0x04: case 0x06:                           // video RAM, 64-bit path
	{
		T v;
		memcpy(&v, &vram[addr & 0xFFFFFF], sizeof(T));
		return v;
	}
	case 0x05: case 0x07:                           // video RAM, 32-bit path (the two banks interleaved)
	{
		T v;
		memcpy(&v, &vram[vram_map32(addr) & ~(u32)(sizeof(T) - 1)], sizeof(T));
		return v;
	}
	case 0x11: case 0x13:                           // area 4: video RAM by the path LMMODE0/1 picks
	{
		bool path32 = holly.sbv(page & 2 ? 0x005F6888 : 0x005F6884) == 1;
		T v;
		memcpy(&v, &vram[path32 ? vram_map32(addr) & ~(u32)(sizeof(T) - 1) : addr & 0xFFFFFF], sizeof(T));
		return v;
	}
	case 0x14: case 0x15: case 0x16: case 0x17:     // external devices (area 5): read 0
		return 0;
	}
	unmapped_reads[addr]++;
	return 0;
}

template <class T> void Board::write(u32 addr, T v)
{
	u32 page = addr >> 24;
	if (page >= 0xE0)
	{
		if (page == 0xFF)
			onchip.write(addr, (u32)v, sizeof(T));
		else if (page <= 0xE3)
			memcpy((u8 *)cpu.s.sq + (addr & 63 & ~(sizeof(T) - 1)), &v, sizeof(T));
		else
			reg_write(addr, (u32)v, sizeof(T));
		return;
	}
	if (page >= 0x7C && page <= 0x7F)
	{
		ocr_write<T>(addr, v);
		return;
	}
	switch (page & 0x1F)
	{
	case 0x00: case 0x01: case 0x02: case 0x03:
		area0_write<T>(addr & 0x1FFFFFFF, v);
		return;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F:
		memcpy(&ram[addr & 0x1FFFFFF], &v, sizeof(T));
		cpu.ram_written(addr, sizeof(T));
		return;
	case 0x08:
		if (sizeof(T) == 4)
			elan_write(addr, (u32)v);
		return;
	case 0x09:
		if (sizeof(T) == 4)
		{
			ta.cmd_write((addr & 31) / 4, (u32)v);
		}
		return;
	case 0x0A: case 0x0B:
		memcpy(&eram[addr & 0x1FFFFFF], &v, sizeof(T));
		eram_gen[(addr & 0x1FFFFFF) >> 12] = snap_gen;
		return;
	case 0x04: case 0x06:
		memcpy(&vram[addr & 0xFFFFFF], &v, sizeof(T));
		vram_pages.touch(addr & 0xFFFFFF);
		return;
	case 0x05: case 0x07:
		if (sizeof(T) == 1)
			return;                                     // Reference: byte writes to the 32-bit path are dropped
		memcpy(&vram[vram_map32(addr & ~(u32)(sizeof(T) - 1))], &v, sizeof(T));
		vram_pages.touch(vram_map32(addr & ~(u32)(sizeof(T) - 1)));
		return;
	case 0x11: case 0x13:
	{
		bool path32 = holly.sbv(page & 2 ? 0x005F6888 : 0x005F6884) == 1;
		if (!path32)
		{
			memcpy(&vram[addr & 0xFFFFFF], &v, sizeof(T));
			vram_pages.touch(addr & 0xFFFFFF);
		}
		else if (sizeof(T) != 1)
		{
			memcpy(&vram[vram_map32(addr & ~(u32)(sizeof(T) - 1))], &v, sizeof(T));
			vram_pages.touch(vram_map32(addr & ~(u32)(sizeof(T) - 1)));
		}
		return;
	}
	case 0x14: case 0x15: case 0x16: case 0x17:
		return;
	}
	unmapped_writes[addr]++;
}

// The SH-4's on-chip RAM (the operand cache used as RAM, CCR.ORA): 8 KB in two 4 KB halves picked by address bit
// 12, or bit 25 when CCR.OIX is set. With ORA clear, reads give 0 and writes are dropped.
static u32 ocr_offset(u32 addr, u32 ccr)
{
	return ((addr >> ((ccr & 0x80) ? 13 : 1)) & 0x1000) | (addr & 0xFFF);
}
template <class T> T Board::ocr_read(u32 addr)
{
	u32 ccr = onchip.ccn.at(0x1C);
	if (!(ccr & 0x20))
		return 0;
	T v;
	memcpy(&v, &ocr[ocr_offset(addr, ccr)], sizeof(T));
	return v;
}
template <class T> void Board::ocr_write(u32 addr, T v)
{
	u32 ccr = onchip.ccn.at(0x1C);
	if (ccr & 0x20)
		memcpy(&ocr[ocr_offset(addr, ccr)], &v, sizeof(T));
}

// The Elan's registers (elan.cpp): page 0x08 also reaches Holly's and the video chip's registers
u32 Board::elan_read(u32 paddr)
{
	u32 addr = paddr & 0x01FFFFFF;
	switch (addr >> 16)
	{
	case 0x5F:
		if (addr >= 0x005F6800 && addr <= 0x005F7CFF) return holly.sb_read(paddr);
		if (addr >= 0x005F8000 && addr <= 0x005F9FFF) return holly.pvr_read(paddr);
		return 0;
	case 0x80:
		switch (addr & 0xFF)
		{
		case 0x00: return 0xE1AD0000;   // ID
		case 0x04: return 0x10;         // revision
		case 0x0C: return 1;            // command queue level
		case 0x10: return elan_reg10;   // SH-4 interface control
		case 0x14: return 0x2029;       // SDRAM refresh
		case 0x1C: return 0x87320961;   // SDRAM configuration
		case 0x30: return elan_reg30;   // macro tiler
		case 0x74: return ta.reg74;     // status: 1 DMA done, 2 command done
		default: return 0;
		}
	}
	return 0;
}

void Board::elan_write(u32 paddr, u32 v)
{
	u32 addr = paddr & 0x01FFFFFF;
	switch (addr >> 16)
	{
	case 0x5F:
		if (addr >= 0x005F6800 && addr <= 0x005F7CFF) holly.sb_write(paddr, v);
		else if (addr >= 0x005F8000 && addr <= 0x005F9FFF) holly.pvr_write(paddr, v);
		return;
	case 0x80:
		switch (addr & 0xFF)
		{
		case 0x08: if (v == 0) ta.reg74 = 0; return;
		case 0x10: elan_reg10 = v; return;
		case 0x30: elan_reg30 = v; return;
		case 0x74: ta.reg74 &= ~v; return;     // writing 1 clears a status bit
		}
		return;
	}
}

// Area 0 (sb_mem.cpp): 0x00000000-0x01FFFFFF, mirrored at 0x02000000 without the boot ROM and flash. NAOMI 2's
// second video chip answers in the mirror.
template <class T> T Board::area0_read(u32 phys)
{
	u32 addr = phys & 0x01FFFFFF;
	bool mirror = phys & 0x02000000;
	switch (addr >> 21)
	{
	case 0:
		if (addr < 0x200000)
		{
			if (mirror)
				return 0;
			T v;
			memcpy(&v, &bios[addr], sizeof(T));
			return v;
		}
		break;
	case 1:
		if (!mirror && addr < 0x00200000 + sizeof sram)   // the SRAM (byte by byte, offset masked to 32 KB)
		{
			u32 v = 0;
			for (u32 i = 0; i < sizeof(T); i++)
				v |= (u32)sram[(addr + i) & 0x7FFF] << (i * 8);
			return (T)v;
		}
		break;
	case 2:
		if (addr >= 0x005F7000 && addr <= 0x005F70FF)
			return (T)cart.read(addr, sizeof(T));
		if (addr >= 0x005F6800 && addr <= 0x005F7CFF)
			return (T)holly.sb_read(phys);
		if (addr >= 0x005F8000 && addr <= 0x005F9FFF)
			return sizeof(T) == 4 ? (T)holly.pvr_read(phys) : 0;   // Reference: other sizes read 0
		break;
	case 3:
		if (addr >= 0x00700000 && addr <= 0x00707FFF)
			return aica.sh4_read<T>(addr);
		if (addr >= 0x00710000 && addr <= 0x0071000B)
			return (T)aica.rtc_read(addr);
		break;
	case 4: case 5: case 6: case 7:
	{
		T v;
		memcpy(&v, &aram[addr & 0x7FFFFF & ~(sizeof(T) - 1)], sizeof(T));
		return v;
	}
	default:
		// G2 external devices (0x01000000-0x01FFFFFF): NAOMI's printer port, else nothing (reads 0)
		if (addr == 0x01018000)
		{
			u32 r = printer_status;
			printer_status |= 1;
			return (T)r;
		}
		return 0;
	}
	return (T)reg_read(phys, sizeof(T));
}

template <class T> void Board::area0_write(u32 phys, T v)
{
	u32 addr = phys & 0x01FFFFFF;
	bool mirror = phys & 0x02000000;
	switch (addr >> 21)
	{
	case 0:
		if (!mirror && addr < 0x200000)
			return;                                  // the boot ROM
		break;
	case 1:
		if (!mirror && addr < 0x00200000 + sizeof sram)
		{
			for (u32 i = 0; i < sizeof(T); i++)
				sram[(addr + i) & 0x7FFF] = (u8)((u64)v >> (i * 8));
			return;
		}
		break;
	case 2:
		if (addr >= 0x005F7000 && addr <= 0x005F70FF)
		{
			cart.write(addr, (u32)v, sizeof(T));
			return;
		}
		if (addr >= 0x005F6800 && addr <= 0x005F7CFF)
		{
			holly.sb_write(phys, (u32)v);
			return;
		}
		if (addr >= 0x005F8000 && addr <= 0x005F9FFF)
		{
			if (sizeof(T) == 4)
				holly.pvr_write(phys, (u32)v);
			return;                                  // Reference: other sizes are dropped
		}
		break;
	case 3:
		if (addr >= 0x00700000 && addr <= 0x00707FFF)
		{
			aica.sh4_write<T>(addr, v);
			return;
		}
		if (addr >= 0x00710000 && addr <= 0x0071000B)
		{
			aica.rtc_write(addr, (u32)v);
			return;
		}
		break;
	case 4: case 5: case 6: case 7:
	{
		const u32 a = addr & 0x7FFFFF & ~u32(sizeof(T) - 1);
		memcpy(&aram[a], &v, sizeof(T));
		aram_gen[a >> 12] = snap_gen;            // (save states: the page written)
		return;
	}
	default:
		if (addr == 0x01018000)
			printer_status &= ~1u;                   // the printer's data register (0x01010000) prints nothing here
		return;
	}
	reg_write(phys, (u32)v, sizeof(T));
}

u32 Board::reg_read(u32 addr, int size)
{
	unknown_reads[addr]++;
	auto it = regs.find(addr);
	u32 v = it == regs.end() ? 0 : it->second;
	return size == 1 ? (v & 0xFF) : size == 2 ? (v & 0xFFFF) : v;
}

void Board::reg_write(u32 addr, u32 v, int size)
{
	unknown_writes[addr]++;
	regs[addr] = size == 1 ? (v & 0xFF) : size == 2 ? (v & 0xFFFF) : v;
}

// Main RAM behind an address (pages 0x0C-0x0F of each 0x20 block), for DMA engines; null elsewhere
u8 *Board::ram_ptr(u32 addr, u32 size)
{
	u32 page = addr >> 24;
	if (page >= 0xE0 || (page & 0x1F) < 0x0C || (page & 0x1F) > 0x0F)
		return nullptr;
	u32 off = addr & 0x1FFFFFF;
	if (off + size > ram.size())
		return nullptr;
	return &ram[off];
}

u16 Board::fetch16(u32 addr) { return read<u16>(addr); }
u8 Board::read8(u32 addr) { return read<u8>(addr); }
u16 Board::read16(u32 addr) { return read<u16>(addr); }
u32 Board::read32(u32 addr) { return read<u32>(addr); }
u64 Board::read64(u32 addr) { return (u64)read<u32>(addr) | (u64)read<u32>(addr + 4) << 32; }
void Board::write8(u32 addr, u8 v) { write<u8>(addr, v); }
void Board::write16(u32 addr, u16 v) { write<u16>(addr, v); }
void Board::write32(u32 addr, u32 v) { write<u32>(addr, v); }
void Board::write64(u32 addr, u64 v) { write<u32>(addr, (u32)v); write<u32>(addr + 4, (u32)(v >> 32)); }

// pref to the store-queue area: 32 bytes to the area QACR0 names. Reference: QACR0's area is used for both
// queues (QACR1 is never consulted).
void Board::storeQueue(u32 addr, const u32 data[8])
{
	u32 area = (onchip.qacr[0] >> 2) & 7;
	u32 target = (area << 26) | (addr & 0x03FFFFE0);
	if (area != 4)
	{
		// The Elan RAM (area 2's pages 0x0A-0x0B: the game's command lists, about 50,000 words a field) and main RAM
		// (area 3) in one copy: the 32 bytes lie in one 4 KB page, so the same bytes and marks as 8 write32s
		const u32 page = (target >> 24) & 0x1F;
		if (page == 0x0A || page == 0x0B)
		{
			const u32 off = target & 0x1FFFFFF;
			memcpy(&eram[off], data, 32);
			eram_gen[off >> 12] = snap_gen;
			return;
		}
		if (page >= 0x0C)
		{
			memcpy(&ram[target & 0x1FFFFFF], data, 32);
			cpu.ram_written(target, 32);
			return;
		}
		for (int i = 0; i < 8; i++)
			write32(target + i * 4, data[i]);
		return;
	}
	// Area 4: the TA's polygon input, the YUV converter, or video RAM
	u32 a = target & 0x01FFFFE0;
	if (a < 0x800000)
		ta.sq_block(data);
	else if (a < 0x1000000)
		yuv_writes++;                                // the YUV converter: not yet
	else
	{
		bool path64 = holly.sbv(target & 0x02000000 ? 0x005F6888 : 0x005F6884) == 0;
		for (int i = 0; i < 8; i++)
		{
			if (path64)
			{
				memcpy(&vram[(a & 0xFFFFFF) + i * 4], &data[i], 4);
				vram_pages.touch((a & 0xFFFFFF) + i * 4);
			}
			else
			{
				memcpy(&vram[vram_map32(a + i * 4)], &data[i], 4);
				vram_pages.touch(vram_map32(a + i * 4));
			}
		}
	}
}

// The 32-bit path to video RAM: the two 4 MB banks are interleaved every 32 bits to make the 64-bit bus
u32 Board::vram_map32(u32 off)
{
	u32 bank = (off >> 22) & 1;
	return (off & 0x800003) | ((off & 0x3FFFFC) * 2) | (bank * 4);
}

// One step of the NAOMI DMA: up to 1 KB from the cart's DMA port
int Board::naomi_dma()
{
	u32 &start = holly.sbv(0x005F74F4), &done = holly.sbv(0x005F74F8);
	u32 total = holly.sbv(0x005F7408);
	u32 len = std::min<u32>(((total + 31) & ~31u) - done, 1024);
	done += len;
	while (len > 0)
	{
		u32 block = len;
		const u8 *p = cart.dma_ptr(block);
		if (block == 0)
		{
			for (u32 i = 0; i < len; i += 8, start += 8)
				write64(start, 0);                  // Reference: past the end of the cart, zeros
			break;
		}
		if (u8 *dst = ram_ptr(start, block))
		{
			memcpy(dst, p, block);
			cpu.ram_written(start, block);
		}
		else
			for (u32 i = 0; i < block; i += 4)
			{
				u32 w;
				memcpy(&w, p + i, 4);
				write32(start + i, w);
			}
		cart.dma_advance(block);
		len -= block;
		start += block;
	}
	if (total <= done)
	{
		holly.sbv(0x005F7418) = 0;
		holly.raise(H_GDROM_DMA);
		return 0;
	}
	return (int)std::min<u32>(total - done, 1024) * 10;
}

// (tests: the CPU's whole state at every slice end, by the clock. VF4_SLICE_WRITE=file writes each (clock, hash of the
// state); VF4_SLICE_CHECK=file reads one and checks every slice end this run takes against the same clock's there: a
// run with the recompiler, whose wait-loop skips pass some slice ends without taking them, against the interpreter's,
// which takes them all. A per-field or sampled hash misses a register left wrong for a slice or two: VF1-VF3's note,
// 11 Dec. One board at a time: the tools', not the player with its Customize preview's second board)
static const uint8_t *slice_ram = nullptr;
static void slice_trace(const sh4::State &st, uint64_t now)
{
	static const char *wr = getenv("VF4_SLICE_WRITE"), *ck = getenv("VF4_SLICE_CHECK");
	static const char *dp = getenv("VF4_SLICE_DUMP");   // (=clock: the state's words at that slice end, to tell two runs' apart)
	if (dp && now == strtoull(dp, nullptr, 10))
	{
		const uint32_t *w = reinterpret_cast<const uint32_t *>(&st);
		for (size_t i = 0; i < sizeof st / 4; i++) fprintf(stderr, "slice dump %zu %08X\n", i * 4, w[i]);
		if (slice_ram && (st.pc & 0x1C000000) == 0x0C000000 && (st.pc & 0xFFFFFF) >= 24 && (st.pc & 0xFFFFFF) < 0xFFFFF0)   // (main RAM's 16 MB only)
			for (int k = -12; k < 6; k++) { uint16_t o; memcpy(&o, slice_ram + ((st.pc + 2 * k) & 0xFFFFFF), 2); fprintf(stderr, "slice code %08X %04X\n", st.pc + 2 * k, o); }
	}
	if (!wr && !ck) return;
	static FILE *f = fopen(wr ? wr : ck, wr ? "wb" : "rb");
	static uint64_t checked = 0, bad = 0;
	static struct Said { ~Said() { if (ck) fprintf(stderr, "slice check: %llu slice ends checked in all, %llu differ\n", (unsigned long long)checked, (unsigned long long)bad); } } said;
	if (!f) return;
	uint64_t h = 0xCBF29CE484222325ull;
	const uint8_t *b = reinterpret_cast<const uint8_t *>(&st);
	for (size_t i = 0; i < sizeof st; i++) h = (h ^ b[i]) * 0x100000001B3ull;
	uint64_t rec[2] = {now, h};
	if (wr) { fwrite(rec, 8, 2, f); return; }
	uint64_t ref[2];
	while (fread(ref, 8, 2, f) == 2)
	{
		if (ref[0] < now) continue;
		if (ref[0] != now || ref[1] != h)
		{
			if (bad++ < 5) fprintf(stderr, "slice check: at clock %llu (the %lluth checked) the state differs%s\n", (unsigned long long)now,
			                         (unsigned long long)checked, ref[0] != now ? ": no slice end there in the other run" : "");
		}
		checked++;
		if (checked % 5000000 == 0) fprintf(stderr, "slice check: %llu slice ends checked, %llu differ\n", (unsigned long long)checked, (unsigned long long)bad);
		return;
	}
}

void Board::sliceEnd()
{
	slice_ram = ram.data();
	slice_trace(cpu.s, sched.now64());
	sched.slice_end();
}



// ---- save states ----

template <class IO> void Board::state_io(IO &io)
{
	io.section("cpu");
	cpu.state_io(io);
	sched.state_io(io);
	io.section("devices");
	onchip.state_io(io);
	holly.state_io(io);
	cart.state_io(io);
	maple.state_io(io);
	ta.state_io(io);
	aica.state_io(io);
	main_serial.state_io(io);
	rom_serial.state_io(io);
	io.section("board");
	uint64_t n = regs.size();
	io.pod(n);
	if constexpr (IO::loading)
	{
		if (!io.check(n <= 0x10000)) return;
		regs.clear();
		for (uint64_t i = 0; i < n; i++) { u32 k = 0, v = 0; io.pod(k); io.pod(v); regs[k] = v; }
	}
	else
		for (auto &kv : regs) { u32 k = kv.first; io.pod(k); io.pod(kv.second); }
	io.pod(ocr); io.pod(sram); io.pod(yuv_writes); io.pod(printer_status); io.pod(elan_reg10); io.pod(elan_reg30);
}

struct StateHeader { u32 magic, version, id, epoch, gen, pad; };
static_assert(sizeof(StateHeader) == Board::STATE_HEADER);

void Board::save_state(std::vector<u8> &out)
{
	const size_t fixed = fixed_state_size();
	StateHeader h{};
	if (out.size() >= fixed) memcpy(&h, out.data(), sizeof h);
	// a buffer this board saved since its last reset: only the pages written since then are copied
	const bool since = out.size() >= fixed && h.magic == STATE_MAGIC && h.version == STATE_VERSION && h.id == snap_id &&
	                   h.epoch == snap_epoch;
	const u32 prev = since ? h.gen : 0;
	// main RAM's pages are known only while the recompiler's watch has run unbroken since then (the first save with
	// a recompiler sets the watch up, and copies the RAM whole)
	if (cpu.rec && cpu.rec->dirty_gen != ram_gen.data())
	{
		cpu.rec->dirty_gen = ram_gen.data();
		cpu.rec->dirty_now = &snap_gen;
		ram_valid_from = ~0u;
	}
	const bool watched = cpu.rec && cpu.rec->dirty_gen == ram_gen.data();
	if (watched && cpu.rec->watch_lost != seen_lost) ram_valid_from = ~0u;
	const bool ram_paged = watched && ram_valid_from != ~0u && prev >= ram_valid_from;
	// (room for the rest after the memories, a quarter as much again, taken at once: grown as it's written the buffer
	// doubled, 176 MB held for a state of 88, nine of them in Customize's two boards, 13 Dec)
	if (out.capacity() < fixed) out.reserve(fixed + fixed / 4);
	out.resize(fixed);   // (no allocation once the buffer has had a state)
	h = {STATE_MAGIC, STATE_VERSION, snap_id, snap_epoch, snap_gen, 0};
	memcpy(out.data(), &h, sizeof h);
	size_t at = STATE_HEADER;
	auto copy = [&](const std::vector<u8> &mem, const std::vector<u32> &gen, bool paged) {
		if (!since || !paged) memcpy(out.data() + at, mem.data(), mem.size());
		else
			for (size_t q = 0; q < gen.size(); q++)
				if (gen[q] > prev) memcpy(out.data() + at + q * 4096, mem.data() + q * 4096, 4096);
		at += mem.size();
	};
	copy(ram, ram_gen, ram_paged);
	copy(aram, aram_gen, true);
	copy(vram, vram_gen, true);
	copy(eram, eram_gen, true);
	StateWriter w(out, nullptr, true);
	state_io(w);
	// the watch armed again: every page's first write from now on is heard
	if (watched)
	{
		if (ram_valid_from == ~0u) ram_valid_from = snap_gen;
		cpu.rec->arm_watch();
		seen_lost = cpu.rec->watch_lost;
	}
	snap_gen++;   // (writes from now on are after this save)
}

void Board::poke_vram(u32 off, const u8 *p, size_t n)
{
	if (!n || off >= vram.size() || n > vram.size() - off) return;
	memcpy(&vram[off], p, n);
	vram_pages.touch(off, (u32)n);
}

void Board::poke_eram(u32 off, const u8 *p, size_t n)
{
	if (!n || off >= eram.size() || n > eram.size() - off) return;
	memcpy(&eram[off], p, n);
	for (size_t q = off >> 12; q <= (off + n - 1) >> 12; q++) eram_gen[q] = snap_gen;
}

bool Board::load_state(const u8 *p, size_t n)
{
	const size_t fixed = fixed_state_size();
	StateHeader h{};
	if (n < fixed) return false;
	memcpy(&h, p, sizeof h);
	if (h.magic != STATE_MAGIC || h.version != STATE_VERSION) return false;
	// a state this board saved since its last reset: only the pages written since it was saved differ
	const bool since = h.id == snap_id && h.epoch == snap_epoch;
	const bool watched = cpu.rec && cpu.rec->dirty_gen == ram_gen.data();
	if (watched && cpu.rec->watch_lost != seen_lost) ram_valid_from = ~0u;
	const bool ram_paged = since && watched && ram_valid_from != ~0u && h.gen >= ram_valid_from;
	size_t at = STATE_HEADER;
	auto restore = [&](std::vector<u8> &mem, std::vector<u32> &gen, bool paged, int which) {
		for (size_t q = 0; q < gen.size(); q++)
		{
			u8 *dst = mem.data() + q * 4096;
			const u8 *src = p + at + q * 4096;
			if (paged ? gen[q] <= h.gen : !memcmp(dst, src, 4096)) continue;
			memcpy(dst, src, 4096);
			gen[q] = snap_gen;   // (changed now: the next save into any buffer copies it)
			if (which == 0 && cpu.rec && (cpu.rec->code_pages[q] & 1)) cpu.rec->code_written((u32)q * 4096, 4096);
			if (which == 2) vram_pages.touch((u32)q * 4096);   // (the player's copies of video RAM: changed)
		}
		at += mem.size();
	};
	restore(ram, ram_gen, ram_paged, 0);
	restore(aram, aram_gen, since, 1);
	restore(vram, vram_gen, since, 2);
	restore(eram, eram_gen, since, 3);
	StateReader r(p + fixed, n - fixed);
	state_io(r);
	return r.done();
}

} // namespace naomi2
