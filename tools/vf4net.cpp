// A netplay match between two boards in one process, over a simulated wire (src/net's SimWire: latency, jitter,
// loss), each player's input random (the stick and buttons held a few frames each, Start now and then), on a clock
// the test moves on. The sessions' own desync check runs every 30 frames: a desync ends the run. At the end, how
// far it got, the rollbacks and what each side's steps cost.
//
//   vf4net --game ~/Downloads/vf4evoct.zip [--frames 3000] [--delay 2] [--ping 60] [--jitter 8] [--loss 0.01]
//          [--seed 1] [--soft | --pace]   (--soft: the player's soft time sync;
//          --pace: that and each side's clock slowed while ahead, as the player's Online::slow_down)
//   vf4net --game ZIP --stress [--looks] [--frames 2000]: the rollback check without a wire; with --looks the two
//   sides dressed differently (each fighter's look at random, its items from the game's lists, change moves on Final
//   Tuned), A the host and B the
//   guest, the looks passed as the handshake's extra does; with --rejoin N each side a session of its own first (A N
//   frames, B N/2), the match's begin then on the recompiler kept from it (Rec::restart), as a room's next pair,
//   one side's begin its boot kept (A's; VF4NET_KEPT_B=1 B's), the other's whole. Over the wire, --rejoin N: both
//   sides' boots kept from a session before, the match's begins load them (READY's check); --spoil: the guest's
//   loaded with a byte changed, so both must start again whole; --slow-boot F: a poll's own time passes on the wire's
//   clock F times over (a slow PC's boot in it, as the guest's whole start after a failed check)
//   vf4net --words "text" | --words-check: the cards' swear filter on a line, or on its cases (exits 1 if any's wrong)
#include "../src/naomi2/board.h"
#include "../src/naomi2/romset.h"
#include "../src/host/vf4_netplay.h"
#include "../src/host/unlocks.h"
#include "../src/net/link.h"
#include "../src/net/session.h"
#include "../src/rec/sh4_rec.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>

using namespace naomi2;

namespace {

struct Side
{
	RomSet roms;
	std::unique_ptr<Board> board;
	std::unique_ptr<sh4rec::Rec> rec;
	std::unique_ptr<vf4net::Adapter> adapter;
	const sh4rec::Map *map = nullptr;
	bool load(const std::string &game)
	{
		if (!roms.load(game)) { fprintf(stderr, "vf4net: %s\n", roms.error.c_str()); return false; }
		board = std::make_unique<Board>(roms.bios, roms.serial, roms.eeprom);
		if (!board->cart.load(game)) { fprintf(stderr, "vf4net: %s\n", board->cart.error.c_str()); return false; }
		if (roms.fit_region(board->cart.rom)) board->bios = roms.bios;
		board->reset();
		const std::string set = game.substr(game.find_last_of('/') + 1, game.size() - game.find_last_of('/') - 5);
		map = sh4rec::disc_map(set);
		if (!map) map = &sh4rec::vf4_map;
		adapter = std::make_unique<vf4net::Adapter>(*board);
		adapter->fresh_rec = [this] {
			if (rec && getenv("VF4NET_FRESH_REC") == nullptr) { rec->restart(); board->cpu.rec = rec.get(); return; }   // (as the player's)
			rec = std::make_unique<sh4rec::Rec>(*map);
			if (board->cart.rom.size() >= 0x424) { uint32_t e; memcpy(&e, &board->cart.rom[0x420], 4); rec->game_entry = e; }
			board->cpu.rec = rec.get();
		};
		adapter->rec_build = [this] { if (rec) rec->ensure(board->cpu); };   // (compiled only if it's neither the build running nor a kept one)
		adapter->rec_hurry = [this] { if (rec) rec->hurry(board->cpu); };
		adapter->rec_in_game = [this] { if (rec) rec->resume_game(); };
		return true;
	}
};

// A player's random input: a held stick direction and buttons, changed every 4-20 frames; Start pressed for 5
// frames every so often
struct Player
{
	std::mt19937 rng;
	uint32_t held = 0;
	int left = 0;
	explicit Player(uint32_t seed) : rng(seed) {}
	uint16_t next(uint32_t frame)
	{
		if (--left <= 0)
		{
			static const uint32_t DIRS[] = {0, NAOMI_UP, NAOMI_DOWN, NAOMI_LEFT, NAOMI_RIGHT, NAOMI_DOWN | NAOMI_LEFT,
			                                NAOMI_DOWN | NAOMI_RIGHT, NAOMI_UP | NAOMI_RIGHT};
			held = DIRS[rng() % 8];
			const uint32_t b = rng() % 8;
			if (b & 1) held |= NAOMI_BTN0;
			if (b & 2) held |= NAOMI_BTN1;
			if ((b & 4) && rng() % 3 == 0) held |= NAOMI_BTN2;
			left = 4 + int(rng() % 17);
		}
		uint32_t in = held;
		if (frame % 240 < 5) in |= NAOMI_START;
		return vf4net::pack(in);
	}
};

}

