#include "boot_ahead.h"
#include "vf4_preview.h"
#include "../naomi2/board.h"
#include "../naomi2/romset.h"
#include "../rec/sh4_rec.h"
#include <chrono>
#include <cstdio>
#include <cstring>

namespace vf4net {

void BootAhead::stop()
{
	quit = true;
	if (th.joinable()) th.join();
	quit = false;
	on = false;
	want = 0;
	std::lock_guard<std::mutex> g(m);
	made.clear();
	made.shrink_to_fit();
}

bool BootAhead::take(std::vector<uint8_t> &state)
{
	if (on) return false;
	std::lock_guard<std::mutex> g(m);
	if (made.empty()) return false;
	state = std::move(made);
	made.clear();
	return true;
}

void BootAhead::start(const std::string &zip, const std::vector<uint8_t> &bios, std::vector<uint8_t> blob, bool cards)
{
	stop();
	want = Adapter::key_for(blob, cards);
	if (!want) return;
	on = true;
	th = std::thread([this, zip, bios, blob = std::move(blob), cards] {
		vf4preview::background_priority();
		const auto t0 = std::chrono::steady_clock::now();
		[&] {
			naomi2::RomSet roms;
			if (!roms.load(zip)) return;
			auto board = std::make_unique<naomi2::Board>(roms.bios, roms.serial, roms.eeprom);
			if (quit || !board->cart.load(zip)) return;
			board->bios = bios;
			board->reset();
			const std::string set = zip.substr(zip.find_last_of("/\\") + 1, zip.size() - zip.find_last_of("/\\") - 5);
			const sh4rec::Map *map = sh4rec::disc_map(set);
			sh4rec::Rec rec(map ? *map : sh4rec::vf4_map);
			if (board->cart.rom.size() >= 0x424) { uint32_t e; memcpy(&e, &board->cart.rom[0x420], 4); rec.game_entry = e; }
			board->cpu.rec = &rec;
			Adapter a(*board);
			a.fresh_rec = [&] { rec.restart(); board->cpu.rec = &rec; };
			a.give_up = [this] { return quit.load(); };
			std::vector<uint8_t> state;
			if (a.boot_state(blob, cards, state)) {
				std::lock_guard<std::mutex> g(m);
				made = std::move(state);
			}
			board->cpu.rec = nullptr;
		}();
		took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		on = false;
	});
}

} // namespace vf4net