int main(int argc, char **argv)
{
	if (argc == 3 && std::string(argv[1]) == "--words")   // (the cards' swear filter on one line: Adapter::clean_words)
	{
		printf("%s\n", vf4net::Adapter::clean_words(argv[2]).c_str());
		return 0;
	}
	if (argc == 2 && std::string(argv[1]) == "--words-check")   // (the swear filter's cases: starred or left; exits 1 if any's wrong)
	{
		struct Case { const char *in; bool starred; };
		static const Case cases[] = {{"SHINIGAMI", false}, {"YAMASHITA", false}, {"MATSUSHITA", false}, {"KINOSHITA", false}, {"MORISHITA", false},
		                             {"SHIITAKE", false}, {"SHITAKE", false}, {"SALTWATER", false}, {"COOK", false}, {"SCUNTHORPE", false}, {"ASSASSIN", false},
		                             {"AS", false}, {"CLASS", false}, {"GRAPE", false}, {"SHIT", true}, {"SH1T", true}, {"SHITASS", true}, {"BULLSHIT", true},
		                             {"N1GGA", true}, {"NIGA", true}, {"TWAT", true}, {"COCK", true}, {"COK", true}, {"COOOK", true}, {"ASS", true}, {"AAASSS", true},
		                             {"F.U.C.K", true}, {"FUUUCK", true}, {"CUNT", true}, {"WHORE", true}};
		int bad = 0;
		for (const Case &c : cases)
		{
			const std::string out = vf4net::Adapter::clean_words(c.in);
			const bool starred = out.find('*') != std::string::npos;
			if (starred != c.starred) { printf("words: %s gave %s, wanted it %s\n", c.in, out.c_str(), c.starred ? "starred" : "left"); bad++; }
		}
		printf("words: %d of %zu as wanted\n", int(sizeof cases / sizeof cases[0]) - bad, sizeof cases / sizeof cases[0]);
		return bad ? 1 : 0;
	}
	std::string game;
	long frames = 3000;
	int delay = 2;
	double ping = 60, jitter = 8, loss = 0.01;
	uint32_t seed = 1;
	bool stress = false, two_looks = false;
	bool pace = false, soft = false;   // --pace: each side's frame clock a little slower while it's ahead, as the player's (Online::slow_down)
	long warm = 0;
	double slow_boot = 0;   // --slow-boot F: a poll's own time (a begin's boot in it) passes on the wire's clock, F times over: a slow PC's boot
	bool spoil = false;   // --spoil: (with --rejoin) the guest's kept boot loaded with a byte changed: both must start again whole
	long rejoin = 0;   // --rejoin N: (--stress) each side a session before, A's N frames, B's N/2, then the match on a restarted recompiler
	bool red_face = true;   // --no-red-face: the host's Game > Shun's red face off
	int guest_shape = -1;   // --guest-shape N
	int round_time = 45;    // --time N: the round's seconds in the host's blob (30, 45, 60; 0 the battery RAM's own)
	bool time_set = false;  // (--time given: board A booted once first, for its battery RAM's settings record)
	bool dural = false;   // --dural: the host's Cheats > Dural on, both players (whatever they pick, Dural)   // --warm N: board A runs N fields of its own first (a player playing alone before a match)
	for (int i = 1; i < argc; i++)
	{
		const std::string a = argv[i];
		auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
		if (a == "--game") game = next();
		else if (a == "--frames") frames = atol(next().c_str());
		else if (a == "--delay") delay = atoi(next().c_str());
		else if (a == "--ping") ping = atof(next().c_str());
		else if (a == "--jitter") jitter = atof(next().c_str());
		else if (a == "--loss") loss = atof(next().c_str());
		else if (a == "--seed") seed = (uint32_t)atoi(next().c_str());
		else if (a == "--stress") stress = true;
		else if (a == "--pace") pace = true;
		else if (a == "--soft") soft = true;
		else if (a == "--looks") two_looks = true;
		else if (a == "--warm") warm = atol(next().c_str());
		else if (a == "--rejoin") rejoin = atol(next().c_str());
		else if (a == "--spoil") spoil = true;
		else if (a == "--slow-boot") slow_boot = atof(next().c_str());
		else if (a == "--dural") dural = true;
		else if (a == "--time") round_time = atoi(next().c_str()), time_set = true;
		else if (a == "--no-red-face") red_face = false;
		else if (a == "--guest-shape") guest_shape = atoi(next().c_str());   // (the guest's picture shape, shapes.h; the host's 16:9)
	}
	if (game.empty()) { fprintf(stderr, "usage: vf4net --game ZIP [--frames N] [--delay D] [--ping MS] [--jitter MS] [--loss F]\n"); return 2; }
	if (const char *t = getenv("VF4_FSCA")) sh4::load_fsca_table(t);

	Side A, B;
	if (!A.load(game) || !B.load(game)) return 3;

	// --stress: no wire. Board A runs the inputs straight; board B, every few frames, runs on 1-6 frames with the
	// other player's input wrong, loads the state from before them and runs the frame again with it right, as a
	// rollback does. After every frame the two states must be the same: the first byte that isn't is named.
	for (long f = 0; f < warm; f++)
	{
		A.board->maple.buttons[0] = f % 240 < 5 ? NAOMI_START : 0;
		A.board->on_field = [&] { A.board->cpu.stop(); };
		A.board->cpu.run();
	}
	// (the host's blob after it: its battery RAM's settings record, made at the game's first boot, what the online
	// overrides go in; a board fresh from the zip has none: with --time, one boot of A's first, as a player's own)
	// (VF4NET_SAVED=1: the same boot first without --time: the host's save as a player's is at every start but their
	// first, its record made and its Card switches off (vf4_card_patch). 12 Dec: every run here started from a board
	// fresh from the zip, the one save whose switches are on, and so never saw that cards online showed for no one else)
	const bool saved = getenv("VF4NET_SAVED") != nullptr;
	if ((time_set || saved) && !vf4net::round_time(*A.board)) A.adapter->begin(vf4net::Adapter::make_blob(*A.board, SHAPE_16_9));
	const std::vector<uint8_t> blob = vf4net::Adapter::make_blob(*A.board, SHAPE_16_9, dural ? 3 : 0, red_face, -1, getenv("VF4NET_CARD_TEXT") != nullptr,
	                                                                  vf4_card_text_lang(getenv("VF4NET_CARD_LANG")), 2, round_time);   // (VF4NET_CARD_LANG=pl ...: its language)
	if (const char *o = getenv("VF4NET_BLOB_SRAM"))   // (tests: the blob's battery RAM, the settings the match plays, for vf4shot's VF4_NVLOAD)
		if (FILE *f = fopen(o, "wb")) { fwrite(blob.data() + 8 + 128, 1, 32768, f); fclose(f); }
	if (time_set) printf("the host's battery RAM: %s\n", vf4net::round_time(*A.board) ? "its settings record" : "no settings record: the game's defaults");
	if (stress)
	{
		if (rejoin > 0)   // (a room's next pair: each board's recompiler kept from a session of its own before, its builds unlike the other's)
		{
			Player qa(seed * 5 + 1), qb(seed * 5 + 2);
			const auto r0 = std::chrono::steady_clock::now();
			A.adapter->begin(blob);
			B.adapter->begin(blob);
			for (long f = 0; f < rejoin; f++)
			{
				const uint16_t in[2] = {qa.next(uint32_t(f)), qb.next(uint32_t(f))};
				A.adapter->advance(in, false);
				if (f < rejoin / 2) B.adapter->advance(in, false);
			}
			const auto r1 = std::chrono::steady_clock::now();
			printf("rejoin: a session before, %ld and %ld frames; ", rejoin, rejoin / 2);
			// (one side's begin the boot kept, the other's whole: VF4NET_KEPT_B=1 B's kept, else A's)
			(getenv("VF4NET_KEPT_B") ? A : B).adapter->begin_whole();
			A.adapter->begin(blob);
			const auto r2 = std::chrono::steady_clock::now();
			printf("the next begin %.0f ms (the first two %.0f ms with the frames)\n", std::chrono::duration<double, std::milli>(r2 - r1).count(),
			       std::chrono::duration<double, std::milli>(r1 - r0).count());
			B.adapter->begin(blob);
			printf("rejoin: A's begin %s, B's %s\n", A.adapter->began_short() ? "its boot kept" : "whole", B.adapter->began_short() ? "its boot kept" : "whole");
		}
		else
		{
			A.adapter->begin(blob);
			B.adapter->begin(blob);
		}
		if (two_looks)
		{
			// each side's own looks at random (items from the game's lists, now they're loaded), then each told the
			// other's through the extra's text, as the handshake does
			std::mt19937 lr(seed * 11 + 5);
			auto random_looks = [&](std::array<Vf4Look, VF4_FIGHTERS> &out) {
				const int colours = vf4_custom_colours(*A.board);
				for (int f = 0; f < VF4_FIGHTERS; f++)
				{
					Vf4Look &l = out[size_t(f)];
					for (int k = 0; k < 4; k++)
					{
						const std::vector<uint8_t> it = vf4_custom_items(*A.board, f, k);
						l.item[k] = it.empty() || lr() % 3 == 0 ? 0 : it[lr() % it.size()];
						l.colour[k] = uint8_t(lr() % unsigned(colours));
					}
					l.hair = uint8_t(lr() % 3);
					l.eye = uint8_t(lr() % 4);
					l.vf1 = vf4_custom_vf1(*A.board) && lr() % 2 == 0;
					l.moves = vf4_custom_moves(*A.board) ? uint8_t(lr() % 4) : 0;
					if (getenv("VF4NET_RGB"))   // (colours of the player's own on every part: a long extra, as a player with many own colours sends)
					{
						for (uint32_t &c : l.rgb) c = 0x01000000u | (lr() & 0xFFFFFF);
						l.hair_rgb = 0x01000000u | (lr() & 0xFFFFFF), l.eye_rgb = 0x01000000u | (lr() & 0xFFFFFF);
					}
					if (const char *o = getenv("VF4NET_OFF"))   // (finding which part of the looks: items, colours, hair, vf1, moves, b)
					{
						const std::string off = o;
						if (off.find("items") != std::string::npos) for (auto &x : l.item) x = 0;
						if (off.find("colours") != std::string::npos) for (auto &x : l.colour) x = 0;
						if (off.find("hair") != std::string::npos) l.hair = 0, l.eye = 0;
						if (off.find("vf1") != std::string::npos) l.vf1 = false;
						if (off.find("moves") != std::string::npos) l.moves = 0;
					}
					if (lr() % 2)   // (costume B's own, half the fighters)
					{
						l.b_own = true;
						for (int k = 0; k < 4; k++)
						{
							const std::vector<uint8_t> it = vf4_custom_items(*A.board, f, k);
							l.b.item[k] = it.empty() || lr() % 3 == 0 ? 0 : it[lr() % it.size()];
							l.b.colour[k] = uint8_t(lr() % unsigned(colours));
						}
						l.b.hair = uint8_t(lr() % 3), l.b.eye = uint8_t(lr() % 4);
						if (getenv("VF4NET_OFF") && std::string(getenv("VF4NET_OFF")).find("b") != std::string::npos) l.b_own = false, l.b = {};
					}
				}
			};
			A.adapter->is_host = true;
			B.adapter->is_host = false;
			random_looks(A.adapter->own_looks);
			random_looks(B.adapter->own_looks);
			A.adapter->own_profile = "HOST";
			B.adapter->own_profile = "GUEST";
			const std::string ea = A.adapter->own_extra(), eb = B.adapter->own_extra();
			A.adapter->peer_extra(eb);
			B.adapter->peer_extra(ea);
			printf("looks: host's extra %zu letters, guest's %zu (%s / %s)\n", ea.size(), eb.size(), B.adapter->peer_profile.c_str(), A.adapter->peer_profile.c_str());
			if (ea.size() > size_t(vfnet::MAX_EXTRA) || eb.size() > size_t(vfnet::MAX_EXTRA)) { printf("looks: an extra too long\n"); return 1; }
			if (!(A.adapter->looks_of[0] == B.adapter->looks_of[0]) || !(A.adapter->looks_of[1] == B.adapter->looks_of[1])) { printf("looks: the two sides read them differently\n"); return 1; }
		}
		{
			std::vector<uint8_t> a0, b0;
			A.board->save_state(a0);
			B.board->save_state(b0);
			const size_t hdr = Board::STATE_HEADER, mem = A.board->fixed_state_size();
			size_t at = hdr, diffs = 0;
			for (size_t i = hdr; i < std::min(a0.size(), b0.size()); i++)
				if (a0[i] != b0[i]) { if (!diffs) at = i; diffs++; }
			if (diffs || a0.size() != b0.size())
			{
				printf("begin: the states differ at %zu bytes, the first at %zu (%s %zu); sizes %zu / %zu\n", diffs, at,
				       at < mem ? "memory" : "devices, offset", at < mem ? at - hdr : at - mem, a0.size(), b0.size());
				for (size_t i = mem, n = 0; i < std::min(a0.size(), b0.size()) && n < 40; i++)
					if (a0[i] != b0[i]) { printf("  device byte %zu: %02x / %02x\n", i - mem, a0[i], b0[i]); n++; }
			}
			else
				printf("begin: the states are the same\n");
		}
		Player pa(seed * 2 + 1), pb(seed * 2 + 2), wrong(seed * 7 + 3);
		std::mt19937 rng(seed);
		std::vector<uint8_t> sa_, sb_, saved;
		for (long f = 0; f < frames; f++)
		{
			const uint16_t in[2] = {pa.next(uint32_t(f)), pb.next(uint32_t(f))};
			A.adapter->advance(in, false);
			B.adapter->save(saved);
			if (rng() % 4 == 0)
			{
				const int k = 1 + int(rng() % 6);
				for (int i = 0; i < k; i++)
				{
					const uint16_t bad[2] = {in[0], wrong.next(uint32_t(f + i))};
					B.adapter->advance(bad, true);
				}
				if (!B.adapter->load(saved)) { printf("stress: the load failed at frame %ld\n", f); return 1; }
			}
			B.adapter->advance(in, false);
			A.board->save_state(sa_);
			B.board->save_state(sb_);
			// (each save against its board's own RAM: a page the patches wrote without marking it (ram_set) is stale in a
			// save, and a rollback that loads it puts the old bytes back, the two sides apart: found 7 Dec, the looks)
			for (auto [sv, bd, nm] : {std::tuple{&sa_, &A, "A"}, std::tuple{&sb_, &B, "B"}})
			{
				const uint8_t *m = bd->board->ram.data(), *q = sv->data() + Board::STATE_HEADER;
				for (size_t i = 0; i < bd->board->ram.size(); i++)
					if (m[i] != q[i]) { printf("stress: frame %ld: %s's save stale at RAM %06zX (%02x saved, %02x now): a write not marked\n", f, nm, i, q[i], m[i]); return 1; }
			}
			const size_t hdr = Board::STATE_HEADER;
			if (sa_.size() != sb_.size() || memcmp(sa_.data() + hdr, sb_.data() + hdr, sa_.size() - hdr) != 0)
			{
				size_t at = hdr;
				while (at < std::min(sa_.size(), sb_.size()) && sa_[at] == sb_[at]) at++;
				const size_t mem = A.board->fixed_state_size();
				const char *where = at < hdr + A.board->ram.size() ? "main RAM"
				                  : at < hdr + A.board->ram.size() + A.board->aram.size() ? "sound RAM"
				                  : at < hdr + A.board->ram.size() + A.board->aram.size() + A.board->vram.size() ? "video RAM"
				                  : at < mem ? "Elan RAM" : "the devices";
				printf("stress: frame %ld differs: first at state byte %zu (%s, offset %zu), sizes %zu / %zu\n", f, at, where,
				       at < mem ? (at - hdr) : (at - mem), sa_.size(), sb_.size());
				{
					size_t n = 0;   // (the bytes that differ near it: where and what, A / B)
					for (size_t i = at; i < std::min(sa_.size(), at + 4096) && n < 24; i++)
						if (sa_[i] != sb_[i]) { printf("  +%06zX: %02x / %02x\n", i - hdr, sa_[i], sb_[i]); n++; }
					size_t total = 0;
					for (size_t i = hdr; i < std::min(sa_.size(), sb_.size()); i++) total += sa_[i] != sb_[i];
					printf("  %zu bytes differ in all\n", total);
				}
				return 1;
			}
			if (f % 300 == 299) { printf("stress: %ld frames the same\n", f + 1); fflush(stdout); }
		}
		printf("stress: all %ld frames the same\n", frames);
		return 0;
	}

	const vfnet::SimWire::Params p{ping / 2, jitter, loss};
	vfnet::SimWire wire(p, p, seed);
	vfnet::Config cfg;
	cfg.delay = delay;
	cfg.soft_sync = soft || pace;   // (--soft: as the player's session, a frame waited only 2.5 ahead; its clock as ever unless --pace)
	cfg.frame_ms = vf4net::FRAME_MS;
	cfg.handshake_ms = 120000;   // (both boots run here one after the other, on the one clock)
	vfnet::Identity ia{"vf4", vf4net::NET_VERSION, 1, "HOST", ""}, ib{"vf4", vf4net::NET_VERSION, 1, "GUEST", ""};
	if (two_looks)   // (over the wire: colours, hair, eyes and the VF1 model, the items' lists not loaded before the handshake)
	{
		std::mt19937 lr(seed * 13 + 1);
		for (Side *sd : {&A, &B})
			for (Vf4Look &l : sd->adapter->own_looks)
			{
				for (uint8_t &c : l.colour) c = uint8_t(1 + lr() % 15);
				l.hair = uint8_t(lr() % 3);
				l.eye = uint8_t(lr() % 4);
				l.vf1 = lr() % 4 == 0;
				l.moves = uint8_t(lr() % 4);
				if (getenv("VF4NET_COLOURS"))   // (own colours too: hair, eyes, the parts)
				{
					l.hair_rgb = 0x01000000u | (lr() & 0xFFFFFF), l.eye_rgb = 0x01000000u | (lr() & 0xFFFFFF);
					for (uint32_t &c : l.rgb) c = lr() % 2 ? 0x01000000u | (lr() & 0xFFFFFF) : 0;
				}
				if (lr() % 2)   // (costume B's own, its colours and own colours too)
				{
					l.b_own = true;
					for (uint8_t &c : l.b.colour) c = uint8_t(1 + lr() % 15);
					l.b.hair = uint8_t(lr() % 3), l.b.eye = uint8_t(lr() % 4);
					if (getenv("VF4NET_COLOURS")) for (uint32_t &c : l.b.rgb) c = lr() % 2 ? 0x01000000u | (lr() & 0xFFFFFF) : 0;
				}
			}
		A.adapter->is_host = true;
		B.adapter->is_host = false;
		A.adapter->own_profile = "HOST";
		B.adapter->own_profile = "GUEST";
		ia.extra = A.adapter->own_extra();
		ib.extra = B.adapter->own_extra();
	}
	for (Side *sd : {&A, &B})   // (Display > Card text and its language; VF4NET_CARD_TEXT_B / VF4NET_CARD_LANG_B: the guest's own)
	{
		const bool b = sd == &B;
		const char *t = b && getenv("VF4NET_CARD_TEXT_B") ? getenv("VF4NET_CARD_TEXT_B") : getenv("VF4NET_CARD_TEXT");
		const char *l = b && getenv("VF4NET_CARD_LANG_B") ? getenv("VF4NET_CARD_LANG_B") : getenv("VF4NET_CARD_LANG");
		sd->adapter->own_card_text = t && strcmp(t, "0") != 0, sd->adapter->own_card_lang = vf4_card_text_lang(l);
	}
	if (getenv("VF4NET_STALE_END"))   // (the host's adapter as a room's last match left it: its W/L watch at phase 15, the fighters who played; the next match must start alike on both)
		A.adapter->end_phase = 15, A.adapter->end_in = true, A.adapter->end_who[0] = 3, A.adapter->end_who[1] = 7;
	if (getenv("VF4NET_CARDS"))   // (each side's Final Tuned card in its extra: both insert the two)
	{
		A.adapter->is_host = true;
		B.adapter->is_host = false;
		int k = 0;
		for (Side *sd : {&A, &B})
		{
			Vf4Card &c = sd->adapter->own_card;
			c.on = true;
			c.name = k ? "GUEST, 2|%" : "HOST ONE";
			c.team = k ? "TEAM B" : "BIG PUNCH";
			c.comment = k ? "hi, there | 100%" : "Hi Shang";
			c.emblem = k ? 29 : 12;
			c.follow = true;
			c.titles[0].level[0] = 3;
			for (int f = 0; f < VF4_FIGHTERS; f++) sd->adapter->own_records[size_t(f)] = {k ? 4 : 12, 40 + f, 3, false, getenv("VF4NET_NO_POINTS") ? -1 : unlocks::rank_start(k ? 5 : 13) - (getenv("VF4NET_TWO_WINS") && !k ? 4 : 2)};
			c.fighter = VF4_FIGHTERS - 1;   // (the card's own fighter, sent since "@f": the most played of these records, as vf4play's card_of picks it. Left at 0 the players started on Akira and the rank-up step watched the wrong fighter)
			// (player 1 one win from the next rank, VF4NET_TWO_WINS=1 two, as a rank up in the middle of a session is (a tester's, 17 Dec);
			// VF4NET_NO_POINTS=1: no points sent, the card's rank as the match connected, as before)
			k++;
		}
		ia.extra = A.adapter->own_extra();
		ib.extra = B.adapter->own_extra();
		printf("cards: extras %zu / %zu letters\n", ia.extra.size(), ib.extra.size());
	}
	if (guest_shape >= 0)   // (each side's shape in its extra: both play the host's only if the guest chose it too)
	{
		A.adapter->is_host = true;
		B.adapter->is_host = false;
		A.adapter->own_shape = SHAPE_16_9;
		B.adapter->own_shape = guest_shape;
		ia.extra = A.adapter->own_extra();
		ib.extra = B.adapter->own_extra();
	}
	if (const char *c = getenv("VF4NET_CHAMP"))   // (side,wins: a room's run of wins put in the fight, the host's; both builds do it)
	{
		A.adapter->is_host = true;
		B.adapter->is_host = false;
		sscanf(c, "%d,%d", &A.adapter->own_champ_side, &A.adapter->own_champ_wins);
		ia.extra = A.adapter->own_extra();
		ib.extra = B.adapter->own_extra();
		if (getenv("VF4NET_CHAMP_OLD") && ib.extra.find(",&1") != std::string::npos) ib.extra.resize(ib.extra.find(",&1"));   // (the guest an older build: not put in)
	}
	if (rejoin > 0)   // (each side's boot kept from a session of its own before, A's N frames, B's N/2: the match's begins load it)
	{
		Player qa(seed * 5 + 1), qb(seed * 5 + 2);
		A.adapter->begin(blob);
		B.adapter->begin(blob);
		for (long f = 0; f < rejoin; f++)
		{
			const uint16_t in[2] = {qa.next(uint32_t(f)), qb.next(uint32_t(f))};
			A.adapter->advance(in, false);
			if (f < rejoin / 2) B.adapter->advance(in, false);
		}
		B.adapter->test_spoil = spoil;
	}
	if (const char *st = getenv("VF4_STAGE"))   // (the fight's stage, both sides: the stages' costs online)
		A.adapter->test_stage = B.adapter->test_stage = atoi(st);
	vfnet::Session sa(wire.a(), *A.adapter, ia, cfg, true, blob);
	vfnet::Session sb(wire.b(), *B.adapter, ib, cfg, false);
	Player pa(seed * 2 + 1), pb(seed * 2 + 2);

	using Clock = std::chrono::steady_clock;
	const auto t0 = Clock::now();
	double t = 0, next_a = 0, next_b = 0;
	const double fa = cfg.frame_ms, fb = cfg.frame_ms * 1.002;   // (the guest's clock a little slow, as two machines' are)
	double ms_a = 0, max_a = 0, ms_b = 0, max_b = 0;
	long steps_a = 0, steps_b = 0;
	long late_a = 0, late_b = 0, over12_a = 0, over12_b = 0;   // (steps over a field's time, a picture late; and over 12 ms)
	double lead_a = 0;   // (the host's lead over the guest, how far out of step, summed over its steps)
	long leads = 0;
	Vf4Card start_cards[2][2];
	bool connected = false;
	uint32_t said = 0;
	while (sa.state() != vfnet::Session::State::ended && sb.state() != vfnet::Session::State::ended &&
	       (long(sa.frame()) < frames || long(sb.frame()) < frames))
	{
		wire.now = t;
		const auto p0 = Clock::now();
		sa.poll(t);
		sb.poll(t);
		if (slow_boot > 0)
			if (const double w = std::chrono::duration<double, std::milli>(Clock::now() - p0).count(); w > 50) t += w * slow_boot;
		if (!connected && sa.state() == vfnet::Session::State::running && sb.state() == vfnet::Session::State::running)
		{
			connected = true;
			printf("connected (both boots run) after %.1f s; the host's begin %s, the guest's %s\n", std::chrono::duration<double>(Clock::now() - t0).count(),
			       A.adapter->began_short() ? "its boot kept" : "whole", B.adapter->began_short() ? "its boot kept" : "whole");
			printf("round time: host %d s, guest %d s\n", vf4net::round_time(*A.board), vf4net::round_time(*B.board));
			start_cards[0][0] = A.adapter->cards[0], start_cards[0][1] = A.adapter->cards[1], start_cards[1][0] = B.adapter->cards[0], start_cards[1][1] = B.adapter->cards[1];
			if (two_looks && getenv("VF4NET_SHOW"))
				printf("A: [%s] [%s]\nB: [%s] [%s]\n", A.adapter->extras[0].c_str(), A.adapter->extras[1].c_str(), B.adapter->extras[0].c_str(), B.adapter->extras[1].c_str());
			if (two_looks)
				printf("looks: the host read \"%s\"'s (%s), the guest \"%s\"'s (%s)\n", A.adapter->peer_profile.c_str(),
				       A.adapter->looks_of[1] == B.adapter->looks_of[1] ? "as sent" : "NOT as sent", B.adapter->peer_profile.c_str(),
				       B.adapter->looks_of[0] == A.adapter->looks_of[0] ? "as sent" : "NOT as sent");
		}
		if (t >= next_a)
		{
			const auto s0 = Clock::now();
			if (sa.step(pa.next(sa.frame()))) steps_a++;
			const double ms = std::chrono::duration<double, std::milli>(Clock::now() - s0).count();
			if (connected) { ms_a += ms; max_a = std::max(max_a, ms); late_a += ms > fa; over12_a += ms > 12; }
			next_a += pace ? fa / (1 - std::clamp(sa.stats().lead * 0.02, 0.0, 0.06)) : fa;
			if (connected) lead_a += std::fabs(sa.stats().lead), leads++;
		}
		if (t >= next_b)
		{
			const auto s0 = Clock::now();
			if (sb.step(pb.next(sb.frame()))) steps_b++;
			const double ms = std::chrono::duration<double, std::milli>(Clock::now() - s0).count();
			if (connected) { ms_b += ms; max_b = std::max(max_b, ms); late_b += ms > fb; over12_b += ms > 12; }
			next_b += pace ? fb / (1 - std::clamp(sb.stats().lead * 0.02, 0.0, 0.06)) : fb;
		}
		t += 1.0;
		if (sa.frame() && sa.frame() % 600 == 0 && said != sa.frame())
		{
			said = sa.frame();
			const auto &s = sa.stats();
			// (and the steps' cost over the last 600 frames, A's: a long match's cost seen to stay flat or not)
			static double win_ms = 0;
			static unsigned long long win_steps = 0;
			const double w_ms = ms_a - win_ms;
			const unsigned long long w_n = steps_a - win_steps;
			win_ms = ms_a, win_steps = steps_a;
			printf("frame %u: rollbacks %llu, frames run again %llu, rollback most of late %d, stalls %llu; A's step %.2f ms\n", sa.frame(),
			       (unsigned long long)s.rollbacks, (unsigned long long)s.resim_frames, s.rollback_max, (unsigned long long)s.stalls,
			       w_n ? w_ms / double(w_n) : 0.0);
			fflush(stdout);
		}
	}
	// (one side ended, a desync: the other polled on a while, so what its player's told is seen too, a desync or the
	// connection lost; the time its disconnect needs and a little more)
	if ((sa.state() == vfnet::Session::State::ended) != (sb.state() == vfnet::Session::State::ended) &&
	    (sa.end_reason() == vfnet::Session::End::desync || sb.end_reason() == vfnet::Session::End::desync)) {
		vfnet::Session &o = sa.state() == vfnet::Session::State::ended ? sb : sa;
		const bool oa = &o == &sa;
		for (const double until = t + 20000; o.state() != vfnet::Session::State::ended && t < until; t += 1.0) {
			wire.now = t;
			o.poll(t);
			double &nx = oa ? next_a : next_b;
			if (t >= nx) { o.step(oa ? pa.next(o.frame()) : pb.next(o.frame())); nx += oa ? fa : fb; }
		}
	}
	auto why = [](vfnet::Session::End e) {
		switch (e)
		{
		case vfnet::Session::End::none: return "running";
		case vfnet::Session::End::desync: return "DESYNC";
		case vfnet::Session::End::quit: return "quit";
		case vfnet::Session::End::opponent_quit: return "opponent quit";
		case vfnet::Session::End::disconnected: return "disconnected";
		case vfnet::Session::End::rejected: return "rejected";
		case vfnet::Session::End::timeout: return "timeout";
		}
		return "?";
	};
	const auto &s = sa.stats(), &g = sb.stats();
	printf("host: frame %u, confirmed %u, %s; rollbacks %llu (%llu frames run again), stalls %llu; step %.2f ms on average, %.1f most\n",
	       sa.frame(), sa.confirmed(), why(sa.end_reason()), (unsigned long long)s.rollbacks, (unsigned long long)s.resim_frames,
	       (unsigned long long)s.stalls, steps_a ? ms_a / steps_a : 0.0, max_a);
	printf("guest: frame %u, confirmed %u, %s; rollbacks %llu (%llu frames run again), stalls %llu; step %.2f ms on average, %.1f most\n",
	       sb.frame(), sb.confirmed(), why(sb.end_reason()), (unsigned long long)g.rollbacks, (unsigned long long)g.resim_frames,
	       (unsigned long long)g.stalls, steps_b ? ms_b / steps_b : 0.0, max_b);
	printf("steps over a field's time (a picture late): host %ld, guest %ld; over 12 ms: host %ld, guest %ld; the host %.2f frames out of step on average, waits %llu / %llu\n",
	       late_a, late_b, over12_a, over12_b, leads ? lead_a / double(leads) : 0.0, (unsigned long long)sa.stats().waits, (unsigned long long)sb.stats().waits);
	printf("host's steps: save %.0f ms, run %.0f ms, run again %.0f ms, hashes %.0f ms; wire: %llu sent, %llu lost; %.1f s\n",
	       s.save_ms, s.run_ms, s.resim_ms, s.hash_ms, (unsigned long long)wire.sent, (unsigned long long)wire.lost,
	       std::chrono::duration<double>(Clock::now() - t0).count());
	if (getenv("VF4NET_CARDS"))
		printf("card text: host msgs %d labels %zu, guest msgs %d labels %zu\n", A.adapter->text_state.msgs, A.adapter->text_state.atlas_en.size(),
		       B.adapter->text_state.msgs, B.adapter->text_state.atlas_en.size());
	if (getenv("VF4NET_CARDS"))
		printf("cards in: host %d %d (locked %d %d), guest %d %d\n", A.board->maple.card[0].inserted, A.board->maple.card[1].inserted,
		       A.board->maple.card[0].locked, A.board->maple.card[1].locked, B.board->maple.card[0].inserted, B.board->maple.card[1].inserted);
	if (getenv("VF4NET_CARDS"))
		printf("cards: on %d / %d; player 1 %s (%s), player 2 %s (%s)\n", A.adapter->cards_on, B.adapter->cards_on, A.adapter->cards[0].name.c_str(),
		       A.adapter->cards[0].comment.c_str(), B.adapter->cards[1].name.c_str(), B.adapter->cards[1].comment.c_str());
	if (getenv("VF4NET_CARDS"))   // (each card's wins and losses gained over the run, as each side has them: both alike)
		for (int sd = 0; sd < 2; sd++)
			for (int p = 0; p < 2; p++)
			{
				const Vf4Card &now = (sd ? B : A).adapter->cards[p], &was = start_cards[sd][p];
				printf("W/L %s player %d:", sd ? "guest" : "host", p + 1);
				for (int f = 0; f < VF4_FIGHTERS; f++)
					if (now.fighters[size_t(f)].wins != was.fighters[size_t(f)].wins || now.fighters[size_t(f)].losses != was.fighters[size_t(f)].losses)
						printf(" fighter %d +%d won +%d lost", f, now.fighters[size_t(f)].wins - was.fighters[size_t(f)].wins, now.fighters[size_t(f)].losses - was.fighters[size_t(f)].losses);
				printf("\n");
				for (int f = 0; f < VF4_FIGHTERS; f++)
					if (now.fighters[size_t(f)].points != was.fighters[size_t(f)].points)
						printf("rank %s player %d: fighter %d, %d points to %d, rank %d to %d\n", sd ? "guest" : "host", p + 1, f, was.fighters[size_t(f)].points,
						       now.fighters[size_t(f)].points, was.fighters[size_t(f)].level, now.fighters[size_t(f)].level);
			}
		if (guest_shape >= 0) printf("shape played: host %d, guest %d (shapes.h)\n", A.adapter->shape, B.adapter->shape);
	if (getenv("VF4NET_CHAMP"))   // (the game's CHAMPION count and side, as each side has it: both alike)
	{
		uint32_t v[2][2];
		for (int sd = 0; sd < 2; sd++) memcpy(&v[sd][0], (sd ? B : A).board->ram.data() + 0x2925DC, 4), memcpy(&v[sd][1], (sd ? B : A).board->ram.data() + 0x2925D4, 4);
		printf("champion: host %u wins side %u (match's %d %d), guest %u wins side %u (match's %d %d)\n", v[0][0], v[0][1], A.adapter->champ_side,
		       A.adapter->champ_wins, v[1][0], v[1][1], B.adapter->champ_side, B.adapter->champ_wins);
	}
	// (with cards: not only the two sides alike, the game must have taken them: each card that's on in its reader and
	// held by the game on both boards at the run's end. Two sides alike in showing no card passed every check before)
	bool cards_bad = false;
	if (getenv("VF4NET_CARDS"))
		for (int sd = 0; sd < 2; sd++)
		{
			const auto &ad = *(sd ? B : A).adapter;
			const auto &bd = *(sd ? B : A).board;
			if (!ad.cards_on) cards_bad = true;
			for (int p = 0; p < 2; p++)
				if (ad.cards[p].on && !(bd.maple.card[p].inserted && bd.maple.card[p].locked)) cards_bad = true;
		}
	if (getenv("VF4NET_CARDS") && memcmp(&A.board->cart.rom[0x134], "BHX", 4) == 0)   // (Final Tuned: the game's own copy of each card, what its panels show)
		for (int sd = 0; sd < 2; sd++)
			for (int p = 0; p < 2; p++)
			{
				const uint8_t *img = (sd ? B : A).board->ram.data() + 0x37E8B4 + 0x68 * p;
				printf("the game's card, %s player %d: fighter %d rank %d, %d-%d\n", sd ? "guest" : "host", p + 1, img[3] & 15, img[4], img[6] | img[7] << 8, img[8] | img[9] << 8);
			}
	if (cards_bad) printf("FAIL: the game didn't take the cards (a card that's on isn't in its reader and held, or the match has none)\n");
	return cards_bad || sa.end_reason() == vfnet::Session::End::desync || sb.end_reason() == vfnet::Session::End::desync ? 1 : 0;
}
