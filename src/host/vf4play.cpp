// vf4play: the playable build. The core (src/sh4 with the recompiler, src/naomi2), the renderer (Metal, or the CPU)
// and the AICA, in an SDL 3 window with keyboard and gamepad input and sound. The menus are VF1-VF3 Recomp's
// (src/host/menu.*, drawn with RmlUi; this game's strings in src/host/lang, 13 languages), and so is the way
// versions are switched: Game > Version saves, closes and starts the program again in the version chosen.
//
//   vf4play                                  (the version last played, found with the player's ROMs)
//   vf4play ~/roms/vf4tuned.zip              (that one, or --game ZIP: the BIOS zip naomi2.zip beside it, a disc's .chd too)
//   vf4play [GAME.zip] [--arcade] [--fullscreen | --window] [--no-sound] [--volume N] [--music N] [--effects N]
//           [--scale N] [--aspect fit|4:3|16:10|16:9|21:9] [--show-boot] [--interp] [--roms <folder>]
//           [--host [--port N] | --join ADDRESS[:PORT]] [--cpu-render]   (as VF1-VF3 Recomp's, and VF4's own)
//
// The versions (src/host/games.h): Virtua Fighter 4 Evolution (the cart, vf4evoct), Evolution (GD-ROM, vf4evo),
// Final Tuned (vf4tuned) and Virtua Fighter 4 (vf4). Each keeps its own cabinet settings (EEPROM) and battery RAM in
// the data folder (<set>/ there), and the menus' choices and the controls are in settings.ini there. The data folder
// is the program's own (the folder a Mac's .app is in: portable), else ~/Library/Application Support/VF4 Recomp
// (data_dir() says when).
//
// Keys and pad buttons are the player's to change (Controls); by default player 1 has the arrows, Z guard, X punch,
// C kick, 1 start, 5 coin; player 2 I J K L, B guard, N punch, M kick, 2 start, 6 coin. A pad: X guard, A punch,
// B kick, Start, View the menu; the shoulders and triggers the button pairs. Esc (or L3 +
// R3) opens the menu. As VF1-VF3 Recomp's: 5 / 6 coins, F2 test, 9 service, P pause, F3 reset, F4 the free camera,
// F5 the render scale, F6 the picture shape, F9 the timings in the title bar, F11 (or F, Alt+Enter) full screen, F12
// a screenshot (into Screenshots in the data folder), Tab held: as fast as it goes.
//
// Pacing follows the display (vsync), one field per 1/60 s of refreshes, with the core on its own thread at most two
// fields ahead; see "Timing" below.
#include "boot_ahead.h"
#include "../naomi2/board.h"
#include "../naomi2/naomi_eeprom.h"
#include "../naomi2/render.h"
#include "../naomi2/render_scene.h"
#include "../naomi2/metal_raster.h"
#include "../naomi2/vf4_patch.h"
#include "../naomi2/vf4_settings.h"
#include "../naomi2/romset.h"
#include "../rec/sh4_rec.h"
#include "controls.h"
#include "customise.h"
#include "item_names.h"
#include "looks.h"
#include "unlocks.h"
#include "card_art.h"
#include "swatches.h"
#include "crt_colours.h"
#include "data_folder.h"
#include "kept_file.h"
#include "safe_write.h"
#include "free_cam.h"
#include "games.h"
#include "links.h"
#include "menu.h"
#include "online.h"
#include "sound_steer.h"
#include "sound_stretch.h"
#include "out_level.h"
#include "update_check.h"
#include "script.h"
#include "text.h"
#include "version.h"   // VF4_VERSION (made by the Makefile)

// The update check's repository (update_check.h: GitHub's mr-finster/<this>): its releases' pages, the only ones Get it opens
static constexpr const char *UPDATE_REPO = "vf4-recomp";
#include "vf4_preview.h"
#include "wide_view.h"

#include <SDL3/SDL.h>
#if defined(__APPLE__) && defined(__aarch64__)
#include <mach/mach.h>
#endif
#ifdef _WIN32
#include <SDL3/SDL_main.h>   // WinMain, and argv as UTF-8 (as VF1-VF3 Recomp's)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>         // (relaunch: CreateProcessW)
#include <io.h>
#include <dxgi.h>            // (the graphics cards' names: CRT Emudriver's left alone, as VF1-VF3's)
#define isatty _isatty
#define fileno _fileno
#define popen _popen
#define pclose _pclose
#else
#include <pthread.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <csignal>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <spawn.h>
#endif

#include "crash_log.h"
#include "pad_seats.h"
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#include <cstdint>
#include <cstdio>
// The memory this copy holds, in MB (0: not known), for the log's line once a minute, so a tester's log shows whether
// it climbs. own_mb: the program's alone (Windows' Private in Resource Monitor; the Mac's footprint, Activity Monitor's
// Memory; Linux's own pages in RAM and swapped). ram_mb: what's in RAM now (Windows' Working Set), most_mb: the most
// that was. (Wine gives no Private: the line then has the other two.)
// (Windows: the most the program's own has been, between the lines too, and what the system can still give any
// program: its memory and page file together. With none left a thread's stack can't grow and the program ends with
// no report: two testers' logs after Customize, 13 Dec)
static unsigned g_own_most_mb = 0, g_left_mb = 0, g_limit_mb = 0;
static void memory_held(unsigned &own_mb, unsigned &ram_mb, unsigned &most_mb)
{
	own_mb = ram_mb = most_mb = 0;
#ifdef _WIN32
	{
		MEMORYSTATUSEX ms{};
		ms.dwLength = sizeof ms;
		if (GlobalMemoryStatusEx(&ms)) g_left_mb = unsigned(ms.ullAvailPageFile >> 20), g_limit_mb = unsigned(ms.ullTotalPageFile >> 20);
	}
	struct Counters { DWORD cb, faults; SIZE_T peak_set, set, qpp, qp, qpnp, qnp, pagefile, peak_pagefile, priv; } c{};   // (PROCESS_MEMORY_COUNTERS_EX)
	c.cb = sizeof c;
	typedef BOOL (WINAPI *Info)(HANDLE, void *, DWORD);
	static const Info info = (Info)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo");
	if (info && info(GetCurrentProcess(), &c, sizeof c))
		own_mb = unsigned(c.priv >> 20), ram_mb = unsigned(c.set >> 20), most_mb = unsigned(c.peak_set >> 20), g_own_most_mb = unsigned(c.peak_pagefile >> 20);
#elif defined(__APPLE__)
	task_vm_info_data_t v{};
	mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
	if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&v, &n) == KERN_SUCCESS)
		own_mb = unsigned(v.phys_footprint >> 20), ram_mb = unsigned(v.resident_size >> 20), most_mb = unsigned(v.resident_size_peak >> 20);
#else
	if (FILE *f = fopen("/proc/self/status", "r"))
	{
		char line[128];
		unsigned long kb, anon = 0, swap = 0;
		while (fgets(line, sizeof line, f))
			if (sscanf(line, "VmRSS: %lu", &kb) == 1) ram_mb = unsigned(kb >> 10);
			else if (sscanf(line, "VmHWM: %lu", &kb) == 1) most_mb = unsigned(kb >> 10);
			else if (sscanf(line, "RssAnon: %lu", &kb) == 1) anon = kb;
			else if (sscanf(line, "VmSwap: %lu", &kb) == 1) swap = kb;
		fclose(f);
		own_mb = unsigned((anon + swap) >> 10);
	}
#endif
}

#ifdef VF4_PROFILE_DUMP
extern "C" void __gcov_dump(void);
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <climits>
#include <cstring>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>
#include "../naomi2/gdrom.h"
#include <functional>
#include <map>
#include <random>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef __APPLE__
extern char **environ;
#endif

using namespace naomi2;

namespace {

std::string home()
{
	const char *h = getenv("HOME");
#ifdef _WIN32
	if (!h || !*h) h = getenv("USERPROFILE");   // (Windows: C:\Users\<name>, its Downloads there too)
#endif
	return h && *h ? h : ".";
}

// The data folder (src/host/data_folder.h, the same file in VF1-VF4 Recomp; VF3 Recomp's docs/PORTABLE.md the
// why of each rule): portable by default on a Mac and Windows (the program's folder: the folder the .app is in), Linux's
// as VF1-VF3's (a roms folder beside the program, as the Linux download has: there; else ~/.local/share/VF4 Recomp),
// the user data folder (~/Library/Application Support/VF4 Recomp, %APPDATA%\VF4 Recomp) when the program's can't be
// used, userdata.txt or portable.txt beside the program or above it to choose. What a portable folder's first start
// brings from the user data folder, VF4's files: settings.ini (its ROM folder and zips absolute, or relative to the
// current folder as ever: no key to rewrite), looks.ini, unlocks.ini, a player's gamecontrollerdb.txt, each version's
// EEPROM and battery RAM. Not swatches.txt or customize.bin (caches, made again), the logs or roms/ (read in place: old_roms).
data_folder::Choice where_data()
{
	// (the user data folder was "VF4 Recomp" till 2 Dec: renamed "Virtua Fighter 4 Recomp" as VF1-VF3's, the old one
	// moved over whole when the new one's still empty)
	if (!getenv("VF4_SYSTEM_DATA"))
		if (char *p = SDL_GetPrefPath(nullptr, "Virtua Fighter 4 Recomp"))
		{
			namespace fs = std::filesystem;
			std::error_code ec;
			const fs::path now = fs::u8path(p);
			SDL_free(p);
			const fs::path was = now.parent_path().parent_path() / "VF4 Recomp";
			// (SDL_GetPrefPath has just made it if it wasn't there: an empty one taken away again, portable.txt or not
			// (GitHub issue 21); made again below if it's the one used)
			if (fs::is_empty(now, ec) && !ec && fs::remove(now, ec) && fs::is_directory(was, ec))
				fs::rename(was, now, ec);
		}
	data_folder::Game g{ "Virtua Fighter 4 Recomp", "VF4_DATA", "VF4_SYSTEM_DATA", nullptr,
		{ "looks.ini", "unlocks.ini", "gamecontrollerdb.txt" }, {}, {}, false };
	for (const auto &v : games::all())
		for (const char *f : { "eeprom.bin", "sram.bin" }) g.files.push_back(std::string(v.set) + "/" + f);
	g.files.insert(g.files.begin(), "settings.ini");
	return data_folder::choose(g);
}
std::string old_roms;   // (the user data folder's roms, read in place: data_folder's old_roms)

// The data folder's note on screen (data_folder.h, as VF1-VF3's): the user data folder, as the program's couldn't be
// used; or what was brought from it
tr::line data_notice(const data_folder::Choice &c)
{
	switch (c.why)
	{
	case data_folder::Reason::hidden_copy: return tr::DATA_USER_HIDDEN_COPY;
	case data_folder::Reason::system_folder: return tr::DATA_USER_SYSTEM;
	case data_folder::Reason::not_writable: return tr::DATA_USER_LOCKED;
	case data_folder::Reason::no_room: return tr::DATA_USER_NO_ROOM;
	case data_folder::Reason::copy_failed: return tr::DATA_USER_COPY_FAILED;
	default: return c.copied.empty() ? tr::line() : tr::line(tr::DATA_COPIED);
	}
}

// Two copies of the game on one folder (a double click twice on a slow start): the one closed last wrote its settings and the
// game's battery RAM, as old as its own start, over the other's. As this copy reads or writes a file it notes what's in it;
// one with something else in it since, another copy's, is left alone where this one has nothing new to say. (Not by the
// file's time: a cloud folder sets its own, and FAT and exFAT round theirs, and one's own save would be taken for another's)
static std::mutex g_written_m;
static std::map<std::string, uint64_t> g_written;
static bool contents_hash(const std::string &path, uint64_t &h)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	uint8_t b[4096];
	h = 1469598103934665603ull;
	for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;)
		for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
	const bool ok = !ferror(f);
	fclose(f);
	return ok;
}
static void note_written(const std::string &path)
{
	uint64_t h = 0;
	const bool ok = contents_hash(path, h);
	std::lock_guard<std::mutex> g(g_written_m);
	if (ok) g_written[path] = h; else g_written.erase(path);
}
static bool written_elsewhere(const std::string &path)
{
	uint64_t h = 0;
	const bool ok = contents_hash(path, h);
	std::lock_guard<std::mutex> g(g_written_m);
	const auto it = g_written.find(path);
	return ok && it != g_written.end() && h != it->second;
}

bool load_file(const std::string &path, void *dst, size_t n)
{
	FILE *f = kept::open(path, "rb");
	if (!f) return false;
	bool ok = fread(dst, 1, n, f) == n;
	kept::check(f, path);
	fclose(f);
	note_written(path);
	return ok;
}

void save_file(const std::string &path, const void *src, size_t n)
{
	if (kept::unread(path)) return;   // (left as it is: kept_file.h)
	// (tests: VF4PLAY_TEST_SLOW_SAVE_MS=N, a drive that takes that long a file)
	if (static const char *const slow = getenv("VF4PLAY_TEST_SLOW_SAVE_MS"); slow) std::this_thread::sleep_for(std::chrono::milliseconds(atoi(slow)));
	std::string tmp = path + ".tmp";
	FILE *f = fopen(tmp.c_str(), "wb");
	if (!f) return;
	if (fwrite(src, 1, n, f) != n) { fclose(f); remove(tmp.c_str()); fprintf(stderr, "couldn't save %s\n", path.c_str()); return; }
	close_and_replace(f, tmp, path);
	note_written(path);
}

bool exists(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	fclose(f);
	return true;
}

// The menus' files (assets/ui, assets/fonts): beside the program, or in the tree it was built in
std::string find_assets()
{
	const char *base = SDL_GetBasePath();
	const std::string b = base ? base : "";
	for (const std::string &d : {b + "assets", b + "../../assets", b + "../Resources/assets", std::string("assets")})
		if (exists(d + "/ui/menu.rml")) return d;
	return "assets";
}

// ---- the settings (settings.ini in the data folder: "key = value") ----
constexpr int MAX_SCALE = 6;   // (render scale, as VF1-VF3 Recomp's)

struct Config
{
	std::string game = "vf4evoct";      // the version played (its set)
	std::string language = "auto";
	bool arcade = false;                // Play style: Arcade (coins and credits) or PC (Start puts a credit in)
	int cabinet = 2;                    // Game > Cabinet: its players, 1 or 2 (set in the EEPROM each start)
	int shape = 0;                      // Display > Picture shape: 0 Fit (the window's; a new player's since 16 Dec, as VF1-VF3's, 16:9 before), 1 4:3, 2 16:10, 3 16:9, 4 21:9 (shapes.h's, one on)
	// render scale (1-6, as VF1-VF3's); 0: none chosen yet, 2x at each start
	// (scale_auto: so, and saved as 0 till the player chooses one)
	int scale = 0;
	bool scale_auto = false;
	bool metal = true;                  // the 3D on the GPU; else the CPU (from renderer3d)
	int renderer3d = 2;                 // Display > Quality > 3D renderer, as VF1-VF3's: 0 the CPU, 1 the GPU, 2 Auto (the GPU where it starts)
	int graphics = 0;                   // Display > Quality > Graphics driver (Windows), as VF1-VF3's: 0 Auto (Vulkan first), 1 Direct3D 12
	static constexpr const char *BUILD = VF4_VERSION " " VF4_DATE " " VF4_COMMIT;   // (what gpu3d_failed was learnt by)
	std::string gpu3d_failed;           // SDL_GPU's drivers whose 3D failed here ("direct3d12 vulkan"): the next start tries the next
	bool fullscreen = false;
	bool show_fps = false;
	bool timings = false;
	// Fullscreen as VF1-VF3's: on Windows a borderless window covering the screen by default (every graphics driver
	// handles it; AMD's on Vulkan froze in the system's own), fullscreen_exclusive = 1 the system's (Display > Picture >
	// Fullscreen mode); fullscreen_window = 1 the borderless way elsewhere too
	bool fs_window = false, fs_exclusive = false;               // F9: the timings in the title bar (and the log) every 2 s, as VF1-VF3's
	bool vsync = true;                  // Display > V-Sync
	// Display > Smooth motion: in-between pictures on a fast screen (Renderer::blend). Off unless asked for, since 16 Dec:
	// a picture between two frames waits for the second, so what's seen runs up to a frame behind whatever the rate, and
	// testers at 120 felt it. Kept as smooth_motion_on: the old smooth_motion = 1 was in every settings file, chosen or not
	bool smooth = false;
	bool hud = true;                    // Display > HUD: the game's 2D over a fight drawn
	int region = naomi2::RomSet::EXPORT;   // Arcade > Country (RomSet's: Japan, USA, Export): its BIOS; online always Export
	bool card_panels = true;            // Card > Card panels: the names, ranks and records where the arcade showed a VF.NET card's
	// Card > Card style (Final Tuned, offline): 0 the game's own panels, from a card of the player's in its reader that
	// follows the select's cursor (vf4_cards_patch); 1 the same, the card one fighter's, as the arcade's (the cursor held
	// to the fighter played most); 2 this program's panels drawn over the game (as online and the other versions)
	int card_style = 0;
	bool inf_time = false;              // (Cheats > Infinite time: offline)
	int inf_energy = 0;                 // (Cheats > Infinite energy: bit 0 player 1, bit 1 player 2; offline)
	int online_profile = -1;            // Game > Online profile: whose profile plays online (-1 Player 1's, as before)
	bool no_card[2] = {};               // (a player playing without a card: Player 1's/2's profile's last choice, "No card")
	// (Rounds to win (vs player) made 3 once, as VF1-VF3's: the board's own 2 to 3; Time limit (vs player) made 45 s
	// once, as online's: the board's own 30 to 45. Each version's own battery RAM: the sets done, space-separated. An
	// older build's 1 counted for the version then in the settings, the one it was started with)
	std::string vs_rounds_3, vs_time_45;
	static bool has_set(const std::string &sets, const char *set) { return (" " + sets + " ").find(" " + std::string(set) + " ") != std::string::npos; }
	static void add_set(std::string &sets, const char *set) { if (!has_set(sets, set)) sets += (sets.empty() ? "" : " ") + std::string(set); }
	// The game's card panels' small text (vf4_card_text) and Challenge mode's goals (vf4_challenge_text) always in the menu's
	// language, never the arcade's Japanese (10 Dec, the owner's: in every case, offline and online; Display > Card text
	// gone, a saved card_text or challenge_text no longer read); with a Japanese menu both are the game's own (a_card_text)
	int window_scale = 0;               // Display > Window size: k times the arcade's 480 lines high (0: Free)
	// The window's place and size as last left in a window (as VF1-VF3 Recomp's, their issue #21), in the window's own
	// units (points on a Mac, as SDL_CreateWindow takes them); window_w 0: none yet. Maximized: the size under it kept,
	// maximized again at the start
	int window_w = 0, window_h = 0, window_x = 0, window_y = 0;
	bool window_max = false;
	int aa = 1;                         // Display > Quality > Antialiasing (as VF1-VF3's): the 3D drawn aa times larger each way and averaged (1 off; the GPU's only)
	int frame_limit = -1;               // Display > Frame limit: pictures a second at most (0 none, -1 the screen's refresh rate)
	int filter = 0;                     // Display > Screen filter: 0 off, 1 scanlines, 2 CRT
	int crt_colours = 0;                // an arcade monitor's colours: 0 off, else crt::PRESETS (crt_colours.h)
	int brightness = 100, gamma = 100;  // the player's own (%), with the colours (crt_colours.h)
	int volume = 100;                   // percent
	int music = 100, effects = 100;     // Sound > Music, Effects and voices: percent, within the volume
	std::string roms;                   // the folder the version last played came from
	std::map<std::string, std::string> added;   // a version's zip, as the player chose it (Game > Add a version)
	player_controls ctl[2] = {player_controls::defaults(0), player_controls::defaults(1)};
	OnlineSettings online;              // Online's (online.h, as VF1-VF3 Recomp's)
	std::vector<std::string> pad_mappings;   // pad_mapping lines: SDL mappings made in Controls > Set up buttons (one a pad)
	int dural = 0;                      // Cheats > Dural on the select: bit 0 player 1, bit 1 player 2 (whatever they pick, Dural)
	bool red_face = true;               // Game > Shun's red face: drunk, his face reddens (as in Japan; vf4_red_face_patch)
	bool detail_low = false;            // Display > Quality > Background detail: Low leaves out crowds and leaves (vf4_detail_patch)
	bool gpu_lighting = true;           // Display > Quality > Lighting: GPU, the Elan's lighting in the vertex shader (render.h)
	bool upscale_sharp = false;         // Display > Quality > Upscaling: Sharp (shaders/upscale.frag), else Smooth (bilinear)
	int customize_stage = -1;           // Customize's stage behind the fighter (vf4_stages' numbers; -1 none, rc7: the fighter alone costs a PC far less)
	bool all_items = false;             // Cheats > All items open: nothing locked in Customize (progress counts either way: unlocks.h)
	// The governor's cuts (smooth motion, then the drawing resolution, when drawing falls behind): off, the player's
	// settings kept as set, as VF1-VF3 Recomp's (whose governor runs only in tests). No row, not saved; VF4PLAY_GOVERNOR=1
	// for tests.
	bool lower_busy = false;   // (Display > Quality: off by default)
	bool soft_highlights = false;       // Display > Quality > Highlights: Arcade (false), Soft (render_scene.h)
	bool log = true;                    // Game > Log file: log.txt in the data folder (from the next start)
	// Game > Check for updates (update_check.h): at the start, once a day; update_checked the last time asked (Unix
	// seconds), update_tag and update_url the newer release it found (kept till a check finds this build up to date:
	// the menu's line on the days not asked), update_seen the one its note was shown for (once)
	bool update_check = true;
	int64_t update_checked = 0;
	std::string update_tag, update_url, update_seen;
	std::array<Vf4Look, VF4_FIGHTERS> looks{};   // (the old look_N lines: taken into looks.ini's profile 1, then no more written)

	void load(const std::string &path)
	{
		std::map<std::string, std::string> kv;
		FILE *f = kept::open(path, "r");
		if (!f) return;
		note_written(path);
		char line[1024];
		while (fgets(line, sizeof line, f))
		{
			std::string s = line;
			while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
			size_t eq = s.find('=');
			if (eq == std::string::npos || s[0] == '#') continue;
			auto trim = [](std::string t) {
				while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
				size_t i = 0;
				while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) i++;
				return t.substr(i);
			};
			const std::string k = trim(s.substr(0, eq)), v = trim(s.substr(eq + 1));
			if (k == "pad_mapping") { if (!v.empty()) pad_mappings.push_back(v); continue; }   // (several: one a pad)
			kv[k] = v;
		}
		kept::check(f, path);
		fclose(f);
		auto num = [&](const char *k, int &v, int lo, int hi) {
			auto it = kv.find(k);
			if (it != kv.end()) v = std::clamp(atoi(it->second.c_str()), lo, hi);
		};
		auto flag = [&](const char *k, bool &v) {
			auto it = kv.find(k);
			if (it != kv.end()) v = atoi(it->second.c_str()) != 0;
		};
		auto str = [&](const char *k, std::string &v) {
			auto it = kv.find(k);
			if (it != kv.end()) v = it->second;
		};
		str("game", game);
		str("language", language);
		flag("arcade", arcade);
		if (auto it = kv.find("cabinet_players"); it != kv.end()) cabinet = std::clamp(atoi(it->second.c_str()), 1, 2);
		if (auto it = kv.find("shape"); it != kv.end())
		{
			if (it->second == "fit") shape = 0;
			for (int s = 0; s < SHAPE_COUNT; s++) if (it->second == shape_name(s)) shape = s + 1;
		}
		else if (auto w = kv.find("widescreen"); w != kv.end())   // (an older build's: 16:9 or 4:3)
			shape = atoi(w->second.c_str()) ? 3 : 1;
		num("scale", scale, 0, MAX_SCALE);
		flag("metal", metal);
		renderer3d = metal ? 2 : 0;   // (an older build's metal: 1 as Auto)
		num("renderer3d", renderer3d, 0, 2);
		metal = renderer3d != 0;
		num("graphics", graphics, 0, 1);
		// (as VF1-VF3's: a GPU failure remembered by another build, another version or commit, forgotten, so each new
		// build tries the GPU again: a driver updated since, or a fix here)
		if (auto it = kv.find("gpu_3d_failed"); it != kv.end()) gpu3d_failed = it->second;
		{
			std::string failed_build;
			if (auto it = kv.find("gpu_3d_failed_build"); it != kv.end()) failed_build = it->second;
			if (!gpu3d_failed.empty() && failed_build != BUILD)
			{
				fprintf(stderr, "settings: the GPU's failures remembered by %s forgotten (%s): this build tries the GPU again\n",
				        failed_build.empty() ? "an older build" : failed_build.c_str(), gpu3d_failed.c_str());
				gpu3d_failed.clear();
			}
		}
		flag("fullscreen", fullscreen);
		flag("show_fps", show_fps);
		flag("timings", timings);
		flag("fullscreen_window", fs_window);
		flag("fullscreen_exclusive", fs_exclusive);
		flag("vsync", vsync);
		flag("smooth_motion_on", smooth);
		flag("lower_busy", lower_busy);
		if (getenv("VF4PLAY_GOVERNOR")) lower_busy = true;
		flag("soft_highlights", soft_highlights);
		flag("hud", hud);
		flag("card_panels", card_panels);
		if (auto it = kv.find("region"); it != kv.end())
			for (int g = 0; g < naomi2::RomSet::REGIONS; g++)
				if (it->second == naomi2::region_name(g)) region = g;
		str("vs_rounds_3", vs_rounds_3);
		str("vs_time_45", vs_time_45);
		// (written "1 vf4tuned vf4evo ...": the 1 first so rc1, which reads a number, sees it done. rc1's own "1" for the
		// rounds was one flag for every version, its 3 made on the first it ran: so every version's done, as rc1 had it.
		// A bare "1" for the time, an earlier build's, the version it was started with)
		for (std::string *v : {&vs_rounds_3, &vs_time_45})
			if (*v == "1") *v = v == &vs_rounds_3 ? std::string("vf4evoct vf4evo vf4tuned vf4cart vf4") : game;
			else if (v->rfind("1 ", 0) == 0) v->erase(0, 2);
			else if (*v == "0") v->clear();
		flag("inf_time", inf_time);
		num("inf_energy", inf_energy, 0, 3);
		flag("no_card_p1", no_card[0]);
		flag("no_card_p2", no_card[1]);
		num("online_profile", online_profile, -1, 63);
		num("card_style", card_style, 0, 2);
		num("screen_filter", filter, 0, 2);
		num("window_scale", window_scale, 0, 16);
		num("window_w", window_w, 0, 65535);
		num("window_h", window_h, 0, 65535);
		num("window_x", window_x, -65535, 65535);
		num("window_y", window_y, -65535, 65535);
		flag("window_maximised", window_max);
		if (window_w < 64 || window_h < 48) window_w = window_h = 0;
		num("antialiasing", aa, 1, 3);
		num("frame_limit", frame_limit, -1, 1000);
		if (frame_limit != -1 && frame_limit != 0 && frame_limit != 30 && frame_limit != 60 && frame_limit != 120 && frame_limit != 144) frame_limit = -1;
		num("crt_colours", crt_colours, 0, crt::N_PRESETS - 1);
		num("brightness", brightness, crt::BRIGHT_MIN, crt::BRIGHT_MAX);
		num("gamma", gamma, crt::GAMMA_MIN, crt::GAMMA_MAX);
		num("volume", volume, 0, 100);
		num("music_volume", music, 0, 100);
		num("effects_volume", effects, 0, 100);
		str("roms", roms);
		for (const auto &v : games::all())
			str((std::string("zip_") + v.set).c_str(), added[v.set]);
		for (int p = 0; p < 2; p++) ctl[p].load(kv, p);
		if (auto it = kv.find("online_name"); it != kv.end()) online.name = online_menu::clean_name(it->second);
		if (auto it = kv.find("online_address"); it != kv.end()) online.address = online_menu::clean_address(it->second);
		if (auto it = kv.find("online_lobby"); it != kv.end() && (it->second.rfind("https://", 0) == 0 || it->second.rfind("http://", 0) == 0))
			online.lobby = it->second.substr(0, 200);   // (another lobby than the built-in one: tests, a server of one's own)
		num("online_delay", online.delay, -1, 10);
		num("online_port", online.port, 1024, 65535);
		num("online_connection", online.show_connection, 0, 2);
		flag("online_hide_ip", online.hide_ip);
		num("online_max_ping", online.max_ping, 0, 1000);
		if (auto it = kv.find("online_room_name"); it != kv.end()) online.room_name = online_menu::clean_room(it->second);
		num("online_room_listed", online.room_who, 0, 2);
		// (online_rooms_show: not read, the Rooms list starts on All each time, oneframekill, 2 Dec)
		flag("online_quick_listed", online.quick_listed);
		if (auto it = kv.find("online_room_rules"); it != kv.end()) {   // (a Rooms 2 room's rules: side dural custom max stage change)
			int a = 0, b = 0, c = 0, d = 0, e = 1, f = 0, g = -1;
			const int got = sscanf(it->second.c_str(), "%d %d %d %d %d %d %d", &a, &b, &c, &d, &e, &f, &g);   // (a seventh, Max ping, ms: -1 never chosen; as VF1-VF3's)
			if (got >= 5) {
				online.rule_side = false; (void)a; online.rule_dural = b != 0; online.rule_custom = c != 0; online.rule_max = std::clamp(d, 0, 32); online.rule_stage = e != 0;
				online.rule_change = got >= 6 && f != 0;
				online.rule_ping = got >= 7 ? std::clamp(g, -1, 1000) : -1;
			}
		}
		if (auto it = kv.find("online_room_ranking"); it != kv.end()) online.rule_ranking = std::clamp(atoi(it->second.c_str()), 0, 2);
		if (auto it = kv.find("online_room_four3"); it != kv.end()) online.rule_four3 = atoi(it->second.c_str()) != 0;
		if (auto it = kv.find("online_room_time"); it != kv.end()) { const int t = atoi(it->second.c_str()); online.rule_time = t == 30 || t == 60 ? t : 45; }
		flag("log", log);
		flag("update_check", update_check);
		if (auto it = kv.find("update_checked"); it != kv.end()) update_checked = std::max<int64_t>(0, strtoll(it->second.c_str(), nullptr, 10));
		{
			update_check::version v;
			auto tag = kv.find("update_tag"), url = kv.find("update_url"), seen = kv.find("update_seen");
			if (tag != kv.end() && url != kv.end() && update_check::parse(tag->second, v) && update_check::page_ok(url->second, UPDATE_REPO))
				update_tag = tag->second, update_url = url->second;
			if (seen != kv.end() && update_check::parse(seen->second, v)) update_seen = seen->second;
		}
		num("cheat_dural", dural, 0, 3);   // (1, as before: player 1)
		flag("red_face", red_face);
		flag("detail_low", detail_low);
		flag("gpu_lighting", gpu_lighting);
		flag("upscale_sharp", upscale_sharp);
		if (const char *l = getenv("VF4_LIGHTING")) gpu_lighting = strcmp(l, "cpu") != 0;   // (tests)
		num("customize_behind", customize_stage, -1, 63);   // (customize_stage till rc6, always written: off once for everyone)
		if (kv.count("all_items")) flag("all_items", all_items);
		else if (auto it = kv.find("items_earned"); it != kv.end()) all_items = it->second == "0";   // (before: Items: All)
		for (int f = 0; f < VF4_FIGHTERS; f++)   // look_N = 4 items, 4 colours, hair, eyes
			if (auto it = kv.find("look_" + std::to_string(f)); it != kv.end())
			{
				int v[10] = {};
				if (sscanf(it->second.c_str(), "%d %d %d %d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]) != 10) continue;
				Vf4Look &l = looks[f];
				for (int k = 0; k < 4; k++) l.item[k] = uint8_t(std::clamp(v[k], 0, 255)), l.colour[k] = uint8_t(std::clamp(v[4 + k], 0, 15));
				l.hair = uint8_t(std::clamp(v[8], 0, 2));
				l.eye = uint8_t(std::clamp(v[9], 0, 3));
			}
		online.chime = false;          // (VF1-VF3's chime is the game's coin sound, made by its sound board: none here yet)
		online.stage_select = false;   // (VF3's own: none here)
	}
	bool save(const std::string &path) const
	{
		if (kept::unread(path)) return true;   // (left as it is: kept_file.h)
		std::string tmp = path + ".tmp";
		FILE *f = fopen(tmp.c_str(), "w");
		if (!f) return false;
		fprintf(f, "# Virtua Fighter 4 Recomp's settings: the menus write them\n");
		fprintf(f, "game = %s\nlanguage = %s\narcade = %d\nshape = %s\nscale = %d\nmetal = %d\nfullscreen = %d\n"
		        "show_fps = %d\nvolume = %d\nroms = %s\n",
		        game.c_str(), language.c_str(), arcade, shape ? shape_name(shape - 1) : "fit", scale_auto ? 0 : scale, metal, fullscreen, show_fps, volume, roms.c_str());
		fprintf(f, "cabinet_players = %d\ncard_panels = %d\ncard_style = %d\n", cabinet, int(card_panels), card_style);
		if (!vs_rounds_3.empty()) fprintf(f, "vs_rounds_3 = 1 %s\n", vs_rounds_3.c_str());
		if (!vs_time_45.empty()) fprintf(f, "vs_time_45 = 1 %s\n", vs_time_45.c_str());
		if (inf_time) fprintf(f, "inf_time = 1\n");
		if (inf_energy) fprintf(f, "inf_energy = %d\n", inf_energy);
		if (no_card[0]) fprintf(f, "no_card_p1 = 1\n");
		if (no_card[1]) fprintf(f, "no_card_p2 = 1\n");
		if (online_profile >= 0) fprintf(f, "online_profile = %d\n", online_profile);
		fprintf(f, "vsync = %d\nhud = %d\nscreen_filter = %d\ncrt_colours = %d\nbrightness = %d\ngamma = %d\n", vsync, hud, filter,
		        crt_colours, brightness, gamma);
		for (const auto &a : added)
			if (!a.second.empty()) fprintf(f, "zip_%s = %s\n", a.first.c_str(), a.second.c_str());
		fprintf(f, "online_name = %s\nonline_delay = %d\nonline_connection = %d\nonline_port = %d\n", online.name.c_str(), online.delay,
		        online.show_connection, online.port);
		if (!online.address.empty()) fprintf(f, "online_address = %s\n", online.address.c_str());
		if (!online.lobby.empty()) fprintf(f, "online_lobby = %s\n", online.lobby.c_str());
		fprintf(f, "online_hide_ip = %d\nonline_max_ping = %d\n", int(online.hide_ip), online.max_ping);
		if (!online.room_name.empty()) fprintf(f, "online_room_name = %s\n", online.room_name.c_str());
		fprintf(f, "online_room_listed = %d\nonline_rooms_show = %d\nonline_quick_listed = %d\n", online.room_who, online.rooms_show,
		        int(online.quick_listed));
		fprintf(f, "online_room_rules = %d %d %d %d %d %d %d\n", int(online.rule_side), int(online.rule_dural), int(online.rule_custom), online.rule_max, int(online.rule_stage), int(online.rule_change), online.rule_ping);
		fprintf(f, "online_room_ranking = %d\n", online.rule_ranking);
		fprintf(f, "online_room_time = %d\n", online.rule_time);
		fprintf(f, "online_room_four3 = %d\n", int(online.rule_four3));
		fprintf(f, "update_check = %d\nupdate_checked = %lld\n", int(update_check), (long long)update_checked);
		if (!update_tag.empty()) fprintf(f, "update_tag = %s\nupdate_url = %s\n", update_tag.c_str(), update_url.c_str());
		if (!update_seen.empty()) fprintf(f, "update_seen = %s\n", update_seen.c_str());
		if (dural) fprintf(f, "cheat_dural = %d\n", dural);
		fprintf(f, "red_face = %d\n", int(red_face));
		fprintf(f, "region = %s\n", naomi2::region_name(region));
		fprintf(f, "detail_low = %d\n", int(detail_low));
		fprintf(f, "gpu_lighting = %d\n", int(gpu_lighting));
		fprintf(f, "upscale_sharp = %d\n", int(upscale_sharp));
		fprintf(f, "customize_behind = %d\n", customize_stage);
		fprintf(f, "all_items = %d\n", int(all_items));
		fprintf(f, "log = %d\nwindow_scale = %d\nframe_limit = %d\nantialiasing = %d\n", int(log), window_scale, frame_limit, aa);
		if (window_w > 0) fprintf(f, "window_w = %d\nwindow_h = %d\nwindow_x = %d\nwindow_y = %d\nwindow_maximised = %d\n", window_w, window_h, window_x, window_y, int(window_max));
		fprintf(f, "music_volume = %d\neffects_volume = %d\n", music, effects);
		fprintf(f, "smooth_motion_on = %d\n", int(smooth));
		fprintf(f, "lower_busy = %d\n", int(lower_busy));
		fprintf(f, "timings = %d\n", int(timings));
		fprintf(f, "renderer3d = %d\n", renderer3d);
		if (graphics) fprintf(f, "graphics = %d\n", graphics);
		if (!gpu3d_failed.empty()) fprintf(f, "gpu_3d_failed = %s\ngpu_3d_failed_build = %s\n", gpu3d_failed.c_str(), BUILD);
		if (fs_window) fprintf(f, "fullscreen_window = 1\n");
		if (fs_exclusive) fprintf(f, "fullscreen_exclusive = 1\n");
		fprintf(f, "soft_highlights = %d\n", int(soft_highlights));
		for (const std::string &m : pad_mappings) fprintf(f, "pad_mapping = %s\n", m.c_str());
		for (int p = 0; p < 2; p++) ctl[p].save(f, p);
		if (!close_and_replace(f, tmp, path)) return false;
		note_written(path);
		return true;
	}
};

// The folders a version's zip is looked for in: where the last one came from, then the usual places
std::vector<std::string> rom_folders(const Config &cfg, const std::string &data)
{
	std::vector<std::string> f;
	if (!cfg.roms.empty()) f.push_back(cfg.roms);
	for (const auto &a : cfg.added)
		if (!a.second.empty()) f.push_back(games::folder_of(a.second));
	const char *base = SDL_GetBasePath();
	if (base) f.push_back(std::string(base) + "roms");
	f.push_back(data + "/roms");
	if (!old_roms.empty()) f.push_back(old_roms);   // (an earlier version's, in the user data folder: read there, never copied)
	f.push_back(home() + "/Downloads");
	f.push_back(home() + "/Downloads/vf4-roms");
	return f;
}

std::string why_text(const games::Where &w)
{
	switch (w.why)
	{
	case games::Where::NOT_A_SET: return tr::fill(tr::G_WHY_NOT_A_SET, {{"file", w.file}});
	case games::Where::NO_BIOS: return tr::G_WHY_NO_BIOS;
	case games::Where::NOT_A_ZIP: return tr::fill(tr::G_WHY_NOT_A_ZIP, {{"found", w.found}, {"file", w.file}});
	case games::Where::NO_DISC: return tr::fill(tr::G_WHY_NO_DISC, {{"file", w.file}});
	case games::Where::NOT_FOUND: return tr::fill(tr::G_WHY_NOT_FOUND, {{"file", w.file}});
	case games::Where::FOUND: break;
	}
	return {};
}

// The recompiler's address map for a version (src/rec/*_map.cpp); none: the interpreter alone
const sh4rec::Map *map_for(const std::string &set)
{
	if (set == "vf4evoct") return &sh4rec::vf4_map;
	return sh4rec::disc_map(set);
}

std::string joystick_guid(SDL_JoystickID id)
{
	char s[64] = {};
	SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), s, sizeof s);
	return s;
}

// Pads SDL doesn't know (as VF1-VF3 Recomp's): an arcade stick that isn't a gamepad is given a stick's layout (its
// buttons in order, its hat the d-pad), and Controls > Player > Set up buttons makes one of its own from what's
// pressed, kept in settings.ini's pad_mapping lines. A gamecontrollerdb.txt in the data folder or beside the program
// is read too.
std::set<std::string> g_stick_guids;   // (the joysticks given a stick's layout here)

std::string mapping_name(const char *n)
{
	std::string s = n && *n ? n : "Joystick";
	for (char &c : s) if (c == ',') c = ' ';
	return s;
}

// A joystick that isn't a gamepad given the stick's layout (true if it was). Not wheels, flight sticks and the like
// (an axis held at one end would hold a direction), nor one without buttons.
bool give_stick_layout(SDL_JoystickID id)
{
	static std::set<SDL_JoystickID> looked;   // (each joystick once)
	if (SDL_IsGamepad(id) || !looked.insert(id).second) return false;
	switch (SDL_GetJoystickTypeForID(id))
	{
	case SDL_JOYSTICK_TYPE_WHEEL: case SDL_JOYSTICK_TYPE_FLIGHT_STICK: case SDL_JOYSTICK_TYPE_THROTTLE:
	case SDL_JOYSTICK_TYPE_GUITAR: case SDL_JOYSTICK_TYPE_DRUM_KIT: return false;
	default: break;
	}
	SDL_Joystick *j = SDL_OpenJoystick(id);
	if (!j) return false;
	const int nb = SDL_GetNumJoystickButtons(j), nh = SDL_GetNumJoystickHats(j), na = SDL_GetNumJoystickAxes(j);
	const std::string name = mapping_name(SDL_GetJoystickName(j)), guid = joystick_guid(id);
	// (axes 0 and 1 the left stick only if both rest in the middle: a slider or a trigger resting at one end would hold
	// a direction)
	bool centred = na >= 2;
	SDL_UpdateJoysticks();
	for (int a = 0; a < 2 && centred; a++)
	{
		Sint16 rest = 0;
		if (SDL_GetJoystickAxisInitialState(j, a, &rest) && std::abs(int(rest)) > 8000) centred = false;
		if (std::abs(int(SDL_GetJoystickAxis(j, a))) > 8000) centred = false;
	}
	SDL_CloseJoystick(j);
	// (a fighting stick: buttons, and a hat, six buttons, or four with a stick's two axes; anything less, as the HID
	// device a keyboard's lights can show up as, isn't made a pad, or it would take a player)
	if (nb <= 0 || (nh == 0 && nb < 6 && !(nb >= 4 && centred)))
	{
		if (nb > 0 || nh > 0) fprintf(stderr, "a joystick SDL doesn't know: %s (%s): %d buttons, %d hats, %d axes: not a stick, left alone\n", name.c_str(), guid.c_str(), nb, nh, na);
		return false;
	}
	static const char *const BUTTONS[] = {"a", "b", "x", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger"};
	std::string m = guid + "," + name + ",";
	for (int b = 0; b < std::min(nb, 8); b++) m += std::string(BUTTONS[b]) + ":b" + std::to_string(b) + ",";
	if (nb >= 10) m += "back:b8,start:b9,";   // (most sticks' Select and Start, after their eight)
	else if (nb == 9) m += "start:b8,";
	if (nh > 0) m += "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,";
	if (centred) m += "leftx:a0,lefty:a1,";
	if (SDL_AddGamepadMapping(m.c_str()) < 0)
	{
		fprintf(stderr, "a joystick SDL doesn't know: %s (%s): couldn't give it a stick's layout: %s\n", name.c_str(), guid.c_str(), SDL_GetError());
		return false;
	}
	g_stick_guids.insert(guid);
	fprintf(stderr, "a joystick SDL doesn't know: %s (%s): given a stick's layout; set its buttons in Controls\n", name.c_str(), guid.c_str());
	return true;
}

void give_unknown_sticks()
{
	int n = 0;
	SDL_JoystickID *ids = SDL_GetJoysticks(&n);
	for (int i = 0; i < n; i++) give_stick_layout(ids[i]);
	SDL_free(ids);
}

// The player's gamecontrollerdb.txt (SDL's community database's format), in the data folder or beside the program,
// then their own mappings (Set up buttons'), before the pads are opened: so both win over a stick's layout
void load_pad_mappings(const std::string &data, const std::vector<std::string> &own)
{
	const char *base = SDL_GetBasePath();
	std::set<std::string> seen;
	for (std::string dir : {data, std::string(base ? base : "")})
	{
		while (!dir.empty() && dir.back() == '/') dir.pop_back();
		if (dir.empty()) continue;
		const std::string f = dir + "/gamecontrollerdb.txt";
		if (!seen.insert(f).second) continue;
		SDL_PathInfo info;
		if (!SDL_GetPathInfo(f.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) continue;
		const int n = SDL_AddGamepadMappingsFromFile(f.c_str());
		if (n < 0) fprintf(stderr, "pads: couldn't read %s: %s\n", f.c_str(), SDL_GetError());
		else fprintf(stderr, "pads: %d mappings from %s\n", n, f.c_str());
	}
	for (const std::string &m : own)
		if (SDL_AddGamepadMapping(m.c_str()) < 0) fprintf(stderr, "pads: a pad_mapping in settings.ini wasn't taken (%s): %s\n", SDL_GetError(), m.c_str());
		else
		{
			const size_t a = m.find(','), b = m.find(',', a + 1);
			fprintf(stderr, "pads: the buttons set up in Controls for %s (%s)\n", m.substr(a + 1, b - a - 1).c_str(), m.substr(0, a).c_str());
		}
}

// (tests: VF4PLAY_TEST_INPUT_TIMES=1: when each field's input was read, and how old it was as the field began, said every
// 1,800 fields. The arcade reads the stick a field apart to the instant; read unevenly, a press exactly a field long is in
// no field or in two of them some of the time: how often, by these readings)
struct InputTimes
{
	std::vector<uint64_t> read;
	double age = 0, most = 0;
	void field(uint64_t read_ns, uint64_t start_ns, double field_ms)
	{
		const double a = double(start_ns - read_ns) / 1e6;
		read.push_back(read_ns), age += a, most = std::max(most, a);
		if (read.size() < 1800) return;
		std::vector<double> d;
		double sum = 0, none = 0, two = 0, sq = 0;
		for (size_t i = 1; i < read.size(); i++)
		{
			const double x = double(read[i] - read[i - 1]) / 1e6;
			d.push_back(x), sum += x, sq += (x - field_ms) * (x - field_ms);
			none += std::max(0.0, x - field_ms), two += std::max(0.0, std::min(field_ms, field_ms - x));
		}
		std::sort(d.begin(), d.end());
		fprintf(stderr, "(test) input: read %.1f ms before its field on average, %.1f at most; the readings apart (a field %.2f ms): %.2f to %.2f, 9 in 10 within %.2f to %.2f, off by %.2f; "
		        "a press exactly a field long in one field %.1f%% of the time, in none %.1f%%, in two %.1f%%\n",
		        age / double(read.size()), most, field_ms, d.front(), d.back(), d[d.size() / 20], d[d.size() * 19 / 20], std::sqrt(sq / double(d.size())),
		        100 * (1 - (none + two) / sum), 100 * none / sum, 100 * two / sum);
		read.clear(), age = most = 0;
	}
};
static InputTimes g_input_times;
static std::atomic<uint64_t> g_input_read{0};   // (when pad_bits was read)
static const bool g_input_test = getenv("VF4PLAY_TEST_INPUT_TIMES") != nullptr;
// (tests: VF4PLAY_TEST_PRESSES=1 with a virtual pad (VF4PLAY_PAD=...): its south button pressed exactly a field long by a
// thread of its own, at any moment, and how many fields each press was in, as the game got them, said every 200)
struct PressTest
{
	std::atomic<bool> on{false}, stop{false};
	std::atomic<uint64_t> at{0};   // (the press being looked for, 0 none)
	std::atomic<int> seen{0};
	std::atomic<uint64_t> first{0};
	std::thread t;
	void start(SDL_Joystick *js, double field_ms)
	{
		if (on.exchange(true)) return;
		t = std::thread([this, js, field_ms] {
			int in[4] = {}, n = 0;
			double wait = 0;
			uint64_t rng = 0x9E3779B97F4A7C15ull;
			while (!stop)
			{
				rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
				SDL_DelayPrecise(Uint64((6 + double(rng % 10000) / 5000) * field_ms * 1e6));
				seen = 0, first = 0, at = SDL_GetTicksNS();
				SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, true);
				SDL_DelayPrecise(Uint64(field_ms * 1e6));
				SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, false);
				SDL_DelayPrecise(Uint64(5 * field_ms * 1e6));
				in[std::min(3, seen.load())]++;
				if (first) wait += double(first - at) / 1e6;
				if (++n < 200) continue;
				fprintf(stderr, "(test) presses a field long, of %d: in one field %d, in none %d, in two %d, in more %d; %.1f ms to its field on average\n", n, in[1], in[0], in[2], in[3], wait / std::max(1, n - in[0]));
				n = 0, wait = 0, in[0] = in[1] = in[2] = in[3] = 0;
			}
		});
	}
	void field(u32 bits) { if (on && at && (bits & (NAOMI_BTN0 | NAOMI_BTN1 | NAOMI_BTN2)) && seen++ == 0) first = SDL_GetTicksNS(); }
	void end() { stop = true; if (t.joinable()) t.join(); }
};
static PressTest g_presses;

// The log kept under its game's name as well, as the program ends or starts again for another version: log-vf4.txt,
// log-vf4tuned.txt (a second copy running: log-vf4.copy2.txt). A tester switching versions to test each (issue 6,
// 19 Dec) couldn't tell whose log.txt, log.1.txt or log.2.txt was; a start plays one version, so its whole log is
// that version's. Read and written as streams: the log is still open for writing (Windows)
// (g_log_next: the next run has been started, and log.txt is its now: no copy after that, or this run's last lines
// would be the next game's first under this game's name. One copy at a time: the quit's watchdog ends the program
// from a thread of its own)
std::string g_log_file, g_log_by_game;
std::atomic<bool> g_log_next{false};
std::mutex g_log_lock;
// (written beside and swapped in: a quit's two ends, main's and its watchdog's, each made the copy in turn, and the
// second began again over the first's as the program ended: an empty or half copy. A review's, 19 Dec)
static bool copy_log(const std::string &from, const std::string &to)
{
	std::ifstream in(from, std::ios::binary);
	if (!in) return false;
	const std::string tmp = to + ".tmp";
	std::error_code ec;
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		out << in.rdbuf();
		out.flush();
		if (!out) { out.close(); std::filesystem::remove(tmp, ec); return false; }
	}
	std::filesystem::rename(tmp, to, ec);
	if (!ec) return true;
	std::filesystem::remove(tmp, ec);
	return false;
}
// (Linux, and a Mac's `open -n`: a second copy on the same data folder has no log of its own as Windows' has
// (links::copy_place). It moves the first one's log.txt aside and begins its own: the first one's copy, made as it
// ended, was then the second one's log under the first one's game's name, and took its note away. log.txt is this
// run's only while it's still the file this program writes to)
static bool log_still_ours()
{
#ifdef _WIN32
	return true;
#else
	struct stat mine{}, there{};
	return fstat(fileno(stderr), &mine) != 0 || stat(g_log_file.c_str(), &there) != 0 || (mine.st_dev == there.st_dev && mine.st_ino == there.st_ino);
#endif
}
void keep_log_by_game()
{
	std::lock_guard<std::mutex> lk(g_log_lock);
	if (g_log_next || g_log_file.empty() || g_log_by_game.empty() || !log_still_ours()) return;
	fflush(stderr);
	log_drain();
	std::error_code ec;
	if (copy_log(g_log_file, g_log_by_game)) std::filesystem::remove(g_log_file + ".game", ec);   // (the note of whose log this is: keep_last_log's)
}
// A run that ended with no copy made (a crash, a freeze ended by hand, the power): its log goes under its game's name
// as the next run starts, by the note it left of whose it was (log.txt.game: one line, the copy's name; taken away
// once the copy's made). Till then that game has no log-<set>.txt at all (taken away as its run starts): the one from
// its run before would be sent as the crash's, with no crash in it (a review's, 19 Dec). (g_log_caught: the copy
// made so at this start. The same game started again keeps it: it's the run to send.)
static std::string g_log_caught;
static void keep_last_log(const std::string &data, const std::string &log)
{
	std::string name;
	{
		std::ifstream note(log + ".game");
		if (!note || !std::getline(note, name)) return;
	}
	std::error_code ec;
	std::filesystem::remove(log + ".game", ec);
	while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
	if (name.size() < 9 || name.size() > 80 || name.compare(0, 4, "log-") != 0 || name.compare(name.size() - 4, 4, ".txt") != 0) return;
	for (char c : name)
		if (!(isalnum(uint8_t(c)) || c == '.' || c == '-' || c == '_')) return;
	if (copy_log(log, data + "/" + name)) g_log_caught = data + "/" + name;
}

// The game started again, in place (Game > Version, Reset): the same program and arguments, after everything's
// saved and closed, as VF3 Recomp does it. A Mac app: opened again by macOS (open -n); else this process becomes the
// new one (execv). False if it couldn't (the player is told to start it again).
static std::string g_relaunch_zip;   // (the version just chosen, told to the next start when settings.ini couldn't be read, so isn't written: kept_file.h)
static int g_game_argi = 0;   // (the argument that is the game's zip on its own, 0 none)
bool relaunch(int argc, char **argv)
{
	keep_log_by_game();
	// (without --game: the version just chosen in the menu is the one the next start plays)
	// (nor the zip it was started with, nor the match it was told to join or host: Game > Version came back as the same)
	std::vector<char *> kept;
	for (int i = 0; i < argc; i++)
	{
		if (i > 0 && i == g_game_argi) continue;
		if (i > 0 && !strcmp(argv[i], "--join")) { i++; continue; }
		if (i > 0 && (!strcmp(argv[i], "--host") || !strncmp(argv[i], "--join=", 7))) continue;
		if (i > 0 && !strcmp(argv[i], "--game")) { i++; continue; }
		if (i > 0 && !strncmp(argv[i], "--game=", 7)) continue;
		if (i > 0 && links::is_link(argv[i])) break;   // (nor a link: followed already, and nothing after one read)
		kept.push_back(argv[i]);
	}
	static char game_arg[] = "--game";
	if (!g_relaunch_zip.empty()) kept.push_back(game_arg), kept.push_back(g_relaunch_zip.data());
	argc = int(kept.size());
	kept.push_back(nullptr);
	argv = kept.data();
	std::string exe;
#ifdef _WIN32
	// Windows: a new process with the same arguments (each quoted, as CommandLineToArgvW reads them), this one then
	// left as the others are (as VF3 Recomp's)
	wchar_t path[32768];
	const DWORD n = GetModuleFileNameW(nullptr, path, 32768);
	if (n == 0 || n >= 32768) return false;
	std::wstring cmd;
	for (int i = 0; i < argc; i++)
	{
		const int len = MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, nullptr, 0);
		std::wstring a(len > 0 ? size_t(len - 1) : 0, L'\0');
		if (len > 1) MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, a.data(), len);
		if (i) cmd += L' ';
		cmd += L'"';
		size_t slashes = 0;
		for (wchar_t c : a)
		{
			if (c == L'\\') { slashes++; continue; }
			cmd.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
			slashes = 0;
			cmd += c;
		}
		cmd.append(slashes * 2, L'\\');
		cmd += L'"';
	}
	STARTUPINFOW si{};
	si.cb = sizeof si;
	PROCESS_INFORMATION pi{};
	SetEnvironmentVariableW(L"VF4PLAY_RESTARTED", L"1");   // (it waits for this one to end, and has its place: links::copy_place)
	if (!CreateProcessW(path, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
	g_log_next = true;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	if (const char *l = getenv("VF4PLAY_TEST_LINGER_MS")) Sleep(DWORD(atoi(l)));   // (tests: slow to end, as on a tester's PC)
	return true;
#else
#ifdef __APPLE__
	uint32_t size = 0;
	_NSGetExecutablePath(nullptr, &size);
	exe.resize(size);
	if (_NSGetExecutablePath(exe.data(), &size) != 0) return false;
	exe.resize(strlen(exe.c_str()));
	if (const size_t app = exe.find(".app/Contents/MacOS/"); app != std::string::npos)
	{
		const std::string bundle = exe.substr(0, app + 4);
		std::vector<std::string> args = {"open", "-n", bundle};
		if (argc > 1)
		{
			args.push_back("--args");
			for (int i = 1; i < argc; i++) args.push_back(argv[i]);
		}
		std::vector<char *> av;
		for (auto &a : args) av.push_back(a.data());
		av.push_back(nullptr);
		pid_t pid = 0;
		const bool started = posix_spawn(&pid, "/usr/bin/open", nullptr, nullptr, av.data(), environ) == 0;
		if (started) g_log_next = true;
		return started;
	}
#else
	std::error_code ec;
	exe = std::filesystem::read_symlink("/proc/self/exe", ec).string();
	if (ec) exe = argv[0];
#endif
	execv(exe.c_str(), argv);   // (returns only if it failed)
	return false;
#endif
}

// The NAOMI bits each of the game's controls gives (the pairs and three at once: their buttons together)
u32 control_bits(int a)
{
	switch (a)
	{
	case C_UP: return NAOMI_UP;
	case C_DOWN: return NAOMI_DOWN;
	case C_LEFT: return NAOMI_LEFT;
	case C_RIGHT: return NAOMI_RIGHT;
	case C_PUNCH: return NAOMI_BTN0;
	case C_KICK: return NAOMI_BTN1;
	case C_GUARD: return NAOMI_BTN2;
	case C_GUARD_PUNCH: return NAOMI_BTN2 | NAOMI_BTN0;
	case C_PUNCH_KICK: return NAOMI_BTN0 | NAOMI_BTN1;
	case C_GUARD_KICK: return NAOMI_BTN2 | NAOMI_BTN1;
	case C_ALL_THREE: return NAOMI_BTN0 | NAOMI_BTN1 | NAOMI_BTN2;
	case C_START: return NAOMI_START;
	case C_COIN: return NAOMI_COIN;
	}
	return 0;
}

tr::text control_name(int a)
{
	static const tr::text names[C_COUNT] = {tr::CTL_UP, tr::CTL_DOWN, tr::CTL_LEFT, tr::CTL_RIGHT, tr::CTL_GUARD,
	                                        tr::CTL_PUNCH, tr::CTL_KICK, tr::CTL_GUARD_PUNCH, tr::CTL_PUNCH_KICK,
	                                        tr::CTL_GUARD_KICK, tr::CTL_ALL_THREE, tr::CTL_START, tr::CTL_COIN, tr::CTL_MENU};
	return names[a];
}

std::string pad_label(int code)
{
	switch (code)
	{
	case SDL_GAMEPAD_BUTTON_LEFT_STICK: return tr::PAD_LEFT_STICK;
	case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return tr::PAD_RIGHT_STICK;
	case SDL_GAMEPAD_BUTTON_TOUCHPAD: return tr::PAD_TOUCHPAD;
	case SDL_GAMEPAD_BUTTON_DPAD_UP: return tr::PAD_DPAD_UP;
	case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return tr::PAD_DPAD_DOWN;
	case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return tr::PAD_DPAD_LEFT;
	case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return tr::PAD_DPAD_RIGHT;
	default: return player_controls::pad_label(code);
	}
}

std::string key_name(SDL_Scancode k)
{
	if (!k) return "-";
	const char *n = SDL_GetScancodeName(k);
	return n && *n ? std::string(n) : tr::fill(tr::CTL_KEY_N, {{"n", std::to_string(int(k))}});
}

int wrap(int i, int n) { return ((i % n) + n) % n; }

// A spinner: three quarters of a ring going round (a turn a second), soft edged, the menu's yellow
void draw_spinner(SDL_Renderer *r, float cx, float cy, float radius, float width)
{
	const float start = float(SDL_GetTicks() % 1000) / 1000.0f * 6.2831853f, sweep = 6.2831853f * 0.75f, f = 0.75f;
	const float radii[4] = {radius - width - f, radius - width + f, radius - f, radius + f}, alpha[4] = {0, 1, 1, 0};
	constexpr int N = 96;
	std::vector<SDL_Vertex> v;
	std::vector<int> idx;
	v.reserve((N + 1) * 4);
	for (int i = 0; i <= N; i++)
	{
		const float u = float(i) / N, a = start + sweep * u, end = std::min(1.0f, std::min(u, 1 - u) * 20);
		for (int k = 0; k < 4; k++)
			v.push_back({{cx + radii[k] * std::cos(a), cy + radii[k] * std::sin(a)}, {0xf2 / 255.0f, 0xd1 / 255.0f, 0x4b / 255.0f, alpha[k] * end}, {}});
	}
	for (int i = 0; i < N; i++)
		for (int k = 0; k < 3; k++)
		{
			const int a = i * 4 + k, b = a + 4;
			idx.insert(idx.end(), {a, b, b + 1, a, b + 1, a + 1});
		}
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
	SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

// Test hooks (headless runs with SDL's offscreen driver): at a display frame, a key or a pad button pressed (and let
// go a little later), or the window saved. VF4PLAY_KEYS="Escape@120,Down@130", VF4PLAY_PAD="south@200",
// VF4PLAY_SHOTS="140:menu.bmp" (keys, pad and video in milliseconds instead with VF4PLAY_TEST_MS=1); a key held from one frame to another, "L@500-700"; a stick or trigger held at a value from a frame on, VF4PLAY_PAD="rightx=0.8@500";
// the window recorded to a video from one frame to another, VF4PLAY_RECORD="600:1800:out.mp4" (with ffmpeg, at the
// pictures' own times, 30 a second or VF4PLAY_RECORD_FPS, 1280 wide or VF4PLAY_RECORD_W), VF4PLAY_SIZE="960x540" the window's size first, VF4PLAY_PREVIEW_SCALE=9 Customize's picture
// drawn at 9 x 480 lines (made smaller to the window: antialiased)
// A freeze said in the log. A game that stops responding ends with no line of its own: the crash report never runs
// (nothing crashed), and the player closes it from the task manager. rc3's and rc4's "crashes after Customize" on
// Windows were that, read for two days as crashes because their logs just stopped (14 Dec). The window's thread counts
// each time round its loop; a watcher says when it hasn't for FROZEN_S seconds, once, and when it's back.
#ifdef _WIN32
// Windows 11 may run a program it takes for a background one on the slow cores and at a coarse timer (15.6 ms a sleep):
// asked not to (Windows 10 1709 and later; anywhere else the call fails, and nothing's changed)
void no_power_throttling()
{
	struct { ULONG version, control, state; } p = {1, 0x1 | 0x4, 0};   // (PROCESS_POWER_THROTTLING_STATE: the speed's and the timer's)
	using Set = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
	const auto set = reinterpret_cast<Set>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation")));
	if (!set) return;
	if (!set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &p, sizeof p)) p.control = 0x1, set(GetCurrentProcess(), 4, &p, sizeof p);   // (Windows 10: the speed's alone)
}
#endif
std::atomic<uint64_t> g_main_beat{0};
std::atomic<bool> g_main_quitting{false};
void freeze_watch()
{
	constexpr int FROZEN_S = 8;
	std::thread([] {
		uint64_t seen = 0;
		int still = 0;
		bool said = false;
		for (;;)
		{
			std::this_thread::sleep_for(std::chrono::seconds(1));
			if (g_main_quitting) return;
			const uint64_t now = g_main_beat.load();
			if (now != seen)
			{
				if (said) fprintf(stderr, "freeze: over, the window's thread is round again after %d s\n", still);
				seen = now, still = 0, said = false;
				continue;
			}
			if (!now) continue;   // (not at its loop yet: the start, its dialogs)
			if (++still == FROZEN_S && !said)
			{
				said = true;
				fprintf(stderr, "freeze: the window's thread hasn't come round its loop for %d s: the game isn't responding (a system dialog left open, or the window held while it's moved or sized, does this too)\n", FROZEN_S);
				fflush(stderr);
			}
		}
	}).detach();
}
struct TestEvent { uint64_t at; std::string what; uint64_t until = 0; };   // (until: a key held to that frame)
std::vector<TestEvent> test_list(const char *env)
{
	std::vector<TestEvent> v;
	const char *s = getenv(env);
	if (!s) return v;
	std::string all = std::string(s) + ",";
	for (size_t i = 0; i < all.size();)
	{
		size_t c = all.find(',', i);
		std::string t = all.substr(i, c - i);
		i = c + 1;
		size_t at = t.find('@');
		if (at == std::string::npos) continue;
		char *end = nullptr;
		const uint64_t from = strtoull(t.c_str() + at + 1, &end, 10);
		v.push_back({from, t.substr(0, at), end && *end == '-' ? strtoull(end + 1, nullptr, 10) : 0});
	}
	return v;
}

} // namespace

// ---- the GPU's start (as VF1-VF3 Recomp's) ----
// The graphics cards by name (Windows: DXGI's adapters, software ones left out); empty elsewhere
static std::string gpu_names()
{
	std::string list;
#ifdef _WIN32
	using create_t = HRESULT(WINAPI *)(REFIID, void **);
	HMODULE dxgi = LoadLibraryA("dxgi.dll");
	auto create = dxgi ? reinterpret_cast<create_t>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
	IDXGIFactory1 *factory = nullptr;
	if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory)
	{
		IDXGIAdapter1 *a = nullptr;
		for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++)
		{
			DXGI_ADAPTER_DESC1 d;
			if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
			{
				char name[256];
				WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
				list += (list.empty() ? "" : ", ") + std::string(name);
			}
			a->Release();
		}
		factory->Release();
	}
	if (dxgi) FreeLibrary(dxgi);
#endif
	return list;
}

// The GPU's start marker: written in place and flushed (no swap: a rename's not on the disk until the folder is, and
// a crash that takes the machine down in the driver would lose it)
static bool write_marker(const std::string &path, const char *text)
{
	FILE *f = fopen(path.c_str(), "wb");
	if (!f) return false;
	const size_t n = strlen(text);
	bool ok = fwrite(text, 1, n, f) == n && fflush(f) == 0;
#ifdef _WIN32
	ok = ok && _commit(_fileno(f)) == 0;
#else
	ok = ok && fsync(fileno(f)) == 0;
#endif
	return fclose(f) == 0 && ok;
}

// A first look at a GPU device's 3D, before anything is drawn (as VF1-VF3's: vf2-recomp #3, a GTX 970 drew no 3D on
// Direct3D 12 and was fine on Vulkan): a made-up scene, one white quad over the screen, on the device and on the
// CPU; the GPU's empty where the CPU's is drawn, the other driver tried at once. 1 drawn, 0 empty, -1 not looked at.
static int draws_3d(SDL_GPUDevice *gd)
{
	if (!gd) return -1;
	auto gpu = naomi2::rend::make_sdlgpu_raster(gd);
	if (!gpu) return -1;
	using namespace naomi2::rend;
	Scene sc;
	Poly py;
	py.isp = 7u << 29;   // (depth: always)
	py.tsp = 1u << 29;   // (blend: one, zero)
	py.list = L_OPAQUE;
	py.gouraud = false;
	sc.polys.push_back(py);
	const float q[4][2] = {{0, 0}, {640, 0}, {640, 480}, {0, 480}};
	for (auto &c : q)
	{
		Vert v{};
		v.x = c[0], v.y = c[1], v.z = 1;
		for (int i = 0; i < 4; i++) v.col[i] = 1;
		sc.verts.push_back(v);
	}
	sc.tris[L_OPAQUE].push_back({{0, 1, 2}, 0, 1});
	sc.tris[L_OPAQUE].push_back({{0, 2, 3}, 0, 1});
	std::vector<uint32_t> pvr(0x2000, 0);
	std::vector<uint8_t> vram(8 << 20, 0);
	const int W = 640, H = 480;
	std::vector<uint32_t> gp(size_t(W) * H, 0), cp(size_t(W) * H, 0);
	RasterOptions opt;
	TexCache tex_g, tex_c;
	gpu->raster(sc, pvr.data(), vram.data(), tex_g, gp.data(), W, H, opt);
	gpu->drain();
	raster(sc, pvr.data(), vram.data(), tex_c, cp.data(), W, H, opt);
	long long cpu_drawn = 0, gpu_drawn = 0;
	for (size_t i = 0; i < cp.size(); i++) { cpu_drawn += (cp[i] & 0xFFFFFF) != 0; gpu_drawn += (gp[i] & 0xFFFFFF) != 0; }
	const long long px = (long long)cp.size();
	if (getenv("VF4_GPU3D_PROBE_ANY"))
		fprintf(stderr, "SDL's gpu renderer: the probe: %lld of %lld pixels drawn on the CPU, %lld on the GPU\n", cpu_drawn, px, gpu_drawn);
	return cpu_drawn > px / 2 && gpu_drawn < px / 100 ? 0 : 1;
}

int main(int argc, char **argv)
{
#ifdef __GLIBC__
	// (Linux: a machine's big pieces, its RAM and kept states, mapped each on its own and given back when freed. glibc
	// raises this size by itself as such pieces are freed, up to 32 MB, and then keeps them: vf4_preview.cpp's end)
	if (!getenv("VF4PLAY_NO_HEAP_TRIM")) mallopt(M_MMAP_THRESHOLD, 1 << 20);
#endif
#ifndef _WIN32
	// (a write to a connection the lobby or a router has reset: an error to the caller, not the program's end. An older
	// libcurl's TLS sends it: Ubuntu 22.04's and like)
	signal(SIGPIPE, SIG_IGN);
#endif
	std::string game_arg;
	int quit_after = 0;      // fields; for tests with SDL's dummy drivers
	bool mute = false;
	bool use_rec = true;     // the recompiled code (step 3); --interpreter for the interpreter only
	data_folder::Choice where = where_data();
	const std::string data = where.folder;
	old_roms = where.old_roms;
	SDL_CreateDirectory(data.c_str());
	// a link from the Online page on the web (vf4recomp://vf4tuned/join/CODE, links.h), as VF1-VF3's: with the game
	// already running (Windows, Linux) handed to it, and this copy's done, before anything of the data folder's is
	// touched (its log.txt the running copy's own). Nothing after a link is read (on Windows that would be its own
	// text, past a quote in it): the command line below stops there too
	std::string arg_link;
	for (int i = 1; i < argc; i++)
		if (links::is_link(argv[i])) { arg_link = std::string(argv[i]).substr(0, 64); break; }
	if (!arg_link.empty() && links::hand_over(data, arg_link)) { fprintf(stderr, "links: handed %s to the copy running\n", arg_link.c_str()); return 0; }
	// (no more copies at once than links::MAX_COPIES on a data folder: one too many ends here, nothing touched)
	const int copy_place = getenv("VF4PLAY_TEST_NO_PLACE") ? 0 : links::copy_place(data);
	if (!copy_place) { fprintf(stderr, "%d copies of the game are running already: not another\n", links::MAX_COPIES); return 0; }
	const std::string settings_path = data + "/settings.ini";
	Config cfg;
	const bool first_start = kept::missing(settings_path);
	// A Steam Deck, as VF1-VF3 Recomp's tells it: Steam's SteamDeck variable, or its APU (the LCD model's 0405, the
	// OLED's 0932). Its defaults as theirs, till settings.ini says otherwise: full screen, 16:10 (its 1280 x 800), 2x.
	const bool deck = [] {
		if (getenv("SteamDeck")) return true;
		bool apu = false;
		if (FILE *f = fopen("/proc/cpuinfo", "r"))
		{
			char line[256];
			while (!apu && fgets(line, sizeof line, f))
				if (!strncmp(line, "model name", 10) && (strstr(line, "Custom APU 0405") || strstr(line, "Custom APU 0932"))) apu = true;
			fclose(f);
		}
		if (apu) fprintf(stderr, "a Steam Deck (its APU), started without Steam\n");
		return apu;
	}();
	if (deck) { cfg.fullscreen = true; cfg.shape = 2; cfg.scale = 2; }
	cfg.load(settings_path);
	// Game > Customize's looks (looks.h): looks.ini, or the old settings.ini look_N lines as profile 1's first looks
	const std::string looks_path = data + "/looks.ini";
	looks::Book book;
	bool looks_dirty = false;
	// A player's profile stepped d (1 or -1), never onto the other player's: one profile is one card, and the arcade's
	// two readers never hold the same one (their records would be scored twice into it)
	// (and after the last, No card: the player plays without one, as at the arcade)
	auto step_profile = [&book, &cfg](int pl, int d) {
		constexpr int N = looks::PROFILES;
		const int other = cfg.no_card[1 - pl] ? -1 : book.player[size_t(1 - pl)];
		int at = cfg.no_card[pl] ? N : book.player[size_t(pl)];
		do at = ((at + d) % (N + 1) + N + 1) % (N + 1);
		while (at == other);
		cfg.no_card[pl] = at == N;
		if (at < N) book.player[size_t(pl)] = at;
	};
	auto profile_shown = [&book, &cfg](int pl) {
		return cfg.no_card[pl] ? std::string(tr::get(tr::G_NO_CARD)) : book.profiles[size_t(book.player[size_t(pl)])].name;
	};
	if (!book.load(looks_path))
	{
		bool any = false;
		for (int f = 0; f < VF4_FIGHTERS; f++)
		{
			book.profiles[0].slots[size_t(f)][0].look = cfg.looks[size_t(f)];
			any = any || !(cfg.looks[size_t(f)] == Vf4Look{});
		}
		looks_dirty = any;
	}
	if (book.player[0] == book.player[1] && !cfg.no_card[0] && !cfg.no_card[1])   // (the two on one profile, as an older build let them: player 2's the next)
	{
		step_profile(1, 1);
		if (cfg.no_card[1]) cfg.no_card[1] = false, book.player[1] = book.player[0] == 0 ? 1 : 0;   // (past the last: the first free one, not No card)
		looks_dirty = true;
	}
	// Items earned by playing (unlocks.h): unlocks.ini, each profile's fighters' ranks and items
	const std::string unlocks_path = data + "/unlocks.ini";
	unlocks::Book unl;
	unl.load(unlocks_path);
	bool unl_dirty = false;
	bool art_lost = false;   // (the renderer lost its textures: the card panels' graphics loaded again)
	// the arcade's rank-up banner (card_art::Art::promotion): the new rank and when it came, shown 3.5 s; promo_art,
	// this version's game image has its pieces (Evolution and Final Tuned)
	struct { int rank = -1; Uint64 at = 0; } promo;
	bool promo_art = false;
	bool emblems_lost = false;   // (and the emblems' sheet)
	bool title_pics_lost = false, card_shadow_lost = false;   // (and the Card page's title pictures and its shadow)
	bool blur_lost = false;      // (and the stage select's blurred sides' two small targets)
	// The log: what the program says, to log.txt in the data folder when it isn't run from a terminal (the last three
	// runs' kept as log.1-3.txt, so a match's report survives the game being opened again); Game > Log file off, none
	if (!cfg.log)
	{
#ifdef _WIN32
		if (!freopen("NUL", "w", stderr)) {}
#else
		if (!freopen("/dev/null", "w", stderr)) {}
#endif
	}
	else if (!isatty(fileno(stderr)) && !getenv("VF4PLAY_NO_LOG_FILE"))
	{
		std::error_code ec;
		// (a second copy running on the same folder, a tester's, 13 Dec: it moved the first one's log aside and wrote into
		// the same file, the two runs' lines tangled. A copy past the first keeps a log of its own, log.copyN.txt)
		if (copy_place > 1)
		{
			keep_last_log(data, data + "/log.copy" + std::to_string(copy_place) + ".txt");
			if (freopen((data + "/log.copy" + std::to_string(copy_place) + ".txt").c_str(), "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0), g_log_file = data + "/log.copy" + std::to_string(copy_place) + ".txt";
		}
		else {
		keep_last_log(data, data + "/log.txt");
		for (int i = 3; i >= 1; i--)
		{
			const std::string from = data + (i == 1 ? std::string("/log.txt") : "/log." + std::to_string(i - 1) + ".txt");
			const std::string to = data + "/log." + std::to_string(i) + ".txt";
			std::filesystem::remove(to, ec);
			std::filesystem::rename(from, to, ec);
		}
		if (freopen((data + "/log.txt").c_str(), "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0), g_log_file = data + "/log.txt";
		}
	}
	if (!g_log_file.empty()) log_off_thread();
	fprintf(stderr, "Virtua Fighter 4 Recomp %s (%s, %s; online %s)\n", VF4_VERSION, VF4_DATE, VF4_COMMIT, vf4net::NET_VERSION);
#ifdef _WIN32
	// (a report of copies started over and over, 12 Dec: what started this one, and how many are running)
	{
		const std::string by = links::started_by();
		fprintf(stderr, "started by %s; copy %d of %d at most at once\n", by.empty() ? "a program that has ended since" : by.c_str(), copy_place, links::MAX_COPIES);
	}
#endif
	crash_log_install();   // (a crash's report in the log: Windows)
	if (const char *tc = getenv("VF4PLAY_TEST_CRASH"))   // (tests: the crash report itself; "stack": one that ran out; "heap": a corrupted heap's; "exit": an exit() not the game's)
	{
		if (!strcmp(tc, "exit")) exit(7);
#ifdef _WIN32
		if (!strcmp(tc, "heap")) RaiseException(0xC0000374, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#endif
		if (!strcmp(tc, "stack")) { struct Deep { static int go(volatile int n) { volatile char pad[4096]; pad[0] = char(n); return go(n + 1) + pad[0]; } }; Deep::go(0); }
		volatile int *nowhere = nullptr;
		*nowhere = 1;
	}
	for (const std::string &l : where.log) fprintf(stderr, "%s\n", l.c_str());   // (the data folder: which, and why)
	kept::log_is_open();   // (and what was said of the files read before the log was)
	if (first_start && exists(data + "/settings.txt"))   // (an older build's settings: picture, renderer, volume)
	{
		FILE *f = fopen((data + "/settings.txt").c_str(), "r");
		char line[256];
		while (f && fgets(line, sizeof line, f))
		{
			char key[64];
			int v;
			if (sscanf(line, "%63[^=]=%d", key, &v) != 2) continue;
			std::string k = key;
			if (k == "widescreen") cfg.shape = v ? 3 : 1;
			else if (k == "scale") cfg.scale = std::clamp(v, 1, MAX_SCALE);
			else if (k == "metal") cfg.metal = v != 0, cfg.renderer3d = v ? 2 : 0;
			else if (k == "fullscreen") cfg.fullscreen = v != 0;
			else if (k == "volume") cfg.volume = std::clamp(v, 0, 100);
		}
		if (f) fclose(f);
	}
	std::string script_path; // inputs from a script instead of the keyboard (headless tests)
	// The command line, as VF1-VF3 Recomp's (the command line wins over settings.ini's), and VF4's own:
	//   vf4play [GAME.zip] [--arcade] [--fullscreen | --window] [--no-sound] [--volume N] [--music N] [--effects N]
	//           [--scale N] [--aspect fit|4:3|16:10|16:9|21:9] [--show-boot] [--interp] [--roms <folder>]
	//           [--host [--port N] | --join ADDRESS[:PORT]]
	//   VF4's: --game GAME.zip (as the zip named alone), --cpu-render (3D renderer: CPU), --script FILE and --fields N
	//   (tests); and the older names --mute (--no-sound), --4:3, --widescreen, --shape (--aspect), --interpreter (--interp)
	bool show_boot = false, arg_host = false;
	std::string arg_join;
	int arg_port = 0;
	auto aspect_arg = [&](const std::string &n) {
		if (n == "fit" || n == "auto") { cfg.shape = 0; return true; }
		for (int s = 0; s < SHAPE_COUNT; s++) if (n == shape_name(s)) { cfg.shape = s + 1; return true; }
		return false;
	};
	for (int i = 1; i < argc; i++)
	{
		std::string a = argv[i];
		if (a == "--help" || a == "-h")
		{
			printf("usage: vf4play [GAME.zip] [--arcade] [--fullscreen | --window] [--no-sound] [--volume N] [--music N] [--effects N]\n"
			       "               [--scale N] [--aspect fit|4:3|16:10|16:9|21:9] [--show-boot] [--interp] [--roms <folder>]\n"
			       "               [--host [--port N] | --join ADDRESS[:PORT]] [--game GAME.zip] [--cpu-render]\n");
			return 0;
		}
		else if (a == "--game" && i + 1 < argc) game_arg = argv[++i];
		else if (a.rfind("--game=", 0) == 0) game_arg = a.substr(7);
		else if (a == "--arcade") cfg.arcade = true;
		else if (a == "--roms" && i + 1 < argc) cfg.roms = argv[++i];
		else if (a.rfind("--roms=", 0) == 0) cfg.roms = a.substr(7);
		else if (a == "--interp" || a == "--interpreter") use_rec = false;
		else if (a == "--fullscreen") cfg.fullscreen = true;
		else if (a == "--window") cfg.fullscreen = false;
		else if (a == "--no-sound" || a == "--mute") mute = true;
		else if (a == "--volume" && i + 1 < argc) cfg.volume = std::clamp(atoi(argv[++i]), 0, 100);
		else if (a == "--music" && i + 1 < argc) cfg.music = std::clamp(atoi(argv[++i]), 0, 100);
		else if (a == "--effects" && i + 1 < argc) cfg.effects = std::clamp(atoi(argv[++i]), 0, 100);
		else if (a == "--scale" && i + 1 < argc) cfg.scale = std::clamp(atoi(argv[++i]), 1, MAX_SCALE);
		else if ((a == "--aspect" || a == "--shape") && i + 1 < argc)
		{
			if (!aspect_arg(argv[++i])) { fprintf(stderr, "--aspect: fit, 4:3, 16:10, 16:9 or 21:9\n"); return 2; }
		}
		else if (a == "--4:3" || a == "--4x3") cfg.shape = 1;
		else if (a == "--widescreen") cfg.shape = 3;
		else if (a == "--show-boot") show_boot = true;
		else if (a == "--host") arg_host = true;
		else if (a == "--join" && i + 1 < argc) arg_join = argv[++i];
		else if (a.rfind("--join=", 0) == 0) arg_join = a.substr(7);
		else if (a == "--port" && i + 1 < argc) arg_port = std::clamp(atoi(argv[++i]), 1024, 65535);
		else if (a.rfind("--port=", 0) == 0) arg_port = std::clamp(atoi(a.c_str() + 7), 1024, 65535);
		else if (a == "--cpu-render") cfg.metal = false, cfg.renderer3d = 0;
		else if (a == "--fields" && i + 1 < argc) quit_after = atoi(argv[++i]);
		else if (a == "--script" && i + 1 < argc) script_path = argv[++i];
		else if (links::is_link(a)) break;   // (arg_link, above)
		else if (a.rfind("--", 0) == 0) { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
		else if (a.rfind("-psn_", 0) == 0) {}   // (macOS's own, opening an app)
		else
		{
			std::error_code ec;
			if (!std::filesystem::is_regular_file(a, ec)) { fprintf(stderr, "%s: no such file (options start with --)\n", a.c_str()); return 2; }
			game_arg = a, g_game_argi = i;
		}
	}
	// this one's the copy links go to (a link handed over above, if one was running), and this user's system told it
	// opens them (not in tests)
	links::running(data);
	if (!getenv("VF4PLAY_HIDDEN") && !quit_after) { const std::string said = links::register_scheme(); if (!said.empty()) fprintf(stderr, "%s\n", said.c_str()); }

	// (no sound system at all: the game without it, not no game)
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD) &&
	    !(fprintf(stderr, "vf4play: %s: tried without sound\n", SDL_GetError()), SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)))
	{
		fprintf(stderr, "vf4play: %s\n", SDL_GetError());
		return 1;
	}
	{
		tr::choice c;
		tr::choice_from(cfg.language, c);
		tr::set(tr::resolve(c));
	}

	// ---- which version: --game, else the one last played, else any found; none: the player chooses one ----
	std::string zip;
	const games::Version *ver = nullptr;
	if (!game_arg.empty())
	{
		games::Where w = games::check(game_arg, ver);
		if (!w.ok())
		{
			fprintf(stderr, "vf4play: %s: %s\n", game_arg.c_str(), why_text(w).c_str());
			if (!getenv("VF4PLAY_NO_DIALOGS")) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Virtua Fighter 4 Recomp", (game_arg + "\n\n" + why_text(w)).c_str(), nullptr);
			return 1;
		}
		zip = w.zip;
	}
	else
	{
		const auto folders = rom_folders(cfg, data);
		std::vector<const games::Version *> order;
		if (const games::Version *v = games::find(cfg.game)) order.push_back(v);
		for (const auto &v : games::all()) if (std::string(v.set) != cfg.game) order.push_back(&v);
		std::string packed;   // (none to play, but a set there as a .7z or .rar: said first, not only "choose your zip")
		for (const games::Version *v : order)
		{
			games::Where w = games::locate(*v, folders, cfg.added[v->set]);
			if (w.ok()) { zip = w.zip; ver = v; break; }
			if (w.why == games::Where::NOT_A_ZIP && packed.empty()) packed = why_text(w);
		}
		// none found: the player's own, chosen with a file picker (asked again until one plays, or Cancel)
		std::string say = packed.empty() ? std::string(tr::ROMS_CHOOSE_VF4) : packed + "\n\n" + std::string(tr::ROMS_CHOOSE_VF4);
		while (zip.empty())
		{
			if (getenv("VF4PLAY_NO_DIALOGS")) fprintf(stderr, "vf4play: asked: %s\n", say.c_str());
			const SDL_MessageBoxButtonData buttons[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"},
			                                            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, tr::CANCEL.c_str()}};
			const SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, nullptr, "Virtua Fighter 4 Recomp", say.c_str(), 2, buttons, nullptr};
			int hit = 0;
			if (getenv("VF4PLAY_NO_DIALOGS") || !SDL_ShowMessageBox(&box, &hit) || hit != 1) return 1;
			struct Pick { std::atomic<bool> done{false}; std::vector<std::string> files; } pick;
			static SDL_DialogFileFilter filters[] = {{"zip", "zip"}};
			SDL_ShowOpenFileDialog([](void *ud, const char *const *list, int) {
				auto *p = static_cast<Pick *>(ud);
				if (list) for (; *list; list++) p->files.push_back(*list);
				p->done.store(true);
			}, &pick, nullptr, filters, 1, nullptr, false);
			while (!pick.done.load())
			{
				SDL_PumpEvents();
				SDL_Delay(10);
			}
			if (pick.files.empty()) return 1;
			games::Where w = games::check(pick.files[0], ver);
			if (!w.ok()) { say = tr::fill(tr::ROMS_CANT_VF4, {{"why", why_text(w)}}); continue; }
			zip = w.zip;
			cfg.added[ver->set] = zip;
		}
	}
	cfg.game = ver->set;
	g_log_by_game = data + "/log-" + ver->set + (copy_place > 1 ? ".copy" + std::to_string(copy_place) : std::string()) + ".txt";
	if (!g_log_file.empty())   // (this game's log from its run before taken away, and whose this run's is noted: keep_last_log)
	{
		std::error_code ec;
		if (g_log_by_game != g_log_caught) std::filesystem::remove(g_log_by_game, ec);
		if (FILE *note = fopen((g_log_file + ".game").c_str(), "w")) { fprintf(note, "%s\n", g_log_by_game.substr(data.size() + 1).c_str()); fclose(note); }
	}
	cfg.roms = games::folder_of(zip);
	cfg.save(settings_path);

	// Each version's own cabinet settings and battery RAM (the first build kept the Evolution cart's at the top)
	const std::string game_dir = data + "/" + ver->set;
	SDL_CreateDirectory(game_dir.c_str());
	if (std::string(ver->set) == "vf4evoct" && kept::missing(game_dir + "/eeprom.bin") && exists(data + "/eeprom.bin"))
	{
		rename((data + "/eeprom.bin").c_str(), (game_dir + "/eeprom.bin").c_str());
		rename((data + "/sram.bin").c_str(), (game_dir + "/sram.bin").c_str());
	}

	RomSet roms;
	if (!roms.load(zip))
	{
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Virtua Fighter 4 Recomp", ("Could not load the game: " + roms.error).c_str(), nullptr);
		keep_log_by_game();
		return 1;
	}
	auto board = std::make_unique<Board>(roms.bios, roms.serial, roms.eeprom);
	// Final Tuned's emblems for Progress > Emblem's grid: their sheet made from the game image the first time it's
	// shown (each one's format from the game's texture list in RAM, 0x321664)
	SDL_Texture *emblems = nullptr;
	const void *emblems_rom = nullptr;
	auto draw_emblem = [&](SDL_Renderer *r, int n, const SDL_FRect &c) {
		if (emblems_lost || emblems_rom != board->cart.rom.data()) {
			if (emblems && !emblems_lost) SDL_DestroyTexture(emblems);
			emblems = nullptr, emblems_lost = false;
			static constexpr uint32_t TABLE = 0x321664;
			if (std::string(ver->set) == "vf4tuned" && TABLE + looks::EMBLEMS * 16 <= board->ram.size())
				emblems = card_art::emblem_sheet(r, board->cart.rom, &board->ram[TABLE], looks::EMBLEMS);
			// (none while the game's still loading, its table not there: asked again the next time)
			if (emblems || std::string(ver->set) != "vf4tuned") emblems_rom = board->cart.rom.data();
		}
		if (!emblems || n < 1 || n > looks::EMBLEMS) return false;
		const SDL_FRect src{ float((n - 1) % card_art::EMBLEM_COLS * 32), float((n - 1) / card_art::EMBLEM_COLS * 32), 32, 32 };
		SDL_RenderTexture(r, emblems, &src, &c);
		return true;
	};
	if (!board->cart.load(zip))
	{
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Virtua Fighter 4 Recomp", board->cart.error.c_str(), nullptr);
		keep_log_by_game();
		return 1;
	}
	// the game files' hash for online, taken now, as loaded: a disc version's game image is the DIMM's memory, which
	// the game writes to as it runs (its buffers), so hashed later it differed by when each side first opened Online,
	// and players with the same files were told theirs weren't the same
	const uint64_t rom_hash = vfnet::hash64(board->cart.rom.data(), board->cart.rom.size());
	if (roms.fit_region(board->cart.rom))
		board->bios = roms.bios;
	// Arcade > Country, as VF3's: the Japan or USA BIOS (naomi2.zip's) and the game's header marked for it; an online
	// match's boards are always Export's (both sides alike: own_region / export_region), this player's own back after
	const std::vector<u8> export_bios = board->bios;
	const u8 export_header = board->cart.rom[0x428];
	// (Evolution's cart isn't a Japan release: its header's regions are USA, Export, Korea and Australia (0x1E), so a
	// Japan board refuses it; with Japan's bit added it plays on to Start and stops there, black, its card panel up,
	// card or none (16 Nov, 18 Dec). Not offered there: Export played, the setting kept for the other versions. The
	// first VF4's cart (0xFE) hasn't Japan's bit either, but plays in Japan right through: offered)
	const bool no_japan = std::string(ver->set) == "vf4evoct";
	// (the first VF4, disc and cart: Shun's drink count moved off a card's name plate, Renderer::gourd_below_plate)
	static bool gourd_fix = false;
	gourd_fix = std::string(ver->set) == "vf4" || std::string(ver->set) == "vf4cart";
	auto region_played = [&] { return cfg.region == RomSet::JAPAN && no_japan ? int(RomSet::EXPORT) : cfg.region; };
	int region_on = RomSet::EXPORT;   // (the BIOS on the board now: the Japan warning's boot hold goes by it)
	// (the header written only if it differs: mine() copies the whole image while Customize's or the wide view's boards
	// share it, 256 MB and more)
	auto export_region = [&] {
		board->bios = export_bios;
		if (board->cart.rom[0x428] != export_header) board->cart.rom.mine()[0x428] = export_header;
		region_on = RomSet::EXPORT;
	};
	auto own_region = [&] {
		const int g = region_played();
		if (g == RomSet::EXPORT) { export_region(); return; }
		if (roms.set_region(board->cart.rom, g)) board->bios = roms.bios, region_on = g;
		else export_region(), fprintf(stderr, "Country: %s's BIOS not in naomi2.zip, Export's kept\n", naomi2::region_name(g));
	};
	if (cfg.region != RomSet::EXPORT)
	{
		own_region();
		fprintf(stderr, "Country: %s%s\n", naomi2::region_name(cfg.region), region_played() != cfg.region ? " (not on this version: Export)" : "");
	}
	// The board's clock: this computer's local time at each power-on, as VF1-VF3 Recomp's (the one-player game takes
	// its opponents and stages by the day of the month); online, the host's (vf4_netplay.cpp). VF4_CLOCK=fixed: the
	// reference's 1970-01-01, for tests run from boot that must match.
	static const bool clock_fixed = getenv("VF4_CLOCK") && strcmp(getenv("VF4_CLOCK"), "fixed") == 0;
	// (Evolution with its own card panels on: today at midday, as its card service closes at night (its operator's close
	// hour not found, as Final Tuned's is: vf4_cards_patch); it counts on from there, nearly 12 hours before it would)
	auto own_clock = [&] {
		uint32_t now = clock_fixed ? naomi2::Aica::RTC_FIXED : naomi2::Aica::local_now();
		if (!clock_fixed && cfg.card_panels && cfg.card_style < 2 && vf4_cards_format(*board) == 2) now = now - now % 86400 + 12 * 3600;
		board->aica.rtc_start = now;
	};
	own_clock();
	board->reset();
	const sh4rec::Map *map = map_for(ver->set);
	std::unique_ptr<sh4rec::Rec> rec;
	if (use_rec && map)
	{
		rec = std::make_unique<sh4rec::Rec>(*map);
		u32 entry;
		memcpy(&entry, &board->cart.rom[0x420], 4);   // (the header's entry point)
		rec->game_entry = entry;
		board->cpu.rec = rec.get();
	}
	fprintf(stderr, "vf4play: %s (%s)%s\n", ver->name, zip.c_str(), rec ? ", recompiled" : ", interpreted");
	load_file(game_dir + "/eeprom.bin", board->maple.eeprom, sizeof board->maple.eeprom);
	load_file(game_dir + "/sram.bin", board->sram, sizeof board->sram);
	// (one of the two unread: neither's saved, they belong together)
	const bool nvram_unread = kept::unread(game_dir + "/eeprom.bin") || kept::unread(game_dir + "/sram.bin");
	if (nvram_unread) kept::leave(game_dir + "/eeprom.bin"), kept::leave(game_dir + "/sram.bin");
	// Two players' matches first to 3 rounds, once, as VF1-VF3's (and SEGA's tournaments, and every online match): the
	// board comes set to 2; Arcade settings' Rounds to win (vs player) changes it after, and a 2 chosen then stays. Once
	// the game has made its record (a first start's is made by its boot: settled at the next start)
	bool rounds_settled = false;
	// (not when the settings, which say whether it's been done, or this memory couldn't be read this run)
	const bool settle = !nvram_unread && !kept::unread(settings_path);
	if (settle && !Config::has_set(cfg.vs_rounds_3, ver->set))
		if (int v[SETTING_COUNT]; vf4_settings_read(*board, v))
		{
			Config::add_set(cfg.vs_rounds_3, ver->set);
			rounds_settled = true;
			if (v[MATCH_VS] == 2)
			{
				v[MATCH_VS] = 3;
				if (vf4_settings_write(*board, v)) fprintf(stderr, "settings: Rounds to win (vs player) 2 (the board's own) to 3, once\n");
			}
		}
	// and a versus round's time 45 s, once, as online's (the owner, 10 Dec): the board's own 30; a later choice stays
	if (settle && !Config::has_set(cfg.vs_time_45, ver->set))
		if (int v[SETTING_COUNT]; vf4_settings_read(*board, v))
		{
			Config::add_set(cfg.vs_time_45, ver->set);
			rounds_settled = true;
			if (v[TIME_VS] == 0)
			{
				v[TIME_VS] = 1;
				if (vf4_settings_write(*board, v)) fprintf(stderr, "settings: Time limit (vs player) 30 s (the board's own) to 45 s, once\n");
			}
		}
	// (a first start, the record not made yet: both set as the game makes it, in the unseen boot, and the machine started
	// again for them (the game reads them at its start): the boot's runner below; kept here once it says so)
	const bool want_rounds_3 = !Config::has_set(cfg.vs_rounds_3, ver->set), want_time_45 = !Config::has_set(cfg.vs_time_45, ver->set);
	std::atomic<bool> a_defaults_late{false};
	auto late_defaults = [&]() {   // (the game's thread, in the boot: true once they're in the record)
		int v[SETTING_COUNT];
		if (!vf4_settings_read(*board, v)) return false;
		if (want_rounds_3 && v[MATCH_VS] == 2) v[MATCH_VS] = 3;
		if (want_time_45 && v[TIME_VS] == 0) v[TIME_VS] = 1;
		if (!vf4_settings_write(*board, v)) return false;
		fprintf(stderr, "settings: a first start's Rounds to win (vs player) 3 and Time limit (vs player) 45 s, set as the game made its record\n");
		return true;
	};
	// PC play style: free play, set in the BIOS's own record before it boots (Arcade: coins, as the cabinet's)
	naomi_eeprom_free_play(board->maple.eeprom, board->cart.rom, !cfg.arcade, cfg.cabinet);
	// Final Tuned with a save from before its card and network switches were turned off: off in the save itself,
	// before the game reads them at its start (a first start, with no save yet, restarts once instead: below)
	if (vf4_card_patch(*board))
		fprintf(stderr, "vf4play: card and network switches turned off in the save\n");
	Online online(*board);   // (online.h: Online's pages and a match's session, VF1-VF3 Recomp's)
	online.set_room2_file(data + "/room2.txt");   // (a Rooms 2 room's membership: taken back after a crash, within 30 s)
	online.release = VF4_VERSION;   // (told the lobby with a Rooms 2 room it creates: an older build given its code told which it needs)
	// (tests: VF4PLAY_ROOM2_READY=now|esc|away, getting ready as the room's line calls this player (online_room.h);
	// VF4PLAY_ROOM2_REGATHER_S=s the room's link gathered again s seconds after it last was, not 5 hours)
	if (const char *r = getenv("VF4PLAY_ROOM2_READY")) online.room2_test_ready = r;
	if (const char *r = getenv("VF4PLAY_ROOM2_REGATHER_S")) online.room2_regather_ms = std::max(5.0, atof(r)) * 1000;
	// (VF4PLAY_HIDDEN=1: tests on the real video driver and GPU renderer, the window never shown)
	int win_w = cfg.shape == 1 ? 1280 : shape_width(cfg.shape == 0 ? int(SHAPE_16_9) : cfg.shape - 1) * 2, win_h = 960, win_x = 0, win_y = 0;   // (Fit: a 16:9 window the first time)
	bool win_placed = false;
	// The window as last left (settings.ini's window_w ...), as VF1-VF3 Recomp's: there if it's still all on a connected
	// screen's usable area; else at that size (no larger than the screen) in the middle of the screen it was most on,
	// or the primary
	if (cfg.window_w > 0)
	{
		int n = 0;
		SDL_DisplayID *ds = SDL_GetDisplays(&n);
		const SDL_Rect r{cfg.window_x, cfg.window_y, cfg.window_w, cfg.window_h};
		SDL_Rect best{0, 0, 0, 0};
		long long best_area = -1;
		for (int i = 0; ds && i < n; i++)
		{
			SDL_Rect u, in;
			if (!SDL_GetDisplayUsableBounds(ds[i], &u) || u.w <= 0 || u.h <= 0) continue;
			const long long a = SDL_GetRectIntersection(&r, &u, &in) ? (long long)in.w * in.h : 0;
			if (r.x >= u.x && r.y >= u.y && r.x + r.w <= u.x + u.w && r.y + r.h <= u.y + u.h) { best = u; best_area = LLONG_MAX; break; }
			if (a > best_area || (best_area <= 0 && ds[i] == SDL_GetPrimaryDisplay())) { best = u; best_area = a; }
		}
		SDL_free(ds);
		if (best.w > 0)
		{
			win_w = std::min(cfg.window_w, best.w);
			win_h = std::min(cfg.window_h, best.h);
			if (best_area == LLONG_MAX) win_x = cfg.window_x, win_y = cfg.window_y;
			else win_x = best.x + (best.w - win_w) / 2, win_y = best.y + (best.h - win_h) / 2;
			win_placed = true;
			fprintf(stderr, "the window as last left: %d x %d at %d, %d%s%s\n", win_w, win_h, win_x, win_y,
			        best_area == LLONG_MAX ? "" : " (centred: not all on a screen now)", cfg.window_max ? ", maximized" : "");
		}
	}
	SDL_PropertiesID wp = SDL_CreateProperties();
	SDL_SetStringProperty(wp, SDL_PROP_WINDOW_CREATE_TITLE_STRING, ver->name);
	SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, win_w);
	SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, win_h);
	if (win_placed)
	{
		SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_X_NUMBER, win_x);
		SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_Y_NUMBER, win_y);
	}
	SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
	                      (win_placed && cfg.window_max ? SDL_WINDOW_MAXIMIZED : 0) | (getenv("VF4PLAY_HIDDEN") ? SDL_WINDOW_HIDDEN : 0));
	SDL_Window *win = SDL_CreateWindowWithProperties(wp);
	SDL_DestroyProperties(wp);
#ifdef _WIN32
	static constexpr bool FS_BORDERLESS_DEFAULT = true;
#else
	static constexpr bool FS_BORDERLESS_DEFAULT = false;   // (a Mac's green button and Spaces, the Deck's gamescope)
#endif
	auto fs_borderless = [&] { return !cfg.fs_exclusive && (FS_BORDERLESS_DEFAULT || cfg.fs_window); };
	if (win && cfg.fullscreen && !fs_borderless())
		SDL_SetWindowFullscreen(win, true);
	SDL_HideCursor();   // (as VF1-VF3's: the menu shows it while it's open)
	// SDL's GPU renderer where it can (Display's CRT colours, brightness and gamma need its shaders: crt_colours.h),
	// else its default
	SDL_Renderer *ren = nullptr;
	// The renderer's GPU device is made here and the 3D is drawn on it too (Renderer::gpu_device), so each picture
	// goes from the drawing to the window as a texture on the GPU, not copied to memory and up again (at 4x, 20 MB a
	// picture), as VF1-VF3 Recomp's on every system. Metal on a Mac, Vulkan on Linux, Vulkan or Direct3D 12 on
	// Windows (the 3D's shaders are SPIR-V, MSL and DXIL). Windows had each its own Vulkan device: a 5080 took ~77 ms a picture to show after a
	// reset, 10 fields a second. No device here: each its own, as before. VF4PLAY_OWN_GPU=1: the same.
	SDL_GPUDevice *shared_gpu = nullptr;
	// (Windows, as VF1-VF3's: the GPU's start marker, the driver chosen, the probe. Elsewhere the one device there is.)
	bool gpu_crashed = false;   // (the last start closed while starting the GPU: the menu's row says so until a choice there)
	bool gpu_rearmed = false;   // (a choice there since: the GPU tried from the next start)
	bool cpu_3d = false;        // (this start's 3D on the CPU whatever the setting: the GPU crashed, or drew nothing)
	bool usual_renderer = false;   // (SDL's usual renderer, not its gpu one: the GPU's start crashed)
	std::string marker_live;
	uint64_t marker_until = 0;
	auto failed_before = [&](const char *d) { return (" " + cfg.gpu3d_failed + " ").find(std::string(" ") + d + " ") != std::string::npos; };
	[[maybe_unused]] auto note_failed = [&](const char *d) {
		if (!failed_before(d)) cfg.gpu3d_failed += (cfg.gpu3d_failed.empty() ? "" : " ") + std::string(d);
		cfg.save(settings_path);   // (now: should the next one close the game, the next start knows)
	};
#ifdef _WIN32
	// (started by another copy, a change of version: what that one set for its own later devices, below, taken away, so
	// overlays and capture programs see this one's window)
	if (GetEnvironmentVariableW(L"VF4_LAYERS_OFF", nullptr, 0))
	{
		SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", nullptr);
		SetEnvironmentVariableW(L"VF4_LAYERS_OFF", nullptr);
		_putenv("VK_LOADER_LAYERS_DISABLE=");   // (and the C library's own copy, which getenv reads)
	}
#endif
	auto make_shared = [&] {
		SDL_GPUShaderFormat fmts = SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_SPIRV;
#ifdef _WIN32
		fmts |= SDL_GPU_SHADERFORMAT_DXIL;
#endif
		shared_gpu = SDL_CreateGPUDevice(fmts, false, nullptr);
		if (!shared_gpu) return false;
		SDL_PropertiesID p = SDL_CreateProperties();
		SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
		SDL_SetStringProperty(p, SDL_PROP_RENDERER_CREATE_NAME_STRING, "gpu");
		SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_GPU_DEVICE_POINTER, shared_gpu);
		ren = SDL_CreateRendererWithProperties(p);
		SDL_DestroyProperties(p);
		if (!ren)
		{
			fprintf(stderr, "vf4play: the renderer on a shared GPU device: %s\n", SDL_GetError());
			SDL_DestroyGPUDevice(shared_gpu);
			shared_gpu = nullptr;
		}
		return ren != nullptr;
	};
	[[maybe_unused]] auto drop_shared = [&] {
		if (ren) SDL_DestroyRenderer(ren);
		if (shared_gpu) SDL_DestroyGPUDevice(shared_gpu);
		ren = nullptr;
		shared_gpu = nullptr;
	};
	if (win && !getenv("SDL_RENDER_DRIVER") && !getenv("VF4PLAY_OWN_GPU"))
	{
		bool try_gpu = true;
#ifdef _WIN32
		if (cfg.renderer3d != 0)
		{
			// (as VF2's: a marker left while the GPU starts, there next time if it crashed then, so SDL's usual
			// renderer and the CPU's 3D; deleting gpu-starting tries again. CRT Emudriver, the modified AMD
			// driver arcade cabinets use, crashes there: not tried at all.)
			const std::string marker = data + "/gpu-starting";
			// (its name till rc3 was gpu-start.crashed: a tester took a healthy start's for a crash's. An old one left
			// behind is another build's, never counted: taken away)
			SDL_RemovePath((data + "/gpu-start" ".crashed").c_str());
			const std::string cards = gpu_names();
			const bool known_bad = cards.find("CRT Emudriver") != std::string::npos;
			const bool any_card = !cards.empty() && cards.find("Microsoft Basic Render") == std::string::npos;
			// (the marker holds the build that left it: another build's, a driver or a fix since, the GPU tried again)
			std::string marker_build;
			bool marker_there = false;
			if (SDL_GetPathInfo(marker.c_str(), nullptr))
			{
				marker_there = true;
				size_t n = 0;
				if (void *d = SDL_LoadFile(marker.c_str(), &n)) { marker_build.assign(static_cast<const char *>(d), n); SDL_free(d); }
			}
			// (a copy past the first: the marker may be the first copy's, still starting: not a start that closed)
			bool crashed = known_bad || (marker_there && marker_build == Config::BUILD && copy_place == 1);
			// (the driver that start was on passed over for this build and the other tried now, not the CPU: a Vulkan
			// driver that closes the game goes to Direct3D 12 by itself, and the other way round. Both: the CPU.)
			if (crashed && !known_bad && !getenv("SDL_GPU_DRIVER"))
			{
				const bool was_vk = (failed_before("direct3d12") || (any_card && cfg.graphics == 0)) && !failed_before("vulkan");
				const char *drv = was_vk ? "vulkan" : "direct3d12", *other = was_vk ? "direct3d12" : "vulkan";
				if (!failed_before(other))
				{
					fprintf(stderr, "SDL's gpu renderer: the last start closed while starting it on %s: %s this start\n", drv, other);
					note_failed(drv);
					crashed = false;
					marker_there = false;   // (said)
				}
			}
			if (known_bad)
				fprintf(stderr, "SDL's gpu renderer: not tried with CRT Emudriver (its start crashes there): SDL's usual renderer, the CPU's 3D\n");
			else if (crashed)
			{
				fprintf(stderr, "SDL's gpu renderer: the last start closed while starting it (%s): SDL's usual renderer, the CPU's 3D (a new build tries it again)\n", marker.c_str());
				gpu_crashed = true;
			}
			else if (marker_there)
				fprintf(stderr, "SDL's gpu renderer: %s closed while starting it: this build tries it again\n", marker_build.empty() ? "an older build" : marker_build.c_str());
			if (crashed)
			{
				try_gpu = false;
				cpu_3d = usual_renderer = true;
			}
			else
			{
				if (copy_place == 1) write_marker(marker, Config::BUILD);   // (flushed to the disk: a crash that takes the machine down keeps it; the first copy's only)
				// (as VF1-VF3's: Vulkan first on Windows for every card, Direct3D 12 if Vulkan won't start or draws
				// no 3D, remembered; Display > Graphics driver: Direct3D 12 first instead. SDL_GPU_DRIVER chooses over
				// this. A 5080 took ~77 ms a picture on Vulkan with two devices, one the window's and one the 3D's:
				// one device now, whichever.)
				const bool vk_first = any_card && cfg.graphics == 0 && !failed_before("vulkan") && !getenv("SDL_GPU_DRIVER");
				const bool try_vulkan = (failed_before("direct3d12") || vk_first) && !failed_before("vulkan") && !getenv("SDL_GPU_DRIVER");
				if (try_vulkan)
				{
					fprintf(stderr, "SDL's gpu renderer: Vulkan (%s)\n", failed_before("direct3d12") ? "the 3D failed on Direct3D 12 here before" : "Windows, first");
					SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
				}
				make_shared();
				if (!ren && try_vulkan)   // (no Vulkan here: Direct3D 12 again)
				{
					fprintf(stderr, "SDL's gpu renderer: Vulkan won't start (%s): Direct3D 12\n", SDL_GetError());
					note_failed("vulkan");
					SDL_ResetHint(SDL_HINT_GPU_DRIVER);
					make_shared();
				}
				// (the probe: VF4_GPU3D_NO_PROBE not done; VF4_GPU3D_PROBE_ANY on any driver, for tests)
				if (ren && !getenv("SDL_GPU_DRIVER") && !getenv("VF4_GPU3D_NO_PROBE") && !(failed_before("direct3d12") && failed_before("vulkan")))
				{
					const char *drv = SDL_GetGPUDeviceDriver(shared_gpu);
					if (drv && !strcmp(drv, "vulkan") && vk_first && !failed_before("direct3d12") && draws_3d(shared_gpu) == 0)
					{
						fprintf(stderr, "SDL's gpu renderer: Vulkan draws no 3D here: Direct3D 12 instead\n");
						note_failed("vulkan");
						drop_shared();
						SDL_ResetHint(SDL_HINT_GPU_DRIVER);
						make_shared();
					}
					else if (drv && (!strcmp(drv, "direct3d12") || getenv("VF4_GPU3D_PROBE_ANY")) && draws_3d(shared_gpu) == 0 && !strcmp(drv, "direct3d12"))
					{
						fprintf(stderr, "SDL's gpu renderer: Direct3D 12 draws no 3D here: Vulkan instead\n");
						note_failed("direct3d12");
						drop_shared();
						SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
						make_shared();
						const int vk = ren ? draws_3d(shared_gpu) : -1;
						if (!ren || vk == 0)   // (no Vulkan, or no 3D on it either: Direct3D 12 for the 2D, the 3D on the CPU)
						{
							fprintf(stderr, "SDL's gpu renderer: Vulkan %s: Direct3D 12, the 3D on the CPU\n", ren ? "draws no 3D either" : "won't start");
							drop_shared();
							note_failed("vulkan");
							SDL_ResetHint(SDL_HINT_GPU_DRIVER);
							make_shared();
							cpu_3d = true;
						}
						else fprintf(stderr, "SDL's gpu renderer: Vulkan draws the 3D here\n");
					}
				}
				// (the marker kept through the first 15 s of play, its shaders, first pictures and checks too, a driver
				// that closes the game there caught as well as one in its start; taken away then, or on quitting)
				if (copy_place == 1) marker_live = marker;
				marker_until = SDL_GetTicks() + 15000;
			}
			try_gpu = false;   // (done)
		}
#endif
		if (try_gpu) make_shared();
		if (try_gpu && shared_gpu && getenv("VF4_GPU3D_PROBE_ANY")) draws_3d(shared_gpu);   // (tests: the probe looked at here too)
	}
	auto marker_done = [&](bool now) {
		if (marker_live.empty() || (!now && SDL_GetTicks() < marker_until)) return;
		SDL_RemovePath(marker_live.c_str());
		marker_live.clear();
	};
	if (shared_gpu)
	{
		// (and which graphics card it's on, with its driver's version: a laptop's built-in one rather than its own card
		// is a tester's question, 10 Dec ("the GPU stays at 0%"))
		const SDL_PropertiesID gp = SDL_GetGPUDeviceProperties(shared_gpu);
		const char *gname = gp ? SDL_GetStringProperty(gp, SDL_PROP_GPU_DEVICE_NAME_STRING, nullptr) : nullptr;
		const char *gver = gp ? SDL_GetStringProperty(gp, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, nullptr) : nullptr;
		fprintf(stderr, "vf4play: the GPU's driver: %s%s%s%s%s\n", SDL_GetGPUDeviceDriver(shared_gpu), gname ? ", on " : "", gname ? gname : "",
		        gver ? ", driver " : "", gver ? gver : "");
	}
	// Overlays and capture programs (Vulkan's implicit layers) kept to the window's device. Customize's preview and color
	// swatches, and a watch's second board, make devices of their own that show nothing, and an overlay that knows one device alone
	// took the newest for the window's: a tester's game ended in HudSight's hudsightvk64.dll, under OBS's capture, at the
	// next picture shown with Customize open (16 Dec, rc6). The loader reads this as each instance's made, so the window's,
	// made already, keeps all of them. (Windows; elsewhere only for tools/linux/overlay-check.sh: setenv with other threads
	// about isn't safe there. A player's own value is left as it is, and a copy this one starts takes ours away
	// at its start, above)
	if (const char *drv = shared_gpu ? SDL_GetGPUDeviceDriver(shared_gpu) : nullptr; drv && !strcmp(drv, "vulkan") && !getenv("VK_LOADER_LAYERS_DISABLE"))
	{
#ifdef _WIN32
		SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", L"~implicit~");
		SetEnvironmentVariableW(L"VF4_LAYERS_OFF", L"1");
#else
		if (getenv("VF4PLAY_TEST_NO_LAYERS")) setenv("VK_LOADER_LAYERS_DISABLE", "~implicit~", 1);
#endif
	}
	if (win && !ren && !getenv("SDL_RENDER_DRIVER") && !usual_renderer) ren = SDL_CreateRenderer(win, "gpu");
	if (win && !ren) ren = SDL_CreateRenderer(win, nullptr);
	if (ren) fprintf(stderr, "vf4play: renderer %s%s\n", SDL_GetRendererName(ren), shared_gpu ? ", the 3D on its device" : "");
	if (!ren)
	{
		fprintf(stderr, "vf4play: %s\n", SDL_GetError());
		keep_log_by_game();
		return 1;
	}
	SDL_Texture *tex = nullptr;
	int tex_w = 0, tex_h = 0;
	// CRT colours, brightness and gamma (crt_colours.h, VF1-VF3 Recomp's): the picture put together in a texture,
	// then drawn into the window through the colours' shader. On SDL's GPU renderer only.
	crt::Colours crt_paint;
	SDL_Texture *crt_tex = nullptr;
	int crt_tex_w = 0, crt_tex_h = 0;
	auto crt_on = [&] { return cfg.crt_colours || cfg.brightness != 100 || cfg.gamma != 100; };
	auto crt_target = [&]() -> SDL_Texture * {   // (null: straight into the window)
		if (!crt_on() || crt_paint.failed()) return nullptr;
		int pw = 0, ph = 0;
		SDL_GetRenderOutputSize(ren, &pw, &ph);
		if (pw < 1 || ph < 1) return nullptr;
		if (!crt_tex || pw != crt_tex_w || ph != crt_tex_h)
		{
			if (crt_tex) SDL_DestroyTexture(crt_tex);
			crt_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, pw, ph);
			if (!crt_tex) return nullptr;
			SDL_SetTextureScaleMode(crt_tex, SDL_SCALEMODE_NEAREST);
			SDL_SetTextureBlendMode(crt_tex, SDL_BLENDMODE_NONE);
			crt_tex_w = pw, crt_tex_h = ph;
		}
		return crt_tex;
	};
	// Display > Quality > Upscaling (shaders/upscale.frag): Sharp draws the picture into the window through a
	// Catmull-Rom filter and a contrast-adaptive sharpen, where the window is larger than the picture drawn (a lower
	// Resolution, for a slower graphics card); Smooth the renderer's bilinear, as before. On SDL's GPU renderer only.
	struct Upscaler
	{
		SDL_GPURenderState *state = nullptr;
		SDL_GPUShader *shader = nullptr;
		SDL_Renderer *for_ren = nullptr;
		bool fail = false;
		bool ready(SDL_Renderer *r)
		{
			if (state && for_ren == r) return true;
			if (for_ren != r) { state = nullptr; shader = nullptr; fail = false; }
			if (fail) return false;
			for_ren = r;
			SDL_GPUDevice *gd = SDL_GetGPURendererDevice(r);
			if (gd)
			{
				SDL_GPUShaderCreateInfo ci{};
				size_t n = 0;
				ci.format = naomi2::rend::upscale_shader(SDL_GetGPUShaderFormats(gd), &ci.code, &n);
				ci.code_size = n;
				if (ci.format)
				{
					ci.entrypoint = ci.format == SDL_GPU_SHADERFORMAT_MSL ? "main0" : "main";
					ci.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
					ci.num_samplers = 1;
					ci.num_uniform_buffers = 1;
					shader = SDL_CreateGPUShader(gd, &ci);
				}
				SDL_GPURenderStateCreateInfo si{};
				si.fragment_shader = shader;
				if (shader) state = SDL_CreateGPURenderState(r, &si);
			}
			if (!state)
			{
				fprintf(stderr, "Upscaling, Sharp: not on this renderer (%s)\n", gd ? SDL_GetError() : SDL_GetRendererName(r));
				fail = true;
			}
			return state != nullptr;
		}
		// tex (w x h) into dst; true if through the sharp filter
		bool draw(SDL_Renderer *r, SDL_Texture *tex, const SDL_FRect &dst, int w, int h, bool sharp)
		{
			if (!sharp || w < 1 || h < 1 || (dst.w <= w * 1.01f && dst.h <= h * 1.01f) || !ready(r))
			{
				SDL_RenderTexture(r, tex, nullptr, &dst);
				return false;
			}
			const float u[8] = {(float)w, (float)h, 1.f / w, 1.f / h, 0.5f, 1.f, 0, 0};
			SDL_SetGPURenderStateFragmentUniforms(state, 0, u, sizeof u);
			SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
			// (tests, VF4PLAY_UPSCALE_SPLIT=1: the left half Smooth, the right Sharp, the same picture side by side)
			static const bool split = getenv("VF4PLAY_UPSCALE_SPLIT") != nullptr;
			if (split)
			{
				SDL_RenderTexture(r, tex, nullptr, &dst);
				const SDL_Rect right{int(dst.x + dst.w / 2), int(dst.y), int(dst.w / 2 + 1), int(dst.h + 1)};
				SDL_SetRenderClipRect(r, &right);
			}
			SDL_SetGPURenderState(r, state);
			SDL_RenderTexture(r, tex, nullptr, &dst);
			SDL_SetGPURenderState(r, nullptr);
			if (split) SDL_SetRenderClipRect(r, nullptr);
			return true;
		}
		void release()
		{
			if (state) SDL_DestroyGPURenderState(state);
			if (shader && for_ren) if (SDL_GPUDevice *gd = SDL_GetGPURendererDevice(for_ren)) SDL_ReleaseGPUShader(gd, shader);
			state = nullptr, shader = nullptr, for_ren = nullptr;
		}
	} upscaler;
	// Screen filters (VF1-VF3 Recomp's): a picture of the monitor's glass multiplied over the game's, at the window's
	// own pixels (made again when the picture's size changes). Scanlines darkens between the game's 480 lines; CRT
	// adds an aperture grille (red, green and blue stripes) and slightly darker corners.
	SDL_Texture *glass = nullptr;
	int glass_w = 0, glass_h = 0, glass_kind = 0;
	auto draw_filter = [&](const SDL_FRect &picture) {
		if (!cfg.filter) return;
		// on whole pixels, one of the glass's to each (a fraction stretched, sampled to the nearest, draws a column twice)
		const float x0 = std::round(picture.x), y0 = std::round(picture.y);
		const SDL_FRect r{x0, y0, std::round(picture.x + picture.w) - x0, std::round(picture.y + picture.h) - y0};
		const int w = int(r.w), h = int(r.h);
		if (w < 1 || h < 1) return;
		if (!glass || w != glass_w || h != glass_h || cfg.filter != glass_kind)
		{
			if (glass) SDL_DestroyTexture(glass);
			glass = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
			if (!glass) return;
			glass_w = w, glass_h = h, glass_kind = cfg.filter;
			const bool crt = cfg.filter == 2;
			// the lines want a couple of pixels each to show: they fade in from 1.5 to 3 per line
			const float per_line = h / 480.0f;
			const float depth = (crt ? 0.45f : 0.6f) * std::clamp((per_line - 1.5f) / 1.5f, 0.0f, 1.0f);
			// a whole number of screen pixels a line, so every line looks the same
			const int period = std::max(1, int(std::lround(per_line)));
			std::vector<float> row(static_cast<size_t>(h));
			for (int y = 0; y < h; y++)
			{
				const float f = period == 2 ? float(y % 2) * 0.5f : (float(y % period) + 0.5f) / float(period);
				row[size_t(y)] = 1 - depth * (1 - std::sin(f * 3.14159265f));   // 1 mid-line, darker at its edges
			}
			auto glass_at = [&](int x, int y, float rgb[3]) {
				rgb[0] = rgb[1] = rgb[2] = row[size_t(y)];
				if (!crt) return;
				for (int c = 0; c < 3; c++) if (c != x % 3) rgb[c] *= 0.78f;   // the grille: one colour per pixel column
				const float dx = (x + 0.5f) / w * 2 - 1, dy = (y + 0.5f) / h * 2 - 1;
				const float d = std::min(1.0f, (dx * dx + dy * dy) / 2);
				for (int c = 0; c < 3; c++) rgb[c] *= 1 - 0.22f * d * d;      // the corners
			};
			// Multiplying only darkens: drawn as twice the product (dst * glass * 2), the glass also brightens the
			// middle of each line, so the picture keeps about its brightness
			const SDL_BlendMode times2 = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_DST_COLOR, SDL_BLENDFACTOR_SRC_COLOR,
				SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
			const bool doubled = SDL_SetTextureBlendMode(glass, times2);
			if (!doubled) SDL_SetTextureBlendMode(glass, SDL_BLENDMODE_MOD);   // a renderer without it: darker
			float gain = 1;
			if (doubled)
			{
				double sum = 0;
				int n = 0;
				for (int y = 0; y < h; y += 3)
					for (int x = 0; x < w; x += 7) { float v[3]; glass_at(x, y, v); sum += v[0] + v[1] + v[2]; n += 3; }
				gain = std::min(1.4f, float(n / sum));
			}
			const float k = 255 * gain / (doubled ? 2 : 1);
			std::vector<uint32_t> px(size_t(w) * h);
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
				{
					float v[3];
					glass_at(x, y, v);
					uint32_t c[3];
					for (int i = 0; i < 3; i++) c[i] = uint32_t(std::min(255.0f, v[i] * k + 0.5f));
					px[size_t(y) * w + x] = 0xff000000u | c[0] << 16 | c[1] << 8 | c[2];
				}
			SDL_UpdateTexture(glass, nullptr, px.data(), w * 4);
			SDL_SetTextureScaleMode(glass, SDL_SCALEMODE_NEAREST);
		}
		SDL_RenderTexture(ren, glass, nullptr, &r);   // over the picture, under the menu
	};
	// what the core and drawing threads read of the settings
	// the shape the window has for Fit (made again as the window's resized), and the one in force
	int fit_shape = SHAPE_16_9;
	auto measure_fit = [&] {
		int w = 0, h = 0;
		SDL_GetWindowSizeInPixels(win, &w, &h);
		if (w > 0 && h > 0) fit_shape = shape_nearest(float(w) / float(h)), set_fit_aspect(float(w) / float(h));
	};
	measure_fit();
	// (Fit: the window's own shape, as VF1-VF3 Recomp's; online, the nearest of the four: own_fixed_shape)
	auto own_shape = [&] { return cfg.shape <= 0 ? int(SHAPE_FIT) : std::min(cfg.shape - 1, SHAPE_COUNT - 1); };
	auto own_fixed_shape = [&] { return cfg.shape <= 0 ? fit_shape : std::min(cfg.shape - 1, SHAPE_COUNT - 1); };
	// (a match's picture: the game runs at the match's shape on both sides (the wider player's: its 3D culled for it),
	// each player seeing their own if it's no wider, the 3D's middle: a 4:3 player sees 4:3, 2 Dec)
	auto match_view = [&](int match) {
		const int own = own_fixed_shape();
		return shape_aspect(own) <= shape_aspect(match) + 1e-4f ? own : match;
	};
	int wide_shape = -1;   // (a watched match's second board's, while its pictures are shown: this player's own, wider than the match's)
	std::atomic<int> a_shape{own_shape()};
	std::atomic<bool> gpu_unavailable{false};   // (the drawing thread's: the GPU renderer wouldn't start)
	std::atomic<bool> a_metal{cfg.metal && !cpu_3d}, a_hud{cfg.hud}, a_red_face{cfg.red_face}, a_detail_low{cfg.detail_low}, a_gpu_lighting{cfg.gpu_lighting}, a_card_text{strcmp(tr::info(tr::current()).code, "ja") != 0};   // (the card panels' text in the menu's language; a Japanese menu: the game's own, 12 Dec)
	// (Display > Card text's language: the menu's when the game's letters can show it, else English)
	auto card_lang_now = [] { return vf4_card_text_lang(tr::info(tr::current()).code); };
	std::atomic<int> a_card_lang{card_lang_now()};
	std::atomic<int> a_dural{cfg.dural};
	std::atomic<bool> a_inf_time{cfg.inf_time};   // (Cheats > Infinite time and energy: the core's, each field)
	std::atomic<int> a_inf_energy{cfg.inf_energy};
	std::atomic<bool> a_at_select{false};   // (Final Tuned's character select on now: the core's, each field)
	// Progress (unlocks.h): each match's end as the core's thread sees it (vf4_fight_read), with the fighter's items in
	// each place, for the main thread to score: always, whatever Cheats > All items open says
	// (game: the items Final Tuned gives that fighter itself, offline with a card: never drawn for a win)
	struct EarnEvent { unlocks::Watch::Result r; std::array<std::vector<uint8_t>, 4> lists; int profile = -1; std::vector<uint8_t> game; bool game_banner = false; };   // (game_banner: the game's own ranking match, its rank-up banner its own)   // (profile: an online match's, Game > Online profile's as it was sent)
	std::mutex earn_m;
	std::vector<EarnEvent> earn_q;
	// The card panels: what the game shows now (vf4_screen_read), as the core's thread sees it each field
	std::mutex screen_m;
	Vf4Screen shared_screen;
	// and online, each player's matches won and lost this session by fighter, added to what the handshake brought (an
	// online match isn't scored in Progress): [player][fighter] {wins, losses}, from the first field of each begin
	std::array<std::array<std::array<int, 2>, VF4_FIGHTERS>, 2> net_tally{};
	bool net_watch_reset = false;
	// Game > Customise's looks, as the core thread reads them each field
	std::mutex looks_m;
	std::array<std::array<Vf4Look, VF4_FIGHTERS>, 2> shared_looks{};   // (each player's, by fighter)
	bool looks_set = false;
	// and Final Tuned's card panels: each player's card, from their profile (vf4_cards_patch); a versus's titles on their
	// way back to the profile (pending: not in shared_cards yet)
	Vf4Card shared_cards[2];
	struct TitleEvent { int player, fighter; Vf4CardTitles t; bool online = false; int profile = -1; };   // (online: its points this game's, added; its levels at least)
	std::vector<TitleEvent> title_q;
	bool title_q_pending[2] = {};
	// and offline, what Final Tuned's own code gave a card (Vf4Card::award_new: a mission's prize, challenge coins, a
	// versus's treasure), on its way to the profile the card was made from; epoch: that profile's resets as the card was
	// made (prof_epoch: Reset progress and Delete profile count up, so a card made before keeps nothing back)
	struct AwardEvent { int player, profile, epoch, fighter; std::vector<uint8_t> items; int coins, money; std::array<std::vector<uint8_t>, 4> lists; };
	std::vector<AwardEvent> award_q;
	std::array<int, looks::PROFILES> prof_epoch{};
	// A profile's Final Tuned card (no_card: none in its reader); a player's, or online Game > Online profile's
	// (online: Card > Card style is the offline game's, its "Drawn over" not a way to play online without a card, 12 Dec:
	// a tester's own card off for it, an older build's choice kept, and a match with nobody's. No card and Card panels off
	// are the ways)
	auto card_of = [&](int prof, bool no_card, bool for_online = false) {
		const looks::Profile &lp = book.profiles[size_t(prof)];
		const unlocks::Profile &up = unl.profiles[size_t(prof)];
		Vf4Card c;
		c.profile = prof;
		c.on = cfg.card_panels && (for_online || cfg.card_style < 2) && !no_card;   // (No card: none in its reader)
		c.name = lp.name.empty() ? "PLAYER " + std::to_string(prof + 1) : lp.name;
		c.team = lp.team;
		c.comment = lp.comment;
		c.emblem = lp.emblem;
		c.title_show = lp.title == 0 ? -1 : lp.title == 8 ? -2 : lp.title - 1;
		c.follow = for_online ? cfg.card_style != 1 : cfg.card_style == 0;
		int most = -1, most_all = -1, fighter_all = 0;
		c.fighter = 0;   // (the one played most: where the cursor starts, or the card's one fighter)
		for (int f = 0; f < VF4_FIGHTERS; f++)
		{
			const unlocks::Fighter &uf = up.fighters[size_t(f)];
			const int rank = unlocks::rank_of(uf.points);
			c.fighters[size_t(f)] = {rank, uf.vs_wins, uf.vs_losses, unlocks::rank_of(uf.points + 2) > rank};   // (a win against a person: 2)
			c.titles[size_t(f)] = uf.titles;
			if (f != 13 && uf.vs_wins + uf.vs_losses > most) most = uf.vs_wins + uf.vs_losses, c.fighter = f;
			if (f != 13 && uf.wins + uf.losses > most_all) most_all = uf.wins + uf.losses, fighter_all = f;
		}
		// (the card's own fighter: the one most played against people, as the online card picks it from the records
		// sent; the one most played at all while nobody's been played. It was every match's, and a card could show
		// one fighter offline and another online)
		if (most <= 0) c.fighter = fighter_all;
		if (!for_online)   // (its PLAYS: every game, the computer's too. Online only the records are sent, and both sides' cards are the same)
		{
			long long all = 0;
			for (const unlocks::Fighter &uf : up.fighters) all += (long long)uf.wins + uf.losses;
			c.plays = int(std::min(all, 999999LL));
		}
		// (progress changed outside the program (unlocks.h): the game's own card shows none of it, named EDITED, at 10th
		// kyu 0-0 with no titles; online too, an older build's side seeing the same)
		bool edited = up.edited;
		for (const unlocks::Fighter &uf : up.fighters) edited = edited || !unlocks::plausible(uf);
		if (edited)
		{
			c.name = "EDITED";
			c.plays = -1;
			for (int f = 0; f < VF4_FIGHTERS; f++) c.fighters[size_t(f)] = {}, c.titles[size_t(f)] = {};
		}
		return c;
	};
	// Whose profile plays online: Game > Online profile, or Player 1's (its No card too) as before
	auto online_prof = [&] { return cfg.online_profile >= 0 ? std::clamp(cfg.online_profile, 0, looks::PROFILES - 1) : std::clamp(book.player[0], 0, looks::PROFILES - 1); };
	int net_prof = -1;   // (the one the handshake sent: an online match scored into it)
	bool online_stale = false;   // (what this player sends online made before a look, a profile or a card changed: online_pass)
	auto share_looks = [&] {
		online_stale = true;
		std::lock_guard<std::mutex> g(looks_m);
		for (int pl = 0; pl < 2; pl++)
		{
			const int prof = std::clamp(book.player[size_t(pl)], 0, looks::PROFILES - 1);
			shared_cards[pl] = card_of(prof, cfg.no_card[pl]);
			// (offline: the profile's items and coins on the card, and the game's own awards read back: vf4_cards_patch)
			shared_cards[pl].items = true;
			shared_cards[pl].epoch = prof_epoch[size_t(prof)];
			for (int f = 0; f < VF4_FIGHTERS; f++)
			{
				shared_cards[pl].owned[size_t(f)] = unl.profiles[size_t(prof)].fighters[size_t(f)].owned;
				// (the VF1 model, item 136, which the select's P+K asks of the card: the arcade's from 1st dan, and in none
				// of the lists items are earned from, so no card had it and P+K did nothing: issue 31, 23 Dec)
				if (cfg.all_items || unlocks::rank_of(unl.profiles[size_t(prof)].fighters[size_t(f)].points) >= unlocks::VF1_RANK)
					shared_cards[pl].owned[size_t(f)].set(136);
				shared_cards[pl].coins[size_t(f)] = uint8_t(std::clamp(unl.profiles[size_t(prof)].fighters[size_t(f)].coins, 0, 3));
			}
		}
		// (and the online one, 12 Dec: made only as the Online page opened, so Card > Card panels turned on, or the card's
		// name changed, in a room reached no match till that page was opened again. A match under way keeps what it sent)
		online.adapter.own_card = card_of(online_prof(), cfg.online_profile < 0 && cfg.no_card[0], true);
		shared_looks = {book.worn_by(0), book.worn_by(1)};
		if (!cfg.all_items)   // (what's not earned yet taken off, unless Cheats > All items open)
			for (int pl = 0; pl < 2; pl++)
				for (int f = 0; f < VF4_FIGHTERS; f++)
					shared_looks[size_t(pl)][size_t(f)] = unlocks::allowed(
						unl.profiles[size_t(std::clamp(book.player[size_t(pl)], 0, looks::PROFILES - 1))].fighters[size_t(f)], shared_looks[size_t(pl)][size_t(f)]);
		looks_set = book.any();
	};
	share_looks();
	// Smooth motion: pictures a field (1: the game's own frames only; 2 at 120-170 Hz, 3 at 180, 4 at 240), as the
	// display loop works it out; busy: the drawing couldn't keep up with them, so 1 for now (the drawer's governor)
	std::atomic<double> field_rate{44100.0 / 738};   // the machine's fields a second, from the sound it makes (core)
	std::atomic<int> a_pictures{1};
	// (smooth motion's pictures a second, a picture each refresh up to the frame limit, as the display loop works
	// it out; 0: k pictures a field, a_pictures, instead)
	std::atomic<double> a_pic_rate{0};
	std::atomic<bool> smooth_busy{false};
	// (the log's "hitch:" lines, a moment the game step, the drawing or the display waited far over a field's time:
	// which of them a player's stutter was, said by their log; 300 a run at most)
	// (each kind its own count, 12 Dec: one kind's many, a window left covered or smooth motion going back and forth,
	// mustn't use up the lines a real stutter would get. 0 a game step, 1 a drawing, 2 a wait between pictures, 3 the
	// pictures a field)
	std::atomic<int> hitch_said[4] = {};
	// The governor's step: 0 as set; 1 the in-betweens off (smooth_busy); 2 on, the drawing resolution one lower each
	std::atomic<int> gov_level{0};
	// Render scale none chosen yet: 2x (10 Dec, the owner: VF4's own textures are already high resolution and 2x looks
	// right; testers' slower PCs fell behind at the 3-4x VF1-VF3's rule picked from the window and the cores). Saved as
	// 0 till the player chooses one
	cfg.scale_auto = cfg.scale <= 0;
	if (cfg.scale_auto)
	{
		cfg.scale = 2;
		fprintf(stderr, "render scale: 2x (none chosen yet)\n");
	}
	std::atomic<int> a_scale{cfg.scale};
	std::atomic<int> a_aa{cfg.aa};
	// The EEPROM and battery RAM saved once a minute when changed, as VF1-VF3's (the game writes its rankings and
	// settings as it goes: a crash or a forced quit kept none of a session's): copied by the core between two fields,
	// so never half a field's writes, then written by the main loop
	std::atomic<bool> a_nv_want{false}, a_nv_ready{false};
	u8 nv_ee[128], nv_sr[sizeof board->sram];
	// What's drawn with the governor's cuts (Lower detail when busy), as VF1-VF3's: level 1 smooth motion's in-betweens
	// off, then the antialiasing off (if on), then the scale a step down at each level; the antialiasing kept to 8 times
	// the arcade's picture each way with the scale (4x: 2x at most)
	auto drawn_at = [](int scale, int aa, int lv, int &sc, int &k) {
		const int aa_step = aa > 1 ? 1 : 0;
		sc = std::max(1, scale - std::max(0, lv - 1 - aa_step));
		k = aa_step && lv >= 2 ? 1 : std::clamp(aa, 1, 3);
		while (k > 1 && sc * k > 8) k--;
	};
	std::atomic<bool> a_lower_busy{cfg.lower_busy};
	naomi2::rend::soft_highlights = cfg.soft_highlights;   // (Display > Quality > Highlights, as saved)   // (Display > Quality > Lower detail when busy: off, the governor makes no cuts)

	SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
	// (none on as the game starts, a headset not in yet or a TV off: opened when one comes, in the loop below; till this,
	// silent till the game was started again. An atomic: the core's thread plays through it. Once set it stays till the
	// end: SDL moves it to another device itself when its own goes. VF4PLAY_TEST_AUDIO_AT=N, tests: none till N ms)
	std::atomic<SDL_AudioStream *> audio{nullptr};
	const int test_audio_at = getenv("VF4PLAY_TEST_AUDIO_AT") ? atoi(getenv("VF4PLAY_TEST_AUDIO_AT")) : 0;
	auto open_sound = [&](bool playing) {
		SDL_AudioStream *s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
		if (!s) { fprintf(stderr, "sound: no device: %s\n", SDL_GetError()); return false; }
		SDL_SetAudioStreamGain(s, cfg.volume / 100.f);
		if (playing) SDL_ResumeAudioStreamDevice(s);
		audio = s;
		return true;
	};
	if (!mute && !test_audio_at) open_sound(true);

	Script script;
	if (!script_path.empty() && !script.load(script_path))
		fprintf(stderr, "vf4play: cannot read %s\n", script_path.c_str());
	const bool free_run = !script.spans.empty() && !audio;   // a scripted test without sound: as fast as it can

	// Timing. The game runs by the clock at its own field rate (59.76 a second: the rate its sound comes at), on its
	// own thread, at most `ahead` fields in front of the display (none); drawing runs on a
	// third thread, and every frame drawn is shown once, in order. vsync times the presents only: a refresh missed
	// shows a frame twice and doesn't slow the game, so the sound stays with it. The sound queue is kept about
	// three fields deep by playing it up to 0.5% faster or slower (the sound card's clock against the system's).
	using clk = std::chrono::steady_clock;
	// No lead, as VF1-VF3 Recomp's: a field runs when the display asks for it, its pad read just before. (Each field
	// of lead is about 15 ms between a button and the screen: from the pad read to the present (hidden window,
	// 120 Hz), 2 measured 49-59 ms, 1 36-50 ms, none 27-36 ms with under 1% of the pictures shown twice, the drawing
	// no longer waiting for the GPU.)
	const int ahead = 0;
	// vsync on whatever the display's rate: it times the presents only (the fields are by the clock, below)
	std::thread saver;                     // (the settings, looks and progress saved during play: see cfg_dirty's)
	std::atomic<bool> saver_busy{false};
	std::thread nv_saver;                  // (the minute's save of the EEPROM and battery RAM; joined before either's saved anywhere else)
	std::atomic<bool> nv_saver_busy{false};
	std::atomic<int> save_again{0};        // (1 the looks, 2 the progress, 4 the settings: a save that failed, to be made again)
	double per_refresh = 0;   // (non-zero: the presents wait for the display; an unknown rate counts as no vsync)
	// A pass's idle time with vsync (its wait for the picture, then the present's wait for the screen), averaged: how long
	// a late picture can be waited for and still make this refresh. 0: not known (no vsync, or the presents don't wait)
	double slack_avg = 0, pic_waited = 0;
	std::atomic<unsigned long long> late_pics{0}, sound_short{0}, sound_over{0}, catch_capped{0};   // (why pictures repeat, for the log: stat_line)
	std::atomic<unsigned long long> let_go{0};   // (fields the clock asked for and the core, behind, was let off: the log's)
	// V-Sync on with the 3D on the window's own GPU device, off a Mac: presented without waiting for the screen
	// (MAILBOX, so a picture never tears; IMMEDIATE where the window doesn't offer it), the presents paced by the
	// clock to the screen's refresh instead (own_pace). Vulkan and Direct3D 12 present inside SDL's lock for the whole
	// device, which the 3D's submits take too: a present waiting for the refresh held the drawing up to a refresh each
	// time (a Windows tester's attract mode lagged at a 60 limit with vsync on, better with it off). A Mac's Metal only
	// schedules its present: as it was. (Tests: VF4PLAY_OWN_PACE=1 the same on a Mac, =0 not off it.)
	bool own_pace = false;
	// (an online match, played or watched, 10 Dec: the presents never wait for the screen (a frame a little late took
	// a whole refresh more, 30 a second on a slower PC: the match's own steps run on this thread between presents),
	// paced by the clock instead, and at most the game's own pictures a second (picture_cap))
	bool net_pace = false;
	auto set_vsync = [&](bool on) {   // (Display > V-Sync: off, the loop paces itself by the clock)
		if (net_pace)
		{
			SDL_SetRenderVSync(ren, 0);
			per_refresh = 0;
			const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win));
			own_pace = on && dm && dm->refresh_rate > 0;
			fprintf(stderr, "an online match: presented without waiting for the screen, %s, the game's pictures a second at most\n",
			        own_pace ? "paced to its refresh by the clock" : "paced by the clock");
			return;
		}
		static const char *op = getenv("VF4PLAY_OWN_PACE");
#ifdef __APPLE__
		const bool shared_lock = op && atoi(op) != 0;
#else
		const bool shared_lock = !op || atoi(op) != 0;
#endif
		own_pace = on && shared_gpu && shared_lock;
		const bool vsync = SDL_SetRenderVSync(ren, on && !own_pace ? 1 : 0) && on && !own_pace;
		const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win));
		per_refresh = vsync && dm && dm->refresh_rate > 0 ? 1 : 0;
		if (own_pace && !(dm && dm->refresh_rate > 0)) own_pace = false;   // (no rate to pace to: as vsync off)
		if (own_pace)
			fprintf(stderr, "display %.2f Hz, vsync on: presented without waiting (%s), paced to the refresh by the clock; the game runs by the clock at its own rate\n",
			        dm->refresh_rate, SDL_WindowSupportsGPUPresentMode(shared_gpu, win, SDL_GPU_PRESENTMODE_MAILBOX) ? "mailbox" : "immediate");
		else
			fprintf(stderr, "display %.2f Hz, vsync %s; the game runs by the clock at its own rate\n", dm ? dm->refresh_rate : 0.f, vsync ? "on" : "off");
	};
	set_vsync(cfg.vsync);

	// PC play style: the boot (the BIOS's NAOMI 2 screen and its checks) runs unseen and as fast as it can, its sound
	// dropped, until the game's program is in RAM (the header's first load: 0x360 its ROM offset, RAM address and
	// length); the game's own first frames are the first shown. A cap of 1,800 fields if that's never seen.
	std::atomic<bool> booting{!cfg.arcade && !show_boot};   // (--show-boot: the boot shown the PC way too, as VF1-VF3's)
	bool test_boot_stall = getenv("VF4PLAY_TEST_BOOT_STALL") != nullptr;   // (tests: the first boot never sees the game: the retry)
	auto game_loaded = [&] {
		if (test_boot_stall) return false;
		const std::vector<u8> &rom = board->cart.rom;
		u32 off, ram, len;
		memcpy(&off, &rom[0x360], 4);
		memcpy(&ram, &rom[0x364], 4);
		memcpy(&len, &rom[0x368], 4);
		off &= 0x1FFFFFFF;
		ram &= 0x1FFFFFF;
		const u32 n = std::min<u32>(256, len);
		return off + n <= rom.size() && ram + n <= board->ram.size() && memcmp(&board->ram[ram], &rom[off], n) == 0;
	};

	std::mutex mtx;
	std::condition_variable cv;       // anything changed: jobs, images, ticks, quit
	bool quit = false;
	// (an online match: the core thread stops (park) and the main thread runs the match's fields through the session;
	// parked: the core has stopped)
	bool park = false, parked = false;
	std::atomic<bool> unseen{false};   // (a field run again after a rollback, or the match's boot: no picture)
	// (an online match played or watched: the game never waits for the drawing; tests: VF4PLAY_TEST_NET_DRAW=1 the same
	// offline, as a slower PC's drawing on a stage with a reflection)
	std::atomic<bool> a_net{getenv("VF4PLAY_TEST_NET_DRAW") != nullptr};
	std::atomic<bool> rolled_back{false};   // (fields run again since the last picture: the next one's a jump, no in-betweens to it)
	int64_t ticks = ahead;            // fields the display has asked for so far
	bool lock_drawing = false;        // (a job taken and not yet done: VF4PLAY_LOCKSTEP waits for it)
	std::atomic<u32> pad_bits[2] = {0, 0};
	u32 pad_held[2] = {0, 0}, pad_kept[2] = {0, 0};   // (what's put in with the player's own: coins, the test menu's; and what's kept from the game: the select's profile step)
	static const bool old_input = getenv("VF4PLAY_TEST_OLD_INPUT") != nullptr;

	// Drawing: frames from the core, in order; images out, in order
	Renderer renderer;
	// (the drawing's threads, for the 3D's geometry, its lighting, the see-through triangles' order and the rows' bands: 4,
	// fewer where the machine has fewer than 5 hardware threads, one kept for the game's own. On 4 cores with one busy, 3
	// built a scene in 2.1 ms and 4 in 1.9, 2 (its number till 23 Dec, the geometry always on 4) in 2.5. A 2-core, 4-thread PC (a tester's Pentium Gold, issue
	// 26) ran 4 helpers against those two; the pictures are the same whatever the count. VF4PLAY_DRAW_THREADS=N to choose:
	// an independent performance audit, 18 Dec)
	{
		const int hw = int(std::thread::hardware_concurrency());
		int n = hw > 0 ? std::clamp(hw - 1, 1, 4) : 4;
		if (const char *t = getenv("VF4PLAY_DRAW_THREADS")) n = std::clamp(atoi(t), 1, 16);
		renderer.threads = renderer.lit_threads = n;
		fprintf(stderr, "vf4play: the drawing's helper threads: %d (%d hardware threads here); lighting: %s, smooth motion %s, background detail %s\n", n, hw,
		        cfg.gpu_lighting ? "graphics card" : "processor", cfg.smooth ? "on" : "off", cfg.detail_low ? "low" : "normal");   // (a tester's log from a slow PC didn't say, issue 39)
	}
	board->ta.capture = true;
	// (the free camera while the game runs, as VF1-VF3's: each frame's job carries it; under mtx)
	bool fc_live_on = false;
	float fc_live_m[16] = {};
	std::atomic<bool> a_ff{false};
	// The arcade's test menu up (the BIOS's system menu, its tests, the game's test mode), as the core sees it: the game's
	// program gone from RAM for 30 fields once it had been running (VF4_PROBE's finding: the system menu is a program
	// of its own, loaded over it); over when the game's is back (its EXIT reboots the board). a_game_ran: the game's
	// program seen since the last boot (reset_now clears it)
	std::atomic<bool> a_in_test{false}, a_game_ran{false};
	// Left by its EXIT (as VF1-VF3's, the PC way: the game started again at once, past the boot): the board reboots,
	// which switches the display off (FB_R_CTRL's enable bit) with no program loaded just before; entering the game's
	// test mode switches it off too, but just after loading that program (test-menu-probe: C.R.T. TEST doesn't)
	std::atomic<bool> a_test_left{false};   // (Tab held: as fast as it goes, as VF1-VF3's; its sound dropped)
	// (gen: the game's run it's from, a_gen; a reset starts another, and what's left of the last one is never shown)
	std::atomic<uint32_t> a_gen{0};
	struct Job { uint32_t gen = 0; bool warm = false; bool redraw = false; bool jump = false; bool fv_on = false; float fv[16] = {}; int64_t field = 0; Ta::Frame frame; std::vector<u8> vram; u32 vram_epoch = 0; std::vector<u32> page_gen; u64 vram_source = 0; bool ws_patched = false; int ws_shape = 0; float ws_aspect = 0; bool blur_sides = false; bool on_select = false; TexRecolours recolours; };
	bool ws_patched = false;   // the game's aspect is patched to a wider shape (core thread): ws_shape
	int ws_shape = SHAPE_4_3;
	float ws_aspect = 4.f / 3.f;   // (the aspect the game's 3D was squeezed for: Fit's changes with the window, a frame keeps its own)
	std::deque<std::unique_ptr<Job>> jobs;
	std::atomic<int64_t> a_field{0};   // (the core's field, as scripts count them: tests' slow drawing log)
	// VF4PLAY_LATENCY=1: each button press's time to its first field's picture drawn (the host's own part: the game's
	// reaction to it is the arcade's, field for field)
	static const bool latency_log = getenv("VF4PLAY_LATENCY") != nullptr;
	std::atomic<int64_t> lat_field{-1};
	std::atomic<uint64_t> lat_t0{0};
	std::vector<std::unique_ptr<Job>> spare_jobs;
	u64 pictures_skipped = 0;   // (frames whose pictures were never drawn, the drawing behind: under mtx; the log's)
	// The free camera (Tab while paused): the last frame shown kept by the drawing thread, and drawn again from a
	// redraw job's camera (only the picture: the frame is the game's as it was, its RAM never touched)
	std::unique_ptr<Job> last_job;
	// A picture on the window's GPU device (shared_gpu): drawn there and shown as it is. Let go on the display's
	// thread (free_surfs), whichever thread drops the last hold of it
	struct Surf { SDL_GPUTexture *t = nullptr; SDL_Texture *tex = nullptr; int w = 0, h = 0; };
	std::mutex surf_m;
	std::vector<Surf *> dead_surfs;
	auto make_surf = [&](int w, int h) -> std::shared_ptr<Surf> {
		SDL_GPUTextureCreateInfo ci{};
		ci.type = SDL_GPU_TEXTURETYPE_2D;
		ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		ci.width = Uint32(w);
		ci.height = Uint32(h);
		ci.layer_count_or_depth = 1;
		ci.num_levels = 1;
		SDL_GPUTexture *t = SDL_CreateGPUTexture(shared_gpu, &ci);
		if (!t) return nullptr;
		return std::shared_ptr<Surf>(new Surf{t, nullptr, w, h}, [&](Surf *s) {
			std::lock_guard<std::mutex> g(surf_m);
			dead_surfs.push_back(s);
		});
	};
	auto free_surfs = [&] {
		std::vector<Surf *> d;
		{
			std::lock_guard<std::mutex> g(surf_m);
			d.swap(dead_surfs);
		}
		for (Surf *s : d)
		{
			if (s->tex) SDL_DestroyTexture(s->tex);
			SDL_ReleaseGPUTexture(shared_gpu, s->t);
			delete s;
		}
	};
	// the window's renderer's own hold of such a picture, made when it's first shown (the display's thread)
	auto surf_texture = [&](Surf &s) -> SDL_Texture * {
		if (s.tex) return s.tex;
		SDL_PropertiesID p = SDL_CreateProperties();
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_ABGR8888);
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, s.w);
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, s.h);
		SDL_SetPointerProperty(p, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, s.t);
		s.tex = SDL_CreateTextureWithProperties(ren, p);
		SDL_DestroyProperties(p);
		if (s.tex)
		{
			SDL_SetTextureScaleMode(s.tex, SDL_SCALEMODE_LINEAR);
			SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_NONE);
		}
		else
			fprintf(stderr, "vf4play: a picture's texture: %s\n", SDL_GetError());
		return s.tex;
	};
	// (gpu: the picture's in surf, px not used)
	struct Img { std::vector<uint32_t> px; int w = 0, h = 0; uint32_t gen = 0; std::shared_ptr<Surf> surf; bool gpu = false; bool blur_sides = false; };
	std::deque<Img> images;
	std::vector<Img> spare_images;
	double t_draw = 0, t_core = 0, t_show = 0, t_built = 0, t_raster = 0, t_lit = 0;
	// (of t_core, the frames handed to the drawing (take_frame: the copy, the lock, a recording's or the boot's wait): the
	// stat line's core said apart from it, else a slower PC's report couldn't say whether the game or the drawing was slow.
	// The core thread's own: added under mtx with t_core)
	double t_hand = 0;
	std::atomic<double> hand_field{0.0};   // (the wide view's board hands its frames over from its own thread too)
	uint64_t t_decoded = 0;   // (the drawing's parts, for testers' logs)
	u64 shown = 0, repeated = 0, dropped = 0, presents = 0;   // (presents: pictures put on the screen)
	// The core and drawing threads as interactive work, so macOS keeps them on the performance cores
	// (elsewhere, above normal: Customize's preview and swatch boards run below it, vf4preview::background_priority)
	// (and this one, which shows the pictures and tells the game's when to run: Windows, whose threads were left behind it
	// at normal, so another program busy on the PC held the picture and the sound up)
#ifdef _WIN32
	constexpr SDL_ThreadPriority MAIN_PRIORITY = SDL_THREAD_PRIORITY_HIGH;
	if (!getenv("VF4PLAY_TEST_NO_PRIORITY")) SDL_SetCurrentThreadPriority(MAIN_PRIORITY), no_power_throttling();
#elif !defined(__APPLE__)
	constexpr SDL_ThreadPriority MAIN_PRIORITY = SDL_THREAD_PRIORITY_NORMAL;
#endif
	auto interactive = [] {
#ifdef __APPLE__
		pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#else
		SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
#endif
	};
	// Watching a match (not playing): the core and drawing threads back to normal, each on its own thread as it sees the
	// change (the main thread, which runs the watched fields, is lowered in the main loop). A watcher catching up runs
	// flat out, and on a PC running a player's game too (a room's members tried on one PC) it took the player's time at
	// the same raised priority
	std::atomic<bool> watch_calm{false};
	auto calm_to = [&](bool &was) {
		const bool want = watch_calm.load(std::memory_order_relaxed);
		if (want == was) return;
		was = want;
		if (!want) { interactive(); return; }
#ifdef __APPLE__
		pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
#else
		SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_NORMAL);
#endif
	};
	// Pictures on the GPU (by tag, in the order made): made, and drawn (copied out by the GPU's thread); each handed
	// to the display in order once both (publish, under mtx)
	std::map<uint64_t, Img> drawing;
	std::set<uint64_t> drawn;
	uint64_t next_tag = 0, next_pub = 0;
	int pub_k = 1;   // (the pictures a field, for how far behind the display may be)
	auto publish = [&] {
		for (;;)
		{
			auto it = drawing.find(next_pub);
			if (it == drawing.end() || !drawn.count(next_pub)) break;
			images.push_back(std::move(it->second));
			drawing.erase(it);
			drawn.erase(next_pub);
			next_pub++;
			// far behind the display: catch up (a picture each refresh: a field's more, as the display keeps; pub_k the
			// pictures a field as the display counts them, not this field's 1 or 2 at 60 Hz)
			while ((int)images.size() > (ahead + 2) * pub_k + (a_pic_rate > 0 ? pub_k : 0))
			{
				spare_images.push_back(std::move(images.front()));
				images.pop_front();
				dropped++;
			}
			cv.notify_all();
		}
	};
	Img *drawing_img = nullptr;   // (the drawing thread's: the picture being drawn, for target_for)
	renderer.gpu_device = shared_gpu;
	if (shared_gpu)
		renderer.target_for = [&](int w, int h) -> void * {
			Img &im = *drawing_img;
			if (!im.surf || im.surf->w != w || im.surf->h != h) im.surf = make_surf(w, h);
			return im.surf ? im.surf->t : nullptr;
		};
	renderer.async = true; renderer.defer = true;   // (a render to a texture: waited for only when the next picture is drawn)
	renderer.done = [&](uint64_t t) {   // (the GPU's thread)
		std::lock_guard<std::mutex> g(mtx);
		drawn.insert(t);
		publish();
	};
	uint32_t drawn_gen = 0;   // (the drawing thread's)
	// (set as each thread ends: quitting waits for them a while, not forever: a Windows report hung at "quitting")
	std::atomic<bool> drawer_done{false}, core_done{false};
	struct Done { std::atomic<bool> &d; ~Done() { d = true; } };
	std::thread drawer([&] {
		// (its lighting helpers ended by the thread itself as it leaves, not by a thread_local's destructor: elan_geom.cpp,
		// the freeze after Customize on Windows, 14 Dec. Declared first: gone last, after the thread's said it's done)
		struct HelpersEnd { ~HelpersEnd() { naomi2::Renderer::thread_end(); } } helpers_end;
		Done said{drawer_done};
		static const bool slow_log = getenv("VF4PLAY_TEST_LOG") != nullptr;
		interactive();
		renderer.gpu = a_metal;
		renderer.prepare();   // (while the boot runs unseen: not with the first picture)
		bool calm = false;
		std::unique_lock<std::mutex> lk(mtx);
		for (;;)
		{
			cv.wait(lk, [&] { return !jobs.empty() || quit; });
			calm_to(calm);
			if (quit)
			{
				lk.unlock();
				fprintf(stderr, "quitting: the drawing thread waits for the GPU's last work\n");
				if (!naomi2::rend::gpu_lost()) renderer.drain();   // (nothing left for the GPU's thread to hand over; a lost device: nothing to wait for, and the wait may never end)
				fprintf(stderr, "quitting: the GPU's last work done\n");
#ifdef _WIN32
				// (Windows: the thread left standing, done said, never ended: testers' games died silently between the
				// GPU's last work and this thread's end (its teardown, the graphics driver's for a thread that used it);
				// the process's own end takes it with it)
				drawer_done = true;
				for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
#endif
				return;
			}
			std::unique_ptr<Job> job = std::move(jobs.front());
			jobs.pop_front();
			lock_drawing = true;
			struct Done { bool &d; std::condition_variable &c; ~Done() { d = false; c.notify_all(); } } done{lock_drawing, cv};   // (under mtx at each pass's end)
			if (job->redraw && !last_job)   // (nothing shown yet to fly around)
			{
				spare_jobs.push_back(std::move(job));
				cv.notify_all();
				continue;
			}
			lk.unlock();
			// (a redraw: the frame kept, from its camera; anything else from the game's)
			Job &src = job->redraw ? *last_job : *job;
			if (src.gen != drawn_gen && !job->redraw)   // (a reset: nothing of the game before carried into the new one's pictures)
			{
				renderer.drain();
				renderer.forget();
				drawn_gen = src.gen;
			}
			renderer.free_view.on = job->fv_on;
			renderer.again = job->redraw;
			if (renderer.free_view.on) memcpy(renderer.free_view.m, job->fv, sizeof job->fv);
			auto a = clk::now();
			renderer.shape = a_shape;
			renderer.gpu = a_metal;
			renderer.gpu_lighting = a_gpu_lighting;
			drawn_at(a_scale, a_aa, gov_level, renderer.scale, renderer.aa);   // (the governor's cuts)
			renderer.widescreen_patched = src.ws_patched;   // (its 3D widened by the frame's aspect: shown at the window's own shape, a match's narrower one its middle)
			renderer.patched_aspect = src.ws_aspect;   // (paused, the window resized under Fit: the frame's own, not the window's now)
			renderer.hide_2d = !a_hud;
			renderer.gourd_below_plate = gourd_fix;
			static const bool keep_motion_always = getenv("VF4PLAY_TEST_KEEP_MOTION") != nullptr;   // (test: as before)
			// (in-betweens being drawn: more than one picture a field, or the pictures on the display's grid (a_pic_rate), where
			// a 75 or 90 Hz screen has a_pictures 1 and still draws in-betweens: the code review's, 19 Dec)
			renderer.keep_motion = a_pic_rate.load() > 0 || a_pictures.load() > 1 || keep_motion_always;   // (in-betweens being drawn: smooth motion on, the screen fast enough)
			if (job->warm)
			{   // (the boot's frame: as many pictures as the display may hold, each drawn and waited for here, then
				// kept for the pictures to come; nothing of the frame is kept, nor shown)
				std::vector<Img> made((ahead + 2) * 2 + 2);
				renderer.async = renderer.defer = false;
				renderer.blend = 1;
				renderer.recolours = job->recolours;
				for (Img &img : made)
				{
					drawing_img = &img;
					renderer.vram_page_gen = job->page_gen.size() == 4096 ? job->page_gen.data() : nullptr, renderer.vram_epoch = job->vram_epoch, renderer.vram_source = job->vram_source;
					renderer.render(job->frame, job->vram.data(), nullptr);
					drawing_img = nullptr;
				}
				renderer.async = renderer.defer = true;
				renderer.forget();
				if (slow_log) fprintf(stderr, "(test) the boot's frame drawn unseen: %zu pictures in %.1f ms\n", made.size(), std::chrono::duration<double, std::milli>(clk::now() - a).count());
				lk.lock();
				for (Img &img : made) spare_images.push_back(std::move(img));
				spare_jobs.push_back(std::move(job));
				cv.notify_all();
				continue;
			}
			// Smooth motion, as VF1-VF3's: a picture for each refresh (a_pic_rate a second: the display's), each at that
			// refresh's time, so the pictures whose times fall in this field are drawn, each between the frame before
			// and this one by its time (0.5 and 1 at 120 Hz, mostly; a third now and then, as 59.76 fields a second
			// make 120 pictures a second); a field none of them falls on, or whose last is an in-between, taken as
			// drawn whole (Renderer::advance) for the next one's. Without the display's grid (the governor's cut, a
			// lockstep recording, smooth motion off): k pictures, evenly between the frame before and this one, the
			// frame itself last. A render to a texture once, with nothing to show.
			const bool rtt = (src.frame.pvr[0x60 / 4] & 0x1000000) != 0;
			float blends[16];
			int k = 0;
			{
				// (pic_t: the next picture's time past the frame before, in fields; < 0: from the start. A field the game
				// made no frame in, a few in 600 in attract mode: its pictures drawn with the next frame's, between the
				// frame before and that one, the time they span its fields; else they were never drawn, a picture shown
				// twice for each, then one too many later dropped)
				static double pic_t = -1;
				static int64_t last_field = 0;
				const double pr = a_pic_rate.load();
				if (!rtt && !smooth_busy && !job->redraw && !job->jump && pr > 0)
				{
					const double s = field_rate.load() / pr;
					const int64_t span = job->field - last_field;
					if (pic_t < 0 || span < 1 || span > 4) pic_t = s;   // (the start, a reset, a pause, Tab: from here)
					const double w = span >= 1 && span <= 4 ? double(span) : 1;
					while (pic_t <= w + 0.0005 && k < 16)
					{
						blends[k++] = pic_t >= w - 0.0005 ? 1.f : float(pic_t / w);
						pic_t += s;
					}
					pic_t = std::max(0.0, pic_t - w);
				}
				else if (!rtt && !job->redraw)
					pic_t = -1;
				if (!rtt && !job->redraw) last_field = job->field;
				if (k == 0 && (rtt || job->redraw || job->jump || smooth_busy || pr <= 0))
				{
					// (a rollback's jump: the picture alone, nothing blended from the one before, whose lists may be
					// another moment's: VF1 Jacky's intro stretched across the screen online)
					k = rtt || smooth_busy || job->redraw || job->jump ? 1 : std::clamp(a_pictures.load(), 1, 4);
					for (int i = 1; i <= k; i++) blends[i - 1] = i == k ? 1.f : float(i) / float(k);
				}
			}
			// On the GPU a picture isn't waited for at all: it's copied out by the GPU's own thread once it's drawn and
			// handed over there, in order (publish), while this thread goes on to the next
			pub_k = std::max({1, k, a_pic_rate > 0 ? a_pictures.load() : 1});
			double built_ms = 0, rastered_ms = 0, lit_ms = 0;   // (tests: the slow drawing's parts)
			uint64_t decoded = 0;
			for (int i = 1; i <= k; i++)
			{
				Img img;
				lk.lock();
				if (!spare_images.empty()) { img = std::move(spare_images.back()); spare_images.pop_back(); }
				lk.unlock();
				img.gen = src.gen;
				renderer.blend = blends[i - 1];
				renderer.tag = next_tag;
				renderer.recolours = src.recolours;
				drawing_img = &img;
				renderer.vram_page_gen = src.page_gen.size() == 4096 ? src.page_gen.data() : nullptr, renderer.vram_epoch = src.vram_epoch, renderer.vram_source = src.vram_source;
				renderer.render(src.frame, src.vram.data(), nullptr);
				drawing_img = nullptr;
				built_ms += renderer.stats.build_ms;
				lit_ms += renderer.stats.light_ms;
				rastered_ms += renderer.stats.raster_ms;
				decoded += renderer.stats.textures_decoded;
			gpu_unavailable = renderer.gpu_unavailable;
				if (renderer.last_rtt)
				{
					lk.lock();
					spare_images.push_back(std::move(img));
					lk.unlock();
					break;
				}
				img.w = renderer.width;
				img.h = renderer.height;
				img.gpu = renderer.last_target;
				img.blur_sides = src.blur_sides || (src.ws_patched && renderer.smear_sides && !src.on_select);   // (its own stage select, or a detailed picture carried: smear_sides)
				if (!img.gpu)
				{
					img.px.swap(renderer.image);   // (the picture handed over, not copied; the renderer draws next into the spare)
					renderer.image.resize(img.px.size());
				}
				lk.lock();
				drawing[next_tag] = std::move(img);
				if (!renderer.last_async) drawn.insert(next_tag);   // (the CPU's: ready now)
				next_tag++;
				publish();
				lk.unlock();
			}
			if (!rtt && (k == 0 || blends[k - 1] < 1)) renderer.advance(src.frame, nullptr);   // (its in-betweens drawn)
			if (latency_log && !rtt && lat_field >= 0 && job->field >= lat_field)
			{
				const double ms = double(SDL_GetTicksNS() - lat_t0) / 1e6;
				fprintf(stderr, "latency: a press to its field's picture drawn %.1f ms (%.2f fields), field %lld\n", ms, ms * field_rate.load() / 1000, (long long)job->field);
				lat_field = -1;
			}
			// (tests: VF4PLAY_TEST_SLOW_DRAW=MS,FROM,TO[,ORDER]: so much longer drawing each of these fields, a slow computer's,
			// and ORDER ms more for the see-through pieces' ordering while it's done, two thirds of it on fewer pixels)
			double slow_order = 0;
			if (static const char *sd = getenv("VF4PLAY_TEST_SLOW_DRAW"); sd)
			{
				int ms = 0, from = 0, to = 0;
				double order = 0;
				if (sscanf(sd, "%d,%d,%d,%lf", &ms, &from, &to, &order) >= 3 && job->field >= from && job->field < to)
				{
					if (naomi2::rend::trans_order_on) slow_order = order * (naomi2::rend::trans_order_light ? 0.67e-3 : 1e-3);
					std::this_thread::sleep_for(std::chrono::duration<double>(ms * 1e-3 + slow_order));
				}
			}
			double d = std::chrono::duration<double>(clk::now() - a).count();
			// (tests: every field's drawing, to see its spikes: field, ms, pictures, built, rastered, the GPU's last, textures decoded)
			if (static const bool draw_log = getenv("VF4PLAY_TEST_DRAWLOG") != nullptr; draw_log)
				fprintf(stderr, "(draw) %lld %.2f %d %.2f %.2f %.2f %llu\n", (long long)job->field, d * 1000, k, built_ms, rastered_ms, renderer.stats.gpu_ms, (unsigned long long)decoded);
			if (d > 2 / field_rate.load() && !booting && hitch_said[1]++ < 100)
				log_say("hitch: field %lld's drawing took %.0f ms (%d picture(s) at %dx: built %.0f, rastered %.0f, %llu texture(s) decoded)\n", (long long)job->field, d * 1000, k, renderer.scale, built_ms, rastered_ms, (unsigned long long)decoded);
			if (slow_log && d > 0.9 / field_rate.load())   // (tests: which moment's drawing went over its field, to find it again)
				fprintf(stderr, "(test) slow drawing at %llu ms, field %lld: %.1f ms for %d picture(s) at %dx (built %.1f, rastered %.1f, %llu texture(s) decoded)\n", (unsigned long long)SDL_GetTicks(), (long long)job->field, d * 1000, k, renderer.scale, built_ms, rastered_ms, (unsigned long long)decoded);
			// The see-through pieces' ordering (long hair's, a fence's bars', order_translucent) cut while the drawing can't keep
			// up, whatever Lower detail when busy says: it costs 2 ms and more a picture on a slow PC, and rc6's, dearer still,
			// had two testers' dropping pictures. Over 90% of a field's time in most of the last second's fields: first a
			// quarter of its looking (two thirds of its time), then, still so a second on, out; each only if it's a twentieth
			// of a field's time or more (else it's something else's doing, and cut it saves nothing). Out, the dojo's fence
			// flickers (issue 35) and a railing shows through Lei-Fei's mist (issue 38: out at once for 0.8 ms of 17.6, and
			// never back in the fight); with the quarter both are right but for a few pixels. So it's back, a step at a time, as
			// soon as there's room: after 5 seconds with the drawing and what the step cost under 75%, twice as long each time
			// it has to go again within a minute of coming back (to 8 minutes), so a PC without the room isn't asked over and
			// over. (1.0.1 and before: after a minute at the soonest, for one busy second)
			// The quarter goes out only if it's dear, a tenth of the drawing's own time or more (a computer that's further behind
			// takes longer over all of it alike: out for less, it'd be as far behind, and wrong as well). By a twentieth of a field, a PC drawing 14.8 ms a field with
			// it or without, nothing late, lost it for the whole fight over 0.9 ms, and had the railing again (issue 38, 27 Dec);
			// then also where the drawing fits only without it, and the same PC lost it whenever the whole stage was in view,
			// 17.0 ms over 0.9 (28 Dec). Kept there, a picture in some dozens is passed over: nobody sees that, the railing they do
			const double ordered = naomi2::rend::trans_order_ns.exchange(0, std::memory_order_relaxed) * 1e-9 + slow_order;
			if (!rtt && !booting)
			{
				static double late = 0, mean = 0, cost = 0, cost_at[2] = {};   // (cost_at: what each step cost as it was cut: full, a quarter)
				static int step = 0, seen = 0, wait_s = 5;                      // (0 full, 1 a quarter of the looking, 2 out; the fields since the last change)
				static clk::time_point calm = clk::time_point{}, back = clk::time_point{};
				const double field_s = 1 / field_rate.load();
				const auto now = clk::now();
				late = late * 0.98 + (d > 0.9 * field_s ? 0.02 : 0);
				mean = mean * 0.98 + d * 0.02;
				seen++;
				if (step < 2) cost = seen == 1 ? ordered : cost * 0.98 + ordered * 0.02;
				// (what the step before would add to the drawing as it is)
				const double more = step ? std::max(cost_at[step - 1] - (step == 1 ? cost : 0), 0.0) : 0;
				auto change = [&](int to) {
					step = to, seen = 0, late = 0, calm = {};
					naomi2::rend::trans_order_light = step == 1;
					naomi2::rend::trans_order_on = step < 2;
				};
				const bool dear = cost > 0.1 * std::max(mean, field_s);
				const bool cut = step ? dear : cost > 0.05 * field_s;
				if (step < 2 && late > 0.5 && cut && seen > 60)
				{
					cost_at[step] = cost;
					wait_s = back != clk::time_point{} && now - back < std::chrono::seconds(60) ? std::min(wait_s * 2, 480) : 5;
					fprintf(stderr, "vf4play: drawing busy (%.1f ms a field, %.1f of it the ordering): see-through pieces' ordering (hair, fences) %s for now\n", mean * 1000, cost * 1000, step ? "left out" : "on fewer pixels");
					change(step + 1);
				}
				else if (!step || mean + more > 0.75 * field_s) calm = {};
				else if (calm == clk::time_point{}) calm = now;
				else if (now - calm > std::chrono::seconds(wait_s))
				{
					fprintf(stderr, "vf4play: drawing calm (%.1f ms a field) for %d s: see-through pieces' ordering %s\n", mean * 1000, wait_s, step == 2 ? "back, on fewer pixels" : "whole again");
					change(step - 1);
					back = now;
				}
			}
			// The governor, as VF1-VF3 Recomp's: a field's drawing (its render to a texture, its in-betweens and its
			// frame) over 90% of a field's time in most of the last frames (one slow frame, a scene's textures decoded,
			// doesn't count) cuts one step: the in-betweens first, then the drawing resolution a step at a time (to
			// 1x). A cut is lifted only when the drawing would fit with it lifted (the in-betweens: half the frame's
			// time each; a step of resolution: by the pixels) in 80% of a field, after 10 calm seconds, and
			// longer for a cut made again soon after one was lifted (20, 40, then 60 s), so it doesn't come and go
			{
				static double field_d = 0, over = 0, avg = 0;
				static int again = 0;   // (cuts made again within a minute of a lift)
				static clk::time_point last_change = clk::now(), last_lift = clk::time_point{}, calm_since = clk::time_point{};
				field_d += d;
				if (!a_lower_busy && gov_level)   // (the option turned off: its cuts lifted at once)
				{
					gov_level = 0;
					smooth_busy = false;
				}
				if (!rtt && a_lower_busy)
				{
					const double field_s = 1 / field_rate.load();
					over = over * 0.9 + (field_d > 0.9 * field_s ? 1 : 0);
					avg = avg * 0.95 + field_d * 0.05;
					const auto now = clk::now();
					const int lv = gov_level, most = 1 + (a_aa > 1 ? 1 : 0) + std::max(0, a_scale.load() - 1);
					const bool can_cut = lv < most && (lv > 0 || k > 1 || most > 1);   // (smooth motion off already: the next step at once)
					if (over > 6 && can_cut && now - last_change > std::chrono::seconds(2))
					{
						if (now - last_lift < std::chrono::seconds(60)) again = std::min(again + 1, 3);
						gov_level = lv + (lv == 0 && k <= 1 ? 2 : 1);
						last_change = now;
						calm_since = {};
						over = 0;
						avg = field_d;
						fprintf(stderr, "vf4play: drawing busy (%.1f ms a field): %s\n", field_d * 1000,
						        gov_level == 1 ? "smooth motion's in-betweens off" : gov_level == 2 && a_aa > 1 ? "the antialiasing off" : "the drawing resolution a step lower");
					}
					else if (lv > 0)
					{
						int sc, kk, sc_up, kk_up;   // (the scale and antialiasing drawn now, and with this cut lifted)
						drawn_at(a_scale, a_aa, lv, sc, kk);
						drawn_at(a_scale, a_aa, lv - 1, sc_up, kk_up);
						// (an in-between is made from its frame, about 0.45 of the frame's drawing: half, to be safe)
					const double want = lv == 1 ? avg * (1 + 0.5 * (std::max(1, a_pictures.load()) - 1))
					                            : avg * double(sc_up * kk_up * sc_up * kk_up) / double(sc * kk * sc * kk);
						const auto wait = std::chrono::seconds(again >= 3 ? 60 : 10 << again);
						if (over > 0.5 || want > 0.8 * field_s)
							calm_since = {};
						else if (calm_since == clk::time_point{})
							calm_since = now;
						else if (now - calm_since > wait && now - last_change > wait)
						{
							gov_level = lv - 1;
							last_change = last_lift = now;
							calm_since = {};
							fprintf(stderr, "vf4play: drawing calm (%.1f ms a field, %.1f with the cut lifted): %s\n", avg * 1000, want * 1000,
							        lv == 1 ? "smooth motion's in-betweens back" : lv == 2 && a_aa > 1 ? "the antialiasing back" : "the drawing resolution a step back up");
						}
					}
					smooth_busy = gov_level > 0;
					field_d = 0;
				}
			}
			lk.lock();
			t_draw += d;
			t_built += built_ms / 1000;
			t_raster += rastered_ms / 1000;
			t_lit += lit_ms / 1000;
			t_decoded += decoded;
			if (!job->redraw && !rtt)   // (the frame shown last kept for the free camera; the one before it spare)
				std::swap(job, last_job);
			if (job) spare_jobs.push_back(std::move(job));
			cv.notify_all();
		}
	});
	bool warm_sent = false;   // (core thread)
	// (a frame to the drawing: the player's board's, or a watched match's second board's, its own thread's: wide_view.h;
	// patched, to_shape, to_aspect: how wide the game's 3D in it is; jump: not one of motion from the frame before)
	auto take_frame = [&](const Ta::Frame &f, Board *board, bool patched, int to_shape, float to_aspect, bool jump, bool warm) {
		const auto hand0 = clk::now();
		struct Handed { std::atomic<double> &to; clk::time_point t0; ~Handed() { to.fetch_add(std::chrono::duration<double>(clk::now() - t0).count()); } } handed{hand_field, hand0};
		std::unique_lock<std::mutex> lk(mtx);
		// The drawing behind, the game doesn't wait for it, as VF1-VF3's keep the game's speed with fewer pictures: the
		// core waiting for the drawing slowed the game itself (45-58 fields a second at 6x on the harbour), and its sound
		// with it, run dry. A picture for the screen still waiting (not begun) is never drawn, this frame's taking its
		// place; a render to a texture (a later frame's textures: the harbour's reflection, each field) is always drawn,
		// in order, and the core waits only with two of them waiting. A recording (every frame) waits as before
		std::unique_ptr<Job> job;
		static const bool every_frame = getenv("VF4PLAY_RECORD") != nullptr || getenv("VF4PLAY_LOCKSTEP") != nullptr;
		if (every_frame || warm)
			cv.wait(lk, [&] { return jobs.empty() || quit; });
		else
		{
			for (size_t i = 0; i < jobs.size();)
			{
				Job &q = *jobs[i];
				if (!(q.frame.pvr[0x60 / 4] & 0x1000000) && !q.warm && !q.redraw)
				{
					spare_jobs.push_back(std::move(jobs[i]));
					jobs.erase(jobs.begin() + long(i));
					pictures_skipped++;
				}
				else
					i++;
			}
			// (an online match, 10 Dec: the game never waits for the drawing, a slower PC's drawing having slowed the
			// match for both players on a stage with a reflection. A render to a texture not begun goes when a newer one to
			// the same place is waiting (the newer has it all), the drawing's own copy of video RAM, never the game's: a
			// reflection a field late on that PC, the game in time. One to a place drawn once is never dropped)
			if (a_net.load() && jobs.size() >= 2)
				for (size_t i = 0; i + 1 < jobs.size() && jobs.size() >= 2;)
				{
					const u32 to = jobs[i]->frame.pvr[0x60 / 4] & 0xFFFFFF;
					bool newer = false;
					for (size_t k = i + 1; k < jobs.size() && !newer; k++)
						newer = (jobs[k]->frame.pvr[0x60 / 4] & 0x1000000) && (jobs[k]->frame.pvr[0x60 / 4] & 0xFFFFFF) == to;
					if (newer && !jobs[i]->warm && !jobs[i]->redraw)
					{
						spare_jobs.push_back(std::move(jobs[i]));
						jobs.erase(jobs.begin() + long(i));
						pictures_skipped++;
					}
					else
						i++;
				}
			if (a_net.load() && jobs.size() >= 2 && (f.pvr[0x60 / 4] & 0x1000000))   // (the newest is this one: the one waiting goes)
			{
				const u32 to = f.pvr[0x60 / 4] & 0xFFFFFF;
				for (size_t i = jobs.size(); i-- > 0;)
					if ((jobs[i]->frame.pvr[0x60 / 4] & 0xFFFFFF) == to && !jobs[i]->warm && !jobs[i]->redraw)
					{
						spare_jobs.push_back(std::move(jobs[i]));
						jobs.erase(jobs.begin() + long(i));
						pictures_skipped++;
						break;
					}
			}
			cv.wait(lk, [&] { return jobs.size() < 2 || quit; });
		}
		if (quit) return;
		if (!spare_jobs.empty()) { job = std::move(spare_jobs.back()); spare_jobs.pop_back(); }
		lk.unlock();
		if (!job) job = std::make_unique<Job>();
		job->frame = f;
		job->gen = a_gen;
		job->warm = warm;
		job->redraw = false;
		job->field = a_field;
		job->jump = jump;   // (after a rollback: what's shown jumped frames, not one of motion)
		job->recolours = board->recolours;   // (own hair and eye colours: recolour.h)
		job->ws_patched = patched;
		job->ws_shape = to_shape;
		job->ws_aspect = to_aspect;
		job->blur_sides = patched && to_shape != SHAPE_4_3 && vf4_stage_select_up(*board);   // (its picture blurred into the sides: vf4_stage_select_up)
		job->on_select = vf4_select_up(*board);   // (a select's sides: the game's art, kept: never blurred for smear_sides)
		// video RAM: only the pages written since this buffer was last filled (whole the first time)
		{
			VramPages &vp = board->vram_pages;
			if (job->vram.size() != board->vram.size() || job->vram_epoch == 0 || job->vram_source != vp.id)   // (or it was another board's)
				job->vram.assign(board->vram.begin(), board->vram.end());
			else
				for (u32 p = 0; p < 4096; p++)
					if (vp.gen[p] > job->vram_epoch)
					{
						// runs of written pages in one copy
						u32 q = p;
						while (q + 1 < 4096 && vp.gen[q + 1] > job->vram_epoch) q++;
						memcpy(job->vram.data() + ((size_t)p << 12), board->vram.data() + ((size_t)p << 12), (size_t)(q - p + 1) << 12);
						p = q;
					}
			job->vram_epoch = vp.epoch++;
			job->page_gen = vp.gen;   // (the marks as this copy was taken, for the textures' hashes: TexCache::set_pages)
			job->vram_source = vp.id;
			static const bool check = getenv("VF4PLAY_CHECK_VRAM") != nullptr;   // tests: the copy is exact
			if (check && memcmp(job->vram.data(), board->vram.data(), board->vram.size()) != 0)
			{
				fprintf(stderr, "vf4play: video RAM copy differs\n");
				abort();
			}
		}
		lk.lock();
		job->fv_on = fc_live_on;
		if (fc_live_on) memcpy(job->fv, fc_live_m, sizeof job->fv);
		jobs.push_back(std::move(job));
		cv.notify_all();
	};
	vf4net::WideView wide;      // (a watched match at this player's wider shape: its second board)
	bool wide_had = false;      // (core thread: the last frame was the second board's)
	board->ta.on_render = [&](const Ta::Frame &f) {
		// The boot isn't shown, nor a rollback's fields run again; one of the boot's frames is drawn unseen, to make
		// the GPU's targets and the window's pictures before the first one shown (made there, the intro's first
		// pictures were late by 20-40 ms at 6x)
		const bool warm = booting && !unseen && !warm_sent && shared_gpu && a_metal && !(f.pvr[0x60 / 4] & 0x1000000);
		if ((booting || unseen) && !warm) return;
		if (warm) warm_sent = true;
		if (wide.showing() >= 0) { wide_had = true; return; }   // (the second board's pictures are the ones shown)
		const bool jump = rolled_back.exchange(false) || wide_had;
		wide_had = false;
		take_frame(f, board.get(), ws_patched, ws_shape, ws_aspect, jump, warm);
	};

	// The core
	std::vector<int16_t> samples;
	board->aica.audio = &samples;
	// Sound > Music and Effects: the music's part added up where the version keeps it (vf4_patch.h), each mixed at its
	// own gain as the samples are handed out (aica.h); the game's state is untouched, so online's too
	board->aica.sound.music_base = vf4_music_base(*board);
	board->aica.music_gain = cfg.music * 256 / 100;
	// (a tester, 13 Dec: "4 is pretty loud" beside VF1 and VF3. Measured, 30 s of a fight as the chip makes it: Final
	// Tuned -5.4 LUFS with 1.4% of its samples cut off at 16 bits, Evolution -7.2, the first VF4 -8.9; VF1-VF3 are
	// -13.6, -15.1 and -16.9 LUFS at Volume 100. Each version lowered to about -15 LUFS in a fight, made from the mix
	// before the chip's clamp so nothing is cut off: Final Tuned 9.5 dB, Evolution 7.8, the first VF4 6.
	// VF4PLAY_OUT_GAIN=256: as the chip makes it)
	{
		const int level = vf4_out_level(ver->set);   // (out_level.h)
		board->aica.out_gain = getenv("VF4PLAY_OUT_GAIN") ? std::clamp(atoi(getenv("VF4PLAY_OUT_GAIN")), 16, 256) : level;
	}
	board->aica.effects_gain = cfg.effects * 256 / 100;
	bool field_done = false;
	// Final Tuned's, the VF4 disc's and the Evo disc's first start (no battery RAM yet): its card and network switches can only be turned off once the
	// game has made its record, and it reads them at its start; so the hidden boot goes on until then, and the machine
	// starts again (its EEPROM and battery RAM kept) for a start without the icons. Once ever, unseen.
	bool card_patched = false;
	const bool no_sram = kept::unread(game_dir + "/sram.bin") || !exists(game_dir + "/sram.bin");   // (there but unread: a first start too, as the game has it)
	bool card_restart = booting && no_sram && board->cart.gdrom &&
	                    (memcmp(&board->cart.rom[0x134], "BHX", 4) == 0 || memcmp(&board->cart.rom[0x134], "BDM", 4) == 0 ||
	                     memcmp(&board->cart.rom[0x134], "BFB", 4) == 0);
	// (the versus defaults still to set: none of the game's record at this start, so the boot sets them, above)
	bool defaults_waiting = booting && (want_rounds_3 || want_time_45) && no_sram;   // (a first start only)
	bool gives_on[2] = {};   // (each player's card in, offline on Final Tuned: the game gives its own items, not a win)
	std::vector<u8> warm_state;   // (the start's code made ahead, below)
	long long warm_at = -1;
	board->on_field = [&] {
		ws_shape = a_shape;
		ws_aspect = shape_aspect(ws_shape);
		ws_patched = vf4_shape_patch(*board, ws_shape);
		vf4_network_patch(*board);
		if (vf4_card_patch(*board)) card_patched = true;
		vf4_region_patch(*board);
		vf4_challenger_prompt_patch(*board, !a_card_text && !online.playing());   // (a Japanese menu: the game's own Japanese)
		vf4_red_face_patch(*board, a_red_face);
		vf4_first_mode_patch(*board, !online.playing());   // (online: the disc's own code, the same on both)
		vf4_detail_patch(*board, a_detail_low && !online.playing());   // (online: always Full)
		{   // (Cheats > Infinite time and energy: offline, this field runner's)
			static Vf4Training training;
			vf4_training_patch(*board, training, a_inf_time, a_inf_energy);
		}
		{   // (tests: VF4PLAY_TEST_POKE=OFF=VALUE,... 32-bit values written into main RAM each field from the 1,100th on,
			// offline, as vf4shot's VF4_POKE: tools/test/awards.sh's forced mission)
			static std::vector<std::pair<u32, u32>> pokes;
			static bool read = false;
			static uint64_t n = 0;
			if (!read)
			{
				read = true;
				if (const char *pk = getenv("VF4PLAY_TEST_POKE"); pk && (getenv("VF4PLAY_HIDDEN") || quit_after))   // (test runs only)
					for (const char *q = pk; *q;)
					{
						char *e;
						const u32 off = u32(strtoul(q, &e, 16));
						if (*e != '=') break;
						const u32 val = u32(strtoul(e + 1, &e, 16));
						if ((off & 0x1FFFFFC) + 4 <= board->ram.size()) pokes.push_back({off & 0x1FFFFFC, val});
						q = *e == ',' ? e + 1 : e;
					}
			}
			if (!pokes.empty() && ++n >= 1100)
				for (const auto &pk : pokes)
					if (memcmp(board->ram.data() + pk.first, &pk.second, 4) != 0)
					{
						memcpy(board->ram.data() + pk.first, &pk.second, 4);
						if (board->cpu.rec) board->cpu.rec->code_written(pk.first, 4);
					}
		}
		{   // (tests: VF4PLAY_TEST_PEEK=OFF:LEN,... those bytes of main RAM, hex offsets and lengths, to the log each field
			// they change, "peek FIELD OFF: hex" with the fields counted from the game's start, as vf4shot's VF4_PEEK)
			static std::vector<std::pair<u32, u32>> peeks;
			static std::vector<std::vector<u8>> peeked;
			static bool read = false;
			static uint64_t n = 0;
			if (!read)
			{
				read = true;
				if (const char *pk = getenv("VF4PLAY_TEST_PEEK"); pk && (getenv("VF4PLAY_HIDDEN") || quit_after))   // (test runs only)
					for (const char *q = pk; *q;)
					{
						char *e;
						const u32 off = u32(strtoul(q, &e, 16));
						if (*e != ':') break;
						const u32 len = u32(strtoul(e + 1, &e, 16));
						if (size_t(off) + len <= board->ram.size() && len <= 0x400) peeks.push_back({off, len});
						q = *e == ',' ? e + 1 : e;
					}
				peeked.resize(peeks.size());
			}
			n++;
			for (size_t k = 0; k < peeks.size(); k++)
			{
				const u8 *b = board->ram.data() + peeks[k].first;
				if (peeked[k].size() == peeks[k].second && memcmp(peeked[k].data(), b, peeks[k].second) == 0) continue;
				peeked[k].assign(b, b + peeks[k].second);
				fprintf(stderr, "peek %llu %06X:", (unsigned long long)n, peeks[k].first);
				for (u32 i = 0; i < peeks[k].second; i++) fprintf(stderr, "%s%02X", i % 12 ? "" : " ", b[i]);
				fprintf(stderr, "\n");
			}
		}
		{
			// Final Tuned's own card panels: the players' cards (held: the stick's state and the card as made, from field to field)
			static Vf4Card cards[2];
			{
				std::lock_guard<std::mutex> g(looks_m);
				for (int pl = 0; pl < 2; pl++)
				{
					const Vf4Card was = cards[pl];
					cards[pl] = shared_cards[pl];
					cards[pl].held = was.held, cards[pl].repeat = was.repeat;
					memcpy(cards[pl].made, was.made, sizeof was.made);
					cards[pl].made_name = was.made_name, cards[pl].out = was.out;
					cards[pl].title_faked = was.title_faked, cards[pl].title_profile = was.title_profile, cards[pl].title_epoch = was.title_epoch;   // (a shown title not earned: taken back after the fight, not kept)
					cards[pl].title_seen = was.title_seen, cards[pl].title_versus = was.title_versus, cards[pl].title_fighter = was.title_fighter;
					memcpy(cards[pl].title_rec, was.title_rec, sizeof was.title_rec);
					if (title_q_pending[pl]) cards[pl].titles[size_t(was.titles_fighter)] = was.titles_out;   // (till it's in the profile)
					cards[pl].titles_fighter = was.titles_fighter, cards[pl].titles_out = was.titles_out;
					cards[pl].money_seen = was.money_seen, cards[pl].made_profile = was.made_profile, cards[pl].made_epoch = was.made_epoch;
					cards[pl].seen_bits = was.seen_bits, cards[pl].seen_coins = was.seen_coins;
					cards[pl].seen_valid = was.seen_valid, cards[pl].coins_own = was.coins_own;
				}
			}
			vf4_cards_patch(*board, cards, a_card_text);
			// (arcade missions and a versus's treasure: offline, with a card in)
			vf4_missions_patch(*board, (cards[0].on && cards[0].items) || (cards[1].on && cards[1].items));
			const bool awards_on = vf4_card_awards_on(*board);   // (Final Tuned)
			for (int pl = 0; pl < 2; pl++) gives_on[pl] = cards[pl].on && cards[pl].items && awards_on;
			for (int pl = 0; pl < 2; pl++)   // (what the game gave: into the profile the card was made from, on the menu's thread)
				if (cards[pl].award_new)
				{
					cards[pl].award_new = false;
					const Vf4Card &c = cards[pl];
					AwardEvent e{pl, c.made_profile, c.made_epoch, c.award_fighter, c.award_items, c.award_coins, c.award_money, {}};
					for (int k = 0; k < 4; k++) e.lists[size_t(k)] = vf4_custom_items(*board, c.award_fighter, k);
					std::lock_guard<std::mutex> g(looks_m);
					award_q.push_back(std::move(e));
				}
			if (const uint32_t ph = vf4_fight_phase_at(*board); ph >= 12 && ph + 4 <= board->ram.size())   // (the select: Start + Left / Right picks a profile)
			{
				uint32_t mode;
				memcpy(&mode, board->ram.data() + ph - 12, 4);
				a_at_select = mode == 2;
			}
			else
				a_at_select = false;
			static Vf4CardText text;   // (Display > Card text: in the menu's language while there are cards)
			vf4_card_text(*board, text, a_card_text && (cards[0].on || cards[1].on), -1, a_card_lang);
			static Vf4ChallengeText chlg;   // (Challenge mode's goals and the arcade's missions, offline: in English, the game's own with a Japanese menu)
			vf4_challenge_text(*board, chlg, a_card_text && !online.playing());
			for (int pl = 0; pl < 2; pl++)   // (a versus's titles: into the player's profile, on the menu's thread)
				if (cards[pl].titles_new)
				{
					cards[pl].titles_new = false;
					std::lock_guard<std::mutex> g(looks_m);
					title_q.push_back({pl, cards[pl].titles_fighter, cards[pl].titles_out, false, cards[pl].profile});   // (the profile that fought: the card's own, not the menu's, read on this thread)
					title_q_pending[pl] = true;
				}
		}
		{
			// Game > Customise: the menu's looks (none set: the game's code as it was)
			static std::array<std::array<Vf4Look, VF4_FIGHTERS>, 2> mine{};
			bool any;
			{
				std::lock_guard<std::mutex> g(looks_m);
				mine = shared_looks;
				any = looks_set;
			}
			// (each player dressed from their own profile: a mirror match two looks)
			vf4_custom_patch(*board, any ? mine[0].data() : nullptr, false, any ? mine[1].data() : nullptr, false, true, true);
		}
		{
			// Progress: a match's end (offline only: an online match runs its own field hook)
			static unlocks::Watch watch;
			static std::vector<unlocks::Watch::Result> ended;
			// (the game's ranking match: its flags seen up in it, its own banner shown; kept through the match, so flags
			// that drop before its end still count, and let go outside one, so one left doesn't stick to a match after)
			static bool seen_ranked = false, was_in = false;
			if (watch.in() && !was_in) seen_ranked = false;   // (a match's start: nothing of before it)
			was_in = watch.in();
			if (vf4_ranking_now(*board)) seen_ranked = true;
			else if (!watch.in()) seen_ranked = false;
			Vf4Fight fight;
			if (vf4_fight_read(*board, fight) && watch.field(fight, ended))
			{
				std::lock_guard<std::mutex> g(earn_m);
				const bool game_banner = seen_ranked;
				seen_ranked = false;
				for (const unlocks::Watch::Result &r : ended)
				{
					EarnEvent e{r, {}};
					e.game_banner = game_banner && r.vs_person;
					for (int k = 0; k < 4; k++) e.lists[size_t(k)] = vf4_custom_items(*board, r.fighter, k);
					if (gives_on[r.player & 1]) e.game = vf4_card_awards(*board, r.fighter, false);   // (the treasure's still a win's: it needs two players)
					earn_q.push_back(std::move(e));
				}
			}
		}
		{
			// the card panels: the select or a fight, who's at the keys, as whom
			Vf4Screen sc;
			if (!vf4_screen_read(*board, sc)) sc = Vf4Screen{};
			std::lock_guard<std::mutex> g(screen_m);
			shared_screen = sc;
		}
		field_done = true;
		board->cpu.stop();
	};
	const std::function<void()> own_on_field = board->on_field;   // (given back after an online match)
	// a field's sound to the device. Offline, as VF1-VF3's: played as made, never faster or slower (a pitch that moved
	// up to 2% as the queue came and went was heard as distortion at 6x, the drawing behind): the queue keeps the
	// game's clock instead (the main loop's sound_trim). An online match's fields come at the session's pace: there the
	// queue's kept about three fields deep by playing it a little faster or slower, as the queue is and as the fields
	// have come of late (SoundSteer: a pace under the clock heard a little lower, not a gap at each frame held; 2%
	// either way on the queue alone before, 10 Dec, its learned pace from tools/watchpace), and dropped if a stall
	// filled it (over 12 fields), the sound starting again in step. Offline only past half a second: a burst (the
	// fields after the boot made faster than they're heard); a device that's only slow has the game wait for it at
	// 300 ms instead
	std::atomic<bool> a_sound_steer{false};   // (the main loop's: an online match or a watched one)
	std::atomic<double> a_pace{1.0};          // (the main loop's: its field clock's pace, 1 less Online::slow_down)
	SoundSteer sound_steer;
	SoundStretch sound_stretch;        // (the speed made without the pitch: play_samples)
	std::vector<int16_t> stretched;
	double steer_speed = 1;
	std::atomic<int> sound_dry{0};   // (the queue found empty as a field's sound came: a gap heard; the log's)
	// (the speed the sound's played at, a match's or a watched one's: its least, most and sum over the log's 600 fields, in
	// 1/1000ths; a pitch heard moving is a spread here, 19 Dec)
	std::atomic<int> steer_lo{1000}, steer_hi{1000}, steer_n{0}, steer_pace_lo{1000}, steer_slowed{0};   // (and the field clock's own slowing: its least pace, the fields slowed)
	std::atomic<long long> steer_sum{0};
	std::atomic<unsigned long long> a_slices{0};   // (the stretcher's slices so far)
	auto play_samples = [&] {
		if (!audio || samples.empty()) return;
		const double field_samples = samples.size() / 2.0;
		const bool steer = a_sound_steer.load(std::memory_order_relaxed);
		// (dry: under a millisecond and a half of it left. Not none at all: while the device's rate is steered, SDL keeps
		// a few frames back for its resampler, and the queue read 0.01 of a field through a gap of several fields, never
		// 0: the old way's gaps went uncounted, and "ran dry 0" was said of match starts that had them, 19 Dec)
		const bool dry = SDL_GetAudioStreamQueued(audio) < 4 * 64;
		if (dry) sound_dry++;
		// (VF4PLAY_SOUND_DRY_LOG=1, tests: each field's sound for 12 fields from a gap on, to see what led to it)
		static const bool dry_log = getenv("VF4PLAY_SOUND_DRY_LOG") != nullptr;
		static int dry_say = 0;
		static unsigned long long dry_field = 0, dry_last = 0;
		const unsigned long long dry_now = SDL_GetTicksNS();
		dry_field++;
		if (dry_log && steer)
		{
			if (dry) dry_say = 12;
			if (dry_say > 0)
				dry_say--, fprintf(stderr, "[dry] field %llu: %.1f ms since the last, queued %.2f fields, owed %.0f, speed %.3f, pace %.3f, %zu in\n",
				                   dry_field, (dry_now - dry_last) / 1e6, SDL_GetAudioStreamQueued(audio) / 4.0 / field_samples,
				                   sound_stretch.owed, steer_speed, a_pace.load(std::memory_order_relaxed), samples.size() / 2);
		}
		dry_last = dry_now;
		if (SDL_GetAudioStreamQueued(audio) / 4.0 > (steer ? 12 * field_samples : 0.5 * 44100))
		{
			SDL_ClearAudioStream(audio);
			sound_stretch.reset();
		}
		// (a match's or a watched one's: played that much faster or slower with its pitch kept, sound_stretch.h, a slice
		// left out or said twice; the speed is the one worked out a field ago, from the queue as it was then. Till
		// 19 Dec the device's rate was moved instead and the pitch with it: at a match's start, the character select,
		// most of a semitone down and back. VF4PLAY_SOUND_RATE_STEER=1 (tests): that way, as before)
		static const bool by_rate = getenv("VF4PLAY_SOUND_RATE_STEER") != nullptr;
		sound_steer.least = by_rate ? 0.96 : 0.92, sound_steer.most = by_rate ? 1.04 : 1.06;
		if (steer && !by_rate)
		{
			// (the queue found empty, a match's start or a stall's end: two fields and a half of silence first, once, so
			// the sound after it has a queue to come out of. Left to fill by playing slower, each field for the next
			// seconds found it empty again: 8 to 15 small gaps at every match's start in place of one. A field and a half
			// of it was at times gone by the next field: the device, run empty too, takes two chunks at once)
			if (dry)
			{
				static const std::vector<int16_t> quiet(size_t(5 * 738), 0);
				SDL_PutAudioStreamData(audio, quiet.data(), (int)(quiet.size() * sizeof(int16_t)));
			}
			stretched.clear();
			sound_stretch.feed(samples.data(), samples.size() / 2, steer_speed, stretched);
			if (!stretched.empty()) SDL_PutAudioStreamData(audio, stretched.data(), (int)(stretched.size() * sizeof(int16_t)));
		}
		else
		{
			sound_stretch.reset();
			SDL_PutAudioStreamData(audio, samples.data(), (int)(samples.size() * sizeof(int16_t)));
		}
		// (the queue as it will be once the stretcher's taken out, or put in, what it still owes: the steering's, so a
		// slice a field long coming out of the queue at once is nothing new to it)
		double q = SDL_GetAudioStreamQueued(audio) / 4.0 - (steer && !by_rate ? sound_stretch.owed : 0.0);
		// (a queue under a field and a half deep, after a stall or a gap: filled to two and a half at once, slices said
		// twice over the next fields, rather than at the steering's own pace, 2% at most. At a match's start the clock
		// is slowed for a second or two after the stalls its connecting makes, the device takes the queue 1,000-odd
		// frames at a time, and a queue left a field deep through that ran empty again 2 to 4 times, 19 Dec)
		if (steer && !by_rate && q < 1.5 * field_samples)
		{
			sound_stretch.owed -= 2.5 * field_samples - q;
			q = 2.5 * field_samples;
		}
		if (!steer) sound_steer.reset();
		const double r = steer ? sound_steer.ratio(q / field_samples, a_pace.load(std::memory_order_relaxed)) : 1.0;
		steer_speed = r;
		a_slices.store(sound_stretch.slices, std::memory_order_relaxed);
		SDL_SetAudioStreamFrequencyRatio(audio, steer && by_rate ? (float)r : 1.0f);
		if (steer)
		{
			const int m = int(std::lround(r * 1000)), pc = int(std::lround(a_pace.load(std::memory_order_relaxed) * 1000));
			if (!steer_n.load() || pc < steer_pace_lo.load()) steer_pace_lo = pc;
			if (pc < 998) steer_slowed++;
			if (!steer_n.load() || m < steer_lo.load()) steer_lo = m;
			if (!steer_n.load() || m > steer_hi.load()) steer_hi = m;
			steer_sum += m;
			steer_n++;
		}
	};
	int64_t fields = 0;
	double sound_samples = 0;   // (stereo samples made since the last log line)
	int64_t rate_fields = 0;
	double rate_samples = 0;
	auto t0 = clk::now();   // (the boot's start: again at a reset's first field, fields counted from 0 again)
	auto t_stat = t0;       // (the last 600 fields' start: the log's rate is theirs, not since the program started)
	// The log's line each 600 fields (under mtx), offline and in an online match alike (a match's had none: testers' room
	// logs said nothing of the drawing), with the stage of the fight on, by vf4_stages' names (some stages draw slower)
	auto stat_line = [&] {
		const auto t_now = clk::now();
		const double s = std::chrono::duration<double>(t_now - t_stat).count() / 600.0;   // (a field's time, these 600)
		t_stat = t_now;
		std::string stage;
		Vf4Fight fight;
		if (vf4_fight_read(*board, fight) && fight.phase >= 4 && fight.phase <= 15)
			if (const uint32_t at = vf4_stage_at(*board))
			{
				int32_t v = 0;
				memcpy(&v, &board->ram[at], 4);
				for (const Vf4Stage &st : vf4_stages())
					if (st.number == v) stage = std::string("; stage ") + st.id;
			}
		if (const unsigned long long lg = let_go.exchange(0)) stage = "; behind its clock, " + std::to_string(lg) + " field(s) let go" + stage;
		if (const int sn = steer_n.exchange(0))
		{
			char b[256];
			static unsigned long long slices_said = 0;
			const unsigned long long sl = a_slices.load(std::memory_order_relaxed);
			snprintf(b, sizeof b, "; sound played at %.1f%% to %.1f%% of its speed (%.1f%% on average, its pitch kept: %llu slice(s); this side's clock slowed in %d field(s), to %.1f%% at most)", steer_lo.load() / 10.0,
			         steer_hi.load() / 10.0, double(steer_sum.exchange(0)) / sn / 10.0, sl - slices_said, steer_slowed.exchange(0), steer_pace_lo.load() / 10.0);
			slices_said = sl;
			stage += b;
		}
		std::string tween_said;   // (smooth motion's in-betweens, and how many of them blended: none said while there are none)
		if (const unsigned long long tw = renderer.tweens.exchange(0), tb = renderer.tweens_blended.exchange(0); tw)
			tween_said = "; in-betweens " + std::to_string(tw) + ", blended " + std::to_string(tb);
		log_say("%s%lld fields, %.1f per second; per field: core %.1f ms (handing over %.1f), drawing %.1f ms (own thread: built %.1f (lighting %.1f), rastered %.1f, at %dx, %llu texture(s) decoded), showing "
		        "%.1f ms; frames shown %llu, repeated %llu (late %llu, sound short %llu, over %llu, steps held %llu), dropped %llu, skipped %llu, presents %llu (%d a field%s); sound %.0f samples a field, %.1f fields queued, ran dry %d%s%s\n",
		        online.playing() ? "[online] " : rec && rec->enabled() ? "[recompiled] " : "", (long long)fields, 1.0 / s, t_core / 600 * 1000, t_hand / 600 * 1000,
		        t_draw / 600 * 1000, t_built / 600 * 1000, t_lit / 600 * 1000, t_raster / 600 * 1000, a_scale.load(), (unsigned long long)t_decoded, t_show / 600 * 1000, (unsigned long long)shown, (unsigned long long)repeated,
		        (unsigned long long)late_pics.exchange(0), (unsigned long long)sound_short.exchange(0), (unsigned long long)sound_over.exchange(0), (unsigned long long)catch_capped.exchange(0),
		        (unsigned long long)dropped, (unsigned long long)pictures_skipped, (unsigned long long)presents, a_pictures.load(), smooth_busy ? ", busy" : "",
		        sound_samples / 600.0,
		        audio ? SDL_GetAudioStreamQueued(audio) / 4.0 / 735.0 : 0.0, sound_dry.exchange(0), stage.c_str(), tween_said.c_str());
		sound_samples = 0;
		pictures_skipped = 0;
		t_core = t_draw = t_show = t_built = t_raster = t_lit = t_hand = 0;
		t_decoded = 0;
		shown = repeated = dropped = presents = 0;
	};
#if defined(__APPLE__) && defined(__aarch64__)
	// (VF4_PCSAMPLE=FILE, Mac, for profiling: the game thread's program counter every 250 us, one hex address a line;
	// read against VF4_REC_SYMS's map to see which of the game's code the native code's time goes to)
	static std::atomic<mach_port_t> core_port{0};
	static std::atomic<bool> sampling{false};
	std::thread sampler;
	if (const char *ps = getenv("VF4_PCSAMPLE"))
	{
		sampling = true;
		sampler = std::thread([path = std::string(ps)] {
			FILE *f = fopen(path.c_str(), "w");
			while (f && sampling)
			{
				std::this_thread::sleep_for(std::chrono::microseconds(250));
				const mach_port_t t = core_port.load();
				if (!t || thread_suspend(t) != KERN_SUCCESS) continue;
				arm_thread_state64_t st;
				mach_msg_type_number_t n = ARM_THREAD_STATE64_COUNT;
				const kern_return_t k = thread_get_state(t, ARM_THREAD_STATE64, (thread_state_t)&st, &n);
				thread_resume(t);
				if (k == KERN_SUCCESS) fprintf(f, "%llx\n", (unsigned long long)arm_thread_state64_get_pc(st));
			}
			if (f) fclose(f);
		});
	}
#endif
	freeze_watch();
	std::thread core([&] {
#if defined(__APPLE__) && defined(__aarch64__)
		core_port = mach_thread_self();
#endif
		Done said{core_done};
		interactive();
		bool calm = false;
		for (;;)
		{
			calm_to(calm);
			{
				std::unique_lock<std::mutex> lk(mtx);
				for (;;)
				{
					if (quit) return;
					if (park)   // (an online match runs the board: stopped till it's given back)
					{
						if (!parked) { parked = true; cv.notify_all(); }
						cv.wait(lk);
						continue;
					}
					parked = false;
					if (free_run || booting || fields < ticks) break;
					cv.wait(lk);
				}
			}
			if (!script.spans.empty())
				script.apply((int)fields, *board);
			else
				for (int p = 0; p < 2; p++)
					board->maple.buttons[p] = pad_bits[p].load();
			g_presses.field(board->maple.buttons[0]);
			if (g_input_test && !booting && !free_run) g_input_times.field(g_input_read.load(), SDL_GetTicksNS(), 1000 / field_rate.load());
			vf4_dural_patch(*board, a_dural);   // (Cheats > Dural: before the field, its buttons decide the pick)
			// (test, as vf4shot: VF4_STAGE=N, the fight's stage by vf4_stages' numbers, written each field from 946 on)
			if (static const char *st = getenv("VF4_STAGE"); st && fields >= 946)
				if (const uint32_t at = vf4_stage_at(*board))
				{
					const int32_t v = atoi(st);
					memcpy(&board->ram[at], &v, 4);
				}
			auto c0 = clk::now();
			field_done = false;
			while (!field_done)
				board->cpu.run();
			// (tests: VF4PLAY_TEST_SLOW_FIELD_MS=N[:from:to], each offline field N ms longer, from field `from` to `to`:
			// a PC too slow for a stage, then fast enough again)
			if (static const char *sf = getenv("VF4PLAY_TEST_SLOW_FIELD_MS"); sf && !booting)
			{
				static double ms = 0; static long long from = 0, to = 1LL << 60; static const int got = sscanf(sf, "%lf:%lld:%lld", &ms, &from, &to);
				(void)got;
				if (fields >= from && fields < to) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
			}
			fields++;
			if (fields == 1) t0 = t_stat = clk::now();   // (a reset or the first start's restart counts again)
			a_field = fields;
			if (static const bool ls = getenv("VF4PLAY_LOCKSTEP") != nullptr; ls) { std::lock_guard<std::mutex> g(mtx); cv.notify_all(); }   // (the recording's wait: this field's run)
			if (a_nv_want.exchange(false))
			{
				memcpy(nv_ee, board->maple.eeprom, sizeof nv_ee);
				memcpy(nv_sr, board->sram, sizeof nv_sr);
				a_nv_ready = true;
			}
			double dc = std::chrono::duration<double>(clk::now() - c0).count();
			// (a first start's defaults, once the game's made its record: with the card's restart, or one of their own)
			bool defaults_now = false;
			if (defaults_waiting && booting && (card_patched || !card_restart) && late_defaults())
				defaults_waiting = false, defaults_now = true, a_defaults_late = true;
			if ((card_restart && (card_patched || fields >= 3000)) || defaults_now)
			{
				card_restart = false;
				if (card_patched || defaults_now)
				{
					u8 ee[128], sr[sizeof board->sram];
					memcpy(ee, board->maple.eeprom, sizeof ee);
					memcpy(sr, board->sram, sizeof sr);
					board->reset();
					memcpy(board->maple.eeprom, ee, sizeof ee);
					memcpy(board->sram, sr, sizeof sr);
					if (rec)
					{
						u32 entry = rec->game_entry;
						rec = std::make_unique<sh4rec::Rec>(*map);
						rec->game_entry = entry;
						board->cpu.rec = rec.get();
					}
					fprintf(stderr, "vf4play: first start: %s, starting again (%lld fields)\n",
					        card_patched ? "card and network off" : "the versus settings set", (long long)fields);
					fields = 0;
					warm_at = -1, warm_state = {};   // (a state kept before this reset isn't this boot's: never put back)
					continue;
				}
			}
			// (a first start's versus defaults waited for: the boot kept unseen till the game's made its record, 3000 at most)
			// The start's stutter hidden (12 Dec: two testers' first seconds, the recompiler making the game's code as it first
			// runs, 1.5 s at a time on their PCs, just after the picture came): as the unseen boot would end, the machine's
			// state is kept, the game run on unseen for WARM fields (its code made), and the state put back; the picture
			// then starts where it always did, with the code there already. VF4PLAY_NO_WARM=1: without.
			static const bool warm_on = !getenv("VF4PLAY_NO_WARM");
			constexpr long long WARM = 170;
			if (booting && warm_at >= 0 && fields >= warm_at + WARM)
			{
				const bool back = board->load_state(warm_state.data(), warm_state.size());
				// (the builds made in those fields are kept; the state put back is of a program from before them, so the
				// recompiler looks for its kept builds often for the next 300 fields, not every field or ten: Windows
				// testers' logs still had fields of 50-140 ms at 526-527 and 661-663, the interpreter's, after this)
				if (back && rec) rec->hurry(board->cpu, 30);
				fprintf(stderr, "vf4play: the game's code made ahead: %lld fields run unseen and taken back%s\n", (long long)(fields - warm_at), back ? "" : " (the state didn't go back: played on from here)");
				if (back) fields = warm_at;
				warm_state = {};
				warm_at = -2;   // (done: the boot ends below)
			}
			// (the unseen boot at its cap with the game's program still not in RAM: started again, as clean as the first
			// start's restart, twice at most; after that shown as it is. 18 Dec: once, the first VF4's disc on a brand new
			// folder, under heavy load here, the arcade's system menu came up and stayed; not seen again in six tries)
			static int boot_retries = 0;
			if (booting && !card_restart && fields >= 1800 && !game_loaded() && boot_retries < 2 && !(defaults_waiting && fields < 3000))
			{
				boot_retries++;
				test_boot_stall = false;
				u8 ee[128], sr[sizeof board->sram];
				memcpy(ee, board->maple.eeprom, sizeof ee);
				memcpy(sr, board->sram, sizeof sr);
				board->reset();
				memcpy(board->maple.eeprom, ee, sizeof ee);
				memcpy(board->sram, sr, sizeof sr);
				if (rec)
				{
					u32 entry = rec->game_entry;
					rec = std::make_unique<sh4rec::Rec>(*map);
					rec->game_entry = entry;
					board->cpu.rec = rec.get();
				}
				fprintf(stderr, "vf4play: the game not in RAM after %lld fields of its boot: started again (%d of 2)\n", (long long)fields, boot_retries);
				fields = 0;
				warm_at = -1, warm_state = {};
				continue;
			}
			// (Arcade > Country's Japan: the game's own 10 s "only in Japan" warning kept unseen too, as VF3's notices are: the
			// SEGA logo by field 1350 on Final Tuned, 1400 on the first VF4's cart; USA and Export have none)
			const bool notice_over = region_on != RomSet::JAPAN || fields >= 1500;
			const bool boot_over = booting && !card_restart && !(defaults_waiting && fields < 3000) && (game_loaded() || fields >= 1800) && notice_over;
			if (boot_over && warm_on && warm_at == -1 && rec && game_loaded())
			{
				board->save_state(warm_state);
				warm_at = fields;
				fprintf(stderr, "vf4play: the boot's state kept at field %lld, the game's code made ahead from here\n", (long long)fields);
			}
			if (boot_over && (warm_at == -2 || !warm_on || !rec || (warm_at == -1 && !game_loaded())))
			{
				warm_at = -1;   // (a reset's boot: again)
				boot_retries = 0;   // (a later boot (a reset, Country) may retry again)
				defaults_waiting = false;   // (none made in this boot: never in a later one (a reset's), over a choice made since)
				std::lock_guard<std::mutex> lk(mtx);
				booting = false;
				ticks = fields + ahead;   // (the display's count of fields starts here)
				fprintf(stderr, "vf4play: the boot ran unseen in %.1f s (%lld fields)\n",
				        std::chrono::duration<double>(clk::now() - t0).count(), (long long)fields);
			}
			{   // (tests: VF4PLAY_TEST_RAM_AT=N,M,...: the game's memory at those fields, as a number, in the log)
				static const char *at = getenv("VF4PLAY_TEST_RAM_AT");
				if (at && !booting)
					for (const char *p = at; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : nullptr)
						if (atoll(p) == (long long)fields)
						{
							uint64_t h = 1469598103934665603ull;
							for (const uint8_t b : board->ram) h = (h ^ b) * 1099511628211ull;
							fprintf(stderr, "(test) field %lld: the game's memory %016llx\n", (long long)fields, (unsigned long long)h);
						}
			}
			if (booting || a_ff) samples.clear();
			{
				static int gone = 0, in_test_fields = 0, since_load = 1000;
				static u64 prog_was = 0;
				static bool disp_was = true;
				const bool loaded = game_loaded();
				if (!booting && loaded) a_game_ran = true;
				gone = !booting && a_game_ran && !loaded ? gone + 1 : 0;
				if (!a_in_test && gone >= 30) { a_in_test = true; in_test_fields = 0; fprintf(stderr, "the arcade's test menu (field %lld)\n", (long long)fields); }
				if (a_in_test && loaded) { a_in_test = false; fprintf(stderr, "the arcade's test menu left: the game again (field %lld)\n", (long long)fields); }
				if (a_in_test)
				{
					in_test_fields++;
					// (the program at 0x0C020000: a test program loaded there changes it, a reboot doesn't)
					u64 h = 0xCBF29CE484222325ull;
					for (u32 i = 0; i < 4096; i += 8) { u64 w; memcpy(&w, &board->ram[0x020000 + i], 8); h = (h ^ w) * 0x100000001B3ull; }
					since_load = h != prog_was ? 0 : since_load + 1;
					prog_was = h;
					const bool disp = (board->holly.pvr[0x44 / 4] & 1) != 0;
					if (disp_was && !disp && in_test_fields > 60 && since_load > 30 && !a_test_left)
					{
						a_test_left = true;
						fprintf(stderr, "the arcade's test menu left by EXIT: the board reboots (field %lld)\n", (long long)fields);
					}
					disp_was = disp;
				}
				else
					disp_was = true, since_load = 1000;
			}

			sound_samples += samples.size() / 2;
			if (!booting && !samples.empty())   // (the field rate: 44,100 over the samples a field, over the last 600 fields)
			{
				rate_samples += samples.size() / 2;
				if (++rate_fields == 600)
				{
					const double spf = rate_samples / rate_fields;
					if (spf > 700 && spf < 780) field_rate = 44100.0 / spf;
					rate_fields = 0;
					rate_samples = 0;
				}
			}
			play_samples();
			samples.clear();

			// (tests, with the drawing's: a field whose core took over half a field's time)
			if (static const bool core_log = getenv("VF4PLAY_TEST_DRAWLOG") != nullptr; core_log && dc > 0.008)
				fprintf(stderr, "(core) %llu %.1f\n", (unsigned long long)fields, dc * 1000);
			if (dc > 0.05 && !booting && !a_ff && hitch_said[0]++ < 100)
				log_say("hitch: field %llu's game step took %.0f ms\n", (unsigned long long)fields, dc * 1000);
			std::lock_guard<std::mutex> lk(mtx);
			t_core += dc;
			t_hand += hand_field.exchange(0.0);
			if (quit_after && fields >= quit_after)
			{
				quit = true;
				cv.notify_all();
			}
			if (fields % 600 == 0) stat_line();
		}
	});

	// ---- pads ----
	SDL_Gamepad *pads[2] = {};
	bool pads_swapped = false;
	load_pad_mappings(data, cfg.pad_mappings);
	give_unknown_sticks();
	// Who holds which pad: VF1-VF3's (pad_seats.h). A pad added or taken away leaves the others open where they are:
	// closing one and opening it again (a Switch Pro Controller on a Mac) can make it leave and come back, and those
	// events opened them all again, a loop that held the game near a picture a second. One that comes back is its
	// player's again, by Bluetooth or USB (till 23 Dec a pad moved from one to the other left its player as player 2)
	pad_seats seats;
	bool pads_looked = false;
	auto seat_pressed = [&](const SDL_Event &e) {   // (a pad being played on is never taken for the other player; a stick past what moves a fighter, read_player's)
		if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) seats.pressed(e.gbutton.which, SDL_GetTicks());
		else if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs(int(e.gaxis.value)) > 12000) seats.pressed(e.gaxis.which, SDL_GetTicks());
	};
	// keep: a pad came or went, only those opened and closed; else (the start, a choice in the menu) all dealt out afresh
	auto open_pads = [&](bool keep = false) {
		if (!keep)
		{
			for (auto &g : pads) if (g) { SDL_CloseGamepad(g); g = nullptr; }
			seats.forget();
		}
		const uint64_t t0 = SDL_GetTicksNS();
		int n = 0;
		SDL_JoystickID *ids = SDL_GetGamepads(&n);
		std::vector<pad_seats::seen> there;
		for (int i = 0; i < n; i++) { const std::string g = joystick_guid(ids[i]); there.push_back({ids[i], g, g_stick_guids.count(g) != 0}); }
		SDL_free(ids);
		const uint32_t was[2] = {seats.held[0], seats.held[1]};
		const std::string choice[2] = {cfg.ctl[0].pad_choice, cfg.ctl[1].pad_choice};
		seats.deal(there, choice, SDL_GetTicks());
		if (!keep && pads_swapped && seats.held[0] && seats.held[1]) seats.swap();
		SDL_Gamepad *const old[2] = {pads[0], pads[1]};
		for (int p = 0; p < 2; p++)   // (one still held stays open, whoever's it is now: its buttons aren't let go)
		{
			pads[p] = nullptr;
			for (int q = 0; q < 2; q++) if (old[q] && seats.held[p] && was[q] == seats.held[p]) pads[p] = old[q];
			if (!pads[p] && seats.held[p] && !(pads[p] = SDL_OpenGamepad(seats.held[p])))
			{
				fprintf(stderr, "player %d's pad: couldn't be opened: %s\n", p + 1, SDL_GetError());
				seats.held[p] = 0;   // (tried again as the next one comes or goes)
			}
		}
		for (int q = 0; q < 2; q++) if (old[q] && old[q] != pads[0] && old[q] != pads[1]) SDL_CloseGamepad(old[q]);
		for (int p = 0; p < 2; p++)
			if (pads[p] && pads[p] != old[p]) fprintf(stderr, "player %d: %s\n", p + 1, SDL_GetGamepadName(pads[p]));
			else if (!pads[p] && old[p]) fprintf(stderr, "player %d: no pad now\n", p + 1);
		if (const double ms = double(SDL_GetTicksNS() - t0) / 1e6; pads_looked && ms > 15) fprintf(stderr, "pads: %.0f ms to open what came\n", ms);
		pads_looked = true;
	};
	open_pads();

	// ---- the menu ----
	auto menu_owner = std::make_unique<game_menu>();   // (let go before the renderer it draws with)
	game_menu &menu = *menu_owner;
	if (!menu.init(win, ren, find_assets()))
		fprintf(stderr, "no menu: its files (assets/ui) weren't found\n");
	menu.set_footer(std::string("Virtua Fighter 4 Recomp · ") + ver->name);
	bool running = true;
	bool restart = false;          // (Game > Version: started again as it quits)
	// Reset (the menu, F3, the play style and cabinet, Arcade's settings as the menu closes), as VF1-VF3 Recomp's: the
	// board started again in the window, not the program (reset_now, below); the program started again only for
	// Game > Version, another program
	std::function<void()> reset_now;
	bool blank = false;   // (a reset: the screen black till the game's first picture, not the last one held)
	// Online: a match on (its fields through the session, on this thread); this player's EEPROM and battery RAM kept
	// aside while the board has the host's; the match's picture shape (the host's: -1 none, this player's own)
	bool match_on = false, nvram_away = false;
	bool p_paused = false;   // (P, as VF1-VF3 Recomp's: the game stopped between fields, not online; the menu opening ends it)
	// The free camera (free_cam.h): F4, as VF1-VF3's, the game running or paused; a match of the player's own ends it. fc_dirty: a picture from
	// it (or, as it ends, the game's own again) still to be drawn
	freecam::Cam fc;
	bool fc_dirty = false;
	float fc_mouse[2] = {}, fc_wheel = 0;
	static bool fc_keys[SDL_SCANCODE_COUNT] = {};   // (the keys held, from their events: the test hooks' too)
	auto fc_t = clk::now();
	auto fc_redraw = [&] {
		std::unique_lock<std::mutex> lk(mtx);
		if (!jobs.empty()) return;   // (the last one not drawn yet: this one next pass)
		std::unique_ptr<Job> job;
		if (!spare_jobs.empty()) { job = std::move(spare_jobs.back()); spare_jobs.pop_back(); }
		else job = std::make_unique<Job>();
		job->warm = false;
		job->redraw = true;
		job->fv_on = fc.on;
		fc.matrix(job->fv);
		jobs.push_back(std::move(job));
		cv.notify_all();
		fc_dirty = false;
	};
	int fc_menu = -1;   // (Display > Free camera's choice, taken when the menu closes; -1: none)
	auto set_freecam = [&](bool on) {
		if (on == fc.on) return;
		fc.on = on;
		fc.reset();
		if (const char *sp = getenv("VF4PLAY_FREECAM_SPEED"))   // (test: a recording's flight, from the first frame at this speed)
			fc.speed = std::clamp(float(atof(sp)), freecam::Cam::SPEED_MIN, freecam::Cam::SPEED_MAX);
		fc_mouse[0] = fc_mouse[1] = fc_wheel = 0;
		fc_t = clk::now();
		fc_dirty = true;   // (the pointer's hidden and held each pass, below: not while the menu's open)
		std::lock_guard<std::mutex> lk(mtx);
		fc_live_on = on;
		if (on) fc.matrix(fc_live_m);
	};
	int match_shape = -1;
	u8 own_eeprom[128], own_sram[sizeof board->sram];
	bool cfg_dirty = rounds_settled;   // (settings.ini to save: the rounds settled at the start, or a change)
	// Version X is out (update_check.h): GitHub asked on a thread of its own, at most once a day; the answer taken in
	// the loop below. Only asks: never downloads or installs anything. (Tests: VF4_UPDATE_URL=u asks u, not GitHub:
	// http(s)://..., or file://... or a path, a JSON file read as a 200 answer; a hidden or timed run asks only with it)
	update_check::checker updates;
	const uint64_t started_ms = SDL_GetTicks();
	if (update_check::AVAILABLE) {
		const char *test_url = getenv("VF4_UPDATE_URL");
		const int64_t now = int64_t(time(nullptr));
		update_check::version mine;
		if (!cfg.update_check) fprintf(stderr, "updates: not checked (Game > Check for updates is Off)\n");
		else if ((getenv("VF4PLAY_HIDDEN") || quit_after) && !test_url) {}   // (tests ask nothing, unless pointed somewhere)
		else if (!update_check::due(cfg.update_checked, now))
			fprintf(stderr, "updates: checked less than a day ago%s\n", cfg.update_tag.empty() ? "" : (" (" + cfg.update_tag + " was out)").c_str());
		else if (!test_url && !update_check::parse(VF4_VERSION, mine))
			fprintf(stderr, "updates: not checked: this build (%s) isn't a release\n", VF4_VERSION);
		else {
			const std::string url = test_url ? test_url : update_check::api_url(UPDATE_REPO, VF4_VERSION);   // (a beta's build: the list, betas too)
			cfg.update_checked = now;
			cfg_dirty = true;
			updates.start(url, std::string("VF4Recomp/") + VF4_VERSION + " (update check)", VF4_VERSION, UPDATE_REPO);
			fprintf(stderr, "updates: asking %s\n", test_url ? "the test's address" : "GitHub");
		}
	}

	// The window's place and size kept in the settings as the player leaves them, in a window only (not full screen;
	// maximized: said so, the size under it kept), as VF1-VF3 Recomp's
	int sound_tries = 0;                   // (a sound device came with none open: this many tries at it left)
	uint64_t sound_try_at = 0;
	bool sound_tested = false;
	bool window_moved = false;   // (moved, resized, maximized: remembered after the pass's events)
	auto remember_window = [&] {
		if (!win || cfg.fullscreen) return;
		const SDL_WindowFlags fl = SDL_GetWindowFlags(win);
		if (fl & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIDDEN)) return;
		const bool mx = (fl & SDL_WINDOW_MAXIMIZED) != 0;
		int w = cfg.window_w, h = cfg.window_h, x = cfg.window_x, y = cfg.window_y;
		if (!mx || w <= 0) { SDL_GetWindowSize(win, &w, &h); SDL_GetWindowPosition(win, &x, &y); }   // (maximized from the first: its size then)
		if (w <= 0 || h <= 0) return;
		if (w == cfg.window_w && h == cfg.window_h && x == cfg.window_x && y == cfg.window_y && mx == cfg.window_max) return;
		cfg.window_w = w, cfg.window_h = h, cfg.window_x = x, cfg.window_y = y, cfg.window_max = mx;
		cfg_dirty = true;
	};
	int hold_test = 0, hold_service = 0;   // fields left to hold the test or service switch (from the menu)
	bool test_pending = false;             // (Arcade > Service menu: the test button once the game's past its boot)
	std::function<void()> menus_relabelled;
	auto on_off = [](bool b) { return std::string(b ? tr::ON : tr::OFF); };
	auto dural_name = [&]() -> std::string {   // (Cheats > Dural's value)
		switch (cfg.dural) { case 1: return tr::P_PLAYER_1; case 2: return tr::P_PLAYER_2; case 3: return tr::C_DURAL_BOTH; default: return tr::OFF; }
	};
	auto back_item = [&] { return menu_item{tr::BACK, tr::BACK_HELP, {}, {}, [&] { menu.pop(); }}; };
	// The arcade's Game Assignments as Arcade's page shows them (read as it opens); changed, they're written into the
	// battery RAM once the core has stopped and the game starts again, when the menu closes (the game reads them as
	// it starts)
	int arcade_set[SETTING_COUNT] = {};
	bool arcade_have = false, arcade_changed = false;
	int region_want = cfg.region;   // (Arcade > Country as chosen: the game starts again with it when the menu closes)
	auto sound_held = [&] { return (menu.is_open() || p_paused) && !match_on && !nvram_away; };   // (a match goes on under the menu)
	auto sync_sound = [&] {
		if (!menu.is_open() && (arcade_changed || region_want != cfg.region) && !match_on && !nvram_away) { if (reset_now) reset_now(); return; }
		if (!audio) return;
		if (sound_held()) SDL_PauseAudioStreamDevice(audio); else SDL_ResumeAudioStreamDevice(audio);
	};
	// Display > Window size (as VF1-VF3 Recomp's): the window k times the arcade's 480 lines high, in the window's own
	// pixels (a Retina window is sized in points: the pixel density's share of them), its width the picture shape's at
	// that height (640 x k for 4:3), so each arcade line is k of the screen's; only the sizes that fit the screen's
	// usable area. Not in fullscreen. Resized by hand: Free again.
	int win_expect_w = 0, win_expect_h = 0;
	auto window_target = [&](int k, int &w, int &h) {
		h = 480 * k;
		w = cfg.shape <= 1 ? 640 * k : int(std::lround(h * shape_aspect(cfg.shape - 1))) & ~1;   // (Fit: as 4:3)
	};
	auto window_fits = [&](int k) {
		int w, h;
		window_target(k, w, h);
		const float d = std::max(SDL_GetWindowPixelDensity(win), 0.25f);
		SDL_Rect usable;
		if (!SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(win), &usable) || usable.w <= 0 || usable.h <= 0) return k == 1;
		int top = 0, left = 0, bottom = 0, right = 0;
		if (!SDL_GetWindowBordersSize(win, &top, &left, &bottom, &right)) top = left = bottom = right = 0;
		return w / d + left + right <= usable.w && h / d + top + bottom <= usable.h;
	};
	auto window_scale_most = [&] {
		int k = 0;
		while (k < 16 && window_fits(k + 1)) k++;
		return k;
	};
	auto apply_window_scale = [&] {
		if (cfg.window_scale <= 0 || (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) return;
		const int most = window_scale_most();
		if (cfg.window_scale > most)
		{
			fprintf(stderr, "window size %dx: larger than the screen, %s\n", cfg.window_scale, most ? "the largest that fits" : "Free");
			cfg.window_scale = most;
			cfg_dirty = true;
			if (!most) return;
		}
		int w, h;
		window_target(cfg.window_scale, w, h);
		if (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) { SDL_RestoreWindow(win); SDL_SyncWindow(win); }
		const float d = std::max(SDL_GetWindowPixelDensity(win), 0.25f);
		int pw = int(std::lround(w / d)), ph = int(std::lround(h / d));
		SDL_SetWindowSize(win, pw, ph);
		SDL_SyncWindow(win);
		int gw = 0, gh = 0;
		SDL_GetWindowSizeInPixels(win, &gw, &gh);
		if ((gw != w || gh != h) && gw > 0 && gh > 0)   // (a fractional density's rounding: a point more or less)
		{
			pw += gw < w ? 1 : gw > w ? -1 : 0;
			ph += gh < h ? 1 : gh > h ? -1 : 0;
			SDL_SetWindowSize(win, pw, ph);
			SDL_SyncWindow(win);
			SDL_GetWindowSizeInPixels(win, &gw, &gh);
		}
		win_expect_w = gw;
		win_expect_h = gh;
		SDL_FlushEvent(SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED);   // (its own sizes on the way: not the player's resize)
		// (Fit: the window's new shape, as that event would have measured it: without it, the 3D kept the shape before
		// (16:9 drawn into Window size 1x's 4:3, everyone squashed) till the window was next resized by hand)
		measure_fit();
		if (cfg.shape <= 0 && match_shape < 0) a_shape = own_shape();
		fprintf(stderr, "window size %dx: %d x %d pixels (%d x %d points, density %.2f)\n", cfg.window_scale, gw, gh, pw, ph, d);
	};
	// Display > Frame limit: the pictures a second at most; the screen's refresh rate for Screen's, none for Off. Only
	// the pictures: the game's fields go by its clock (and online, the session's) whatever it is
	auto screen_hz = [&] {
		const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win));
		return dm && dm->refresh_rate > 0 ? double(dm->refresh_rate) : 60.0;
	};
	// (Screen's: the screen's rate up to 144, so a 240 Hz screen isn't asked for 240 pictures a second: at 6x a
	// tester's fell far behind there, fine at 120. Off: none.)
	auto screen_cap = [&] { return std::min(screen_hz(), 144.0); };
	auto picture_cap = [&] {
		const double cap = cfg.frame_limit < 0 ? screen_cap() : cfg.frame_limit > 0 ? double(cfg.frame_limit) : 1e9;
		return net_pace ? std::min(cap, field_rate.load()) : cap;   // (an online match: the game's own pictures a second at most)
	};
	// (the presents' pace: the frame limit's, and with own_pace the screen's refresh at most, vsync's stand-in)
	auto pace_cap = [&] { return own_pace ? std::min(picture_cap(), screen_hz()) : picture_cap(); };
	// The pictures the screen takes a second with vsync, as measured at the presents (0: the screen's own rate). A Mac in
	// Low Power Mode shows 60 a second on a screen that says it's 120 Hz: smooth motion's 2 pictures a field then had
	// each present wait 2-3 refreshes, 30-40 pictures a second and the game itself slowed to 48 fields a second
	double shown_hz = 0;
	auto present_hz = [&] { return shown_hz > 0 ? shown_hz : screen_hz(); };
	// Fullscreen on or off, as VF1-VF3's: the borderless way (fs_borderless) a window without a frame over the whole
	// screen, the window's place and size kept for the way back; else the system's
	bool fs_win_on = false, fs_win_max = false;
	SDL_Rect fs_win_was{0, 0, 0, 0}, fs_screen{0, 0, 0, 0};   // (fs_screen: the screen it was last put over)
	SDL_DisplayID fs_screen_id = 0;
	int fs_refit_asks = 0;
	auto set_fs = [&](bool on) {
		SDL_Rect b;
		const SDL_DisplayID at = SDL_GetDisplayForWindow(win);
		if (on && !fs_win_on && fs_borderless() && SDL_GetDisplayBounds(at, &b))
		{
			if (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) { SDL_SetWindowFullscreen(win, false); SDL_SyncWindow(win); }
			fs_win_max = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;
			if (fs_win_max) { SDL_RestoreWindow(win); SDL_SyncWindow(win); }   // (the size under it, for the way back)
			SDL_GetWindowPosition(win, &fs_win_was.x, &fs_win_was.y);
			SDL_GetWindowSize(win, &fs_win_was.w, &fs_win_was.h);
			SDL_SetWindowBordered(win, false);
			SDL_SetWindowPosition(win, b.x, b.y);
			SDL_SetWindowSize(win, b.w, b.h + 1);
			fs_win_on = true;
			fs_screen = b, fs_screen_id = at, fs_refit_asks = 0;
			fprintf(stderr, "fullscreen: a borderless window, %d x %d%s\n", b.w, b.h + 1,
			        cfg.fs_window ? " (fullscreen_window)" : " (fullscreen_exclusive = 1 for the driver's own)");
		}
		else if (!on && fs_win_on)
		{
			SDL_SetWindowBordered(win, true);
			if (fs_win_was.w > 0)
			{
				// (its place on a screen that's gone since: the middle of the one it's on, no larger than that)
				bool on_one = false;
				int n = 0;
				SDL_DisplayID *ds = SDL_GetDisplays(&n);
				for (int i = 0; ds && i < n; i++)
					if (SDL_Rect u, in; SDL_GetDisplayUsableBounds(ds[i], &u) && SDL_GetRectIntersection(&fs_win_was, &u, &in) && in.w >= 120 && in.h >= 60) on_one = true;
				SDL_free(ds);
				const SDL_DisplayID here = SDL_GetDisplayForWindow(win);
				if (SDL_Rect u; !on_one && SDL_GetDisplayUsableBounds(here, &u) && u.w > 0 && u.h > 0)
				{
					int top = 0, left = 0, bottom = 0, right = 0;   // (its frame on the screen too: the place and size are what's inside it)
					if (!SDL_GetWindowBordersSize(win, &top, &left, &bottom, &right)) top = left = bottom = right = 0;
					if (u.w > left + right && u.h > top + bottom) u.x += left, u.y += top, u.w -= left + right, u.h -= top + bottom;
					fs_win_was.w = std::min(fs_win_was.w, u.w), fs_win_was.h = std::min(fs_win_was.h, u.h);
					fs_win_was.x = u.x + (u.w - fs_win_was.w) / 2, fs_win_was.y = u.y + (u.h - fs_win_was.h) / 2;
					fprintf(stderr, "fullscreen: off, the window's place on no screen now: in the middle of this one\n");
				}
				SDL_SetWindowSize(win, fs_win_was.w, fs_win_was.h);
				SDL_SetWindowPosition(win, fs_win_was.x, fs_win_was.y);
			}
			if (fs_win_max) SDL_MaximizeWindow(win);
			fs_win_on = false;
		}
		else if (!fs_win_on)
			SDL_SetWindowFullscreen(win, on);
		SDL_SyncWindow(win);
	};
	// The screen under borderless fullscreen changed (its resolution, or it went: a TV unplugged, a laptop undocked), as
	// VF1-VF3's: the window over the screen it's on now again (to the system it's a window like any other, its size kept)
	// Told of it by the system, and looked at once a second too: in the middle of a change the screen can have no size yet,
	// and one change went by with nothing more said once it had settled (one run in nine under Wine, 25 Dec)
	uint64_t fs_refit_at = 0, fs_look_at = 0;
	// (the screen it's to be over: its own, if that's what changed: made smaller, the window over it still has its old size,
	// its middle on the screen beside it, and the system would have it on that one. Its own with no size yet: none, so
	// later. Else the one it's on: its own gone, or the window moved to another)
	auto fs_display = [&]() -> SDL_DisplayID {
		SDL_Rect b;
		if (fs_screen_id && SDL_GetDisplayBounds(fs_screen_id, &b))
		{
			if (b.w <= 0 || b.h <= 0) return 0;
			if (!SDL_RectsEqual(&b, &fs_screen)) return fs_screen_id;
		}
		return SDL_GetDisplayForWindow(win);
	};
	auto refit_fullscreen = [&] {
		SDL_Rect b;
		const SDL_DisplayID to = fs_win_on ? fs_display() : 0;
		int x = 0, y = 0, w = 0, h = 0;
		if (!to || !SDL_GetDisplayBounds(to, &b) || b.w <= 0 || b.h <= 0) return;
		if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) { fs_refit_at = SDL_GetTicks() + 500; return; }   // (once it's back)
		if (!SDL_RectsEqual(&b, &fs_screen)) fs_screen = b, fs_refit_asks = 0;
		fs_screen_id = to;
		SDL_GetWindowPosition(win, &x, &y);
		SDL_GetWindowSize(win, &w, &h);
		if (x == b.x && y == b.y && w == b.w && h == b.h + 1) { fs_refit_asks = 0; return; }
		if (fs_refit_asks++ >= 3) return;   // (asked for three times, and the system has it otherwise: left)
		fprintf(stderr, "fullscreen: the screen changed: %d x %d at %d, %d (was %d x %d at %d, %d)\n", b.w, b.h + 1, b.x, b.y, w, h, x, y);
		SDL_SetWindowPosition(win, b.x, b.y);
		SDL_SetWindowSize(win, b.w, b.h + 1);
		fs_refit_at = SDL_GetTicks() + 1000;   // (seen to have been done)
	};
	auto look_at_screen = [&] {
		SDL_Rect b;
		if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) && SDL_GetDisplayBounds(fs_display(), &b) && b.w > 0 && b.h > 0 &&
		    !SDL_RectsEqual(&b, &fs_screen)) fs_refit_at = SDL_GetTicks() + 250;
	};
	auto screen_changed = [](uint32_t t) {
		return t == SDL_EVENT_DISPLAY_REMOVED || t == SDL_EVENT_DISPLAY_ADDED || t == SDL_EVENT_DISPLAY_MOVED || t == SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED ||
		       t == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED || t == SDL_EVENT_WINDOW_DISPLAY_CHANGED;
	};
	auto apply_display = [&] {
		set_fs(cfg.fullscreen);
		a_shape = match_shape < 0 ? own_shape() : wide_shape >= 0 ? wide_shape : match_view(match_shape);   // (a match's: the host's)
		a_metal = cfg.metal && !cpu_3d;
		a_scale = cfg.scale;
		a_aa = cfg.aa;
		cfg_dirty = true;
		if (!cfg.fullscreen) apply_window_scale();   // (the shape changed: the window's width with it)
	};
	if (cfg.fullscreen && fs_borderless()) set_fs(true);   // (the borderless way from the start)
	// F5 / View + LB and F6 / View + RB, as VF1-VF3's: the render scale's next and the picture shape's next
	auto step_scale = [&] { cfg.scale = cfg.scale % MAX_SCALE + 1; cfg.scale_auto = false; apply_display(); };
	auto step_shape = [&] { cfg.shape = (cfg.shape + 1) % (SHAPE_COUNT + 1); apply_display(); };
	if (!cfg.fullscreen) apply_window_scale();
	auto restart_game = [&] {
		if (reset_now) { reset_now(); return; }
		restart = true;
		running = false;
	};
	// (a list as a sentence has it, in the language: the pages' helps name their rows, the summaries their parts)
	auto listed = [](std::initializer_list<std::string> parts) {
		std::string out;
		for (const std::string &x : parts)
			if (!x.empty()) out = out.empty() ? x : tr::fill(tr::LIST_PAIR, {{"a", out}, {"b", x}});
		return out;
	};

	// Display's rows in three pages of their own, as VF1-VF3 Recomp's (a page is 14 rows at most: menu.rcss), each a
	// row of Display with what it's set to in a few words: Picture, Quality, Screen filter and colours
	auto picture_page = [&] {
		menu_page p{tr::D_PICTURE, "", {}};
		p.items.push_back({tr::D_SHAPE, tr::D_SHAPE_HELP,
		                   [&] {
			                   return cfg.shape <= 0 ? std::string(tr::D_SHAPE_FIT)   // (as VF1-VF3's: its ratio in the title)
		                                               : std::string(shape_name(cfg.shape - 1)); },
		                   [&](int d) { cfg.shape = wrap(cfg.shape + d, SHAPE_COUNT + 1); apply_display(); }});
		p.items.push_back({tr::D_WINDOW_SIZE, tr::D_WINDOW_SIZE_HELP,
		                   [&] {
			                   if (cfg.window_scale <= 0) return std::string(tr::D_FREE);
			                   int w, h;
			                   window_target(cfg.window_scale, w, h);
			                   return tr::fill(cfg.fullscreen ? tr::D_WINDOW_N_IN_WINDOW : tr::D_WINDOW_N,
			                                   {{"n", std::to_string(cfg.window_scale)}, {"w", std::to_string(w)}, {"h", std::to_string(h)}});
		                   },
		                   [&](int d) {
			                   cfg.window_scale = wrap(cfg.window_scale + d, window_scale_most() + 1);
			                   cfg_dirty = true;
			                   apply_window_scale();
		                   }});
		p.items.push_back({tr::D_FULLSCREEN, tr::D_FULLSCREEN_HELP, [&] { return on_off(cfg.fullscreen); },
		                   [&](int) { cfg.fullscreen = !cfg.fullscreen; apply_display(); }});
#ifdef _WIN32
		p.items.push_back({tr::D_FS_MODE, tr::D_FS_MODE_HELP,   // (as VF1-VF3's: Windows only)
		                   [&] { return std::string(fs_borderless() ? tr::D_BORDERLESS : tr::D_STANDARD); },
		                   [&](int) {
			                   const bool was = cfg.fullscreen;
			                   if (was) set_fs(false);
			                   cfg.fs_exclusive = fs_borderless();
			                   cfg_dirty = true;
			                   if (was) set_fs(true);
			                   menu.refresh();
		                   }});
#endif
		p.items.push_back({tr::D_HUD, tr::D_HUD_HELP, [&] { return on_off(cfg.hud); },
		                   [&](int) { cfg.hud = !cfg.hud; a_hud = cfg.hud; cfg_dirty = true; }});
		p.items.push_back({tr::D_SHOW_FPS, tr::D_SHOW_FPS_HELP, [&] { return on_off(cfg.show_fps); },
		                   [&](int) { cfg.show_fps = !cfg.show_fps; cfg_dirty = true; }});
		p.items.push_back(back_item());
		return p;
	};
	auto quality_page = [&] {
		menu_page p{tr::D_QUALITY, "", {}};
		p.items.push_back({tr::D_SCALE, tr::D_SCALE_HELP,
		                   [&] {
			                   int now, k;
			                   drawn_at(cfg.scale, cfg.aa, gov_level, now, k);   // (the governor's cut)
			                   if (now == cfg.scale) return tr::fill(tr::N_X, {{"n", std::to_string(cfg.scale)}});
			                   return tr::fill(tr::D_SCALE_LOWERED, {{"n", std::to_string(cfg.scale)}, {"now", std::to_string(now)}});   // (as VF1-VF3's)
		                   },
		                   [&](int d) { cfg.scale = std::clamp(cfg.scale + d, 1, MAX_SCALE); cfg.scale_auto = false; apply_display(); }});
		// Antialiasing (as VF1-VF3's): what it is for now, and why, where that's less than the setting
		p.items.push_back({tr::D_AA, tr::D_AA_HELP,
		                   [&] {
			                   int sc, k;
			                   drawn_at(cfg.scale, cfg.aa, gov_level, sc, k);
			                   const bool cpu = !cfg.metal || gpu_unavailable;
			                   if (cpu) k = 1;
			                   if (cfg.aa > 1 && k < cfg.aa)
			                   {
				                   int sc0, k0;
				                   drawn_at(cfg.scale, cfg.aa, 0, sc0, k0);
				                   const tr::text why = cpu ? tr::D_AA_NOW_CPU : k0 < cfg.aa ? tr::D_AA_NOW_SCALE : tr::D_AA_NOW_BUSY;
				                   return tr::fill(why, {{"n", std::to_string(cfg.aa)}, {"now", k > 1 ? tr::fill(tr::N_X, {{"n", std::to_string(k)}}) : std::string(tr::OFF_LOWER)}});
			                   }
			                   return k > 1 ? tr::fill(tr::N_X, {{"n", std::to_string(k)}}) : std::string(tr::OFF);
		                   },
		                   [&](int d) { cfg.aa = std::clamp(cfg.aa + d, 1, 3); apply_display(); }});
		// (the GPU: Metal on a Mac, SDL's GPU API, Vulkan, elsewhere; the CPU where neither starts)
		// (as VF1-VF3's: Auto, CPU, GPU, Auto the default; changed at once, as VF4 can: its window's renderer is the GPU's
		// whichever draws the 3D)
		p.items.push_back({tr::D_RENDERER, tr::D_RENDERER_HELP, [&] {
			                   if (gpu_crashed) return std::string(tr::D_R3D_CRASHED);
			                   if (gpu_rearmed && cfg.renderer3d != 0) return tr::fill(tr::D_R3D_NEXT_START, {{"what", std::string(cfg.renderer3d == 1 ? tr::R3D_GPU : tr::AUTO)}});
			                   if (cfg.renderer3d == 2) return tr::fill(tr::AUTO_IS, {{"what", std::string(gpu_unavailable ? tr::R3D_CPU : tr::R3D_GPU)}});
			                   if (cfg.renderer3d == 1 && gpu_unavailable) return std::string(tr::D_R3D_FAILED);
			                   return std::string(cfg.renderer3d == 1 ? tr::R3D_GPU : tr::R3D_CPU);
		                   },
		                   [&](int d) {
			                   // (after a crashed start the first press only tries the GPU again, the setting kept: one press on
			                   // to CPU would have left it there)
			                   if (!gpu_crashed)
			                   {
				                   static const int ORDER[] = {2, 0, 1};   // (Auto, CPU, GPU)
				                   int i = 0;
				                   while (i < 2 && ORDER[i] != cfg.renderer3d) i++;
				                   cfg.renderer3d = ORDER[wrap(i + d, 3)];
				                   cfg.metal = cfg.renderer3d != 0;
			                   }
			                   gpu_rearmed = gpu_crashed || gpu_rearmed;
			                   gpu_crashed = false;
			                   cfg.gpu3d_failed.clear();   // (the player's choice: every GPU driver tried again from the next start, a crashed start too)
			                   SDL_RemovePath((data + "/gpu-starting").c_str());
			                   apply_display();
		                   }});
#ifdef _WIN32
		p.items.push_back({tr::D_DRIVER, tr::D_DRIVER_HELP,
		                   [&] { return std::string(cfg.graphics ? "Direct3D 12" : tr::D_DRIVER_AUTO.c_str()); },
		                   [&](int) {
			                   cfg.graphics = !cfg.graphics;
			                   SDL_RemovePath((data + "/gpu-starting").c_str());   // (another driver: a crashed start tried again with it)
			                   gpu_rearmed = gpu_crashed || gpu_rearmed;
			                   gpu_crashed = false;
			                   cfg.gpu3d_failed.clear();   // (and the drivers' failures forgotten: they'd choose the order over this)
			                   apply_display();
		                   }});
#endif
		p.items.push_back({tr::D_SMOOTH_MOTION, tr::D_SMOOTH_MOTION_VF4_HELP,
		                   [&] { return cfg.smooth && smooth_busy ? std::string(tr::D_SMOOTH_BUSY) : on_off(cfg.smooth); },
		                   [&](int) { cfg.smooth = !cfg.smooth; cfg_dirty = true; }});
		p.items.push_back({tr::D_LOWER_BUSY, tr::D_LOWER_BUSY_HELP, [&] { return on_off(cfg.lower_busy); },
		                   [&](int) { cfg.lower_busy = !cfg.lower_busy; a_lower_busy = cfg.lower_busy; cfg_dirty = true; }});
		p.items.push_back({tr::D_UPSCALE, tr::D_UPSCALE_HELP,
		                   [&] { return std::string(cfg.upscale_sharp ? tr::D_UPSCALE_SHARP : tr::D_UPSCALE_SMOOTH); },
		                   [&](int) { cfg.upscale_sharp = !cfg.upscale_sharp; cfg_dirty = true; }});
		p.items.push_back({tr::D_LIGHTING, tr::D_LIGHTING_HELP,
		                   [&] { return std::string(cfg.gpu_lighting ? tr::D_LIGHTING_GPU : tr::D_LIGHTING_CPU); },
		                   [&](int) { cfg.gpu_lighting = !cfg.gpu_lighting; a_gpu_lighting = cfg.gpu_lighting; cfg_dirty = true; }});
		p.items.push_back({tr::D_DETAIL, tr::D_DETAIL_HELP,
		                   [&] { return std::string(cfg.detail_low ? tr::D_DETAIL_LOW : tr::D_DETAIL_FULL); },
		                   [&](int) { cfg.detail_low = !cfg.detail_low; a_detail_low = cfg.detail_low; cfg_dirty = true; }});
		p.items.push_back({tr::D_HIGHLIGHTS, tr::D_HIGHLIGHTS_HELP,
		                   [&] { return std::string(cfg.soft_highlights ? tr::D_HIGHLIGHTS_SOFT : tr::D_HIGHLIGHTS_ARCADE); },
		                   [&](int) { cfg.soft_highlights = !cfg.soft_highlights; naomi2::rend::soft_highlights = cfg.soft_highlights; cfg_dirty = true; }});
		p.items.push_back({tr::D_VSYNC, tr::D_VSYNC_HELP, [&] { return on_off(cfg.vsync); },
		                   [&](int) { cfg.vsync = !cfg.vsync; cfg_dirty = true; set_vsync(cfg.vsync); }});
		p.items.push_back({tr::D_FRAME_LIMIT, tr::D_FRAME_LIMIT_HELP,
		                   [&] {
			                   if (cfg.frame_limit == 0) return std::string(tr::OFF);
			                   if (cfg.frame_limit < 0) return tr::fill(tr::D_FRAME_LIMIT_SCREEN, {{"n", std::to_string(int(std::lround(screen_cap())))}});
			                   return std::to_string(cfg.frame_limit);
		                   },
		                   [&](int d) {
			                   static const int ORDER[] = {0, 30, 60, 120, 144, -1};
			                   int i = 0;
			                   while (i < 5 && ORDER[i] != cfg.frame_limit) i++;
			                   cfg.frame_limit = ORDER[wrap(i + d, 6)];
			                   cfg_dirty = true;
		                   }});
		p.items.push_back(back_item());
		return p;
	};
	auto screen_page = [&] {
		menu_page p{tr::D_SCREEN, "", {}};
		// (a renderer that can't do the colours' pass: said under each of its three rows, their values as set)
		auto not_with_renderer = [&] {
			return crt_on() && crt_paint.failed() ? std::string(tr::D_NOT_WITH_RENDERER) : std::string();
		};
		p.items.push_back({tr::D_SCREEN_FILTER, tr::D_SCREEN_FILTER_HELP,
		                   [&] { const tr::text names[] = {tr::OFF, tr::D_SCANLINES, tr::D_CRT}; return std::string(names[cfg.filter]); },
		                   [&](int d) { cfg.filter = wrap(cfg.filter + d, 3); cfg_dirty = true; }});
		p.items.push_back({tr::D_CRT_COLOURS, tr::D_CRT_COLOURS_HELP,
		                   [&] {
			                   const tr::text names[] = {tr::OFF, tr::CRT_SEGA, tr::CRT_SONY, tr::CRT_NTSC_JP, tr::CRT_NTSC_US, tr::CRT_PAL};
			                   static_assert(sizeof names / sizeof names[0] == crt::N_PRESETS, "a name for each of crt::PRESETS");
			                   return std::string(names[cfg.crt_colours]);
		                   },
		                   [&](int d) { cfg.crt_colours = wrap(cfg.crt_colours + d, crt::N_PRESETS); cfg_dirty = true; }});
		p.items.back().below = not_with_renderer;
		p.items.push_back({tr::D_BRIGHTNESS, tr::D_BRIGHTNESS_HELP,
		                   [&] { return tr::fill(tr::N_PERCENT, {{"n", std::to_string(cfg.brightness)}}); },
		                   [&](int d) { cfg.brightness = std::clamp(cfg.brightness + 5 * d, crt::BRIGHT_MIN, crt::BRIGHT_MAX); cfg_dirty = true; }});
		p.items.back().below = not_with_renderer;
		p.items.push_back({tr::D_GAMMA, tr::D_GAMMA_HELP,
		                   [&] { return tr::fill(tr::N_PERCENT, {{"n", std::to_string(cfg.gamma)}}); },
		                   [&](int d) { cfg.gamma = std::clamp(cfg.gamma + 5 * d, crt::GAMMA_MIN, crt::GAMMA_MAX); cfg_dirty = true; }});
		p.items.back().below = not_with_renderer;
		p.items.push_back(back_item());
		return p;
	};
	auto display_page = [&] {
		menu_page p{tr::P_DISPLAY, "", {}};
		// Picture: its shape, and fullscreen or the window's size ("16:9, Fullscreen", "4:3, Window 2x")
		p.items.push_back({tr::D_PICTURE, listed({tr::D_SHAPE, tr::D_WINDOW_SIZE, tr::D_FULLSCREEN, tr::D_HUD, tr::D_SHOW_FPS}),
		                   [&] {
			                   return listed({cfg.shape <= 0 ? std::string(tr::D_SUM_FIT) : std::string(shape_name(cfg.shape - 1)),
			                                  cfg.fullscreen ? std::string(tr::D_FULLSCREEN)
			                                  : cfg.window_scale > 0 ? tr::fill(tr::D_SUM_WINDOW_N, {{"n", std::to_string(cfg.window_scale)}})
			                                                         : std::string(tr::D_SUM_WINDOW)});
		                   },
		                   {}, [&] { menu.push(picture_page()); }});
		// Quality: the render scale (as drawn now) and the 3D renderer ("3x, GPU")
		p.items.push_back({tr::D_QUALITY,
#ifdef _WIN32
		                   listed({tr::D_SCALE, tr::D_AA, tr::D_RENDERER, tr::D_DRIVER, tr::D_SMOOTH_MOTION, tr::D_VSYNC, tr::D_FRAME_LIMIT}),
#else
		                   listed({tr::D_SCALE, tr::D_AA, tr::D_RENDERER, tr::D_SMOOTH_MOTION, tr::D_VSYNC, tr::D_FRAME_LIMIT}),
#endif
		                   [&] {
			                   int now, k;
			                   drawn_at(cfg.scale, cfg.aa, gov_level, now, k);
			                   const bool gpu = cfg.metal && !gpu_unavailable;
			                   return listed({tr::fill(tr::N_X, {{"n", std::to_string(now)}}),
			                                  gpu && k > 1 ? tr::fill(tr::D_SUM_AA, {{"n", tr::fill(tr::N_X, {{"n", std::to_string(k)}})}}) : std::string(),
			                                  std::string(gpu ? tr::R3D_GPU : tr::R3D_CPU)});
		                   },
		                   {}, [&] { menu.push(quality_page()); }});
		// Screen filter and colours: the filter, and the CRT colours if on ("Scanlines", "Off, CRT colours")
		p.items.push_back({tr::D_SCREEN, listed({tr::D_SCREEN_FILTER, tr::D_CRT_COLOURS, tr::D_BRIGHTNESS, tr::D_GAMMA}),
		                   [&] {
			                   const tr::text names[] = {tr::OFF, tr::D_SCANLINES, tr::D_CRT};
			                   return listed({std::string(names[cfg.filter]), cfg.crt_colours ? std::string(tr::D_CRT_COLOURS) : std::string()});
		                   },
		                   {}, [&] { menu.push(screen_page()); }});
		// Free camera, as VF1-VF3's: taken when the menu closes; not in a match of the player's own
		p.items.push_back({tr::D_FREECAM, tr::D_FREECAM_HELP,
		                   [&] { return match_on ? std::string(tr::D_FREECAM_NOT_ONLINE) : on_off(fc_menu >= 0 ? fc_menu == 1 : fc.on); },
		                   [&](int) {
			                   if (match_on) { menu.toast(tr::FREECAM_NOT_ONLINE); return; }
			                   fc_menu = (fc_menu >= 0 ? fc_menu == 1 : fc.on) ? 0 : 1;
		                   }});
		p.items.push_back(back_item());
		return p;
	};
	auto sound_page = [&] {
		menu_page p{tr::P_SOUND, "", {}};
		p.items.push_back({tr::S_VOLUME, tr::S_VOLUME_HELP,
		                   [&] { return tr::fill(tr::N_PERCENT, {{"n", std::to_string(cfg.volume)}}); },
		                   [&](int d) {
			                   cfg.volume = std::clamp(cfg.volume + 10 * d, 0, 100);
			                   cfg_dirty = true;
			                   if (audio) SDL_SetAudioStreamGain(audio, cfg.volume / 100.f);
		                   }});
		auto part = [&](tr::text label, tr::text help, int &v, int &gain) {
			p.items.push_back({label, help, [&] { return tr::fill(tr::N_PERCENT, {{"n", std::to_string(v)}}); },
			                   [&](int d) {
				                   v = std::clamp(v + 10 * d, 0, 100);
				                   gain = v * 256 / 100;   // (read as each sample's made: a word, so no lock)
				                   cfg_dirty = true;
			                   }});
		};
		part(tr::S_MUSIC, tr::S_MUSIC_HELP, cfg.music, board->aica.music_gain);
		part(tr::S_EFFECTS, tr::S_EFFECTS_HELP, cfg.effects, board->aica.effects_gain);
		p.items.push_back(back_item());
		return p;
	};
	// Game > Version: every version, and where it is; one found and not playing asks first, as VF3's switch does
	auto version_page = [&] {
		menu_page p{tr::G_VERSION, "", {}};
		const auto folders = rom_folders(cfg, data);
		int i = 0;
		for (const games::Version &v : games::all())
		{
			games::Where w = games::locate(v, folders, cfg.added[v.set]);
			const bool now = &v == ver, ok = w.ok();
			if (now) p.start = i;
			const std::string help = now ? std::string(tr::G_VERSION_HELP)
			                       : ok ? tr::fill(tr::G_SWITCH_RESTART_HELP, {{"game", v.name}}) : why_text(w);
			menu_item it{v.name, help, [now, ok] { return std::string(now ? tr::G_PLAYING.c_str() : ok ? "" : tr::G_MISSING.c_str()); }, {}, {}};
			if (!now && ok)
				it.activate = [&, vv = &v, z = w.zip] {
					menu_page q{tr::fill(tr::G_SWITCH_Q, {{"game", vv->name}}), "", {}};
					q.items.push_back({tr::G_SWITCH_RESTART, tr::fill(tr::G_SWITCH_RESTART_HELP, {{"game", vv->name}}), {}, {},
					                   [&, vv, z] {
						                   cfg.game = vv->set;
						                   cfg.added[vv->set] = z;
						                   cfg_dirty = true;
						                   if (kept::unread(settings_path)) g_relaunch_zip = z;
						                   fprintf(stderr, "Game > Version: %s, the game starts again\n", vv->name);
						                   restart = true;   // (another program: started again as this one quits, not a reset)
						                   running = false;
					                   }});
					q.items.push_back({tr::CANCEL, tr::fill(tr::G_STAY_IN, {{"game", ver->name}}), {}, {}, [&] { menu.pop(); }});
					q.start = 1;   // (Cancel: a press too many changes nothing)
					menu.push(q);
				};
			p.items.push_back(it);
			i++;
		}
		p.items.push_back(back_item());
		return p;
	};
	// Game > Add a version: the player's zip, chosen with the system's file picker (it answers on its own thread)
	struct ZipPick { std::atomic<bool> done{false}; bool failed = false; std::vector<std::string> files; };
	std::unique_ptr<ZipPick> add_pick;
	std::string add_error;
	auto language_choice = [&] { tr::choice c; tr::choice_from(cfg.language, c); return c; };
	auto set_language = [&](tr::choice c) {
		cfg.language = tr::choice_key(c);
		cfg_dirty = true;
		tr::set(tr::resolve(c));
		a_card_lang = card_lang_now();
		a_card_text = strcmp(tr::info(tr::current()).code, "ja") != 0;
		menu.set_language();
		if (menus_relabelled) menus_relabelled();
	};
	auto open_versions = [&] { menu.push(version_page()); };
	// Game > Customise: its screen (customise.cpp), the fighter drawn live by a second board of the same version
	// (vf4_preview.h), started the first time the screen opens and held while it's not shown
	std::unique_ptr<vf4preview::Preview> preview;
	// The preview's end, off the main loop (as VF1-VF3 Recomp's PreviewReaper): ending one joins its thread, which may
	// still be loading or booting. Each is ended on a small thread of its own; the finished are joined at each put,
	// the rest at quit.
	struct PreviewReaper
	{
		std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> going;
		void put(std::unique_ptr<vf4preview::Preview> p)
		{
			if (!p) return;
			for (auto it = going.begin(); it != going.end();)
				if (it->second->load()) { it->first.join(); it = going.erase(it); } else ++it;
			// (no wait here for an older one still ending: with two going the main loop joined the oldest, and a tester's
			// Customize opened and closed a few times in a row stood still 2.5 s and 1.6 s, 13 Dec. Each ends on its own;
			// the finished are joined above, the rest at quit. Four at once is the most, each a board's memory: past that
			// (the menu opened and closed over and over within their few seconds) the oldest is waited for after all)
			while (going.size() >= 4) { going.front().first.join(); going.erase(going.begin()); }
			auto done = std::make_shared<std::atomic<bool>>(false);
			going.emplace_back(std::thread([q = std::move(p), done]() mutable { q.reset(); done->store(true); }), done);
		}
		void finish() { for (auto &g : going) g.first.join(); going.clear(); }
		~PreviewReaper() { finish(); }
	} preview_reaper;
	std::string preview_zip;
	std::unique_ptr<swatches::Book> swatch_book;   // (the color chips' swatches: a small board of their own, when first asked)
	std::string swatch_zip;                        // (the version it's for)
	uint64_t swatch_done = 0;
	// (read as the game starts, not only with Customize: its cache holds the parts' colours as made and the hair and
	// eye masks own colours need in a match; reading it starts no board, swatches are only made when asked for)
	auto ensure_swatches = [&] {
		if (!vf4_custom_supported(*board) || (swatch_book && swatch_zip == zip)) return;
		swatch_book = std::make_unique<swatches::Book>(zip, game_dir + "/swatches.txt", vf4_custom_colours(*board), vf4_custom_hair_eyes(*board));
		swatch_zip = zip;
		swatch_done = 0;
	};
	SDL_Texture *preview_tex = nullptr;            // (the picture shown: its own, or preview_surf's)
	std::shared_ptr<void> preview_surf;            // (the picture as drawn on the window's device)
	auto drop_preview_tex = [&] {
		if (preview_tex && !preview_surf) SDL_DestroyTexture(preview_tex);
		preview_tex = nullptr;
		preview_surf.reset();
	};
	int preview_w = 0, preview_h = 0, preview_said = -1;
	uint64_t preview_seq = 0, preview_drawn = 0;   // (preview_drawn: SDL_GetTicks when the screen last drew it)
	uint64_t preview_wanted = 0;                   // (and when it was last started for: the menu opened, or Customize)
	uint64_t preview_since = 0, preview_draws = 0, preview_new = 0;   // (VF4PLAY_TEST_LOG's rates)
	std::vector<uint32_t> preview_px;
	customise::Host cu{menu, book};
	cu.items = [&](int f, int place) { return preview ? preview->items(f, place) : vf4_custom_items(*board, f, place); };
	cu.items_not_on = [&](int f, int c) { return preview ? preview->items_not_on(f, c) : vf4_items_not_on(*board, f, c); };
	cu.changed = [&] { cfg_dirty = true; looks_dirty = true; share_looks(); };
	cu.show = [&](int f, int c, const Vf4Look &l) {
		if (preview) preview->want(f, c, l);
		// (the color chips' swatches: only asked for by the Colors and Hair & eyes pages themselves, cu.swatch, for the
		// fighter shown. Here only for a look with colors of the player's own, which needs them to be drawn right, and
		// with own hair or eyes its head and face items' masks too)
		swatches::Set own;
		if (swatch_book) swatch_book->hair_first(f, c, l.hair_rgb || l.eye_rgb);
		if (swatch_book && (l.rgb[0] || l.rgb[1] || l.rgb[2] || l.rgb[3] || l.hair_rgb || l.eye_rgb)) swatch_book->get(f, c, own);
		if (swatch_book && (l.hair_rgb || l.eye_rgb)) swatch_book->want_under(f, c, l);
	};
	cu.swatch = [&](int f, int c, swatches::Set &set) { return swatch_book && swatch_book->get(f, c, set); };
	// What the looks worn need of the swatches to be drawn right in a fight, those with a color of the player's own
	// (Book::worn): either player's and the online profile's, in each costume as it's dressed. Every one's hair and eyes and
	// their items' first, a few seconds each, then the colors' parts
	auto worn_needs = [&] {
		std::vector<std::pair<int, int>> hair, parts;
		const bool own_hair = vf4_custom_own_eyes(*board), own_parts = vf4_custom_own_colours(*board);   // (not in the first VF4)
		auto add = [](std::vector<std::pair<int, int>> &to, std::pair<int, int> n) { if (std::find(to.begin(), to.end(), n) == to.end()) to.push_back(n); };
		std::array<std::array<Vf4Look, VF4_FIGHTERS>, 3> all{book.worn_by(0), book.worn_by(1), {}};
		for (int f = 0; f < VF4_FIGHTERS; f++) all[2][size_t(f)] = book.profiles[size_t(online_prof())].worn(f);
		for (const auto &looks : all)
			for (int f = 0; f < VF4_FIGHTERS; f++)
				for (int c = 0; c < 2 && f != 13; c++)
				{
					const Vf4Look l = looks[size_t(f)].as_costume(c);
					const int key = f * 2 + c;
					if (own_hair && (l.hair_rgb || l.eye_rgb))
					{
						add(hair, {key, swatches::Book::HAIR});
						for (int place = 0; place < 2; place++) if (l.item[size_t(place)]) add(hair, {key, place * 256 + l.item[size_t(place)]});
					}
					if (own_parts && (l.rgb[0] || l.rgb[1] || l.rgb[2] || l.rgb[3])) add(parts, {key, swatches::Book::ALL});
				}
		hair.insert(hair.end(), parts.begin(), parts.end());
		return hair;
	};
	cu.earned = [&](int prof, int f) -> const unlocks::Fighter * {
		if (prof < 0 || prof >= looks::PROFILES || f < 0 || f >= VF4_FIGHTERS) return nullptr;
		return &unl.profiles[size_t(prof)].fighters[size_t(f)];
	};
	cu.all_open = [&] { return cfg.all_items; };
	cu.game_gives = [&](int prof, int f, int item) {   // (the card of the player on that profile in, player 1's first)
		const int pl = book.player[0] == prof ? 0 : book.player[1] == prof ? 1 : -1;
		if (!cfg.card_panels || cfg.card_style >= 2 || (pl >= 0 && cfg.no_card[pl]) || !preview) return false;
		const std::vector<uint8_t> g = preview->awards(f);   // (the preview board's lists, made on its own thread)
		return std::find(g.begin(), g.end(), uint8_t(item)) != g.end();
	};
	// The shop (Final Tuned, the owner's, 10 Dec): an item not earned yet for the profile's fight money, priced by where
	// the game's own tables put it (vf4_item_sources): a versus's treasure 1,000, 2,000 or 4,000 G by its tier (the
	// commonest first), the game's prizes (missions, coins) 3,000 G, VF.NET's shop, quests and Battle Arena's 8,000 G
	// (VF.NET's own price for a head item). A challenge run gives about 350-650 G.
	if (std::string(ver->set) == "vf4tuned")   // (no shop elsewhere: no money there, nor its line in the panel's head)
	{
	cu.price = [&](int f, int item) {
		if (!preview || item <= 0 || item > 255) return 0;
		const std::vector<uint8_t> src = preview->sources(f);
		if (src.size() < 256) return 0;
		static constexpr int PRICE[5] = {8000, 1000, 2000, 4000, 3000};
		return PRICE[std::min<int>(src[size_t(item)], 4)];
	};
	cu.money = [&](int prof) { return prof >= 0 && prof < looks::PROFILES ? unl.profiles[size_t(prof)].money : 0LL; };
	cu.buy = [&](int prof, int f, int item) {
		const int g = cu.price(f, item);
		if (g <= 0 || prof < 0 || prof >= looks::PROFILES || f < 0 || f >= VF4_FIGHTERS || item <= 0 || item > 255) return false;
		unlocks::Profile &up = unl.profiles[size_t(prof)];
		if (up.money < g || up.fighters[size_t(f)].owned.test(size_t(item))) return false;
		up.money -= g;
		up.fighters[size_t(f)].owned.set(size_t(item));
		unl_dirty = cfg_dirty = true;
		share_looks();   // (what's earned goes with the looks: the card's and online's)
		fprintf(stderr, "shop: profile %d bought fighter %d's item %d for %d G, %lld G left\n", prof + 1, f, item, g, up.money);
		return true;
	};
	}
	// (none: the fighter alone, in the dojo's light, the plainest; Preview::alone)
	auto preview_stage = [&](int s) {
		if (!preview) return;
		preview->alone(s < 0);
		preview->stage(s < 0 ? 16 : s);
	};
	cu.stage_changed = [&](int s) {
		cfg.customize_stage = s;
		cfg_dirty = true;
		preview_stage(s);
	};
	// (the game sets the camera's height and aim itself, at the hips on most versions: nearer than PICTURE_AT the picture
	// is enlarged instead, the height the point of it at the box's middle (0 its top, 1 its foot), so the head and the
	// shoes are always there to be seen)
	float preview_zoom = 1, preview_mid = 0.5f, preview_side = 0, preview_shown = 1;
	int preview_detail = 2;              // (the preview's drawing scale now: Preview::detail)
	uint64_t preview_detail_at = 0;      // (when a scale at least that was last wanted: it's lowered a second later)
	bool preview_detail_fixed = false;   // (VF4PLAY_PREVIEW_SCALE: a test's own, left as set)
	cu.camera = [&](float yaw, float d, float h) {
		preview_zoom = d < customise::PICTURE_AT ? customise::PICTURE_AT / d : 1;
		preview_mid = h;
		if (preview) preview->camera(yaw, std::max(d, customise::PICTURE_AT), 0);
	};
	cu.shown = [&] { return preview_shown; };
	cu.status = [&] {
		if (!preview) return 3;
		switch (preview->state())
		{
		case vf4preview::Preview::State::showing: return 2;
		case vf4preview::Preview::State::failed: return 3;
		default: return preview_seq ? 1 : 0;
		}
	};
	cu.picture = [&](SDL_Renderer *r, const SDL_FRect &box) {
		preview_drawn = SDL_GetTicks();
		if (swatch_book && swatch_book->done() != swatch_done)   // (new swatches: the chips made again)
		{
			swatch_done = swatch_book->done();
			menu.redraw_at(SDL_GetTicks());   // (made again at the next frame's start: this is inside the menu's drawing)
		}
		if (const int st = cu.status(); st != preview_said)   // (the state shown by the screen's text: made again)
		{
			preview_said = st;
			menu.redraw_at(SDL_GetTicks());
		}
		if (!preview) return;
		preview->hold(false);
		preview->pictures(1);   // (the game's own, smooth motion or not: in-betweens here cost a PC as much again)
		int w = 0, h = 0;
		std::shared_ptr<void> sf;
		if (preview->picture(preview_px, w, h, preview_seq, &sf))
		{
			if (sf)
			{
				if (preview_tex && !preview_surf) SDL_DestroyTexture(preview_tex);
				preview_surf = std::move(sf);
				preview_tex = surf_texture(*static_cast<Surf *>(preview_surf.get()));
				preview_w = w;
				preview_h = h;
			}
			else if (!preview_tex || preview_surf || w != preview_w || h != preview_h)
			{
				drop_preview_tex();
				preview_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
				SDL_SetTextureScaleMode(preview_tex, SDL_SCALEMODE_LINEAR);
				preview_w = w;
				preview_h = h;
			}
			if (preview_tex && !preview_surf) SDL_UpdateTexture(preview_tex, nullptr, preview_px.data(), w * 4);
			preview_new++;
			if (static FILE *dump = getenv("VF4PLAY_PREVIEW_DUMP") ? fopen(getenv("VF4PLAY_PREVIEW_DUMP"), "wb") : nullptr; dump && !preview_surf)
			{   // (test: each new picture, sampled to 160 x 100 grey, with its time in microseconds)
				const uint64_t us = SDL_GetTicksNS() / 1000;
				fwrite(&us, 8, 1, dump);
				for (int y = 0; y < 100; y++)
					for (int x = 0; x < 160; x++)
					{
						const uint32_t c = preview_px[size_t(y * h / 100) * w + size_t(x * w / 160)];
						const uint8_t g = uint8_t(((c & 255) + ((c >> 8) & 255) * 2 + ((c >> 16) & 255)) / 4);
						fwrite(&g, 1, 1, dump);
					}
				fflush(dump);
			}
		}
		static const bool test_log = getenv("VF4PLAY_TEST_LOG") != nullptr;   // (read once: this runs every frame)
		if (test_log)   // (test: the screen's draws and the preview's new pictures, every 2 s)
		{
			preview_draws++;
			const uint64_t now = SDL_GetTicks();
			if (!preview_since) preview_since = now;
			if (now - preview_since >= 2000)
			{
				fprintf(stderr, "(test) customize: %.1f draws and %.1f new pictures a second (%d a field)\n", preview_draws * 1000.0 / (now - preview_since),
				        preview_new * 1000.0 / (now - preview_since), a_pictures.load());
				preview_since = now, preview_draws = 0, preview_new = 0;
			}
		}
		const int st = cu.status();
		// the picture fills the window, under the screen's panel (Skyrim's character screen), the fighter in the middle of
		// the box left open for them; the box is the element "picture"
		int ow = 0, oh = 0;
		SDL_GetCurrentRenderOutputSize(r, &ow, &oh);
		const SDL_FRect win{0, 0, float(ow), float(oh)};
		const float fx = box.x + box.w / 2, fy = box.y + box.h / 2;   // (where the fighter's shown)
		const float spin_r = box.h * 0.045f, spin_w = std::max(3.0f, box.h * 0.008f);
		if (!preview_tex)   // (the first boot: a spinner over the box's "Getting the fighter ready", on the screen's dark)
		{
			preview_shown = win.h > 0 ? box.h / win.h : 1;   // (till a picture's here: as one of the window's shape would be)
			SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
			SDL_SetRenderDrawColor(r, 11, 16, 38, 255);
			SDL_RenderFillRect(r, &win);
			if (st < 2) draw_spinner(r, fx, box.y + box.h * 0.43f, spin_r, spin_w);
			return;
		}
		// the picture as large as covers the window (its shape the window's, near enough), then nearer than PICTURE_AT
		// enlarged, the point of it the height names at the box's middle
		// (only the part of it crop() says: its bottom middle, where the version sets the camera's height itself)
		const float c = preview ? std::clamp(preview->crop(), 0.5f, 1.0f) : 1;
		// (sharp when enlarged: drawn with about 0.6 of a pixel of it a pixel of the screen, 2 to 4 times the game's 480
		// lines (3 to 6 till rc6: a 16:9 picture of 6 is 59 MB, and a few are on their way at once); raised at once, lowered a second after)
		if (preview && !preview_detail_fixed)
		{
			const int want = std::clamp(int(std::ceil(win.h * preview_zoom * 0.6f / (480 * c))), 2, 4);
			const uint64_t now = SDL_GetTicks();
			if (want > preview_detail || (want < preview_detail && now - preview_detail_at > 1000)) { preview_detail = want; preview->detail(want); }
			if (want >= preview_detail) preview_detail_at = now;
		}
		const float pw = preview_w * c, ph = preview_h * c;
		const SDL_FRect src{(preview_w - pw) / 2, preview_h - ph, pw, ph};
		const float cover = std::max(win.w / pw, win.h / ph) * preview_zoom;
		const float dw = pw * cover, dh = ph * cover;
		// (the fighter's in the picture where across() put them, in the middle up and down)
		const float px = pw / 2 * (1 + preview_side);
		float dx = fx - px * cover, dy = fy - preview_mid * dh;
		preview_shown = box.h / (ph * std::max(win.w / pw, win.h / ph));
		if (getenv("VF4PLAY_TEST_LOG")) { static float said = -1; if (said != preview_mid) { said = preview_mid; fprintf(stderr, "(test) picture: win %.0fx%.0f box %.0f,%.0f %.0fx%.0f pic %.0fx%.0f zoom %.2f mid %.3f shown %.3f dh %.0f dy %.0f\n", win.w, win.h, box.x, box.y, box.w, box.h, pw, ph, preview_zoom, preview_mid, preview_shown, dh, std::min(0.0f, std::max(dy, win.h - dh))); } }
		dx = std::min(0.0f, std::max(dx, win.w - dw));   // (not std::clamp: at zoom 1 win - d can round a hair above 0)
		dy = std::min(0.0f, std::max(dy, win.h - dh));
		const SDL_FRect dst{dx, dy, dw, dh};
		SDL_RenderTexture(r, preview_tex, &src, &dst);
		// the fighter's place across the picture, for the camera: where fx falls in it at zoom 1
		{
			const float c1 = std::max(win.w / pw, win.h / ph);
			const float want = std::clamp((fx - (win.w - pw * c1) / 2) / (pw * c1) * 2 - 1, -0.9f, 0.9f);
			if (want != preview_side) { preview_side = want; preview->across(want); }
		}
		static const bool no_spinner = getenv("VF4PLAY_NO_SPINNER") != nullptr;   // (test: a recording, the last picture held as it is)
		if (st < 2 && !no_spinner)   // (a change on its way: the last picture dimmed, a spinner over it, so it never looks stuck)
		{
			SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
			SDL_SetRenderDrawColor(r, 6, 10, 24, 70);   // (light: a change tried on, often, shouldn't feel like a hang)
			SDL_RenderFillRect(r, &win);
			draw_spinner(r, fx, fy, spin_r, spin_w);
		}
	};
	// (started with the main menu, so it's ready, or nearly, by the time Customise opens: its boot takes 8-10 s)
	auto start_preview = [&] {
		if (!vf4_custom_supported(*board)) return;
		preview_wanted = SDL_GetTicks();
		// (the time it holds the menu up, in the test log: the version's loaded on the preview's own thread, a few ms)
		struct Said { uint64_t t0 = SDL_GetTicksNS(); ~Said() { if (getenv("VF4PLAY_TEST_LOG")) fprintf(stderr, "(test) start_preview took %.1f ms\n", (SDL_GetTicksNS() - t0) / 1e6); } } said;
		if (!preview || preview_zip != zip)
		{
			fprintf(stderr, "customize: the fighter's board started\n");
			preview.reset();
			preview_seq = 0;
			auto pv = std::make_unique<vf4preview::Preview>();
			pv->looked_at = true;
			// (its start kept for the next time, for this build and these files alone; a build from changed sources says the
			// same of itself each time: not kept)
			if (!strstr(VF4_VERSION, "dirty") || getenv("VF4PLAY_TEST_KEEP_START"))
			{
				pv->keep_file = game_dir + "/customize.bin";
				pv->keep_key = Config::BUILD;
				std::error_code ec;
				for (const std::string &f : {zip, games::folder_of(zip) + "naomi2.zip", board->cart.gdrom ? naomi2::gdrom_disc_path(zip) : std::string()})
					if (!f.empty())
					{
						const auto path = std::filesystem::u8path(f);
						const auto size = std::filesystem::file_size(path, ec);
						const auto when = std::filesystem::last_write_time(path, ec).time_since_epoch().count();
						pv->keep_key += "|" + f + "|" + std::to_string(size) + "|" + std::to_string((long long)when);
					}
			}
			pv->scale = preview_detail = 2;   // (raised for close views: Preview::detail)
			if (const char *sc = getenv("VF4PLAY_PREVIEW_SCALE")) pv->scale = std::clamp(atoi(sc), 1, 12), preview_detail_fixed = true;   // (test: big shots drawn larger, made smaller on the screen)
			{   // (the window's shape, the picture filling it behind the screen's panel)
				int ww = 0, wh = 0;
				SDL_GetWindowSizeInPixels(win, &ww, &wh);
				pv->shape = ww > 0 && wh > 0 ? shape_nearest(float(ww) / wh) : SHAPE_16_9;
			}
			// (drawn on the window's own device, shown from there. VF4PLAY_PREVIEW_COPY=1: copied out and up again, as rc6)
			if (shared_gpu && a_metal && !getenv("VF4PLAY_PREVIEW_COPY"))
			{
				pv->gpu_device = shared_gpu;
				pv->make_surface = [&](int w, int h) -> std::shared_ptr<void> { return make_surf(w, h); };
				pv->texture_of = [](void *sf) -> void * { return static_cast<Surf *>(sf)->t; };
			}
			std::string err;
			if (pv->open(zip, err))
			{
				preview = std::move(pv), preview_zip = zip;
				preview_stage(cfg.customize_stage);   // (Customize's stage, before the first picture's asked for)
				ensure_swatches();
			}
			else fprintf(stderr, "customise: no preview (%s)\n", err.c_str());
			if (preview) preview->hold(true);
		}
	};
	auto open_customise = [&] {
		if (!vf4_custom_supported(*board)) return;
		start_preview();
		cu.in_game = [&](int f) { return f < 14 || (std::string(ver->set) != "vf4" && std::string(ver->set) != "vf4cart"); };   // (Goh and Brad: not the first VF4's)
		cu.items_work = vf4_custom_items_work(*board);   // (the carts have no item models)
		cu.colours = vf4_custom_colours(*board);
		cu.vf1 = vf4_custom_vf1(*board);
		cu.moves = vf4_custom_moves(*board);
		cu.hair_eyes = vf4_custom_hair_eyes(*board);
		cu.own_colours = vf4_custom_own_colours(*board);
		cu.own_hair_eyes = vf4_custom_own_eyes(*board);
		cu.stages.clear();
		if (vf4_stage_at(*board))
			for (const Vf4Stage &st : vf4_stages())
				if (st.number != 18) cu.stages.push_back(st.number);   // (the VIP room: a versus doesn't set it up, it draws garbage)
		if (std::find(cu.stages.begin(), cu.stages.end(), cfg.customize_stage) == cu.stages.end()) cfg.customize_stage = -1;
		cu.stage = cfg.customize_stage;
		preview_said = -1;
		menu.push(customise::page(cu));
	};
	auto game_page = [&] {
		menu_page p{tr::P_GAME, "", {}};
		p.items.push_back({tr::G_LANGUAGE, tr::G_LANGUAGE_HELP,
		                   [&] {
			                   const tr::choice c = language_choice();
			                   return c.automatic() ? tr::fill(tr::LANG_AUTO_IS, {{"lang", tr::info(tr::system()).name}}) : tr::choice_name(c);
		                   },
		                   [&](int d) { set_language(tr::step(language_choice(), d)); }});
		p.items.push_back({tr::G_PLAY_STYLE, tr::G_PLAY_STYLE_HELP, [&] { return std::string(cfg.arcade ? tr::G_ARCADE : tr::G_PC); },
		                   [&](int) { cfg.arcade = !cfg.arcade; cfg_dirty = true; restart_game(); }});   // (the boot and coins: from the start)
		p.items.push_back({tr::G_CABINET, tr::G_CABINET_HELP, [&] { return std::string(cfg.cabinet == 1 ? tr::G_CABINET_1 : tr::G_CABINET_2); },
		                   [&](int) { cfg.cabinet = cfg.cabinet == 1 ? 2 : 1; cfg_dirty = true; restart_game(); }});   // (the BIOS reads it as it boots)
		p.items.push_back({tr::G_RED_FACE, tr::G_RED_FACE_HELP, [&] { return on_off(cfg.red_face); },
		                   [&](int) { cfg.red_face = !cfg.red_face; a_red_face = cfg.red_face; cfg_dirty = true; }});
		for (int pl = 0; pl < 2; pl++)   // (whose saved looks each player wears)
			p.items.push_back({pl ? tr::G_LOOKS_P2 : tr::G_LOOKS_P1, tr::G_LOOKS_HELP,
			                   [&, pl] { return profile_shown(pl); },
			                   [&, pl](int d) { step_profile(pl, d); looks_dirty = cfg_dirty = true; share_looks(); }});
		p.items.push_back({tr::G_ONLINE_PROFILE, tr::G_ONLINE_PROFILE_HELP,   // (any profile: online uses only one, never two players' at once)
		                   [&] { return cfg.online_profile < 0 ? std::string(tr::get(tr::G_ONLINE_PROFILE_P1)) : book.profiles[size_t(std::clamp(cfg.online_profile, 0, looks::PROFILES - 1))].name; },
		                   [&](int d) { cfg.online_profile = (cfg.online_profile + 1 + (d < 0 ? looks::PROFILES : 1)) % (looks::PROFILES + 1) - 1; cfg_dirty = true; online_stale = true; }});
		p.items.push_back({tr::G_RESET, tr::G_RESET_HELP, {}, {}, [&] { restart_game(); }});
		p.items.push_back({tr::G_VERSION, tr::G_VERSION_HELP, [&] { return std::string(ver->name); },
		                   [&](int) { open_versions(); }, [&] { open_versions(); }});
		p.items.push_back({tr::G_ADD_VERSION, tr::G_ADD_VERSION_HELP,
		                   [&] { return add_pick ? std::string(tr::G_CHOOSING) : std::string(); }, {},
		                   [&] {
			                   if (add_pick) return;
			                   add_error.clear();
			                   add_pick = std::make_unique<ZipPick>();
			                   static std::string filter_name;
			                   filter_name = tr::G_ZIP_FILTER;
			                   static SDL_DialogFileFilter filters[] = {{"", "zip"}};
			                   filters[0].name = filter_name.c_str();
			                   SDL_ShowOpenFileDialog([](void *ud, const char *const *list, int) {
				                   auto *c = static_cast<ZipPick *>(ud);
				                   if (!list) c->failed = true;
				                   else for (; *list; list++) c->files.push_back(*list);
				                   c->done.store(true, std::memory_order_release);
			                   }, add_pick.get(), win, filters, 1, nullptr, false);
		                   }});
		p.items.back().below = [&] { return add_error; };
		p.items.push_back({tr::G_LOG, tr::G_LOG_HELP, [&] { return on_off(cfg.log); }, [&](int) { cfg.log = !cfg.log; cfg_dirty = true; },
		                   [&] { cfg.log = !cfg.log; cfg_dirty = true; }});
		if (update_check::AVAILABLE) {   // (Off: no request at all; the main page's line gone at once, the pages made again as a language change's)
			auto flip = [&] { cfg.update_check = !cfg.update_check; cfg_dirty = true; if (menus_relabelled) menus_relabelled(); };
			p.items.push_back({tr::G_UPDATES, tr::G_UPDATES_HELP, [&] { return on_off(cfg.update_check); }, [flip](int) { flip(); }, flip});
		}
		p.items.push_back(back_item());
		return p;
	};
	auto arcade_page = [&] {
		menu_page p{tr::P_ARCADE, "", {}};
		if (!arcade_changed) arcade_have = vf4_settings_read(*board, arcade_set);
		if (!arcade_have)
			p.items.push_back({tr::A_NOT_YET, "", {}, {}, {}, true});
		else
		{
			auto choice = [&](tr::text label, const std::string &help, Setting k, std::function<std::string(int)> name) {
				p.items.push_back({label, help,
				                   [&, k, name] {
					                   const int v = arcade_set[k];
					                   return v < SETTING_RANGE[k].lo || v > SETTING_RANGE[k].hi ? std::string("-") : name(v);
				                   },
				                   [&, k](int d) {
					                   const int v = arcade_set[k], lo = SETTING_RANGE[k].lo, hi = SETTING_RANGE[k].hi;
					                   if (v < lo || v > hi) return;
					                   const int n = std::clamp(v + d, lo, hi);
					                   if (n != v) { arcade_set[k] = n; arcade_changed = true; }
				                   }});
			};
			static const tr::text LEVEL[] = {tr::A_VERY_EASY, tr::A_EASY, tr::A_NORMAL, tr::A_HARD, tr::A_VERY_HARD};
			auto num = [](int n) { return std::to_string(n); };
			auto energy = [](int v) { return std::to_string(180 + 20 * v); };
			choice(tr::A_DIFFICULTY, tr::A_DIFFICULTY_HELP, ENEMY_LEVEL, [](int v) { return std::string(LEVEL[v]); });
			choice(tr::A_ROUNDS_CPU, tr::A_ROUNDS_CPU_HELP, MATCH_1P, num);
			choice(tr::A_ROUNDS_VS, tr::A_ROUNDS_VS_HELP4, MATCH_VS, num);
			choice(tr::A_ENERGY_CPU, tr::A_ENERGY_CPU_HELP, ENERGY_1P, energy);
			choice(tr::A_ENERGY_VS, tr::A_ENERGY_VS_HELP, ENERGY_VS, energy);
			choice(tr::A_TIME_LIMIT, tr::A_TIME_LIMIT_HELP, TIME_LIMIT,
			       [](int v) { return tr::fill(tr::N_SECONDS, {{"n", std::to_string(30 + 15 * v)}}); });
			choice(tr::A_TIME_VS, tr::A_TIME_VS_HELP, TIME_VS,
			       [](int v) { return tr::fill(tr::N_SECONDS, {{"n", std::to_string(30 + 15 * v)}}); });
			choice(tr::A_STAGE_PICK, tr::A_STAGE_PICK_HELP, STAGE_SELECT,
			       [](int v) { return std::string(v ? tr::A_SELECTIVE : tr::A_RANDOM); });
			choice(tr::A_CONTINUE, tr::A_CONTINUE_HELP, CONTINUE, [&](int v) { return on_off(v == 0); });
			choice(tr::A_VS_FINISH, tr::A_VS_FINISH_HELP, VS_FINISH, [](int v) {
				return v == 0 ? std::string(tr::OFF) : v == 1 ? std::string(tr::N_ONE_WIN) : tr::fill(tr::N_WINS, {{"n", std::to_string(v)}});
			});
		}
		// Country, as VF3's (its row last of the game's settings): the region's BIOS; offline only (an online match is
		// Export's on both sides), so not while one's on
		{
			static const tr::text COUNTRY[] = {tr::A_JAPAN, tr::A_USA, tr::A_EXPORT};
			// (shown as played: Evolution's cart's Japan is Export there, the setting kept for the other versions till changed)
			auto shown = [&] { return no_japan && region_want == RomSet::JAPAN ? int(RomSet::EXPORT) : region_want; };
			p.items.push_back({tr::A_COUNTRY, tr::A_COUNTRY_HELP,
			                   [shown] { return std::string(COUNTRY[std::clamp(shown(), 0, int(RomSet::REGIONS) - 1)]); },
			                   [&, shown](int d) {
				                   if (match_on || nvram_away) return;
				                   const int n = std::clamp(shown() + d, no_japan ? int(RomSet::USA) : 0, int(RomSet::REGIONS) - 1);
				                   // (back on what's played now: the setting as it was, no restart, a Japan kept for the others)
				                   if (n != shown()) region_want = n == region_played() ? cfg.region : n;
			                   }});
		}
		p.note = tr::A_RESTART_NOTE;
		// Service menu, as VF1-VF3's: the arcade's test menu (the test button, once the game is past its boot), driven
		// with Down and Start
		p.items.push_back({tr::A_SERVICE, tr::A_SERVICE_HELP, {}, {}, [&] { p_paused = false; menu.close(); sync_sound(); test_pending = true; }});
		p.items.push_back(back_item());
		return p;
	};

	// Controls, as VF1-VF3 Recomp's: each player's pad, keys, pad buttons, and second ones
	auto pad_name = [&](int p) {
		const std::string &c = cfg.ctl[p].pad_choice;
		const char *nm = pads[p] ? SDL_GetGamepadName(pads[p]) : nullptr;
		std::string now = pads[p] ? (nm && *nm ? nm : tr::CTL_GAMEPAD.c_str()) : "";
		if (c == "none") return std::string(tr::CTL_NONE);
		if (c == "auto") return now.empty() ? std::string(tr::CTL_ANY_PAD_NONE) : tr::fill(tr::CTL_ANY_PAD, {{"pad", now}});
		return now.empty() ? std::string(tr::CTL_CHOSEN_PAD_GONE) : now;
	};
	auto cycle_pad = [&](int p, int d) {
		std::vector<std::string> opts = {"auto"};
		int n = 0;
		SDL_JoystickID *ids = SDL_GetGamepads(&n);
		for (int i = 0; i < n; i++)   // (two of the same model once: Right stopped at the second for good)
			if (std::string g = joystick_guid(ids[i]); std::find(opts.begin(), opts.end(), g) == opts.end()) opts.push_back(std::move(g));
		SDL_free(ids);
		opts.push_back("none");
		auto it = std::find(opts.begin(), opts.end(), cfg.ctl[p].pad_choice);
		int i = it == opts.end() ? 0 : int(it - opts.begin());
		cfg.ctl[p].pad_choice = opts[wrap(i + d, int(opts.size()))];
		if (cfg.ctl[p].pad_choice != "auto" && cfg.ctl[p].pad_choice != "none" && cfg.ctl[1 - p].pad_choice == cfg.ctl[p].pad_choice)
			cfg.ctl[1 - p].pad_choice = "auto";
		cfg_dirty = true;
		open_pads();
	};
	auto key_of = [&](int p, int slot, int a) -> SDL_Scancode & { return slot ? cfg.ctl[p].key2[a] : cfg.ctl[p].key[a]; };
	auto pad_of = [&](int p, int slot, int a) -> int & { return slot ? cfg.ctl[p].pad2[a] : cfg.ctl[p].pad[a]; };
	std::function<menu_page(int, int, bool)> keys_page = [&](int p, int slot, bool combos) {
		menu_page pg{combos ? tr::CTL_COMBOS : slot ? (p ? tr::P_P2_KEYBOARD2 : tr::P_P1_KEYBOARD2) : (p ? tr::P_P2_KEYBOARD : tr::P_P1_KEYBOARD), "", {}};
		for (int a = 0; a < C_COUNT; a++)
		{
			const bool combo = a >= C_GUARD_PUNCH && a <= C_ALL_THREE;
			if (!combos && a == C_GUARD_PUNCH)
				pg.items.push_back({tr::CTL_COMBOS,
				                    tr::fill(tr::CTL_COMBOS_HELP, {{"list", listed({control_name(C_GUARD_PUNCH), control_name(C_PUNCH_KICK),
				                                                                     control_name(C_GUARD_KICK), control_name(C_ALL_THREE)})}}),
				                    {}, {}, [&, p, slot] { menu.push(keys_page(p, slot, true)); }});
			if (combo != combos) continue;
			pg.items.push_back({control_name(a), a == C_COIN ? tr::CTL_KEY_HELP_COIN : a == C_MENU ? tr::CTL_KEY_HELP_MENU : tr::CTL_KEY_HELP,
			                    [&, p, slot, a] { return key_name(key_of(p, slot, a)); }, {},
			                    [&, p, slot, a] {
				                    menu.capture(tr::fill(p ? tr::CTL_PRESS_KEY_P2 : tr::CTL_PRESS_KEY_P1, {{"control", control_name(a)}}),
				                                 [&, p, slot, a](const SDL_Event &e) {
					                                 if (e.type != SDL_EVENT_KEY_DOWN) return false;
					                                 const SDL_Scancode k = e.key.scancode == SDL_SCANCODE_BACKSPACE || e.key.scancode == SDL_SCANCODE_DELETE
					                                                            ? SDL_SCANCODE_UNKNOWN : e.key.scancode;
					                                 // (as VF1-VF3's: the system's keys and the cabinet's own)
					                                 static const SDL_Scancode RESERVED[] = {SDL_SCANCODE_P, SDL_SCANCODE_TAB, SDL_SCANCODE_F2, SDL_SCANCODE_F3,
					                                                                         SDL_SCANCODE_F4, SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F9,
					                                                                         SDL_SCANCODE_F11, SDL_SCANCODE_F12, SDL_SCANCODE_5, SDL_SCANCODE_6,
					                                                                         SDL_SCANCODE_9};
					                                 for (SDL_Scancode r : RESERVED) if (k == r) return false;
					                                 // (a key does one thing: taken from wherever else it was)
					                                 if (k)
						                                 for (auto &c : cfg.ctl)
						                                 {
							                                 for (auto &x : c.key) if (x == k) x = SDL_SCANCODE_UNKNOWN;
							                                 for (auto &x : c.key2) if (x == k) x = SDL_SCANCODE_UNKNOWN;
						                                 }
					                                 key_of(p, slot, a) = k;
					                                 cfg_dirty = true;
					                                 return true;
				                                 });
			                    },
			                    false, [&, p, slot, a] { key_of(p, slot, a) = SDL_SCANCODE_UNKNOWN; cfg_dirty = true; }});
		}
		pg.items.push_back(back_item());
		return pg;
	};
	auto pad_buttons_page = [&](int p, int slot) {
		menu_page pg{slot ? (p ? tr::P_P2_PAD2 : tr::P_P1_PAD2) : (p ? tr::P_P2_PAD : tr::P_P1_PAD), "", {}};
		for (int a = C_GUARD; a < C_COUNT; a++)
			pg.items.push_back({control_name(a), a == C_COIN ? tr::CTL_PADB_HELP_COIN : a == C_MENU ? tr::CTL_PADB_HELP_MENU : tr::CTL_PADB_HELP,
			                    [&, p, slot, a] { return pad_label(pad_of(p, slot, a)); }, {},
			                    [&, p, slot, a] {
				                    const bool view_ok = a >= C_COIN && !slot;
				                    menu.capture(tr::fill(view_ok ? (p ? tr::CTL_PRESS_PAD_P2 : tr::CTL_PRESS_PAD_P1)
				                                                  : (p ? tr::CTL_PRESS_PAD_VIEW_P2 : tr::CTL_PRESS_PAD_VIEW_P1),
				                                          {{"control", control_name(a)}}),
				                                 [&, p, slot, a, view_ok](const SDL_Event &e) {
					                                 int code = PAD_NONE;
					                                 if (e.type == SDL_EVENT_KEY_DOWN)
					                                 {
						                                 if (e.key.scancode != SDL_SCANCODE_DELETE && e.key.scancode != SDL_SCANCODE_BACKSPACE) return false;
						                                 pad_of(p, slot, a) = PAD_NONE;
						                                 cfg_dirty = true;
						                                 return true;
					                                 }
					                                 if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
					                                 {
						                                 if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK && !view_ok) return true;
						                                 code = e.gbutton.button;
					                                 }
					                                 else if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.value > 16000 &&
					                                          (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
						                                 code = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? PAD_LT : PAD_RT;
					                                 else
						                                 return false;
					                                 for (int b = C_GUARD; b < C_COUNT; b++)
					                                 {
						                                 if (cfg.ctl[p].pad[b] == code) cfg.ctl[p].pad[b] = PAD_NONE;
						                                 if (cfg.ctl[p].pad2[b] == code) cfg.ctl[p].pad2[b] = PAD_NONE;
					                                 }
					                                 pad_of(p, slot, a) = code;
					                                 cfg_dirty = true;
					                                 return true;
				                                 });
			                    },
			                    false, [&, p, slot, a] { pad_of(p, slot, a) = PAD_NONE; cfg_dirty = true; }});
		pg.items.push_back(back_item());
		return pg;
	};
	// Set up buttons (VF1-VF3 Recomp's): each of the game's controls asked for in turn, read from the pad's own joystick
	// (its buttons, hats and axes as they are, not through its mapping), and a mapping made of them for its GUID (as
	// SDL's database's): the directions the d-pad, Guard Punch Kick on X A B (the Pad buttons' defaults, set back to
	// them) and Start, Menu on View, the buttons left over LB RB LT RT and the rest (for the combinations), a pad's left
	// stick kept where it rests in the middle and wasn't pressed for something else. Kept in settings.ini (pad_mapping).
	// Esc stops; Delete skips one (a stick without it); 10 s with nothing pressed stops too.
	struct setup_step { const char *name, *target; int action; };
	static const setup_step SETUP_STEPS[] = {
		{"Up", "dpup", -1}, {"Down", "dpdown", -1}, {"Left", "dpleft", -1}, {"Right", "dpright", -1},
		{"Guard", "x", C_GUARD}, {"Punch", "a", C_PUNCH}, {"Kick", "b", C_KICK},
		{"Start", "start", C_START}, {"Menu (View or Select; Start again if it has none)", "back", -1}};
	constexpr int N_SETUP = int(sizeof SETUP_STEPS / sizeof SETUP_STEPS[0]);
	constexpr int SETUP_START = N_SETUP - 2, SETUP_FIRST_BUTTON = 4;   // (Start's step, Menu after it; Guard's the first button's)
	static_assert(N_SETUP == 9, "SETUP_START, SETUP_FIRST_BUTTON and CODE below follow SETUP_STEPS");
	struct
	{
		int player = -1;            // the player whose pad's being set up (-1: none)
		SDL_Joystick *joy = nullptr;
		int step = 0;
		bool wait_release = true;   // (the press before, or the button that chose Set up buttons, let go first)
		uint64_t since = 0;         // (SDL_GetTicks: the prompt's, for its time out)
		bool skip = false;          // (Delete: this one skipped)
		std::vector<std::string> got;   // each prompt's input, as a mapping has it ("b3", "h0.1", "-a1"; empty: skipped)
		std::vector<Sint16> rest;   // the axes as they were at the start (a trigger's rest is one end)
		std::string orig;           // the pad's mapping before (what of it isn't pressed for something else is kept)
	} setup;
	auto setup_end = [&] {
		if (setup.joy) SDL_CloseJoystick(setup.joy);
		setup.joy = nullptr;
		setup.player = -1;
	};
	auto setup_prompt = [&] {
		const int p = setup.player;
		static const tr::text SETUP_NAMES[] = {tr::CTL_UP, tr::CTL_DOWN, tr::CTL_LEFT, tr::CTL_RIGHT, tr::CTL_GUARD, tr::CTL_PUNCH, tr::CTL_KICK,
		                                       tr::CTL_START, tr::SETUP_MENU_STEP};
		static_assert(sizeof SETUP_NAMES / sizeof SETUP_NAMES[0] == N_SETUP, "a name for each of SETUP_STEPS");
		menu.capture(tr::fill(tr::SETUP_PRESS, {{"button", SETUP_NAMES[setup.step]}, {"player", std::to_string(p + 1)},
		                                        {"n", std::to_string(setup.step + 1)}, {"of", std::to_string(N_SETUP)}}),
		             [&](const SDL_Event &e) {   // (the pad's own events are swallowed meanwhile: what counts is read in setup_poll)
			             if (e.type == SDL_EVENT_KEY_DOWN && (e.key.scancode == SDL_SCANCODE_DELETE || e.key.scancode == SDL_SCANCODE_BACKSPACE)) setup.skip = true;
			             return false;
		             },
		             [&] { setup_end(); fprintf(stderr, "set up buttons: stopped\n"); });
	};
	auto setup_start = [&](int p) {
		if (!pads[p]) { menu.toast(tr::SETUP_NO_PAD); return; }
		setup_end();
		setup.joy = SDL_OpenJoystick(SDL_GetGamepadID(pads[p]));   // (a reference of its own: pads are opened again as they come and go)
		if (!setup.joy) { menu.toast(tr::SETUP_UNREADABLE); return; }
		setup.player = p;
		setup.step = 0;
		setup.wait_release = true;
		setup.skip = false;
		setup.since = SDL_GetTicks();
		setup.got.clear();
		setup.rest.clear();
		if (char *om = SDL_GetGamepadMapping(pads[p])) { setup.orig = om; SDL_free(om); } else setup.orig.clear();
		for (int a = 0; a < SDL_GetNumJoystickAxes(setup.joy); a++) setup.rest.push_back(SDL_GetJoystickAxis(setup.joy, a));
		fprintf(stderr, "set up buttons: player %d, %s (%s): %d buttons, %d hats, %d axes\n", p + 1, SDL_GetJoystickName(setup.joy),
		        joystick_guid(SDL_GetJoystickID(setup.joy)).c_str(), SDL_GetNumJoystickButtons(setup.joy), SDL_GetNumJoystickHats(setup.joy),
		        SDL_GetNumJoystickAxes(setup.joy));
		setup_prompt();
	};
	auto forget_mapping = [&](const std::string &guid) {   // (settings.ini's pad_mapping for that GUID: true if there was one)
		auto &all = cfg.pad_mappings;
		const size_t was = all.size();
		all.erase(std::remove_if(all.begin(), all.end(), [&](const std::string &o) { return o.compare(0, o.find(','), guid) == 0; }), all.end());
		return all.size() != was;
	};
	auto setup_finish = [&] {
		SDL_Joystick *j = setup.joy;
		const int p = setup.player;
		const std::string guid = joystick_guid(SDL_GetJoystickID(j));
		std::string m = guid + "," + mapping_name(SDL_GetJoystickName(j)) + ",";
		std::set<std::string> targets, sources;   // (what's mapped, and from what: an axis without its sign)
		auto source = [](std::string v) {
			if (v.size() > 1 && (v[0] == '+' || v[0] == '-')) v.erase(0, 1);
			if (!v.empty() && v.back() == '~') v.pop_back();
			return v;
		};
		auto add = [&](const std::string &t, const std::string &v) { m += t + ":" + v + ","; targets.insert(t); sources.insert(source(v)); };
		for (size_t i = 0; i < setup.got.size(); i++)
			if (!setup.got[i].empty()) add(SETUP_STEPS[i].target, setup.got[i]);
		// the pad's own mapping where it doesn't clash: a pad's triggers, sticks and the rest kept as they were
		for (size_t at = setup.orig.find(',', setup.orig.find(',') + 1); at != std::string::npos && at + 1 < setup.orig.size();)
		{
			const size_t end = setup.orig.find(',', at + 1);
			const std::string f = setup.orig.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
			at = end;
			const size_t colon = f.find(':');
			if (colon == std::string::npos || f.compare(0, colon, "platform") == 0 || f.compare(0, colon, "crc") == 0) continue;
			const std::string t = f.substr(0, colon), v = f.substr(colon + 1);
			if (!targets.count(t) && !sources.count(source(v))) add(t, v);
		}
		if (!targets.count("leftx") && !sources.count("a0") && !sources.count("a1") && setup.rest.size() >= 2 &&
		    std::abs(int(setup.rest[0])) < 8000 && std::abs(int(setup.rest[1])) < 8000)
		{
			add("leftx", "a0");
			add("lefty", "a1");
		}
		static const char *const EXTRA[] = {"leftshoulder", "rightshoulder", "lefttrigger", "righttrigger", "y", "misc1", "paddle1", "paddle2", "paddle3", "paddle4"};
		size_t x = 0;
		for (int b = 0; b < SDL_GetNumJoystickButtons(j); b++)
		{
			if (sources.count("b" + std::to_string(b))) continue;
			while (x < std::size(EXTRA) && targets.count(EXTRA[x])) x++;
			if (x == std::size(EXTRA)) break;
			add(EXTRA[x], "b" + std::to_string(b));
		}
		setup_end();
		menu.end_capture();
		// (a mapping given before ours with more say, as Steam's SDL_GAMECONTROLLERCONFIG, keeps its place: not taken)
		const int added = SDL_AddGamepadMapping(m.c_str());
		char *now = added < 0 ? nullptr : SDL_GetGamepadMappingForGUID(SDL_StringToGUID(guid.c_str()));
		const std::string body = m.substr(guid.size() + 1, m.size() - guid.size() - 2);   // (the name and the fields, no last comma)
		const bool taken = now && std::string(now).find(body) != std::string::npos;
		if (now) SDL_free(now);
		if (!taken)
		{
			fprintf(stderr, "set up buttons: the mapping wasn't taken (%s): %s\n", added < 0 ? SDL_GetError() : "another, from Steam or SDL_GAMECONTROLLERCONFIG, decides", m.c_str());
			menu.toast(added < 0 ? tr::SETUP_FAILED : tr::SETUP_STEAM);
			return;
		}
		fprintf(stderr, "set up buttons: %s\n", m.c_str());
		g_stick_guids.erase(guid);
		forget_mapping(guid);
		cfg.pad_mappings.push_back(m);
		// the Pad buttons back on what was pressed for them (each code taken from whatever else had it), for this player
		// and the other if theirs is the same kind of pad (a mapping is a GUID's: two identical sticks share it)
		static const int CODE[] = {SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_START};
		for (int q = 0; q < 2; q++)
		{
			if (q != p && !(pads[q] && joystick_guid(SDL_GetGamepadID(pads[q])) == guid)) continue;
			for (int i = SETUP_FIRST_BUTTON; i <= SETUP_START && i < int(setup.got.size()); i++)
			{
				if (setup.got[i].empty()) continue;
				const int code = CODE[i - SETUP_FIRST_BUTTON];
				for (int b = C_GUARD; b < C_COUNT; b++)
				{
					if (cfg.ctl[q].pad[b] == code) cfg.ctl[q].pad[b] = PAD_NONE;
					if (cfg.ctl[q].pad2[b] == code) cfg.ctl[q].pad2[b] = PAD_NONE;
				}
				cfg.ctl[q].pad[SETUP_STEPS[i].action] = code;
			}
		}
		cfg_dirty = true;
		menu.refresh();
		menu.toast(pads[1 - p] && joystick_guid(SDL_GetGamepadID(pads[1 - p])) == guid
		           ? tr::fill(tr::SETUP_DONE_BOTH, {{"player", std::to_string(p + 1)}, {"other", std::to_string(2 - p)}})
		           : tr::fill(tr::SETUP_DONE, {{"player", std::to_string(p + 1)}}));
	};
	// each pass of the loop while it's on: the joystick's state read (SDL updates it as the events are polled)
	auto setup_poll = [&] {
		if (setup.player < 0) return;
		SDL_Joystick *j = setup.joy;
		if (!menu.capturing() || !SDL_JoystickConnected(j))
		{
			const bool gone = menu.capturing();
			setup_end();
			if (gone) { menu.end_capture(); menu.toast(tr::SETUP_DISCONNECTED); }
			return;
		}
		const int nb = SDL_GetNumJoystickButtons(j), nh = SDL_GetNumJoystickHats(j), na = std::min(SDL_GetNumJoystickAxes(j), int(setup.rest.size()));
		std::string in;   // the first input pressed now, as a mapping has it
		bool any = false;
		for (int b = 0; b < nb; b++)
			if (SDL_GetJoystickButton(j, b)) { any = true; if (in.empty()) in = "b" + std::to_string(b); }
		for (int h = 0; h < nh; h++)
		{
			const Uint8 v = SDL_GetJoystickHat(j, h);
			if (v == SDL_HAT_CENTERED) continue;
			any = true;
			if (in.empty() && (v == SDL_HAT_UP || v == SDL_HAT_RIGHT || v == SDL_HAT_DOWN || v == SDL_HAT_LEFT))   // (not a diagonal)
				in = "h" + std::to_string(h) + "." + std::to_string(v);
		}
		for (int a = 0; a < na; a++)
		{
			const int v = SDL_GetJoystickAxis(j, a), d = v - setup.rest[a];
			if (std::abs(d) > 8000) any = true;
			if (in.empty() && std::abs(d) > 16000) in = (d < 0 ? "-a" : "+a") + std::to_string(a);
		}
		const uint64_t now = SDL_GetTicks();
		if (setup.wait_release)
		{
			if (!any) { setup.wait_release = false; setup.since = now; }
			else if (now - setup.since > 10000)   // (a switch that reads as held, or an axis off its rest: never let go)
			{
				setup_end();
				menu.end_capture();
				menu.toast(tr::SETUP_HELD);
				fprintf(stderr, "set up buttons: something held for 10 s\n");
			}
			return;
		}
		// (Start again on Menu, its last: skipped, for a pad without one)
		const bool start_again = setup.step > SETUP_START && !in.empty() && in == setup.got[SETUP_START];
		if (setup.skip || start_again) { setup.skip = false; in.clear(); }
		else if (in.empty() || std::find(setup.got.begin(), setup.got.end(), in) != setup.got.end())   // (nothing new pressed)
		{
			if (now - setup.since > 10000)
			{
				if (setup.step > SETUP_START)   // (Start's had: what was pressed kept, Menu left as it was)
				{
					fprintf(stderr, "set up buttons: Menu not pressed for 10 s: kept as it was\n");
					setup.got.push_back("");
					setup_finish();
					return;
				}
				setup_end();
				menu.end_capture();
				menu.toast(tr::SETUP_TIMEOUT);
				fprintf(stderr, "set up buttons: nothing pressed for 10 s\n");
			}
			return;
		}
		fprintf(stderr, "set up buttons: %s is %s\n", SETUP_STEPS[setup.step].name, in.empty() ? "skipped" : in.c_str());
		setup.got.push_back(in);
		setup.wait_release = true;
		setup.since = now;
		if (++setup.step == N_SETUP) setup_finish();
		else setup_prompt();
	};
	auto player_page = [&](int p) {
		menu_page pg{p ? tr::P_PLAYER_2 : tr::P_PLAYER_1, "", {}};
		pg.items.push_back({tr::CTL_PAD, tr::CTL_PAD_HELP, [&, p] { return pad_name(p); }, [&, p](int d) { cycle_pad(p, d); }});
		pg.items.push_back({tr::CTL_KEYBOARD, tr::CTL_KEYBOARD_HELP, {}, {}, [&, p] { menu.push(keys_page(p, 0, false)); }});
		pg.items.push_back({tr::CTL_KEYBOARD2, tr::CTL_KEYBOARD2_HELP, {}, {}, [&, p] { menu.push(keys_page(p, 1, false)); }});
		pg.items.push_back({tr::CTL_PAD_BUTTONS, tr::CTL_PAD_BUTTONS_HELP, {}, {}, [&, p] { menu.push(pad_buttons_page(p, 0)); }});
		pg.items.push_back({tr::CTL_PAD_BUTTONS2, tr::CTL_PAD_BUTTONS2_HELP, {}, {}, [&, p] { menu.push(pad_buttons_page(p, 1)); }});
		pg.items.push_back({tr::CTL_SETUP, tr::CTL_SETUP_HELP, {}, {}, [&, p] { setup_start(p); }});
		pg.items.push_back({tr::CTL_RESET, tr::CTL_RESET_HELP, {}, {},
		                    [&, p] {
			                    // (a pad's set-up buttons forgotten, unless the other player's pad is the same kind: the mapping's theirs too;
			                    // SDL keeps it for this run, its own back next start)
			                    if (pads[p])
			                    {
				                    const std::string g = joystick_guid(SDL_GetGamepadID(pads[p]));
				                    if (pads[1 - p] && joystick_guid(SDL_GetGamepadID(pads[1 - p])) == g) menu.toast(tr::CTL_RESET_SAME_KIND);
				                    else if (forget_mapping(g)) menu.toast(tr::CTL_RESET_FORGOTTEN);
			                    }
			                    cfg.ctl[p] = player_controls::defaults(p);
			                    for (auto k : cfg.ctl[p].key)
				                    if (k)
				                    {
					                    for (auto &x : cfg.ctl[1 - p].key) if (x == k) x = SDL_SCANCODE_UNKNOWN;
					                    for (auto &x : cfg.ctl[1 - p].key2) if (x == k) x = SDL_SCANCODE_UNKNOWN;
				                    }
			                    cfg_dirty = true;
			                    open_pads();
		                    }});
		pg.items.push_back(back_item());
		return pg;
	};
	auto controls_page = [&] {
		menu_page pg{tr::P_CONTROLS, "", {}};
		pg.items.push_back({tr::P_PLAYER_1, tr::CTL_P1_HELP, [&] { return pad_name(0); }, {}, [&] { menu.push(player_page(0)); }});
		pg.items.push_back({tr::P_PLAYER_2, tr::CTL_P2_HELP, [&] { return pad_name(1); }, {}, [&] { menu.push(player_page(1)); }});
		pg.items.push_back({tr::CTL_SWAP, tr::CTL_SWAP_HELP, {}, {},
		                    [&] {
			                    auto choice = [&](int p) { return pads[p] ? joystick_guid(SDL_GetGamepadID(pads[p])) : std::string("none"); };
			                    std::string a = choice(0), b = choice(1);
			                    if (a == b) { pads_swapped = !pads_swapped; std::swap(pads[0], pads[1]); seats.swap(); return; }
			                    cfg.ctl[0].pad_choice = b;
			                    cfg.ctl[1].pad_choice = a;
			                    cfg_dirty = true;
			                    open_pads();
		                    }});
		pg.items.push_back(back_item());
		return pg;
	};
	// Cheats: Dural on the select (vf4_patch.h's vf4_dural_patch), at once; online, a match plays the host's. Off,
	// Player 1, Player 2 or Both: whatever they pick, Dural
	auto cheats_page = [&] {
		menu_page p{tr::P_CHEATS, "", {}};
		p.items.push_back({tr::C_DURAL,
		                   tr::C_DURAL_VF4_HELP, [&] { return dural_name(); },
		                   [&](int d) { cfg.dural = wrap(cfg.dural + d, 4); a_dural = cfg.dural; cfg_dirty = true; }});
		// (everything open in Customize; ranks, wins and items earned still counted, so Off is back to what's earned)
		if (vf4_training_time_supported(*board))
			p.items.push_back({tr::C_INF_TIME, tr::C_INF_TIME_HELP, [&] { return on_off(cfg.inf_time); },
			                   [&](int) { cfg.inf_time = !cfg.inf_time; a_inf_time = cfg.inf_time; cfg_dirty = true; }});
		if (vf4_training_energy_supported(*board))
			p.items.push_back({tr::C_INF_ENERGY, tr::C_INF_ENERGY_HELP,
			                   [&] { switch (cfg.inf_energy) { case 1: return std::string(tr::P_PLAYER_1); case 2: return std::string(tr::P_PLAYER_2); case 3: return std::string(tr::C_DURAL_BOTH); default: return std::string(tr::OFF); } },
			                   [&](int d) { cfg.inf_energy = wrap(cfg.inf_energy + d, 4); a_inf_energy = cfg.inf_energy; cfg_dirty = true; }});
		p.items.push_back({tr::C_ALL_ITEMS, tr::C_ALL_ITEMS_HELP, [&] { return std::string(cfg.all_items ? tr::ON : tr::OFF); },
		                   [&](int) { cfg.all_items = !cfg.all_items; cfg_dirty = true; share_looks(); }});
		p.items.push_back(back_item());
		return p;
	};
	// ---- online (online.h): the identity for the handshake, the Online page ----
	bool online_ready = false;
	auto online_identity = [&] {
		online.adapter.own_shape = own_fixed_shape();   // (a host's blob says its picture shape: both play it)
		online.adapter.own_dural = cfg.dural;             // (and Cheats > Dural)
		online.adapter.own_red_face = cfg.red_face;       // (and Game > Shun's red face)
		online.adapter.own_card_text = a_card_text;   // (a Japanese menu: the game's own text, said as none)
		online.adapter.own_card_lang = a_card_lang;
		const int op = online_prof();   // (Game > Online profile's, or Player 1's: its looks, name, records and card)
		net_prof = op;
		online_stale = false;
		for (int f = 0; f < VF4_FIGHTERS; f++) online.adapter.own_looks[size_t(f)] = book.profiles[size_t(op)].worn(f);
		if (!cfg.all_items)   // (what isn't earned left off, as offline, unless Cheats > All items open)
			for (int f = 0; f < VF4_FIGHTERS; f++)
				online.adapter.own_looks[size_t(f)] = unlocks::allowed(unl.profiles[size_t(op)].fighters[size_t(f)], online.adapter.own_looks[size_t(f)]);
		online.adapter.own_profile = book.profiles[size_t(op)].name;
		online.default_name = online.adapter.own_profile;   // (the lobby's name when Online > Your name is empty)
		if (online_menu::clean_name(online.default_name).empty()) online.default_name = "PLAYER";   // (a name of kana only: none of its letters the lobby's)
		for (int f = 0; f < VF4_FIGHTERS; f++)   // (and each fighter's rank and record, for the card panels)
		{
			const unlocks::Fighter &uf = unl.profiles[size_t(op)].fighters[size_t(f)];
			bool edited = unl.profiles[size_t(op)].edited;
			for (const unlocks::Fighter &x : unl.profiles[size_t(op)].fighters) edited = edited || !unlocks::plausible(x);
			online.adapter.own_records[size_t(f)] = f == 13 ? vf4net::Adapter::Record{}
			                                      : edited ? vf4net::Adapter::Record{0, 0, 0, true}   // (edited: none of it sent, "#!" says why)
			                                               : vf4net::Adapter::Record{unlocks::rank_of(uf.points), uf.vs_wins, uf.vs_losses, false, uf.points};
		}
		{   // (and Final Tuned's card, player 1's, as offline: the game's own card panels online too)
			std::lock_guard<std::mutex> g(looks_m);
			online.adapter.own_card = card_of(op, cfg.online_profile < 0 && cfg.no_card[0], true);   // (Player 1's No card only when following Player 1)
		}
		if (online_ready) return;
		// the game (each version its own), the online version, and the ROM's hash: the same on both sides or no match
		online.identity = {ver->set, vf4net::NET_VERSION, rom_hash, ""};
		online.game_title = ver->name;
		online_ready = true;
	};
	auto online_page = [&] {
		online_identity();
		return online_menu::page(online, cfg.online, menu, [&] { cfg_dirty = true; });
	};
	const int online_row = 6;   // (the main page's Online row)
	// a newer release out, to be said: the check on, nothing online going on (never in or around a match)
	auto update_out = [&] {
		return update_check::AVAILABLE && cfg.update_check && update_check::newer(cfg.update_tag, VF4_VERSION) && update_check::page_ok(cfg.update_url, UPDATE_REPO) &&
		       online.phase() == Online::Phase::off && !online.in_room2() && !nvram_away;
	};
	// The Card page: a profile's card in one place (Customize's profile row, Progress and Online > Settings open it): its
	// name (the profile's, Final Tuned's card name), team, comment, title and emblem, the version's own of them; beside
	// the rows, and under a name, team or comment as it's typed, the card as others will see it: the letters the game
	// can't show as spaces (vf4_card_shown), words online's filter catches starred (Adapter::clean_words)
	static int card_profile = 0;
	// (field: 0 the name, 1 the team, 2 the comment being typed, -1 none; compact: as it's typed, only that part's). Drawn
	// as the arcade's character data card was: white, "IN" at the top, the card's name, a blue band with the fighter's
	// name large and faint behind the player's, the emblem in its corner (aside_art draws it), the fighters played most
	// under it; nothing of the card's own pictures or makers' marks
	// (the fighters played most, most first: the first the card's own, as card_of has it; the first even if none played)
	// (most played: by the record, the matches against people, as the card online picks its fighter from what's sent;
	// by every match while nobody's been played. card_games: a fighter's count by that rule)
	auto card_games = [&](int prof, int i) {
		const unlocks::Profile &up = unl.profiles[size_t(prof)];
		bool people = false;
		for (int k = 0; k < VF4_FIGHTERS; k++) people = people || (k != 13 && up.fighters[size_t(k)].vs_wins + up.fighters[size_t(k)].vs_losses > 0);
		const unlocks::Fighter &uf = up.fighters[size_t(i)];
		return people ? uf.vs_wins + uf.vs_losses : uf.wins + uf.losses;
	};
	auto card_most = [&](int prof) {
		std::vector<int> most;
		for (int i = 0; i < VF4_FIGHTERS; i++)
			if (i != 13) most.push_back(i);
		std::stable_sort(most.begin(), most.end(), [&](int a, int b) { return card_games(prof, a) > card_games(prof, b); });
		return most;
	};
	// (the title kind a card shows for its fighter, the game's order (combos, chickens, throws, reversals, aggression,
	// guarding, punishes): the one picked, else the highest level's; -1 none, or none earned)
	auto card_best_kind = [&](int prof, int f) {   // (Highest level: the fighter's best title's kind, -1 none yet)
		const naomi2::Vf4CardTitles &t = unl.profiles[size_t(prof)].fighters[size_t(f)].titles;
		if (t.god) return 7;   // (the ninth, above them all: the game's pick on the highest, as vf4_patch.cpp's)
		int best = -1;
		for (int k = 0; k < 7; k++)
			if (t.level[k] > 0 && (best < 0 || t.level[k] > t.level[best])) best = k;
		return best;
	};
	auto card_title_kind = [&](int prof, int f) {
		const looks::Profile &lp = book.profiles[size_t(prof)];
		if (lp.title >= 8) return -1;
		if (lp.title >= 1) return lp.title - 1;
		return card_best_kind(prof, f);
	};
	auto card_preview = [&](int prof, int field, const std::string &typed, bool compact) {
		auto E = [](const std::string &t) { return menu_escape(t); };
		const looks::Profile &lp = book.profiles[size_t(prof)];
		const unlocks::Profile &up = unl.profiles[size_t(prof)];
		const std::string name0 = field == 0 ? typed : lp.name, team0 = field == 1 ? typed : lp.team, comment0 = field == 2 ? typed : lp.comment;
		const std::string name = vf4net::Adapter::clean_words(vf4_card_name_shown(name0.empty() ? "PLAYER " + std::to_string(prof + 1) : name0));   // (as typed: lower case and kana too, as the game draws them)
		const std::string team = vf4net::Adapter::clean_words(vf4_card_shown(team0, false));
		const std::string comment = vf4net::Adapter::clean_words(vf4_card_shown(comment0, true));
		std::vector<int> most = card_most(prof);
		auto games = [&](int i) { return card_games(prof, i); };
		const int f = most[0];
		while (most.size() > 1 && (most.size() > 3 || games(most.back()) == 0)) most.pop_back();
		const int rank = unlocks::rank_of(up.fighters[size_t(f)].points);
		std::string big, small;
		bool word = false;
		unlocks::rank_badge(rank, big, small, word);
		const bool tuned = std::string(ver->set) == "vf4tuned", has_comment = tuned || std::string(ver->set) == "vf4evo";
		std::string ghost = customise::fighter_name(f);
		ghost = ghost.substr(0, ghost.find(' '));   // (the first name: AKIRA, JEFFRY, LEI-FEI)
		for (char &c : ghost) c = char(toupper(uint8_t(c)));
		// (one object, the card: the comment on it as the game shows it under the player's name, the emblem in the band's corner)
		std::string r = "<div class=\"cprev" + std::string(compact ? " compact" : "") + "\">";
		if (compact && field == 2) return r + "<div class=\"cpbar alone\">" + (comment.empty() ? std::string("&nbsp;") : E(comment)) + "</div></div>";
		r += "<div id=\"cpcard\" class=\"cpcard" + std::string(tuned ? " tuned" : "") + std::string(tuned && !compact && card_title_kind(prof, f) >= 0 ? " titled" : "") + std::string(has_comment ? " said" : "") + "\">";
		if (!compact) r += "<div id=\"cparrow\" class=\"cparrow\"></div><div class=\"cpin\">IN</div><div class=\"cptitle\">VF4 CHARACTER DATA CARD</div>";
		r += "<div class=\"cpband\"><div class=\"cpghost\">" + E(ghost) + "</div>";
		r += "<div class=\"cpbadge" + std::string(word ? " word" : "") + "\"><div class=\"big\">" + E(big) + "</div>" + (small.empty() ? "" : "<div class=\"small\">" + E(small) + "</div>") + "</div>";
		size_t letters = 0;   // (a long name smaller, to fit: the card holds 19 letters)
		for (unsigned char ch : name) letters += (ch & 0xC0) != 0x80;
		r += "<div class=\"cpname" + std::string(letters > 15 ? " long" : letters > 12 ? " mid" : "") + "\">" + E(name) + "</div>";
		if (tuned) r += "<div class=\"cpteam\">" + (team.empty() ? std::string("&nbsp;") : E(team)) + "</div>";
		if (compact) return r + "</div></div></div>";
		r += "<div class=\"cprank\">" + E(std::string(customise::fighter_name(f)) + "  \xC2\xB7  " + unlocks::rank_name(rank)) + "</div>";
		if (tuned)
		{
			r += "<div id=\"cpemb\" class=\"cpemb\">" + (lp.emblem > 0 ? std::to_string(lp.emblem) : std::string("\xE2\x80\x93")) + "</div>";   // (its number till its picture's drawn over; none a dash)
			// (the title shown, left of the emblem: its kind's picture on the gold gem, as the game shows it at a round's
			// start; card_pictures draws it)
			if (card_title_kind(prof, f) >= 0) r += "<div id=\"cpticon\" class=\"cpticon\"></div>";
		}
		r += "</div>";
		if (has_comment) r += "<div class=\"cpbar\">" + (comment.empty() ? std::string("&nbsp;") : E(comment)) + "</div>";
		r += "<div class=\"cpmosth\">" + E(tr::get(tr::CARD_MOST_PLAYED)) + "</div>";
		for (size_t i = 0; i < most.size(); i++)
		{
			const unlocks::Fighter &uf = up.fighters[size_t(most[i])];
			r += "<div class=\"cpchip c" + std::to_string(i) + "\"><div class=\"who\">" + E(customise::fighter_name(most[i])) + "</div><div class=\"rec\">" +
			     E(unlocks::rank_name(unlocks::rank_of(uf.points)) + "  \xC2\xB7  " + std::to_string(uf.vs_wins) + "\xE2\x80\x93" + std::to_string(uf.vs_losses)) + "</div></div>";
		}
		return r + "<div class=\"cpfoot\"><div class=\"l\">" + E(ver->name) + "</div><div class=\"r\">VF4 Recomp</div></div></div></div>";
	};
	// (under the card: its shadow, soft, a little below it: a blurred rounded box made once, stretched by its 9 parts)
	SDL_Texture *card_shadow = nullptr;
	auto card_under = [&](SDL_Renderer *r, const std::function<bool(const char *, SDL_FRect &)> &box) {
		SDL_FRect b;
		if (!box("cpcard", b)) return;
		constexpr int S = 96, B = 24, R = 12;   // (the texture's size, the blur, the box's corners: in its pixels, at 1 dp each)
		if (card_shadow_lost) card_shadow = nullptr, card_shadow_lost = false;   // (the renderer's textures lost: made again)
		if (!card_shadow)
		{
			std::vector<float> a(S * S, 0), t(S * S);
			for (int y = 0; y < S; y++)
				for (int x = 0; x < S; x++)
				{   // (the rounded box, B in from each edge)
					const float dx = std::max({float(B + R) - x - 0.5f, x + 0.5f - float(S - B - R), 0.0f});
					const float dy = std::max({float(B + R) - y - 0.5f, y + 0.5f - float(S - B - R), 0.0f});
					a[size_t(y * S + x)] = std::clamp(R + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
				}
			for (int pass = 0; pass < 3; pass++)   // (three box blurs across and down: near enough a Gaussian)
				for (int dir = 0; dir < 2; dir++)
				{
					const int rad = B / 3;
					for (int y = 0; y < S; y++)
						for (int x = 0; x < S; x++)
						{
							float sum = 0;
							for (int k = -rad; k <= rad; k++)
							{
								const int xx = dir ? x : std::clamp(x + k, 0, S - 1), yy = dir ? std::clamp(y + k, 0, S - 1) : y;
								sum += a[size_t(yy * S + xx)];
							}
							t[size_t(y * S + x)] = sum / float(2 * rad + 1);
						}
					a.swap(t);
				}
			std::vector<uint32_t> px(S * S);
			for (int i = 0; i < S * S; i++) px[size_t(i)] = uint32_t(std::lround(a[size_t(i)] * 230)) << 24 | 0x180a06u;   // (ABGR8888 as a word: A B G R, a dark navy)
			card_shadow = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, S, S);
			if (!card_shadow) return;
			SDL_UpdateTexture(card_shadow, nullptr, px.data(), S * 4);
			SDL_SetTextureBlendMode(card_shadow, SDL_BLENDMODE_BLEND);
			SDL_SetTextureScaleMode(card_shadow, SDL_SCALEMODE_LINEAR);
		}
		const float k = b.w / 440;   // (a dp in window pixels: the card's 440 dp across)
		const float out = float(B) * k;
		const SDL_FRect d{b.x - out, b.y - out + 14 * k, b.w + 2 * out, b.h + 2 * out};
		SDL_RenderTexture9Grid(r, card_shadow, nullptr, float(B + R), float(B + R), float(B + R), float(B + R), k, &d);
	};
	// (over the card: the "IN" arrow, and the emblem from the game image where its number is)
	SDL_Texture *title_pics = nullptr;
	const void *title_pics_rom = nullptr;
	// (a title's icon as the game draws it: its kind's black and white picture on a gem its level's: 1-5 the white gem
	// in white, cyan, green, yellow and red, 6 bronze, 7 silver, as the game's own at a round's start under the life
	// bar; the ninth (kind 7) gold. dim: one not earned, faint; false: none)
	auto draw_title_icon = [&](SDL_Renderer *r, int kind, int level, const SDL_FRect &b, bool dim = false) {
		if (title_pics_lost || title_pics_rom != board->cart.rom.data())   // (made again after the renderer's textures were lost, or another game)
		{
			if (title_pics && !title_pics_lost) SDL_DestroyTexture(title_pics);
			title_pics_lost = false;
			title_pics = std::string(ver->set) == "vf4tuned" ? card_art::title_sheet(r, board->cart.rom) : nullptr;
			title_pics_rom = board->cart.rom.data();
		}
		// (each kind's picture in the sheet, the game's order: as their pictures show them; 7 the ninth title, above
		// them all, the burst)
		static constexpr int PIC[8] = {10, 9, 15, 16, 8, 11, 12, 13};
		if (!title_pics || kind < 0 || kind >= 8) return false;
		static constexpr Uint8 TINT[5][3] = {{255, 255, 255}, {0, 255, 255}, {0, 255, 0}, {255, 255, 0}, {255, 0, 0}};
		const int lv = std::clamp(level, 1, 7);
		const int cell = kind == 7 ? 2 : lv >= 7 ? 6 : lv == 6 ? 0 : 4;   // (the sheet's large gems: 0 bronze, 2 gold, 4 white, 6 silver)
		const SDL_FRect gem{float(cell * 64), 0, 64, 64}, pic{float(PIC[kind] * 64), 0, 64, 64};
		if (cell == 4) SDL_SetTextureColorMod(title_pics, TINT[lv - 1][0], TINT[lv - 1][1], TINT[lv - 1][2]);
		SDL_SetTextureAlphaModFloat(title_pics, dim ? 0.3f : 1.0f);
		SDL_RenderTexture(r, title_pics, &gem, &b);
		SDL_SetTextureColorMod(title_pics, 255, 255, 255);
		const float in = b.w * 0.16f;
		const SDL_FRect mid{b.x + in, b.y + in, b.w - 2 * in, b.h - 2 * in};
		SDL_RenderTexture(r, title_pics, &pic, &mid);
		SDL_SetTextureAlphaModFloat(title_pics, 1.0f);
		return true;
	};
	auto card_pictures = [&](SDL_Renderer *r, const std::function<bool(const char *, SDL_FRect &)> &box) {
		SDL_FRect b;
		if (box("cpticon", b))
		{
			const int prof = std::clamp(card_profile, 0, looks::PROFILES - 1), f = card_most(prof)[0];
			const int kind = card_title_kind(prof, f);
			draw_title_icon(r, kind, kind >= 0 && kind < 7 ? unl.profiles[size_t(prof)].fighters[size_t(f)].titles.level[kind] : 7, b);
		}
		if (box("cparrow", b))
		{
			const SDL_FColor c{0x1b / 255.f, 0x23 / 255.f, 0x40 / 255.f, 1};
			const SDL_Vertex v[3] = {{{b.x, b.y + b.h / 2}, c, {}}, {{b.x + b.w, b.y}, c, {}}, {{b.x + b.w, b.y + b.h}, c, {}}};
			SDL_RenderGeometry(r, nullptr, v, 3, nullptr, 0);
		}
		if (box("cpemb", b))
		{
			const int n = book.profiles[size_t(std::clamp(card_profile, 0, looks::PROFILES - 1))].emblem;
			const float in = b.w * 0.08f;
			const SDL_FRect pic{b.x + in, b.y + in, b.w - 2 * in, b.h - 2 * in};
			if (n > 0 && draw_emblem(r, n, SDL_FRect{pic.x, pic.y, 0, 0}))   // (its pictures there: drawn over its number)
			{
				SDL_SetRenderDrawColor(r, 0x0d, 0x2a, 0x66, 255);
				SDL_RenderFillRect(r, &pic);
				draw_emblem(r, n, pic);
			}
		}
	};
	std::function<menu_page()> card_page;
	card_page = [&] {
		const int pr = std::clamp(card_profile, 0, looks::PROFILES - 1);
		auto prof = [&]() -> looks::Profile & { return book.profiles[size_t(std::clamp(card_profile, 0, looks::PROFILES - 1))]; };
		auto saved = [&] { looks_dirty = cfg_dirty = true; share_looks(); };
		// (no letter counts on the rows, 11 Dec: the typing pages' boxes show what's left)
		const bool tuned = std::string(ver->set) == "vf4tuned", has_comment = tuned || std::string(ver->set) == "vf4evo";
		menu_page p{tr::M_CARD, "", {}};
		p.aside = [&, pr] { return card_preview(pr, -1, "", false); };
		p.aside_art = card_pictures;
		p.aside_under = card_under;
		p.items.push_back({tr::CU_PROFILE, "", [prof] { return prof().name; },
		                   [&](int d) { card_profile = wrap(card_profile + d, looks::PROFILES); menu.replace(card_page(), 0); }});
		p.items.push_back({tr::CARD_NAME, tr::CARD_NAME_SUB, [prof] { return prof().name; }, {},
		                   [&, prof, saved] {
			                   menu.push(online_menu::card_name_page(menu, tr::CU_NAME_PROFILE, tr::CARD_NAME_SUB, prof().name, VF4_CARD_NAME_BYTES, vf4_card_name_bytes,
			                                                    [prof, saved](const std::string &t, std::string &problem) {
				                                                    if (t.empty()) { problem = tr::NAME_NEEDS; return false; }
				                                                    prof().name = t;
				                                                    saved();
				                                                    return true;
			                                                    }));   // (no card under it: the boxes show the name, 10 Dec)
		                   }});
		if (tuned)
			p.items.push_back({tr::PR_TEAM, tr::PR_TEAM_SUB, [prof] { const std::string &t = prof().team; return t.empty() ? std::string(tr::get(tr::PR_TEAM_NONE)) : t; }, {},
			                   [&, prof, saved] {
				                   menu.push(online_menu::card_name_page(menu, tr::PR_NAME_TEAM, tr::PR_TEAM_SUB, prof().team, VF4_CARD_TEAM_BYTES, vf4_card_name_bytes,   // (kana, signs and kanji too, as the name: 12 Dec)
				                                                    [prof, saved](const std::string &t, std::string &) { prof().team = t; saved(); return true; }));   // (no card under it: the boxes show the team)
			                   }});
		if (has_comment)
			p.items.push_back({tr::PR_COMMENT, tr::PR_COMMENT_SUB, [prof] { const std::string &t = prof().comment; return t.empty() ? std::string(tr::get(tr::PR_TEAM_NONE)) : t; }, {},
			                   [&, prof, saved, pr] {
				                   menu.push(online_menu::card_name_page(menu, tr::PR_NAME_COMMENT, tr::PR_COMMENT_SUB, prof().comment, VF4_CARD_COMMENT_BYTES, vf4_card_comment_bytes,
				                                                       [prof, saved](const std::string &t, std::string &) { prof().comment = t; saved(); return true; },
				                                                       [&, pr](const std::string &t) { return card_preview(pr, 2, t, true); }));
			                   }});
		if (tuned)   // (as Final Tuned's own card panels show them)
		{
			p.items.push_back({tr::PR_TITLE, "", [prof] {
				                   static const tr::text KINDS[] = {tr::PR_TITLE_HIGHEST, tr::PR_TK_COMBOS, tr::PR_TK_CHICKENS, tr::PR_TK_THROWS, tr::PR_TK_REVERSALS,
				                                                    tr::PR_TK_AGGRESSION, tr::PR_TK_GUARDING, tr::PR_TK_PUNISHES, tr::PR_EMBLEM_NONE};
				                   return std::string(KINDS[std::clamp(prof().title, 0, 8)]);
			                   },
			                   [prof, saved](int d) { prof().title = wrap(prof().title + d, 9); saved(); },
			                   [&, prof, saved, pr] {   // (A: all of them in a row, the game's own icons)
				                   static const tr::text KINDS[] = {tr::PR_TITLE_HIGHEST, tr::PR_TK_COMBOS, tr::PR_TK_CHICKENS, tr::PR_TK_THROWS, tr::PR_TK_REVERSALS,
				                                                    tr::PR_TK_AGGRESSION, tr::PR_TK_GUARDING, tr::PR_TK_PUNISHES, tr::PR_EMBLEM_NONE};
				                   // (each kind's level for the fighter played most, as the card shows: "Lv 3" under its name; one not
				                   // earned faint)
				                   const int mf = card_most(pr)[0];
				                   const naomi2::Vf4CardTitles &tt = unl.profiles[size_t(pr)].fighters[size_t(mf)].titles;
				                   std::vector<std::string> names;
				                   for (int i = 0; i < 9; i++)
				                   {
					                   std::string n = tr::get(KINDS[i]);
					                   if (i >= 1 && i <= 7 && tt.level[i - 1] > 0) n += " \xC2\xB7 Lv " + std::to_string(tt.level[i - 1]);
					                   names.push_back(n);
				                   }
				                   menu.push(online_menu::picture_row_page(menu, tr::get(tr::PR_TITLE), names, prof().title,
				                                                           [&, pr, mf](SDL_Renderer *r, int i, const SDL_FRect &c) {
					                                                           const naomi2::Vf4CardTitles &t = unl.profiles[size_t(pr)].fighters[size_t(mf)].titles;
					                                                           if (i == 0) { const int k = card_best_kind(pr, mf); return draw_title_icon(r, k, k >= 0 && k < 7 ? t.level[k] : 7, c); }
					                                                           if (i > 7) return false;
					                                                           return draw_title_icon(r, i - 1, t.level[i - 1], c, t.level[i - 1] == 0);
				                                                           },
				                                                           [prof, saved](int i) { prof().title = i; saved(); }));
			                   }});
			p.items.push_back({tr::PR_EMBLEM, "", [prof] {
				                   const int e = prof().emblem;
				                   return e ? tr::fill(tr::PR_EMBLEM_N, {{"n", std::to_string(e)}}) : std::string(tr::get(tr::PR_EMBLEM_NONE));
			                   },
			                   [prof, saved](int d) { prof().emblem = wrap(prof().emblem + d, looks::EMBLEMS + 1); saved(); },
			                   [&, prof, saved] {   // (A: all of them in a grid, the game's own pictures)
				                   menu.push(online_menu::emblem_page(menu, tr::get(tr::PR_EMBLEM), looks::EMBLEMS, prof().emblem,
				                                                      [&](SDL_Renderer *r, int n, const SDL_FRect &c) { return draw_emblem(r, n, c); },
				                                                      [prof, saved](int n) { prof().emblem = n; saved(); }));
			                   }});
		}
		// (how the cards show, every profile's: here with the rest of the card since 16 Dec, in Display > Picture before,
		// where a player held to one fighter by Arcade couldn't find it)
		p.items.push_back({tr::D_CARD_PANELS, tr::D_CARD_PANELS_HELP, [&] { return on_off(cfg.card_panels); },
		                   [&](int) { cfg.card_panels = !cfg.card_panels; cfg_dirty = true; share_looks(); }});
		p.items.push_back({tr::D_CARD_STYLE, tr::D_CARD_STYLE_HELP,
		                   [&] { return std::string(cfg.card_style == 0 ? tr::D_CARD_FOLLOW : cfg.card_style == 1 ? tr::D_CARD_ARCADE : tr::D_CARD_DRAWN); },
		                   [&](int d) { cfg.card_style = wrap(cfg.card_style + d, 3); cfg_dirty = true; share_looks(); }});
		// (a player with No card in Customize: said here, where the card's made, in the settings' own words: a tester's "of
		// course I have the card" with none in his matches, 12 Dec)
		if (cfg.card_panels)
			for (int pl = 0; pl < 2; pl++)
				if (cfg.no_card[pl])
					p.items.push_back({std::string(pl ? tr::G_LOOKS_P2 : tr::G_LOOKS_P1) + ": " + std::string(tr::G_NO_CARD), "", {}, {}, {}, true});
		return p;
	};
	auto open_card = [&](int prof) { card_profile = std::clamp(prof, 0, looks::PROFILES - 1); menu.push(card_page()); };
	online_menu::open_card = [&] { open_card(online_prof()); };
	cu.open_card = open_card;
	// Progress: each fighter's rank and items earned, for a profile, on the version being played: always counted
	// (Cheats > All items open only opens Customize, and the title says when it's on)
	static int prog_profile = -1;
	std::function<menu_page()> progress_page;
	progress_page = [&] {
		if (prog_profile < 0 || prog_profile >= looks::PROFILES) prog_profile = std::clamp(book.player[0], 0, looks::PROFILES - 1);
		// (the version in the title, and the cheat when it's on: every row the same height, none cut off by the scroll)
		menu_page p{std::string(tr::get(tr::M_PROGRESS)) + "  ·  " + ver->name + (cfg.all_items ? "  ·  " + std::string(tr::get(tr::C_ALL_ITEMS)) : std::string()), "", {}};
		p.wide = true;   // (columns: the panel wider, and no help under them, as they say it all)
		p.items.push_back({tr::CU_PROFILE, "", [&] { return book.profiles[size_t(prog_profile)].name; },
		                   [&](int d) { prog_profile = (prog_profile + d + looks::PROFILES) % looks::PROFILES; menu.replace(progress_page(), 0); }});
		const bool tuned = std::string(ver->set) == "vf4tuned";
		p.items.push_back({tr::M_CARD, "", {}, {}, [&] { open_card(prog_profile); }});   // (its name, team, comment, title and emblem)
		if (tuned)   // (the fight money the game's given the profile, all of it: kept for a shop to come)
			p.items.push_back({tr::UN_CARD_MONEY, "", [&] { return std::to_string(unl.profiles[size_t(prog_profile)].money) + " G"; }});
		// Reset progress (every fighter's rank, record, items and titles on this profile, all versions) and Delete profile
		// (that and its name, looks, card and comment: the slot as new), 2 Dec (oneframekill). Pressed twice: the first
		// says to press again
		{
			static int armed = -1;   // (0 reset, 1 delete: pressed once, on prog_profile)
			static int armed_on = -1;
			auto row = [&](int which, tr::text label) {
				menu_item it{label, "", [which] { return armed == which && armed_on == prog_profile ? std::string(tr::get(tr::PR_PRESS_AGAIN)) : std::string(); }, {},
				             [&, which] {
					             if (armed != which || armed_on != prog_profile) { armed = which, armed_on = prog_profile; return; }
					             armed = armed_on = -1;
					             unl.profiles[size_t(prog_profile)] = {};
					             prof_epoch[size_t(prog_profile)]++;   // (a card of it in now gives nothing back: Vf4Card::epoch)
					             unl_dirty = true;
					             if (which == 1) { looks::Book fresh; book.profiles[size_t(prog_profile)] = fresh.profiles[size_t(prog_profile)]; looks_dirty = true; }
					             cfg_dirty = true;
					             share_looks();
					             menu.replace(progress_page(), 0);
				             }};
				p.items.push_back(it);
			};
			armed = armed_on = -1;
			row(0, tr::PR_RESET);
			row(1, tr::PR_DELETE);
		}
		{   // (the columns' names, small, over them: a drawn row of the same height, so the scroll keeps whole rows)
			menu_item head{"", "", {}, {}, {}, true};
			head.rml = [tuned] {
				auto esc = [](const std::string &t) {
					std::string o;
					for (char c : t) o += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
					return o;
				};
				return "<span class=\"pk blank\"></span><span class=\"pn\">" + esc(tr::get(tr::PR_COL_FIGHTER)) + "</span><span class=\"pr\">" +
				       esc(tr::get(tr::PR_COL_RANK)) + "</span><span class=\"pi\">" + esc(tr::get(tr::PR_COL_ITEMS)) + "</span><span class=\"pw\">" +
				       esc(tr::get(tr::PR_COL_WON)) + "</span><span class=\"pw\">" + esc(tr::get(tr::PR_COL_LOST)) + "</span>" + (tuned ? "<span class=\"pt\">" + esc(tr::get(tr::PR_COL_UNLOCKS)) + "</span>" : std::string());
			};
			p.items.push_back(head);
		}
		for (int f : customise::fighter_order())
		{
			int all = 0;
			for (int k = 0; k < 4; k++) all += int(vf4_custom_items(*board, f, k).size());
			if (!all) continue;   // (not in this version: Goh and Brad on the first VF4; Dural)
			auto fighter = [&, f] () -> const unlocks::Fighter & { return unl.profiles[size_t(prog_profile)].fighters[size_t(f)]; };
			auto have = [&, f] {
				int n = 0;
				for (int k = 0; k < 4; k++)
					for (uint8_t i : vf4_custom_items(*board, f, k)) n += unl.profiles[size_t(prog_profile)].fighters[size_t(f)].owned.test(i);
				return n;
			};
			const int rank = unlocks::rank_of(fighter().points);
			const int n = have();
			menu_item row{customise::fighter_name(f), "", {}, {}, {}, false};
			const unlocks::Fighter fr = fighter();
			row.rml = [rank, n, all, tuned, fr, name = std::string(customise::fighter_name(f))] {
				auto esc = [](const std::string &t) {
					std::string o;
					for (char c : t) o += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
					return o;
				};
				// (the rank's kanji as its icon, in every language: 段 a dan rank, 級 a kyu rank, a title its own)
				static const char *const TITLES[] = {"強者", "猛者", "王者", "名将", "智将", "闘将", "拳聖", "武聖", "帝聖", "小覇王", "覇王"};
				const bool title = rank >= unlocks::FIRST_TITLE, kyu = rank < unlocks::FIRST_DAN;
				const std::string kanji = title ? TITLES[std::min(rank - unlocks::FIRST_TITLE, 10)] : kyu ? "級" : "段";
				std::string r = "<span class=\"pk" + std::string(title ? " title" : kyu ? " kyu" : "") + "\">" + kanji + "</span>";
				r += "<span class=\"pn\">" + esc(name) + "</span>";
				r += "<span class=\"pr\">" + esc(unlocks::rank_name(rank)) + "</span>";
				r += "<span class=\"pi\"><span class=\"pbar\"><div style=\"width: " + std::to_string(all ? n * 100 / all : 0) + "%;\"></div></span>" +
				     std::to_string(n) + "/" + std::to_string(all) + "</span>";
				r += "<span class=\"pw\">" + std::to_string(fr.vs_wins) + "</span><span class=\"pw\">" + std::to_string(fr.vs_losses) + "</span>";
				if (tuned)
					r += "<span class=\"pt\"><span class=\"tag" + std::string(rank >= unlocks::VF1_RANK ? "" : " off") + "\">VF1</span>"
					     "<span class=\"tag" + std::string(rank >= unlocks::MOVES_RANK ? "" : " off") + "\">M2</span></span>";
				return r;
			};
			p.items.push_back(row);
		}
		{ menu_item back = back_item(); back.help.clear(); p.items.push_back(back); }   // (no help on this page: the columns say it)
		return p;
	};
	auto main_page = [&] {
		menu_page p{"", "", {}};
		if (online.playing() || nvram_away)   // (the match goes on under the menu; or it's starting, on its board)
		{
			p.items.push_back({tr::M_RESUME, tr::M_RESUME_MATCH_HELP, {}, {}, [&] { menu.close(); sync_sound(); }});
			online_menu::match_rows(online, cfg.online, menu, [&] { cfg_dirty = true; }, p.items);
			p.items.push_back({tr::P_DISPLAY, tr::M_DISPLAY_HELP, {}, {}, [&] { menu.push(display_page()); }});
			p.items.push_back({tr::P_SOUND, tr::M_SOUND_HELP, {}, {}, [&] { menu.push(sound_page()); }});
			p.items.push_back({tr::P_CONTROLS, tr::M_CONTROLS_MATCH_HELP, {}, {}, [&] { menu.push(controls_page()); }});
			return p;
		}
		ensure_swatches();
		// (no board of Customize's: the fighter's booted with every opening of the menu till rc6, a whole second game for a
		// pause. It starts as Customize opens)
		p.items.push_back({tr::M_RESUME, tr::M_RESUME_HELP, {}, {}, [&] { menu.close(); sync_sound(); }});
		p.items.push_back({tr::P_DISPLAY, tr::M_DISPLAY_HELP, {}, {}, [&] { menu.push(display_page()); }});
		p.items.push_back({tr::P_SOUND, tr::M_SOUND_HELP, {}, {}, [&] { menu.push(sound_page()); }});
		p.items.push_back({tr::P_GAME, tr::M_GAME_HELP, {}, {}, [&] { menu.push(game_page()); }});
		p.items.push_back({tr::G_CUSTOMISE, tr::G_CUSTOMISE_HELP,   // (a row of its own on the main page, after Game)
		                   [&] { return vf4_custom_supported(*board) ? std::string() : std::string(tr::CU_NOT_HERE); }, {},
		                   [&] { open_customise(); }});
		p.items.push_back({tr::M_PROGRESS, tr::M_PROGRESS_HELP, {}, {}, [&] { menu.push(progress_page()); }});
		p.items.push_back({tr::M_ARCADE, tr::M_ARCADE_HELP, {}, {}, [&] { menu.push(arcade_page()); }});
		p.items.push_back({tr::P_ONLINE, tr::M_ONLINE_HELP, {}, {}, [&] { menu.push(online_page()); }});
		p.items.push_back({tr::P_CONTROLS, tr::M_CONTROLS_HELP, {}, {}, [&] { menu.push(controls_page()); }});
		// (as VF1-VF3's: with Dural on, the help says so first: "Dural on the select: ON. Play as Dural, the boss.")
		p.items.push_back({tr::P_CHEATS, (cfg.dural ? std::string(tr::C_DURAL) + ": " + dural_name() + ". " : std::string()) +
		                                 (cfg.all_items ? std::string(tr::C_ALL_ITEMS) + ": " + std::string(tr::ON) + ". " : std::string()) + std::string(tr::M_CHEATS_VF4_HELP),
		                   {}, {}, [&] { menu.push(cheats_page()); }});
		if (update_out()) {   // (Version X is out: Get it opens the release's page; selected the first time it's seen)
			const std::string url = cfg.update_url;
			p.items.push_back({tr::fill(tr::UPD_OUT, {{"v", update_check::shown(cfg.update_tag)}}), tr::UPD_OUT_HELP, [] { return std::string(tr::UPD_GET); }, {},
				[url] {
					if (SDL_OpenURL(url.c_str())) fprintf(stderr, "updates: opened %s\n", url.c_str());
					else fprintf(stderr, "updates: couldn't open %s: %s\n", url.c_str(), SDL_GetError());
				}});
			if (cfg.update_seen != cfg.update_tag) { p.start = int(p.items.size()) - 1; cfg.update_seen = cfg.update_tag; cfg_dirty = true; }
		}
		// (as VF2's, 6 Dec: Quit asks first, Back selected, so a stray A after a wrap from the top doesn't close the game)
		p.items.push_back({tr::M_QUIT, tr::M_QUIT_HELP, {}, {}, [&] {
			menu_page q;
			q.name = tr::M_QUIT;
			q.items.push_back({tr::BACK, tr::BACK_HELP, {}, {}, [&] { menu.pop(); }});
			q.items.push_back({tr::M_QUIT, tr::M_QUIT_HELP, {}, {}, [&] { fprintf(stderr, "quit from the menu\n"); running = false; }});
			q.start = 0;
			menu.push(q);
		}});
		return p;
	};
	menus_relabelled = [&] {   // (Game > Language changed: the main page and Game made again in it, Language selected)
		const int row = menu.selected();
		menu.set_title(tr::TITLE_PAUSED);
		menu.open(main_page());
		menu.select_row(3);
		menu.push(game_page());
		menu.select_row(row);
	};
	auto open_menu = [&] {
		if (!menu.ready() || menu.is_open()) return;   // (a P pause stays: as VF1-VF3's)
		menu.set_title(match_on ? tr::TITLE_ONLINE_MATCH : online.phase() == Online::Phase::watching ? tr::TITLE_WATCHING : tr::TITLE_PAUSED);   // (as VF1-VF3's)
		menu.open(main_page());
		sync_sound();
	};

	// ---- an online match: the core thread stops, and this one runs the match's fields through the session ----
	auto park_core = [&] {
		std::unique_lock<std::mutex> lk(mtx);
		park = true;
		cv.notify_all();
		cv.wait(lk, [&] { return parked || quit; });
	};
	auto unpark_core = [&] {
		std::lock_guard<std::mutex> lk(mtx);
		park = false;
		cv.notify_all();
	};
	online.adapter.settle = park_core;
	// (the match's boot, a second or two: the system doesn't take the game for hung; a watcher's or a seat's, the versus
	// screen and its line drawn on, never the last picture frozen under it)
	online.adapter.booting = [&] {
		SDL_PumpEvents();
		if (!menu.versus_showing() || menu.in_event()) return;   // (booted from a menu action: the menu can't draw from inside it, the last picture left up rather than black)
		menu.keep_versus(1.0);
		SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
		SDL_RenderClear(ren);
		menu.render(false);
		if (!naomi2::rend::gpu_lost()) SDL_RenderPresent(ren);   // (a lost device: not presented on, the loop's next turn closes the game)
	};
	online.adapter.fresh_rec = [&] {   // (the recompiler's record of the game's start goes with the boot; its builds of the
		if (!rec) return;               // game kept, taken back once the boot's loaded it again: Rec::restart, 4.1 s to 3.4)
		rec->restart();
		board->cpu.rec = rec.get();
	};
	online.adapter.rec_build = [&] { if (rec) rec->ensure(board->cpu); };   // (compiled only if it's neither the build running nor a kept one)
	online.adapter.rec_hurry = [&] { if (rec) rec->hurry(board->cpu); };
	online.adapter.rec_in_game = [&] { if (rec) rec->resume_game(); };   // (a kept boot's state loaded: past the game's entry)
	// (the boot of a match this side would host, made on another board while they wait: boot_ahead.h)
	vf4net::BootAhead pre;
	static const bool no_ahead = getenv("VF4PLAY_NO_PREBOOT") != nullptr;
	auto ahead_take = [&] {
		std::vector<uint8_t> st;
		const uint64_t key = pre.key();
		if (!pre.take(st)) return;
		online.adapter.keep_boot(key, std::move(st));
		fprintf(stderr, "online: the match's boot made ahead, in %.1f s, while waiting\n", pre.seconds());
	};
	online.adapter.ahead = [&](uint64_t key) {
		if (pre.key() != key) { pre.stop(); return; }   // (another match's: this one's own now, with nothing beside it)
		const uint64_t t0 = SDL_GetTicks();
		while (pre.running()) { online.adapter.booting(); SDL_Delay(15); }
		if (SDL_GetTicks() - t0 > 30) fprintf(stderr, "online: the match's boot under way already: waited %.1f s for it\n", double(SDL_GetTicks() - t0) / 1000);
		ahead_take();
	};
	auto ahead_tick = [&] {
		static uint64_t looked = 0;
		if (no_ahead || SDL_GetTicks() - looked < 250) return;
		looked = SDL_GetTicks();
		auto &hs = online.adapter.host_start;
		if (!pre.running()) ahead_take();
		if (!online.in_room2() && !online.hosting_soon() && !online.waiting() && !online.playing() && !match_on) {   // (online left)
			if (!hs.on && !pre.key()) return;
			pre.stop();
			hs.on = false;
			online.adapter.forget_boots();
			return;
		}
		if (match_on || pre.running() || !online.hosting_soon()) return;
		// the start's settings, battery RAM and clock: taken once, again only when the player changes a setting (the battery
		// RAM read twice alike: the game may be writing it)
		const uint8_t *ee = nvram_away ? own_eeprom : board->maple.eeprom, *sr = nvram_away ? own_sram : board->sram;
		std::vector<uint8_t> ram(sr, sr + sizeof own_sram);
		if (memcmp(ram.data(), sr, ram.size())) return;
		int now_set[SETTING_COUNT] = {}, was_set[SETTING_COUNT] = {};
		const bool can = vf4_settings_read(*board, ram.data(), now_set), had = hs.on && vf4_settings_read(*board, hs.sram.data(), was_set);
		if (!hs.on || can != had || memcmp(now_set, was_set, sizeof now_set)) {
			memcpy(hs.eeprom, ee, sizeof hs.eeprom);
			hs.sram = std::move(ram);
			hs.rtc = board->aica.rtc_start;
			hs.on = true;
		}
		// (a card in the match when either player has one: with none here, the other's most likely; without one last)
		const std::vector<uint8_t> blob = online.soon_blob();
		for (const bool cards : {true, false}) {
			if (!cards && online.adapter.own_card.on) break;
			const uint64_t key = vf4net::Adapter::key_for(blob, cards);
			if (!key || online.adapter.has_boot(key) || pre.key() == key) continue;   // (the same one failed: not again)
			pre.start(zip, export_bios, blob, cards);
			break;
		}
	};
	online.adapter.on_begin = [&] {
		if (!nvram_away)   // (this player's own, given back after the match)
		{
			memcpy(own_eeprom, board->maple.eeprom, sizeof own_eeprom);
			memcpy(own_sram, board->sram, sizeof own_sram);
			nvram_away = true;
			online.adapter.own_eeprom = own_eeprom, online.adapter.own_sram = own_sram;   // (a room's next blob from these)
		}
		if (region_played() != RomSet::EXPORT && board->bios != export_bios)   // (every side's board Export's: Arcade > Country is offline's)
		{
			export_region();
			fprintf(stderr, "Country: Export for online (%s again after)\n", naomi2::region_name(region_played()));
		}
		{
			std::lock_guard<std::mutex> lk(mtx);
			booting = false;   // (a solo boot under way when the match came: the match's own boot is the one now)
			a_gen++;   // (the last match's pictures still queued: dropped)
			for (auto &j : jobs) spare_jobs.push_back(std::move(j));
			jobs.clear();
		}
		blank = true;   // (the screen black under the versus card till the match's first picture, not the last match's held)
		match_shape = online.adapter.shape;   // (the host's picture shape, as the game's patched to it)
		wide.leave("another match");
		wide_shape = -1;
		a_shape = match_view(match_shape);
		hold_test = hold_service = 0;
		{
			std::lock_guard<std::mutex> g(screen_m);
			net_tally = {};
			net_watch_reset = true;
		}
	};
	std::function<void()> net_on_field = [&] {
		ws_shape = online.adapter.shape;
		ws_aspect = shape_aspect(ws_shape);
		ws_patched = online.adapter.field_patches();
		if (!unseen)   // (the card panels: as offline, from the fields shown, not a rollback's run again)
		{
			static unlocks::Watch watch;
			static std::vector<unlocks::Watch::Result> ended;
			Vf4Screen sc;
			if (!vf4_screen_read(*board, sc)) sc = Vf4Screen{};
			Vf4Fight fight;
			const bool read = vf4_fight_read(*board, fight);
			std::vector<unlocks::Watch::Result> mine;   // (this side's player's matches: Progress, as offline's against a person)
			const int me = online.adapter.is_host ? 0 : 1;
			{
				// A versus's treasure online (both with cards: the game runs it there too): this side's card read as it
				// stands (it holds no items online), a change kept once it's held 60 fields, far past any rollback, so a
				// run that's taken back gives nothing; new item bits and fight money to Game > Online profile's, as offline
				struct Held { bool on = false; int fighter = -1, money = 0; uint64_t bits = 0; };
				static Held base, pend;
				static uint64_t pend_at = 0;
				static const void *for_session = nullptr;
				if (for_session != online.session_key()) base = pend = Held{}, for_session = online.session_key();
				Held now;
				if (!online.adapter.watching && online.adapter.cards_on)   // (a watcher's none: no prize of theirs)
					now.on = vf4_card_prize_read(*board, me, now.fighter, now.bits, now.money);
				const uint64_t at = online.adapter.frame;
				auto same = [](const Held &x, const Held &y) { return x.on == y.on && x.fighter == y.fighter && x.bits == y.bits && x.money == y.money; };
				if (!now.on || !base.on || now.fighter != base.fighter) base = now, pend = Held{};   // (no card, or another fighter's: a new start)
				else if (same(now, base)) pend = Held{};
				else if (!same(now, pend)) pend = now, pend_at = at;
				else if (at >= pend_at + 60)
				{
					AwardEvent e{me, net_prof, net_prof >= 0 ? prof_epoch[size_t(net_prof)] : 0, now.fighter, {}, -1, 0, {}};
					if (const uint64_t fresh = now.bits & ~base.bits)
						for (int i = 1; i < 200; i++)
							if (const int b = vf4_card_item_bit(*board, now.fighter, i); b >= 0 && (fresh >> b & 1)) e.items.push_back(uint8_t(i));
					if (now.money > base.money) e.money = 50 * (now.money - base.money);
					base = now, pend = Held{};
					if (net_prof >= 0 && (!e.items.empty() || e.money > 0))
					{
						for (int k = 0; k < 4; k++) e.lists[size_t(k)] = vf4_custom_items(*board, e.fighter, k);
						fprintf(stderr, "Items: online treasure for this side: %zu items, %d G\n", e.items.size(), e.money);
						std::lock_guard<std::mutex> g(looks_m);
						award_q.push_back(std::move(e));
					}
				}
			}
			{
				std::lock_guard<std::mutex> g(screen_m);
				if (net_watch_reset) { watch.reset(); net_watch_reset = false; }
				if (read && watch.field(fight, ended))
					for (const unlocks::Watch::Result &r : ended)
						if (r.fighter >= 0 && r.fighter < VF4_FIGHTERS)
						{
							if (r.vs_person) net_tally[size_t(r.player & 1)][size_t(r.fighter)][r.won ? 0 : 1]++;   // (the record's: against people, not the winner's matches against the computer while the other's away)
							if (!online.adapter.watching && (r.player & 1) == me) mine.push_back(r);
						}
				shared_screen = sc;
			}
			// (a ranking match: the room's always, else the game's flags seen up in it (vf4_ranking_patch leaves them only
			// for one); read through the match, taken with its result)
			static bool net_seen_ranked = false;
			if (online.adapter.frame < 2) net_seen_ranked = false;   // (a match's start: nothing of the one before)
			if (vf4_ranking_now(*board)) net_seen_ranked = true;
			const bool net_ranked = online.adapter.ranking >= 2 || net_seen_ranked, net_game_banner = net_seen_ranked;
			if (!mine.empty()) net_seen_ranked = false;
			if (!mine.empty())   // (scored for the profile it was played with: Player 1's, as the handshake sent)
			{
				std::lock_guard<std::mutex> g(earn_m);
				for (unlocks::Watch::Result r : mine)
				{
					EarnEvent e{r, {}};
					e.r.player = 0;   // (against a person or, the other side gone, the computer: as the game had it)
					e.profile = net_prof;   // (Game > Online profile's, as sent)
					e.r.ranked = net_ranked;   // (the room's ranking matches: this one one, or not)
					e.game_banner = net_game_banner && r.vs_person;
					for (int k = 0; k < 4; k++) e.lists[size_t(k)] = vf4_custom_items(*board, r.fighter, k);
					earn_q.push_back(std::move(e));
				}
			}
			naomi2::Vf4Card &c = online.adapter.cards[me];   // (and its titles: a versus between two cards)
			static Vf4CardTitles last_out;   // (a rollback's state can bring the same hand-back again: added once)
			static int last_fighter = -1;
			if (online.adapter.cards_on && !online.adapter.watching && c.titles_new && !(last_fighter == c.titles_fighter && last_out == c.titles_out))
			{
				// (titles_new left as it is: the card is rollback state both sides hash, and only this side's would be
				// cleared, a desync; last_out keeps it from being added twice. And the card's points are the match's
				// running total for the fighter: only what this game added goes on, the last total taken off (a new
				// card, its points under the last's, starts again))
				last_fighter = c.titles_fighter, last_out = c.titles_out;
				static std::array<Vf4CardTitles, VF4_FIGHTERS> sent{};
				static const void *sent_for = nullptr;
				if (sent_for != online.session_key()) sent = {}, sent_for = online.session_key();   // (a new session: its cards' totals start again)
				const size_t f = size_t(std::clamp(c.titles_fighter, 0, VF4_FIGHTERS - 1));
				Vf4CardTitles add = c.titles_out;
				bool again = true;
				for (int i = 0; i < 8; i++) for (int j = 0; j < 3; j++) again = again && c.titles_out.pt[i][j] >= sent[f].pt[i][j];
				if (again) for (int i = 0; i < 8; i++) for (int j = 0; j < 3; j++) add.pt[i][j] = uint16_t(c.titles_out.pt[i][j] - sent[f].pt[i][j]);
				sent[f] = c.titles_out;
				std::lock_guard<std::mutex> g(looks_m);
				title_q.push_back({0, c.titles_fighter, add, true, net_prof});
			}
		}
		field_done = true;
		board->cpu.stop();
	};
	online.adapter.run = [&](bool resim) {
		unseen = resim;
		if (resim) rolled_back = true;
		board->on_field = net_on_field;
		field_done = false;
		while (!field_done)
			board->cpu.run();
		// (tests: VF4PLAY_TEST_SLOW_MS=N: every online frame N ms longer, run again or not, as on a slower machine: the
		// testers' PCs take 7 ms a frame where this Mac takes 3, and only they heard what that does to rollbacks)
		if (static const double slow = getenv("VF4PLAY_TEST_SLOW_MS") ? atof(getenv("VF4PLAY_TEST_SLOW_MS")) : 0; slow > 0)
		{
			const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(slow);
			while (std::chrono::steady_clock::now() < until) {}
		}
		unseen = false;
		if (!resim && !online.adapter.mute) play_samples();
		samples.clear();
		if (!resim)
		{
			std::lock_guard<std::mutex> lk(mtx);
			fields++;
			if (fields % 600 == 0) stat_line();   // (core: the match's frame step, its own log line)
		}
	};
	// A watched match at this player's own shape when it's wider than the match's (wide_view.h): its second board made as
	// the watch begins and gone with it, and the window's shape its pictures' while they're shown (each pass of the main
	// loop, which runs the watched frames too). VF4PLAY_NO_WIDE_WATCH=1: none, the match's own shape as it was before
	static const bool no_wide = getenv("VF4PLAY_NO_WIDE_WATCH") != nullptr;
	auto wide_pass = [&] {
		const int own = own_fixed_shape();
		const bool want = !no_wide && online.watching() && match_shape >= 0 && shape_aspect(own) > shape_aspect(match_shape) + 1e-4f;
		if (want && !wide.is_open())
		{
			wide.open(zip, [&](const Ta::Frame &f, Board &b, bool patched, int shape, bool first) { take_frame(f, &b, patched, shape, shape_aspect(shape), first, false); });
			online.adapter.wide_before = [&](const uint16_t in[2], bool resim) {
				const int o = own_fixed_shape();
				if (shape_aspect(o) > shape_aspect(online.adapter.shape) + 1e-4f) wide.before(online.adapter, o, in, !resim);
				else wide.leave("no wider than the match now");
			};
			online.adapter.wide_after = [&] { wide.after(online.adapter, *board); };
		}
		else if (!want && wide.is_open())
		{
			online.adapter.wide_before = nullptr;
			online.adapter.wide_after = nullptr;
			wide.close();
		}
		// The watched match itself slowed by the second board (two on a machine with hardly the cores for one: the board
		// beside it keeps up and never says so): frames waiting to be run for 4 s on end, and fewer run than come, 57 a
		// second. A line that's slow has none waiting. (16 Dec: an ARM64 machine with no GPU, 45 a second alone, 22 with it)
		{
			static uint64_t since = 0;
			static uint32_t from = 0;
			const uint64_t t = SDL_GetTicks();
			const uint32_t at = online.watch_at();
			if (!want || wide.showing() < 0 || online.watch_spare() < 20 || at < from) since = t, from = at;
			else if (t - since >= 4000)
			{
				if (double(at - from) * 1000 / double(t - since) < 57) wide.give_up("the match itself slowed on this machine");
				since = t, from = at;
			}
		}
		if (const int now = wide.showing(); now != wide_shape)
		{
			wide_shape = now;
			if (match_shape >= 0) a_shape = now >= 0 ? now : match_view(match_shape);
			fprintf(stderr, "wide view: %s\n", now >= 0 ? (std::string("shown, ") + shape_name(now)).c_str() : "not shown: the match's own pictures");
		}
	};
	uint16_t step_carry = 0;   // (a Start pressed for a step that couldn't run: it goes with the next one tried)
	// A Rooms 2 room's seat over (or its watched match), the player still in the room: what was the match's shown no
	// more, but no EEPROM or battery RAM given back nor the game restarted (the room's next match, watched or played,
	// comes at once; the room left, end_match does it all): the board held still meanwhile, on its last picture
	auto end_seat = [&] {
		park_core();
		if (match_on) fprintf(stderr, "online: Rooms 2: the room's match over for this player at field %llu; still in the room\n", (unsigned long long)fields);
		match_on = false;
		menu.set_notice("");
		// (no hide_versus: the room's own card, shown again each pass for a second, times out by itself; hidden here it
		// blinked off when a watch ended under the next pair's card)
		step_carry = 0;
		menu.set_net("", 0);
	};
	// back to playing alone, from the boot, with this player's own EEPROM and battery RAM
	// (room_solo: a room's holder alone at its table, nobody to play: back to their own game without leaving the room,
	// the Online page not opened and the kept boots kept for the next challenger's match)
	bool room_solo = false;
	auto end_match = [&](bool in_room = false) {
		park_core();
		const bool reopen = match_on || nvram_away;
		if (match_on) fprintf(stderr, "online: the match ended; back to playing alone\n");
		match_on = false;
		match_shape = -1;
		a_shape = own_shape();
		menu.set_notice("");
		menu.set_banner("");
		menu.hide_versus();
		menu.set_net("", 0);
		if (nvram_away || reopen)
		{
			if (nvram_away)
			{
				memcpy(board->maple.eeprom, own_eeprom, sizeof own_eeprom);
				memcpy(board->sram, own_sram, sizeof own_sram);
				nvram_away = false;
				online.adapter.own_eeprom = online.adapter.own_sram = nullptr;
			}
			if (!in_room) online.adapter.forget_boots();   // (online left: the kept boots' memory back)
			u8 ee[128], sr[sizeof board->sram];
			memcpy(ee, board->maple.eeprom, sizeof ee);
			memcpy(sr, board->sram, sizeof sr);
			own_clock();   // (this computer's again, after an online match's host's)
			own_region();
			board->reset();
			memcpy(board->maple.eeprom, ee, sizeof ee);
			memcpy(board->sram, sr, sizeof sr);
			naomi_eeprom_free_play(board->maple.eeprom, board->cart.rom, !cfg.arcade, cfg.cabinet);
			// (and no card of the match's left in the readers, 12 Dec: the offline game read the last opponent's, its name and
			// record on this player's side, till the game was started again; the players' own are made again at once)
			board->maple.card[0] = board->maple.card[1] = {};
			vf4_card_patch(*board);
			online.adapter.fresh_rec();
			board->on_field = own_on_field;
			std::lock_guard<std::mutex> lk(mtx);
			fields = 0;
			warm_at = -1, warm_state = {};   // (as above)
			booting = true;
			a_gen++;        // (the match's last pictures dropped and the screen black till the game's own, as a Reset's:
			blank = true;   // the match's last picture stayed up through the unseen boot, and looked stuck, 12 Dec)
			for (auto &j : jobs) spare_jobs.push_back(std::move(j));
			jobs.clear();
		}
		menu.set_title(tr::TITLE_PAUSED);
		unpark_core();
		if (reopen && menu.ready() && !in_room)   // back on the Online page: what ended the match, and the same again a press away
		{
			if (menu.is_open()) menu.close();
			menu.open(main_page());
			menu.select_row(online_row);
			menu.push(online_page());
		}
		sync_sound();
	};
	// Reset, as VF1-VF3 Recomp's: the menu closes, a paused game unpauses, the screen goes black and the boot runs as at
	// the start (unseen the PC way), with this player's EEPROM and battery RAM (saved first, and Arcade's settings
	// written into them) and this computer's clock. Never in an online match: that's the host's board.
	reset_now = [&] {
		if (match_on || nvram_away) { fprintf(stderr, "(no reset: an online match's board)\n"); return; }
		park_core();
		if (arcade_changed && vf4_settings_write(*board, arcade_set))
			fprintf(stderr, "Arcade: the game's settings changed, saved for its start\n");
		arcade_changed = arcade_have = false;
		if (region_want != cfg.region)
		{
			cfg.region = region_want;
			cfg_dirty = true;
			own_region();
			fprintf(stderr, "Country: %s, for this start on\n", naomi2::region_name(cfg.region));
		}
		if (nv_saver.joinable()) nv_saver.join();   // (the minute's save under way: done first, the same files)
		save_file(game_dir + "/eeprom.bin", board->maple.eeprom, sizeof board->maple.eeprom);
		save_file(game_dir + "/sram.bin", board->sram, sizeof board->sram);
		u8 ee[128], sr[sizeof board->sram];
		memcpy(ee, board->maple.eeprom, sizeof ee);
		memcpy(sr, board->sram, sizeof sr);
		own_clock();
		board->reset();
		memcpy(board->maple.eeprom, ee, sizeof ee);
		memcpy(board->sram, sr, sizeof sr);
		naomi_eeprom_free_play(board->maple.eeprom, board->cart.rom, !cfg.arcade, cfg.cabinet);
		vf4_card_patch(*board);
		online.adapter.fresh_rec();
		{
			std::lock_guard<std::mutex> lk(mtx);
			fields = 0;
			warm_at = -1, warm_state = {};   // (as above)
			ticks = ahead;
			booting = !cfg.arcade;
			a_game_ran = a_in_test = false;
			a_gen++;   // (the pictures still queued or being drawn from before: dropped, the screen black till the new game's)
			for (auto &j : jobs) spare_jobs.push_back(std::move(j));
			jobs.clear();
		}
		if (menu.is_open()) menu.close();
		p_paused = false;
		blank = true;
		unpark_core();
		sync_sound();
		fprintf(stderr, "the game restarted\n");
	};
	// The button this player presses for Start (player 1's controls): a pad's own name for it, else the key
	auto start_button = [&]() -> std::string {
		const int b = cfg.ctl[0].pad[C_START];
		std::string n;
		if (pads[0] && b != PAD_NONE)
		{
			const char *bn = b == PAD_LT ? "LT" : b == PAD_RT ? "RT" : SDL_GetGamepadStringForButton(SDL_GamepadButton(b));
			n = bn ? bn : "START";
		}
		else
			n = SDL_GetScancodeName(SDL_Scancode(cfg.ctl[0].key[C_START]));
		for (char &ch : n) ch = char(toupper(uint8_t(ch)));
		return n;
	};
	std::string room2_far_note;   // (Max ping's note as it was said: not kept for a later match once the room's own screen has said it; VF1-VF3's)
	online.clock = [] { return double(SDL_GetTicksNS()) / 1e6; };   // (poll's own clock: a session dates each packet as it reads it)
	Online::Phase online_was = Online::Phase::off;
	std::string online_code_was;
	uint64_t online_refresh_t = 0;
	// A match found (a room's call, a match joined), as VF1-VF3's chime.h: the window flashed in the Dock or the
	// taskbar if it's not the one in front (a player waiting in another window), till it's chosen. (Their chime, the
	// game's coin sound made by its sound board, none here yet.) Hidden tests' windows: never
	auto match_found_flash = [&] {
		static const bool hidden = getenv("VF4PLAY_HIDDEN") != nullptr;
		if (hidden) { fprintf(stderr, "online: a match found: the window not flashed (hidden)\n"); return; }
		if (win && !(SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS)) SDL_FlashWindow(win, SDL_FLASH_UNTIL_FOCUSED);
	};
	auto online_pass = [&] {
		// (changed while waiting for a match, in the menu or at the select: sent with the next one, and its result that
		// profile's. Not once a session has sent the old one: that match is still the old one's)
		if (online_stale && online_ready && !match_on && online.adapter.sent_extra.empty()) online_identity();
		online.poll(double(SDL_GetTicksNS()) / 1e6);
		wide_pass();
		Online::Notice n;
		while (online.next_notice(n))
		{
			if (n.kind == Online::Notice::called) {   // (a Rooms 2 room's line: this player's turn, the ready check: as a match found)
				match_found_flash();
				fprintf(stderr, "online: %s\n", Online::log_masked(n.text.en()).c_str());
				continue;
			}
			if (n.kind == Online::Notice::left_room) { menu.toast(n.text.str(), 8); fprintf(stderr, "online: %s\n", Online::log_masked(n.text.en()).c_str()); continue; }
			if (n.kind == Online::Notice::watch_failed) {   // (a room's watch that never got going: said, the room's page (its WATCH to try again))
				menu.toast(n.text.str(), 8);
				fprintf(stderr, "online: %s\n", Online::log_masked(n.text.en()).c_str());
				menu.hide_versus();
				if (menu.ready() && !menu.is_open()) {   // (a page the player has open (settings, a key being set) left as it is: the toast says it)
					menu.open(main_page());
					menu.select_row(online_row);
					online_menu::room2_start_on_leave = true;   // (WATCH selected to try again, never READY)
					menu.push(online_page());
					online_menu::room2_start_on_leave = false;
				}
				continue;
			}
			if (n.kind == Online::Notice::tip && online.in_room2())
			{
				menu.toast(n.text.str(), 6);
				room2_far_note = n.too_far ? n.text.str() : std::string();
				fprintf(stderr, "online: %s\n", Online::log_masked(n.text.en()).c_str());
				continue;
			}
			if (n.kind == Online::Notice::joined || n.kind == Online::Notice::watching)
			{
				const bool watching = n.kind == Online::Notice::watching;
				if (!watching) match_found_flash();
				match_on = true;
				p_paused = false;   // (a match starts unpaused, as VF1-VF3's: main.cpp 4596)
				step_carry = 0;
				if (menu.is_open()) menu.close();
				sync_sound();
				const std::string host = online.player_name(0), guest = online.player_name(1);
				const int ms = online.ping();
				if (watching && online.in_room2()) online.room2_next_on();   // (the loser's banner not over the next match)
				if (watching)
					menu.show_versus({tr::VS_PLAYER_1, host, tr::VS_PLAYER_2, guest, tr::WATCHING_BEHIND, tr::WATCHING_HOW_TO_STOP, false,
					                  online.player_country(0), online.player_country(1)});
				else
					menu.show_versus({tr::VS_PLAYER_1_HOST, host, tr::VS_PLAYER_2, guest,
					                  ms > 0 ? tr::fill(online.via_relay() ? tr::VS_RELAY_MS : tr::VS_DIRECT_MS, {{"ms", std::to_string(ms)}})
					                         : std::string(online.via_relay() ? tr::VS_RELAY : tr::VS_DIRECT),
					                  online.slow_local() ? std::string(tr::VS_MAC_LOCAL) : online.in_room2() ? std::string() : std::string(tr::VS_BOTH_PRESS_START),   // (a room's seat presses Start itself)
					                  online.via_relay(),
					                  online.player_country(0), online.player_country(1)});
			}
			fprintf(stderr, "online: %s\n", Online::log_masked(n.text.en()).c_str());
		}
		ahead_tick();
		if (online.in_room2()) {   // (a room's seat or watched match over: still in the room)
			if (match_on && !online.playing()) end_seat();
			// (in a room, none of its matches played or watched here now (between seats, connecting, waiting for the next to
			// watch): the board stays still on its last picture, nothing of the player's reaching it. Run alone it played on
			// from the match before, and a Start began a match of its own there: a match the lobby never seated)
			// (15 Dec, shang: but alone at the table, nobody to play or watch, the player's own game meanwhile, as a Quick
			// match's wait has it: room_solo, set below once they've been alone a moment. Its Start begins nothing the
			// lobby knows of: an offline game of their own, dropped when a challenger's seat begins)
			else if (!match_on && !online.playing() && !room_solo) {
				bool stopped;
				{
					std::lock_guard<std::mutex> lk(mtx);
					stopped = park;
				}
				if (!stopped) park_core();
			}
		}
		else if ((match_on && !online.playing()) || (nvram_away && !online.playing() && !online.starting())) end_match();   // (ended, left, or never got going)
		else if (!match_on && !nvram_away && !online.starting())   // (a host waiting plays on alone meanwhile)
		{
			bool stopped;
			{
				std::lock_guard<std::mutex> lk(mtx);
				stopped = park;
			}
			if (stopped) unpark_core();
		}
		{   // (in a room, nothing of it on here (no seat starting or on, nothing watched): never a still picture that looks stuck.
			// Alone at the table after a match here: the room's page after a moment ("Waiting for a challenger"), LEAVE ROOM
			// selected (never READY: a mashing player's A would turn it off); never between YOU LOST and the next versus, nor
			// while a watch is coming. The menu closed (or never opened: a room just made over the player's own game), the
			// room's own screen over the board: this player waiting for a challenger, the two at the table, or "Your turn"
			// connecting; the room's code, Esc for its page (once a spell: then the menu as ever). Opened here and the room's
			// match back on: closed again
			static uint64_t idle_since = 0;
			static bool idle_paged = false, idle_opened = false, idle_menu_was = false, idle_pushed = false;
			const RoomMember *im = online.room2();
			const bool idle = online.in_room2() && online.phase() == Online::Phase::off && im && im->have_state;
			const bool alone = idle && im->pos == 0 && (im->has_a != im->has_b);   // (at the table, nobody to play)
			// (their own game while they wait: after 3 s alone with nobody in the line (a challenger on the way would find
			// the board a moment into a boot), not with the menu open, a seat starting or a match being watched. Those the
			// lobby passes over for Max ping, too far from this player, aren't on their way: the game goes on, and the line
			// over it says who's too far (a review's, 21 Dec: any at all in the line ended it, and that was never seen).
			// VF4PLAY_NO_ROOM_SOLO=1: as before, the room's page and the board still)
			static const bool no_room_solo = getenv("VF4PLAY_NO_ROOM_SOLO") != nullptr;
			const bool none_coming = im && std::all_of(im->line.begin(), im->line.end(), [](const RoomMember::Who &w) { return !w.ready && w.too_far; });
			const bool solo_ok = alone && !no_room_solo && none_coming && !online.starting() && !online.watching() && !online.playing() && !match_on;
			if (room_solo && !solo_ok) {
				room_solo = false;
				fprintf(stderr, "online: Rooms 2: no longer alone at the table: the player's own game set aside\n");
			} else if (!room_solo && solo_ok && idle_since && SDL_GetTicks() - idle_since > 3000 && !menu.is_open()) {
				room_solo = true;
				fprintf(stderr, "online: Rooms 2: alone at the table: the player's own game meanwhile%s\n", nvram_away ? " (from its start)" : "");
				menu.hide_versus();
				if (nvram_away) end_match(true);
				else {
					bool stopped;
					{
						std::lock_guard<std::mutex> lk(mtx);
						stopped = park;
					}
					if (stopped) unpark_core();
				}
			}
			if (!idle) {
				if (idle_opened && menu.is_open() && menu.depth() <= 2 && menu.top_name() == tr::P_ONLINE.c_str() && !menu.capturing() &&
				    (online.watching() || online.starting() || online.playing())) menu.close();
				idle_since = 0;
				idle_paged = idle_opened = idle_pushed = false;
			} else {
				if (!idle_since) idle_since = SDL_GetTicks();
				if (!idle_paged && alone && nvram_away && no_room_solo && SDL_GetTicks() - idle_since > 3000 && menu.ready()) {
					idle_paged = true;
					if (!menu.is_open()) {
						idle_opened = idle_pushed = true;
						fprintf(stderr, "online: Rooms 2: alone at the table: the room's page\n");
						menu.open(main_page());
						menu.select_row(online_row);
						online_menu::room2_start_on_leave = true;   // (LEAVE ROOM selected, not READY)
						menu.push(online_page());
						online_menu::room2_start_on_leave = false;
					}
				} else if (menu.is_open() && !idle_menu_was && !idle_pushed && menu.depth() == 1 && !menu.capturing() && menu.ready()) {
					idle_pushed = true;   // (Esc: the room's page at once, the menu under it; once a spell)
					menu.select_row(online_row);
					online_menu::room2_start_on_leave = true;   // (not opened on READY: an Enter there would make this player AWAY)
					menu.push(online_page());
					online_menu::room2_start_on_leave = false;
				}
				if (!menu.is_open() && !room_solo) {
					// ("Your turn, connecting" only while the lobby seats this table's pair (CONNECTING): just after a match is
					// decided its state still has the two at the table (DECIDED, READY), the loser too, till the next pair's is in)
					const bool two = im->has_a && im->has_b, seated = two && im->pos == 0 && im->phase == "CONNECTING";
					const std::string left = im->has_a ? im->a.name : std::string("?"), right = im->has_b ? im->b.name : std::string("?");
					// (Max ping, as VF1-VF3's: the next in line kept from the one at the table. Said here: the one passed over in
					// place of "Waiting for a challenger" (they are one), the one at the table under it, where the room's code
					// is. Its note is held back while this screen's up: after a while of this screen saying it, not kept for
					// the next match, where it would come up late)
					const std::string too_far = online.room2_far_line(true);
					if (!too_far.empty() && !room2_far_note.empty() && SDL_GetTicks() - idle_since > 8000)
					{
						if (menu.toast_text() == room2_far_note) menu.toast("");
						room2_far_note.clear();
					}
					menu.show_versus({tr::VS_PLAYER_1, left, tr::VS_PLAYER_2, right,
					                  seated ? std::string(tr::ROOM2_CHIP_YOUR_TURN) + " \xC2\xB7 " + std::string(tr::ST_CONNECTING_OPPONENT) :
					                  !too_far.empty() && im->pos != 0 ? too_far : two ? std::string() : std::string(tr::ROOM2_WAITING),
					                  (!too_far.empty() && im->pos == 0 ? too_far : tr::fill(tr::ROOM2_CODE, {{"code", online.room_code()}})) + "  \xC2\xB7  " + std::string(tr::ROOM2_IDLE_HINT), false,
					                  im->has_a ? im->a.country : std::string(), im->has_b ? im->b.country : std::string()}, 1.0);
				}
			}
			idle_menu_was = menu.is_open();
		}
		static bool said_interrupted = false;
		watch_calm.store(online.watching(), std::memory_order_relaxed);
		{
			// (and this thread: a watched match's fields, its catch-up flat out included, run here, the core parked; a Mac
			// app's main thread is user-interactive, elsewhere normal; while watching a step below)
			static bool main_calm = false;
			if (online.watching() != main_calm)
			{
				main_calm = online.watching();
#ifdef __APPLE__
				pthread_set_qos_class_self_np(main_calm ? QOS_CLASS_USER_INITIATED : QOS_CLASS_USER_INTERACTIVE, 0);
#else
				SDL_SetCurrentThreadPriority(main_calm ? SDL_THREAD_PRIORITY_LOW : MAIN_PRIORITY);
#endif
			}
		}
		const bool interrupted = online.playing() && online.interrupted() && (said_interrupted || (online.hold_left() <= 6 && !menu.versus_showing()));
		said_interrupted = interrupted;
		int wait = online.playing() && !menu.is_open() && !menu.versus_showing() && !interrupted ? online.start_wait() : 0;
		if (online.in_room2() && wait != 3) wait = 0;   // (in a room, "press Start" only for this player's rematch)
		const bool press = wait == 1 || wait == 3;
		// (a room's host, someone in its line: the guest about to make way for them, said for the moment before)
		std::string r2_name;
		const int r2_banner = online.room2_banner(r2_name), r2_ready = online.room2_ready_left();
		const RoomMember *r2m = online.room2();
		if (online.making_way()) menu.set_banner(tr::BANNER_NEXT_IN_LINE, tr::fill(tr::BANNER_MAKES_WAY, {{"name", online.opponent()}}));
		else if (r2_ready >= 0) {   // (a Rooms 2 room's ready check: this player called, its seconds counting down)
			const std::string stays = !r2m ? "" : r2m->holder == "a" ? r2m->a.name : r2m->holder == "b" ? r2m->b.name : r2m->has_a ? r2m->a.name : r2m->b.name;
			menu.set_banner(tr::fill(tr::ROOM2_GET_READY_N, {{"n", std::to_string(r2_ready)}}), (stays.empty() ? std::string(tr::ROOM2_CHIP_YOUR_TURN) : tr::fill(tr::ROOM2_YOU_PLAY, {{"name", stays}})));
		} else if (r2_banner == 1) menu.set_banner(tr::fill(tr::ROOM2_LOST_NEXT, {{"name", r2_name}}), tr::ROOM2_TO_LINE);
		// (no HERE COMES A NEW CHALLENGER nor the winner's "you stay on" over the game (2, 4): the versus screen says who's on
		// next, nothing tacked on between the room's matches)
		else if (r2_banner == 3) menu.set_banner(tr::ROOM2_YOURE_NEXT);
		else if (r2_banner == 5 && r2m) menu.set_banner(room2_streak_text(r2m->streak), tr::fill(tr::ROOM2_FORFEIT, {{"name", r2_name}}));
		else if (match_on || online.phase() != Online::Phase::off)
			menu.set_banner(press ? std::string(tr::BANNER_PRESS) : wait ? tr::fill(tr::BANNER_WAITING_FOR, {{"name", online.opponent()}}) : "",
			                wait == 2 ? std::string(tr::BANNER_TO_PRESS_START) : wait == 3 ? std::string(tr::BANNER_FOR_REMATCH)
			                : wait == 4 ? std::string(tr::BANNER_TO_PRESS_REMATCH) : "", press ? start_button() : "");
		else if (online.in_room2()) menu.set_banner("");   // (alone at the table, the player's own game on: "... left: you win by forfeit" stayed over it till the next challenger)
		if (menu.is_open() && online.in_room2()) menu.set_banner("");   // (a Rooms 2 room's banners never over the menu's buttons: its page says the same)
		// (a Rooms 2 room's next match, seated or watched, on its way: its versus screen, the two at the table as the lobby has
		// them, held over the last picture till the match is up, how it's going in its line (connecting, catching up), never a
		// notice's card come and gone between the room's matches: one versus screen from the seat to the fight)
		const bool r2_next_vs = r2m && online.in_room2() && r2m->has_a && r2m->has_b && (r2m->phase == "CONNECTING" || r2m->phase == "PLAYING") &&
		                        !interrupted && (online.starting() || (online.waiting() && r2m->in_seat) || online.watch_between() ||
		                                         (online.watching() && !online.watch_showing()) ||
		                                         (online.watching() && r2m->phase == "CONNECTING" && online.watch_still(700)));
		static uint64_t r2_vs_since = 0;   // (its line says how it's going only after a moment: a quick start never shows "catching up")
		static int r2_vs_pct = -1;         // (the highest "Catching up n%" said for this match's catch-up: never lower after it)
		static uint64_t r2_vs_match = 0;   // (the match it's for: a new match's catch-up counts from its own start)
		static bool r2_vs_short = false;   // (that match's catch-up a few seconds' worth when it began: no percentage, its picture in a moment)
		if (!r2_next_vs) { r2_vs_since = 0; r2_vs_pct = -1; r2_vs_match = 0; r2_vs_short = false; }
		else if (!r2_vs_since) r2_vs_since = SDL_GetTicks();
		// (one owner: the room page while it's open, the versus screen down meanwhile)
		if (r2_next_vs && menu.is_open()) menu.hide_versus();
		else if (r2_next_vs) {
			const bool catching = online.watching() && online.watch_has_match() && !online.watch_showing() && !online.watch_between();
			const int pct = catching && online.watch_catching() ? online.watch_progress() : -1;
			if (pct >= 0 && online.watch_match_id() != r2_vs_match) {
				r2_vs_match = online.watch_match_id();
				r2_vs_pct = -1;
				r2_vs_short = online.watch_behind() < 300;   // (5 s of frames: the next pair's match just begun, or a moment behind)
			}
			if (pct > r2_vs_pct && pct > 0 && !r2_vs_short) r2_vs_pct = pct;
			const bool said = catching && r2_vs_pct > 0 && online.watch_match_id() == r2_vs_match;
			const std::string how = said ? tr::fill(tr::WATCH_CATCHING_UP, {{"pct", std::to_string(r2_vs_pct)}})
			                       : pct >= 0 ? std::string(tr::WATCH_GETTING)
			                       : SDL_GetTicks() - r2_vs_since < 3000 && !online.watching() ? std::string() : online.watching() ? online.watch_status() : online.status();
			menu.show_versus({tr::VS_PLAYER_1, r2m->a.name, tr::VS_PLAYER_2, r2m->b.name, how, online.watching() ? std::string(tr::WATCHING_HOW_TO_STOP) : std::string(),
			                  false, r2m->a.country, r2m->b.country}, 1.0);
		}
		if (interrupted)
			menu.set_notice(tr::fill(tr::BANNER_WAITING_FOR, {{"name", online.opponent()}}), tr::fill(tr::NOTICE_DROPPED, {{"n", std::to_string(online.hold_left())}}),
			                tr::NOTICE_CARRIES_ON);
		else if (r2_next_vs || (online.in_room2() && online.watch_between())) menu.set_notice("");   // (said in the versus screen's line; between the room's matches nothing)
		// (10 Dec, foops: a room's watcher whose two left before their match began kept STARTING THE MATCH, "Getting the
		// match...", up over the room page, the two fighting for the top. In a Rooms 2 room it's said only while a match
		// is on at its table, and never over its page: the room page says what's going on)
		else if (online.in_room2() && online.watching() && (menu.is_open() || !(r2m && (r2m->phase == "CONNECTING" || r2m->phase == "PLAYING"))))
			menu.set_notice("");
		else if (online.starting()) menu.set_notice(tr::NOTICE_STARTING, online.status());
		else if (online.watch_between()) menu.set_notice(tr::MATCH_OVER, online.watch_status());
		else menu.set_notice("");
		std::string line;
		if (cfg.online.show_connection && online.waiting() && !online.starting())   // (playing alone meanwhile: still waiting, and where)
			line = online.phase() == Online::Phase::hosting && online.by_code() && !online.is_random()
				? (online.room_code().empty() ? std::string(tr::LINE_HOSTING_A_ROOM) : tr::fill(tr::LINE_HOSTING_ROOM, {{"code", online.room_code()}})) + "   " + online.status()
				: online.phase() == Online::Phase::hosting && !online.by_code()
				? tr::fill(tr::LINE_HOSTING_AT, {{"address", online.local_address().empty() ? std::string(tr::LINE_NO_NETWORK) : online.local_address()}}) + "   " + online.status()
				: online.status();
		if (room_solo && !menu.is_open())   // (a room's lone holder playing meanwhile: still waiting, and the room's code)
		{
			// (VF4's own: the lone holder plays the game meanwhile, so the room's waiting screen isn't up. Max ping's
			// "too far" said on this line then, in place of Waiting for a challenger)
			const std::string too_far = online.room2_far_line(true);
			line = (too_far.empty() ? std::string(tr::ROOM2_WAITING) : too_far) + "   " + tr::fill(tr::ROOM2_CODE, {{"code", online.room_code()}}) + "  \xC2\xB7  " + std::string(tr::ROOM2_IDLE_HINT);
		}
		static game_menu::net_cells cells;
		static uint64_t cells_at = 0;
		static bool had_cells = false;
		if (!online.playing() || (!cfg.online.show_connection && !online.watching()) || menu.versus_showing())
		{
			had_cells = false;
			menu.set_net(menu.versus_showing() ? std::string() : line, 0);
		}
		else if (!had_cells || SDL_GetTicks() - cells_at >= 250 || online.interrupted() != cells.interrupted)
		{
			had_cells = online.connection(cells, cfg.online.show_connection == 2 && !online.watching());
			cells_at = SDL_GetTicks();
			if (had_cells) menu.set_net(cells);
			else menu.set_net(std::string(), 0);
		}
		// the Online page as things change: its rows made again with the phase, its status lines a few times a second
		static int room2_was = 0;
		const int room2_now = online.room2_version();
		if (menu.is_open() && room2_now != room2_was && menu.top_name() == tr::P_ONLINE.c_str() && !menu.capturing()) {
			room2_was = room2_now;   // (a Rooms 2 room's page: the table, the line, watching or not)
			menu.replace(online_page(), -1);
		} else if (menu.is_open() && online.room2_ready_left() >= 0 && menu.top_name() == tr::P_ONLINE.c_str() && SDL_GetTicks() - online_refresh_t > 250) {
			online_refresh_t = SDL_GetTicks();   // (its ready check's countdown)
			menu.refresh();
		} else if (menu.is_open() && (online.phase() != online_was || online.room_code() != online_code_was) && menu.top_name() == tr::P_ONLINE.c_str() && !menu.capturing())
			menu.replace(online_page(), -1);
		else if (menu.is_open() && online.phase() != online_was && !menu.capturing())
			menu.refresh();
		else if (menu.is_open() && online.playing() && !menu.capturing() && SDL_GetTicks() - online_refresh_t > 500)
		{
			online_refresh_t = SDL_GetTicks();
			menu.refresh();
		}
		else if (menu.is_open() && online.waiting() && SDL_GetTicks() - online_refresh_t > 250)
		{
			online_refresh_t = SDL_GetTicks();
			static std::string said;
			if (const std::string now = online.status(); now != said) { said = now; menu.refresh(); }
		}
		else if (menu.is_open() && online.phase() == Online::Phase::off && menu.top_name() == tr::P_ONLINE.c_str() && !menu.capturing())
			online_menu::keep_up(online, cfg.online, menu, online_page);
		online_was = online.phase();
		if (!menu.capturing()) online_code_was = online.room_code();
	};

	// ---- input ----
	int pad_coin[2] = {};   // (fields left of a coin from View tapped, Coin set as View: the arcade way)
	auto read_player = [&](int p, const bool *ks) {
		const player_controls &c = cfg.ctl[p];
		SDL_Gamepad *g = pads[p];
		u32 b = 0;
		// (View held: its combos', none of the pad's buttons reach the game; Coin set as View is View tapped: below)
		const bool view = g && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK);
		for (int a = 0; a < C_COUNT; a++)
		{
			if (a == C_MENU) continue;
			bool down = (c.key[a] && ks[c.key[a]]) || (c.key2[a] && ks[c.key2[a]]);
			if (a >= C_GUARD && g && !view)
			{
				const bool on_view = a == C_COIN && c.pad[a] == SDL_GAMEPAD_BUTTON_BACK;
				down = down || (!on_view && c.pad_down(g, c.pad[a])) || c.pad_down(g, c.pad2[a]);
			}
			if (down) b |= control_bits(a);
		}
		if (pad_coin[p] > 0) b |= NAOMI_COIN;
		if (g)
		{
			const int dead = 12000;
			int ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX), ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
			if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP) || ay < -dead) b |= NAOMI_UP;
			if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ay > dead) b |= NAOMI_DOWN;
			if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || ax < -dead) b |= NAOMI_LEFT;
			if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || ax > dead) b |= NAOMI_RIGHT;
		}
		return b;
	};
	auto menu_pressed = [&](const SDL_Event &e) {
		if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
		{
			if (e.key.scancode == SDL_SCANCODE_ESCAPE) return true;
			for (const auto &c : cfg.ctl)
				if ((c.key[C_MENU] && e.key.scancode == c.key[C_MENU]) || (c.key2[C_MENU] && e.key.scancode == c.key2[C_MENU])) return true;
		}
		if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
		{
			for (int p = 0; p < 2; p++)   // (not the Guide button: as VF1-VF3's)
			{
				if (!pads[p] || SDL_GetGamepadID(pads[p]) != e.gbutton.which) continue;
				// (Menu on View is View tapped, polled each pass, so View + LB and the like stay its combos)
				if (e.gbutton.button != SDL_GAMEPAD_BUTTON_BACK &&
				    (cfg.ctl[p].pad[C_MENU] == e.gbutton.button || cfg.ctl[p].pad2[C_MENU] == e.gbutton.button)) return true;
				// the touchpad's click (a PlayStation pad's) opens it too, unless it's a control, as VF1-VF3's
				if (e.gbutton.button == SDL_GAMEPAD_BUTTON_TOUCHPAD)
				{
					bool bound = false;
					for (int a = C_GUARD; a < C_COUNT; a++) bound |= cfg.ctl[p].pad[a] == SDL_GAMEPAD_BUTTON_TOUCHPAD || cfg.ctl[p].pad2[a] == SDL_GAMEPAD_BUTTON_TOUCHPAD;
					if (!bound) return true;
				}
				const bool l3 = SDL_GetGamepadButton(pads[p], SDL_GAMEPAD_BUTTON_LEFT_STICK), r3 = SDL_GetGamepadButton(pads[p], SDL_GAMEPAD_BUTTON_RIGHT_STICK);
				if (l3 && r3) return true;
			}
		}
		return false;
	};

	// ---- test hooks ----
	std::vector<TestEvent> test_keys = test_list("VF4PLAY_KEYS"), test_pad = test_list("VF4PLAY_PAD");
	std::vector<std::pair<uint64_t, std::string>> test_shots;
	if (const char *s = getenv("VF4PLAY_SHOTS"))
		for (std::string all = std::string(s) + ","; !all.empty(); all.erase(0, all.find(',') + 1))
		{
			const std::string t = all.substr(0, all.find(','));
			if (size_t c = t.find(':'); c != std::string::npos) test_shots.push_back({strtoull(t.c_str(), nullptr, 10), t.substr(c + 1)});
		}
	// (a video: frames from..to piped to ffmpeg as they're shown)
	uint64_t rec_from = 0, rec_to = 0;
	std::string rec_path;
	FILE *rec_pipe = nullptr;
	if (const char *r = getenv("VF4PLAY_RECORD"))
	{
		const std::string t = r;
		const size_t a = t.find(':'), b = a == std::string::npos ? a : t.find(':', a + 1);
		if (b != std::string::npos)
		{
			rec_from = strtoull(t.c_str(), nullptr, 10);
			rec_to = strtoull(t.c_str() + a + 1, nullptr, 10);
			rec_path = t.substr(b + 1);
		}
	}
	if (const char *z = getenv("VF4PLAY_SIZE"))
	{
		int w = 0, h = 0;
		if (sscanf(z, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) SDL_SetWindowSize(win, w, h);
	}
	SDL_JoystickID test_joy = 0;
	if (!test_pad.empty())   // a virtual gamepad the test presses
	{
		SDL_VirtualJoystickDesc d;
		SDL_INIT_INTERFACE(&d);
		d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
		d.naxes = SDL_GAMEPAD_AXIS_COUNT;
		d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
		d.name = "Test pad";
		test_joy = SDL_AttachVirtualJoystick(&d);
		fprintf(stderr, "(test) a virtual pad: %s\n", test_joy ? "attached" : SDL_GetError());
	}
	// (tests: VF4PLAY_TEST_PADS=A1+100,A1=150-400,B1+200,A1-500,...: virtual pads plugged in (+) and pulled out (-) at
	// those passes, and their South button held (=); the letter is the model, the number another GUID of it, as the same
	// pad's by Bluetooth and by USB. tools/mac/pads-test.sh)
	struct TestPad { std::string name; char what; uint64_t at, until; };
	std::vector<TestPad> test_pads;
	std::map<std::string, SDL_JoystickID> test_pads_in;
	std::vector<SDL_Joystick *> test_pads_open;
	if (const char *tp = getenv("VF4PLAY_TEST_PADS"))
		for (const char *c = tp; *c;)
		{
			char name[8] = {}, what = 0;
			unsigned long long at = 0, until = 0;
			if (sscanf(c, "%7[A-Z0-9]%c%llu-%llu", name, &what, &at, &until) >= 3) test_pads.push_back({name, what, at, until});
			c = strchr(c, ',');
			if (!c) break;
			c++;
		}
	SDL_Joystick *test_js = nullptr;
	std::vector<std::pair<uint64_t, int>> test_release;   // (a virtual button let go a few frames on)
	uint64_t frame = 0;

	// The display
	double tick_acc = 0;
	auto next_tick = clk::now();
	int sub_phase = 0;   // (smooth motion: the pictures of this field shown so far)
	bool smooth_fast = false;   // (smooth motion: the screen fast enough for in-betweens)
	// Smooth motion's pictures each refresh (a_pic_rate), as VF1-VF3's: the passes' clock, moved by the whole refreshes
	// each pass took and pulled a tenth of the way to the real clock (a hitch, more than 2 refreshes off: taken whole),
	// in pictures (pic_clock's whole part: the pictures due); the presents' time apart over many (the screen's real
	// rate: 59.94 for a screen that says 60)
	// (pass_rate, below: the passes' rate, any way they're paced: a window whose presents wait for the screen with vsync
	// off, as a Mac's, gives 120 at most, a frame limit of 144 or not)
	double pic_clock = 0, even_real = 0, even_shown = 0, pass_avg = 0, presents_apart = 0;
	// (the passes' rate as counted over whole seconds while smooth motion's on: the first second after it comes on left
	// out (its first passes often slow), and any second with a stall in it (a pass over 0.1 s) not counted; 0 till one)
	double pass_win_t = 0, pass_rate = 0;
	int pass_win_n = 0, pass_wins = 0;
	bool pass_win_stall = false;
	auto pass_t = clk::now();
	Img img;
	auto fps_t0 = clk::now();
	const auto mem_t0 = clk::now();
	int64_t fps_pics = 0;
	// (the window's title, as VF1-VF3's: the scale and shape, or with F9 the timings; F12's screenshot to take)
	std::string title_now;
	struct T9 { uint64_t t0 = 0; int64_t field0 = -1, pics0 = 0; } t9;
	bool shot_pending = false;
	int shot_n = 0;   // (the last screenshot number tried: F12's vf4_NNNN.png)
	static const bool hidden_window = getenv("VF4PLAY_HIDDEN") != nullptr;
	// Where a pass of this loop went, for the log's "hitch: ... from one picture shown to the next": two testers' short
	// freezes had neither the game's step nor the drawing slow, and the log couldn't say what was (issue 33, 23 Dec)
	struct PassParts
	{
		struct Part { const char *name; double ms; };
		Part parts[16];
		int n = 0;
		clk::time_point at = clk::now();
		void end(const char *name)   // (what's gone since the last one ended was this)
		{
			const auto now = clk::now();
			const double ms = std::chrono::duration<double, std::milli>(now - at).count();
			at = now;
			for (int i = 0; i < n; i++) if (parts[i].name == name) { parts[i].ms += ms; return; }
			if (n < 16) parts[n++] = {name, ms};
		}
		std::string said() const
		{
			std::string s;
			char b[64];
			for (int i = 0; i < n; i++)
				if (parts[i].ms >= 3) snprintf(b, sizeof b, "%s%s %.0f", s.empty() ? "" : ", ", parts[i].name, parts[i].ms), s += b;
			return s.empty() ? "nothing over 3" : s;
		}
	} pass_parts;
	static const char *const pass_file = getenv("VF4PLAY_TEST_PASSES");
	std::string passes_said;
	static const char *const PART_EVENTS = "events", *const PART_LOOP = "menus and saves", *const PART_WAIT = "waiting its turn", *const PART_FIELDS = "input and online",
	                  *const PART_LOCK = "the game's lock", *const PART_PICTURE = "the picture", *const PART_DRAW = "putting it on", *const PART_MENU = "the overlay", *const PART_PRESENT = "the present";
	// A link another copy handed over, looked for once a second on a thread of its own: two small files opened on the
	// game's drive, and on a hard drive busy with something else the picture stood still for it (issue 33, 23 Dec).
	// VF4PLAY_TEST_LINKS_ON_LOOP=1: on the main loop, as before
	static const bool link_on_loop = getenv("VF4PLAY_TEST_LINKS_ON_LOOP") != nullptr;
	std::mutex link_m;
	std::condition_variable link_cv;
	std::string link_handed;
	std::atomic<bool> link_came{false};
	bool link_end = false;
	std::thread link_watch;
	if (!link_on_loop)
		link_watch = std::thread([&, data] {
			std::unique_lock<std::mutex> g(link_m);
			while (!link_end)
			{
				g.unlock();
				std::string handed;
				const bool got = links::take(data, handed);
				g.lock();
				if (got) link_handed = handed, link_came = true;
				link_cv.wait_for(g, std::chrono::seconds(1), [&] { return link_end; });
			}
		});
	while (running)
	{
		// The GPU's device lost (Windows reset the driver under the game): said, and closed as the menu's Quit does (the
		// player's saves written), not drawn on till the driver crashes. On Windows the start marker's left, so the
		// next start goes to the other driver (Vulkan to Direct3D 12, or back) as after a start that closed there
		if (naomi2::rend::gpu_lost())
		{
			fprintf(stderr, "vf4play: the GPU's device was lost: closing (the next start tries the other driver, where there is one)\n");
#ifdef _WIN32
			write_marker(data + "/gpu-starting", Config::BUILD);
			marker_live.clear();   // (not taken away as the game closes, as a start's own is: this one is to be found)
#endif
			if (!getenv("VF4PLAY_NO_DIALOGS") && !getenv("VF4PLAY_HIDDEN"))
				SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Virtua Fighter 4 Recomp",
				                         "The graphics driver stopped responding and was reset.\n\nThe game has to close. Your progress is saved. Start it again: it will use the other graphics driver if there is one.", nullptr);
			running = false;
			break;
		}
		frame++;
		ensure_swatches();   // (own colours' masks and colours as made, from the cache: swatches.cpp)
		// where the data's kept (data_folder.h), said once at the start, never over a match or the menu (as VF1-VF3's):
		// the user data folder, as the program's couldn't be used; or what was brought from it
		if (where.note && !hidden_window && !menu.is_open() && !menu.toast_showing() && online.phase() == Online::Phase::off)
		{
			const tr::line said = data_notice(where);
			if (!said.empty())
			{
				menu.toast(said.str(), 12);
				fprintf(stderr, "the notice: %s\n", said.en().c_str());
			}
			data_folder::noted(where);
			where.note = false;
		}
		// (the test clock: frames, or with VF4PLAY_TEST_MS milliseconds from here, for keys and a video timed alike
		// however fast the pictures come)
		static const bool test_ms = getenv("VF4PLAY_TEST_MS") != nullptr;
		static const auto test_t0 = clk::now();
		static uint64_t test_was = 0;
		// (VF4PLAY_LOCKSTEP, for recordings: a 60th of a second each pass, whatever the pass took, so a slow 4K run records
		// every frame at its own time; the game's fields one a pass, each waited for)
		static const bool lockstep = getenv("VF4PLAY_LOCKSTEP") != nullptr;
		g_main_beat++;   // (freeze_watch)
		const uint64_t test_now = lockstep ? frame * 1000 / 60 : test_ms ? uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - test_t0).count()) : frame;
		auto crossed = [&](uint64_t x) { return test_was < x && x <= test_now; };
		for (const auto &t : test_keys)
			if (crossed(t.at) || crossed(t.until ? t.until : t.at + (test_ms ? 30 : 2)))
			{
				// ("Size:WxH": the window resized to W x H points, as if by hand)
				if (t.what.rfind("Size:", 0) == 0)
				{
					int w = 0, h = 0;
					if (crossed(t.at) && sscanf(t.what.c_str() + 5, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) SDL_SetWindowSize(win, w, h);
					continue;
				}
				// ("Click:X:Y": the mouse moved there, in window points, and its left button pressed, then let go)
				if (t.what.rfind("Click:", 0) == 0)
				{
					float x = 0, y = 0;
					sscanf(t.what.c_str() + 6, "%f:%f", &x, &y);
					SDL_Event m{};
					m.motion.windowID = m.button.windowID = SDL_GetWindowID(win);
					if (crossed(t.at))
					{
						m.type = SDL_EVENT_MOUSE_MOTION;
						m.motion.x = x, m.motion.y = y;
						SDL_PushEvent(&m);
						m = SDL_Event{};
						m.button.windowID = SDL_GetWindowID(win);
					}
					m.type = crossed(t.at) ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
					m.button.button = SDL_BUTTON_LEFT;
					m.button.down = m.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
					m.button.clicks = 1;
					m.button.x = x, m.button.y = y;
					SDL_PushEvent(&m);
					continue;
				}
				SDL_Event k{};
				k.type = crossed(t.at) ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
				// ("Gui+V": with a modifier held; a letter also typed, as the keyboard's, while text is being typed)
				std::string name = t.what;
				SDL_Keymod mod = SDL_KMOD_NONE;
				for (size_t plus; (plus = name.find('+')) != std::string::npos && plus + 1 < name.size(); name = name.substr(plus + 1))
				{
					const std::string m = name.substr(0, plus);
					mod |= m == "Gui" || m == "Cmd" ? SDL_KMOD_GUI : m == "Ctrl" ? SDL_KMOD_CTRL : m == "Shift" ? SDL_KMOD_SHIFT : m == "Alt" ? SDL_KMOD_ALT : SDL_KMOD_NONE;
				}
				k.key.scancode = SDL_GetScancodeFromName(name.c_str());
				k.key.key = SDL_GetKeyFromScancode(k.key.scancode, SDL_KMOD_NONE, false);
				k.key.mod = mod;
				k.key.down = k.type == SDL_EVENT_KEY_DOWN;
				k.key.windowID = SDL_GetWindowID(win);
				SDL_PushEvent(&k);
				if (k.type == SDL_EVENT_KEY_DOWN && (name.size() == 1 || name == "Space") && !mod && SDL_TextInputActive(win))
				{
					static std::string typed[256];   // (the event keeps a pointer to its text; Space types a space)
					const char ch = name == "Space" ? ' ' : name[0];
					std::string &text = typed[uint8_t(ch)];
					text = std::string(1, ch);
					SDL_Event ti{};
					ti.type = SDL_EVENT_TEXT_INPUT;
					ti.text.windowID = k.key.windowID;
					ti.text.text = text.c_str();
					SDL_PushEvent(&ti);
				}
				if (getenv("VF4PLAY_TEST_LOG")) fprintf(stderr, "(test) %s %s at %llu\n", t.what.c_str(), k.type == SDL_EVENT_KEY_DOWN ? "down" : "up", (unsigned long long)test_now);
			}
		if (test_joy)
		{
			if (!test_js) test_js = SDL_OpenJoystick(test_joy);
			if (static const bool presses = getenv("VF4PLAY_TEST_PRESSES") != nullptr; presses && test_js && !booting) g_presses.start(test_js, 1000 / field_rate.load());
			for (const auto &t : test_pad)
				if (test_ms ? crossed(t.at) : t.at == frame)   // (in milliseconds with VF4PLAY_TEST_MS, as the keys)
				{
					if (const size_t eq = t.what.find('='); eq != std::string::npos)   // (an axis, held)
					{
						const SDL_GamepadAxis a = SDL_GetGamepadAxisFromString(t.what.substr(0, eq).c_str());
						if (a != SDL_GAMEPAD_AXIS_INVALID && test_js)
							SDL_SetJoystickVirtualAxis(test_js, a, Sint16(std::clamp(atof(t.what.c_str() + eq + 1), -1.0, 1.0) * 32767));
						continue;
					}
					SDL_GamepadButton b = SDL_GetGamepadButtonFromString(t.what.c_str());
					if (b != SDL_GAMEPAD_BUTTON_INVALID && test_js)
					{
						SDL_SetJoystickVirtualButton(test_js, b, true);
						test_release.push_back({t.until ? t.until : test_ms ? test_now + 100 : frame + 3, b});   // ("back@500-900": held)
						if (getenv("VF4PLAY_TEST_LOG")) fprintf(stderr, "(test) pad %s at %llu\n", t.what.c_str(), (unsigned long long)test_now);
					}
				}
			for (auto &r : test_release)
				if ((test_ms ? crossed(r.first) : r.first == frame) && test_js) SDL_SetJoystickVirtualButton(test_js, r.second, false);
		}

		for (const TestPad &t : test_pads)
		{
			if (t.at != frame && t.until != frame) continue;
			SDL_JoystickID &id = test_pads_in[t.name];
			if (t.what == '+' && !id)
			{
				SDL_VirtualJoystickDesc d;
				SDL_INIT_INTERFACE(&d);
				d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
				d.naxes = SDL_GAMEPAD_AXIS_COUNT;
				d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
				d.vendor_id = 0x1234, d.product_id = Uint16(t.name[0]);
				d.name = t.name.c_str();
				id = SDL_AttachVirtualJoystick(&d);
				if (SDL_Joystick *j = SDL_OpenJoystick(id)) test_pads_open.push_back(j);
			}
			else if (t.what == '-' && id) SDL_DetachVirtualJoystick(id), id = 0;
			else if (t.what == '=' && id) SDL_SetJoystickVirtualButton(SDL_GetJoystickFromID(id), SDL_GAMEPAD_BUTTON_SOUTH, t.at == frame);
		}
		if (!test_pads.empty())
		{
			static std::string was;
			std::string now;
			for (int p = 0; p < 2; p++)
			{
				const char *nm = pads[p] ? SDL_GetJoystickName(SDL_GetGamepadJoystick(pads[p])) : nullptr;   // (its own: a gamepad's name is its model's)
				now += std::string(p ? ", player 2 " : "player 1 ") + (nm ? nm : "none") + (pads[p] && SDL_GetGamepadButton(pads[p], SDL_GAMEPAD_BUTTON_SOUTH) ? " (held)" : "");
			}
			if (now != was) fprintf(stderr, "(test) pads at %llu: %s\n", (unsigned long long)frame, now.c_str()), was = now;
		}
		marker_done(false);
		SDL_Event e;
		while (SDL_PollEvent(&e))
		{
			seat_pressed(e);   // (first: the menu keeps what it takes)
			if (e.type == SDL_EVENT_QUIT) { fprintf(stderr, "the window was closed (quit event)\n"); running = false; continue; }
			// (a Mac's open-URL event, as SDL gives it: a link from the web, the game running or just started by it)
			if (e.type == SDL_EVENT_DROP_FILE && e.drop.data && links::is_link(e.drop.data)) arg_link = std::string(e.drop.data).substr(0, 64);
			// (a Rooms 2 room's ready check on this player: Start, the keyboard's or a pad's, says ready, whatever's on:
			// watching, the game alone, or the room's page; the press goes on to whatever else takes it. No key or button
			// sets AWAY while getting ready: Esc or B opens the menu as ever, its SKIP THIS TURN the way)
			if (online.room2_ready_left() >= 0) {
				const player_controls &c = cfg.ctl[0];
				const bool k = e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && (e.key.scancode == c.key[C_START] || (c.key2[C_START] != SDL_SCANCODE_UNKNOWN && e.key.scancode == c.key2[C_START]));
				const bool b = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && (e.gbutton.button == SDL_GAMEPAD_BUTTON_START || int(e.gbutton.button) == c.pad[C_START] || int(e.gbutton.button) == c.pad2[C_START]);
				if ((k || b) && online.room2_ready()) fprintf(stderr, "online: Rooms 2: Start pressed (%s): ready\n", k ? "keyboard" : "pad");
			}
			if (e.type == SDL_EVENT_RENDER_DEVICE_RESET || e.type == SDL_EVENT_RENDER_TARGETS_RESET)
			{
				menu.textures_lost();
				art_lost = true;   // (the card panels' graphics too)
				emblems_lost = true;
				title_pics_lost = card_shadow_lost = true;
				blur_lost = true;
				if (tex) { SDL_DestroyTexture(tex); tex = nullptr; tex_w = tex_h = 0; }
			}
			if (e.type == SDL_EVENT_AUDIO_DEVICE_ADDED && !e.adevice.recording && !audio && !mute && !test_audio_at) sound_tries = 8, sound_try_at = SDL_GetTicks() + 300;
			if (fs_win_on && screen_changed(e.type) && !getenv("VF4PLAY_TEST_NO_SCREEN_EVENTS")) fs_refit_at = SDL_GetTicks() + 250;   // (once it's settled)
			if (e.type == SDL_EVENT_JOYSTICK_ADDED) give_unknown_sticks();   // (a gamepad's added event follows for one given a layout)
			if (e.type == SDL_EVENT_GAMEPAD_ADDED || e.type == SDL_EVENT_GAMEPAD_REMOVED)
			{
				open_pads(true);
				menu.refresh();
			}
			if (e.type == SDL_EVENT_WINDOW_MOVED || e.type == SDL_EVENT_WINDOW_RESIZED || e.type == SDL_EVENT_WINDOW_MAXIMIZED ||
			    e.type == SDL_EVENT_WINDOW_RESTORED)
				window_moved = true;
			if (e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN || e.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN)
			{
				cfg.fullscreen = e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
				if (!cfg.fullscreen) apply_window_scale();
				menu.refresh();
			}
			// (Picture shape: Fit follows the window's shape)
			if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
			{
				measure_fit();   // (Fit: the window's shape as it now is, for the next field's patch and picture)
				if (cfg.shape <= 0 && match_shape < 0)
				{
					a_shape = own_shape();
					menu.refresh();
				}
			}
			// (Window size: the window resized by hand, not by it: Free again)
			if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && cfg.window_scale > 0 && !cfg.fullscreen &&
			    !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) && (e.window.data1 != win_expect_w || e.window.data2 != win_expect_h))
			{
				cfg.window_scale = 0;
				cfg_dirty = true;
				menu.refresh();
			}
			// Fullscreen: F11, Alt+Enter, and F as VF1's to VF3's (F not while a player has it as a control, nor with Ctrl,
			// Alt or Cmd). Ahead of the menu, which takes every key: so in the menus and Customise too, only not while a
			// key's being bound or a name or color typed (F a letter then)
			if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && !menu.capturing())
			{
				auto f_key = [&] {
					if (e.key.scancode != SDL_SCANCODE_F || (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) || menu.typing()) return false;
					for (const player_controls &c : cfg.ctl)
						for (int a = 0; a < C_COUNT; a++)
							if (c.key[a] == SDL_SCANCODE_F || c.key2[a] == SDL_SCANCODE_F) return false;
					return true;
				};
				if (e.key.scancode == SDL_SCANCODE_F11 || ((e.key.mod & SDL_KMOD_ALT) && e.key.scancode == SDL_SCANCODE_RETURN) || f_key())
				{
					cfg.fullscreen = !cfg.fullscreen;
					apply_display();
					menu.refresh();
					continue;
				}
			}
			const bool was_open = menu.is_open();
			if (e.type == SDL_EVENT_KEY_UP && e.key.scancode < SDL_SCANCODE_COUNT) fc_keys[e.key.scancode] = false;   // (let go under the menu too: the free camera spun on by itself)
			if (menu.handle_event(e))
			{
				if (was_open != menu.is_open()) sync_sound();
				continue;
			}
			if (was_open != menu.is_open()) sync_sound();
			if (!menu.is_open() && menu_pressed(e)) { open_menu(); continue; }
			if (fc.on && e.type == SDL_EVENT_MOUSE_MOTION) { fc_mouse[0] += e.motion.xrel; fc_mouse[1] += e.motion.yrel; }
			if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.scancode < SDL_SCANCODE_COUNT) fc_keys[e.key.scancode] = e.type == SDL_EVENT_KEY_DOWN;
			if (fc.on && e.type == SDL_EVENT_MOUSE_WHEEL) fc_wheel += e.wheel.y;
			if (fc.on && e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) { fc.reset(); fc_dirty = true; }
			if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
			{
				const bool alt = e.key.mod & SDL_KMOD_ALT;
				// F as well, as VF1's to VF3's: not while a player has it as a control, nor with Ctrl, Alt or Cmd
				auto f_key = [&] {
					if (e.key.scancode != SDL_SCANCODE_F || (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) return false;
					for (const player_controls &c : cfg.ctl)
						for (int a = 0; a < C_COUNT; a++)
							if (c.key[a] == SDL_SCANCODE_F || c.key2[a] == SDL_SCANCODE_F) return false;
					return true;
				};
				if (e.key.scancode == SDL_SCANCODE_F11 || (alt && e.key.scancode == SDL_SCANCODE_RETURN) || f_key())
				{
					cfg.fullscreen = !cfg.fullscreen;
					apply_display();
				}
				else if (e.key.scancode == SDL_SCANCODE_F3) { if (!match_on && !nvram_away) restart_game(); }
				// P pauses and carries on (as VF1-VF3's: always P, never a control; not online)
				else if (e.key.scancode == SDL_SCANCODE_P && !(e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) && !match_on &&
				         (p_paused || online.phase() == Online::Phase::off))   // (paused before a match was looked for: carried on)
				{
					p_paused = !p_paused;
					if (p_paused)   // (stopped at the field it's on: not the fields the core was behind the display by, run on)
					{
						std::lock_guard<std::mutex> g(mtx);
						ticks = std::min(ticks, a_field.load() + 1);
					}
					sync_sound();
				}
				// F4 the free camera, as VF1-VF3's: at any time, the game running or not; not in a match of the player's own
				else if (e.key.scancode == SDL_SCANCODE_F4)
				{
					if (match_on && !fc.on) menu.toast(tr::FREECAM_NOT_ONLINE);
					else
					{
						set_freecam(!fc.on);
						if (fc.on) menu.toast(tr::FREECAM_ON_KEYS);
					}
				}
				// F9 the timings in the title (and the log) every 2 s, as VF1-VF3's
				else if (e.key.scancode == SDL_SCANCODE_F9)
				{
					cfg.timings = !cfg.timings;
					cfg_dirty = true;
					title_now.clear();
					t9 = {};
					t9.t0 = SDL_GetTicksNS();
				}
				// F12 a screenshot, as VF1-VF3's: the picture as drawn, without the bars or the screen filter, into
				// Screenshots in the data folder, numbered, never overwritten
				else if (e.key.scancode == SDL_SCANCODE_F12)
					shot_pending = true;
				else if (e.key.scancode == SDL_SCANCODE_R && fc.on)
				{
					fc.reset();
					fc_dirty = true;
				}
				else if (e.key.scancode == SDL_SCANCODE_F5)
					step_scale();
				// F6 the next picture shape, as VF1-VF3's (Fit the window, 4:3, 16:10, 16:9, 21:9)
				else if (e.key.scancode == SDL_SCANCODE_F6)
					step_shape();
			}
		}
		pass_parts.end(PART_EVENTS);
		// the file picker's answer (Game > Add a version)
		if (add_pick && add_pick->done.load(std::memory_order_acquire))
		{
			if (!add_pick->failed && !add_pick->files.empty())
			{
				const games::Version *v = nullptr;
				games::Where w = games::check(add_pick->files[0], v);
				if (w.ok())
				{
					cfg.added[v->set] = w.zip;
					cfg_dirty = true;
					menu.toast(tr::fill(tr::G_ADDED, {{"game", v->name}}));
				}
				else
					add_error = why_text(w);
			}
			add_pick.reset();
			menu.refresh();
		}
		{
			// Items earned by playing: each match ended, scored for the profile of each player at the keys, and
			// what it brought said ("Akira Yuki is now 2nd kyu and earned Headband"); both players' in one notice
			std::vector<EarnEvent> evs;
			{
				std::lock_guard<std::mutex> g(earn_m);
				evs.swap(earn_q);
			}
			// an item's unlock card: its number in its place's list, as Customize numbers it, over the place; its name, or
			// "Item 07" (earned for both costumes, the costume played not known: B's name too where the same number is
			// another thing on B)
			auto item_card = [&](int fighter, uint8_t it, const std::array<std::vector<uint8_t>, 4> &lists) {
				static const tr::text PLACES[4] = {tr::CU_HEAD, tr::CU_FACE, tr::CU_UPPER, tr::CU_LOWER};
				game_menu::unlock_card card;
				for (int k = 0; k < 4 && card.badge.empty(); k++)
					for (size_t i = 0; i < lists[size_t(k)].size(); i++)
						if (lists[size_t(k)][i] == it)
						{
							card.badge = (i + 1 < 10 ? "0" : "") + std::to_string(i + 1);
							card.badge_small = tr::get(PLACES[k]);
							break;
						}
				const char *nm = customise::item_name(fighter, it, 0), *nb = customise::item_name(fighter, it, 1);
				card.title = nm ? nm : tr::fill(tr::CU_ITEM, {{"n", card.badge}});
				if (nm && nb && strcmp(nm, nb) != 0) card.title += std::string(" / ") + nb;
				card.label = tr::get(tr::UN_CARD_ITEM);
				card.sub = customise::fighter_name(fighter);
				menu.show_unlock(card, 5);
			};
			for (const EarnEvent &ev : evs)
			{
				if (ev.profile < 0 && cfg.no_card[ev.r.player & 1]) continue;   // (No card: no profile to score into; its hidden one may be the other player's now)
				const int prof = std::clamp(ev.profile >= 0 ? ev.profile : book.player[size_t(ev.r.player)], 0, looks::PROFILES - 1);
				unlocks::Fighter &uf = unl.profiles[size_t(prof)].fighters[size_t(ev.r.fighter)];
				const unlocks::Earned e = unlocks::played(uf, ev.r.fighter, ev.r.won, ev.r.vs_person, ev.lists, ev.r.ranked, ev.game);
				fprintf(stderr, "Items: player %d (profile %d) %s %s as fighter %d: %d points, rank %d to %d, %zu items\n", ev.r.player + 1, prof + 1,
				        ev.r.won ? "won" : "lost", ev.r.vs_person ? "against a person" : "against the computer", ev.r.fighter, uf.points,
				        e.rank_was, e.rank_now, e.items.size());
				unl_dirty = cfg_dirty = true;
				// an unlock card each, as a platform's achievements, queued: the new rank, then what came with it (Final
				// Tuned's VF1 model at 1st dan, its change moves' option 2 at 1st kyu), then each item
				const std::string who = customise::fighter_name(ev.r.fighter);
				// (Evolution and Final Tuned: the arcade's own rank-up banner over the game, its pieces from the game
				// image (card_art), unless the game's ranking match showed its own; else the card)
				if (e.rank_now > e.rank_was && promo_art)
				{
					if (!ev.game_banner) promo = {e.rank_now, SDL_GetTicks()};
				}
				else if (e.rank_now > e.rank_was)
				{
					game_menu::unlock_card card;
					unlocks::rank_badge(e.rank_now, card.badge, card.badge_small, card.word);
					card.label = tr::get(tr::UN_CARD_RANK_UP);
					card.title = unlocks::rank_name(e.rank_now);
					card.sub = who;
					menu.show_unlock(card, 5);
				}
				auto crossed = [&](int rank) { return e.rank_was < rank && e.rank_now >= rank; };
				if (vf4_custom_vf1(*board) && crossed(unlocks::VF1_RANK))
					menu.show_unlock({"VF1", "", tr::get(tr::UN_CARD_UNLOCKED), tr::get(tr::CU_VF1), who, true}, 5);
				if (vf4_custom_moves(*board) && crossed(unlocks::MOVES_RANK))
					menu.show_unlock({"2", tr::get(tr::CU_MOVES), tr::get(tr::UN_CARD_UNLOCKED),
					                  std::string(tr::get(tr::CU_MOVES)) + " · " + tr::fill(tr::CU_OPTION_N, {{"n", "2"}}), who, false}, 5);
				// (the carts: earned all the same, for the disc versions, but not said: they can't be worn there, and a tester
				// went looking for them in Customize, 17 Dec)
				if (vf4_custom_items_work(*board))
					for (uint8_t it : e.items) item_card(ev.r.fighter, it, ev.lists);
			}
			// (testers, 13 Dec: in a room a player's rank and wins on the other's screen, and the ranks the game's ranking
			// matches go by, stayed as they were when the Online page was last opened: match after match played against a
			// card that never moved, till the room was left.) What this player sends with their next match made again from
			// what was just scored: the record and the card. A match under way keeps what it was sent
			if (!evs.empty() && online_ready)
			{
				online_identity();
				fprintf(stderr, "online: this player's card and record made again after a match's result (sent with the next match)\n");
			}
			// Final Tuned's own awards, offline: what its missions, challenge coins and treasure gave a card, kept in the
			// profile it was made from (items, the coins as the game left them, fight money added up) and shown as a win's
			std::vector<AwardEvent> aws;
			{
				std::lock_guard<std::mutex> g(looks_m);
				aws.swap(award_q);
			}
			for (const AwardEvent &a : aws)
			{
				if (a.profile < 0 || a.profile >= looks::PROFILES || a.fighter < 0 || a.fighter >= VF4_FIGHTERS) continue;
				if (a.epoch != prof_epoch[size_t(a.profile)]) continue;   // (the profile reset since its card was made: nothing back)
				unlocks::Profile &up = unl.profiles[size_t(a.profile)];
				unlocks::Fighter &uf = up.fighters[size_t(a.fighter)];
				const std::string who = customise::fighter_name(a.fighter);
				for (uint8_t it : a.items)
					if (!uf.owned.test(it)) uf.owned.set(it), item_card(a.fighter, it, a.lists);
				if (a.coins >= 0)
				{
					if (a.coins > uf.coins)   // (one more; at 4 an item instead, the count back to 0)
						menu.show_unlock({std::to_string(a.coins), tr::get(tr::UN_BADGE_COIN), tr::get(tr::UN_CARD_COIN),
						                  tr::fill(tr::UN_COINS_N, {{"n", std::to_string(a.coins)}}), who, false}, 5);
					uf.coins = a.coins;
				}
				if (a.money > 0)
				{
					up.money += a.money;
					menu.show_unlock({"G", "", tr::get(tr::UN_CARD_MONEY), "+" + std::to_string(a.money) + " G",
					                  tr::fill(tr::UN_MONEY_TOTAL, {{"g", std::to_string(up.money)}}), false}, 5);
				}
				fprintf(stderr, "Items: the game gave player %d (profile %d) as fighter %d: %zu items, coins %d, %d G (%lld G in all)\n", a.player + 1,
				        a.profile + 1, a.fighter, a.items.size(), a.coins, a.money, up.money);
				unl_dirty = cfg_dirty = true;
			}
			if (!evs.empty() || !aws.empty()) share_looks();   // (an item earned may be one a look has on)
			{
				std::vector<TitleEvent> tq;
				{
					std::lock_guard<std::mutex> g(looks_m);
					tq.swap(title_q);
				}
				for (const TitleEvent &e : tq)
				{
					const int prof = std::clamp(e.profile >= 0 ? e.profile : book.player[size_t(e.player)], 0, looks::PROFILES - 1);
					if (unl.profiles[size_t(prof)].edited) continue;   // (its card had no titles on it (card_of): none to read back over the profile's)
					Vf4CardTitles &kept = unl.profiles[size_t(prof)].fighters[size_t(std::clamp(e.fighter, 0, VF4_FIGHTERS - 1))].titles;
					if (!e.online) kept = e.t;
					else   // (an online card carried the levels, not the points: the game's points this game added to the profile's)
					{
						kept.games = uint8_t(std::min(255, kept.games + 1));
						kept.god = kept.god || e.t.god;
						for (int i = 0; i < 8; i++)
						{
							kept.level[i] = std::max(kept.level[i], e.t.level[i]);
							for (int j = 0; j < 3; j++) kept.pt[i][j] = uint16_t(std::min(0xFFFF, kept.pt[i][j] + e.t.pt[i][j]));
						}
					}
					unl_dirty = cfg_dirty = true;
					fprintf(stderr, "titles: player %d's fighter %d, %d versus games\n", e.player + 1, e.fighter, e.t.games);
				}
				if (!tq.empty())
				{
					share_looks();
					std::lock_guard<std::mutex> g(looks_m);
					title_q_pending[0] = title_q_pending[1] = false;
				}
			}
		}
		if (window_moved) { window_moved = false; remember_window(); }
		if (fs_win_on && !fs_refit_at && SDL_GetTicks() >= fs_look_at) fs_look_at = SDL_GetTicks() + 1000, look_at_screen();
		if (fs_refit_at && SDL_GetTicks() >= fs_refit_at) { fs_refit_at = 0; refit_fullscreen(); }
		// (a sound device that came with none open: opened outside a match, whose picture would wait for it; not there
		// yet as it's said to be, tried again a few times)
		if (test_audio_at && !sound_tested && SDL_GetTicks() >= uint64_t(test_audio_at)) sound_tested = true, sound_tries = 1;
		if (sound_tries > 0 && !audio && !match_on && !nvram_away && SDL_GetTicks() >= sound_try_at)
		{
			if (open_sound(!sound_held())) sound_tries = 0, fprintf(stderr, "sound: a device came: sound from here\n");
			else sound_tries--, sound_try_at = SDL_GetTicks() + 700;
		}
		// As the menu closes, as VF1-VF3's: Display > Free camera's choice taken, and the settings saved (a hotkey's
		// change, the menu closed: within 3 s)
		static bool menu_was = false;
		const bool menu_closed = menu_was && !menu.is_open();
		menu_was = menu.is_open();
		if (menu_closed && fc_menu >= 0) { set_freecam(fc_menu == 1); fc_menu = -1; }
		static uint64_t dirty_since = 0;
		if (!cfg_dirty) dirty_since = 0;
		else if (!dirty_since) dirty_since = SDL_GetTicksNS();
		{   // (the minute's save of the EEPROM and battery RAM: not an online match's, which are the host's)
			static uint64_t nv_t = SDL_GetTicksNS();
			static u8 nv_saved_ee[sizeof nv_ee], nv_saved_sr[sizeof nv_sr];
			static bool nv_have = false;
			if (a_nv_ready.exchange(false) && !match_on && !nvram_away)
			{
				if (!nv_have || memcmp(nv_ee, nv_saved_ee, sizeof nv_ee) || memcmp(nv_sr, nv_saved_sr, sizeof nv_sr))
				{
					memcpy(nv_saved_ee, nv_ee, sizeof nv_ee);
					memcpy(nv_saved_sr, nv_sr, sizeof nv_sr);
					// (on a thread of its own, as the settings below: each is flushed to the disk, and on a slow drive the
					// picture stood still for it, once a minute: 0.2 and 0.6 s in a tester's log (issue 33, 23 Dec).
					// VF4PLAY_TEST_SAVE_ON_LOOP=1: here, as before)
					auto write = [dir = game_dir, ee = std::vector<u8>(nv_ee, nv_ee + sizeof nv_ee), sr = std::vector<u8>(nv_sr, nv_sr + sizeof nv_sr)] {
						if (written_elsewhere(dir + "/eeprom.bin") || written_elsewhere(dir + "/sram.bin")) return;   // (another copy's, newer)
						save_file(dir + "/eeprom.bin", ee.data(), ee.size());
						save_file(dir + "/sram.bin", sr.data(), sr.size());
					};
					if (static const bool on_loop = getenv("VF4PLAY_TEST_SAVE_ON_LOOP") != nullptr; on_loop) write();
					else
					{
						if (nv_saver.joinable()) nv_saver.join();   // (done: none's asked for while one's writing)
						nv_saver_busy = true;
						nv_saver = std::thread([&nv_saver_busy, write = std::move(write)] { write(); nv_saver_busy = false; });
					}
				}
				nv_have = true;
			}
			if (SDL_GetTicksNS() - nv_t > 60000000000ull && !nv_saver_busy)
			{
				nv_t = SDL_GetTicksNS();
				if (!match_on && !nvram_away && !booting) a_nv_want = true;
			}
		}
		// the update check's answer (update_check.h), logged: a newer release kept for the main page's line; a check that
		// finds this build up to date forgets an older find. Its note said once, at the start (over the boot or the
		// attract, never a match), else the main page's line is selected the first time it's seen
		if (update_check::result u; updates.take(u)) {
			fprintf(stderr, "updates: %s\n", u.why.c_str());
			if (u.is == update_check::result::what::newer) { cfg.update_tag = u.tag; cfg.update_url = u.url; cfg_dirty = true; }
			else if (u.is == update_check::result::what::none && !cfg.update_tag.empty()) { cfg.update_tag.clear(); cfg.update_url.clear(); cfg_dirty = true; }
		}
		if (cfg.update_seen != cfg.update_tag && SDL_GetTicks() - started_ms < 30000 && !menu.is_open() && !menu.toast_showing() && update_out()) {
			menu.toast(tr::fill(tr::UPD_TOAST, {{"v", update_check::shown(cfg.update_tag)}}), 6);
			fprintf(stderr, "updates: the note said (%s is out)\n", cfg.update_tag.c_str());
			cfg.update_seen = cfg.update_tag;
			cfg_dirty = true;
		}
		if (a_defaults_late.exchange(false) && !nvram_unread)   // (a first start's versus defaults set in its boot: kept as done)
		{
			Config::add_set(cfg.vs_rounds_3, ver->set);
			Config::add_set(cfg.vs_time_45, ver->set);
			cfg_dirty = true;
		}
		// (a save that failed: dirty again, tried in 3 s)
		if (!saver_busy.load())
			if (const int again = save_again.exchange(0))
			{
				looks_dirty = looks_dirty || (again & 1), unl_dirty = unl_dirty || (again & 2);
				cfg_dirty = true;
				dirty_since = SDL_GetTicksNS();
			}
		if (cfg_dirty && !menu.is_open() && (menu_closed || SDL_GetTicksNS() - dirty_since >= 3000000000ull))
		{
			// (on a thread of its own, from copies: each file is flushed to the disk before it's swapped in, 5-50 ms a
			// file on Windows, and this comes 3 s after a match's awards, in the next round. One at a time: while one's
			// still writing, this waits for the next pass)
			if (!saver_busy.load())
			{
				if (saver.joinable()) saver.join();
				saver_busy = true;
				saver = std::thread([&saver_busy, &save_again, looks_path, unlocks_path, settings_path, b = looks_dirty ? std::make_unique<looks::Book>(book) : nullptr,
				                     u = unl_dirty ? std::make_unique<unlocks::Book>(unl) : nullptr, c = cfg]() mutable {
					// (one that didn't save, a file locked or the disk full: tried again, the next pass sets it dirty)
					int failed = 0;
					if (b && !b->save(looks_path)) failed |= 1;
					if (u && !u->save(unlocks_path)) failed |= 2;
					if (!c.save(settings_path)) failed |= 4;   // (the settings: dirty again, as they are whenever one is)
					save_again |= failed;
					saver_busy = false;
				});
				looks_dirty = unl_dirty = false;
				cfg_dirty = false;
				dirty_since = 0;
			}
		}
		// a link (the command line, a Mac's open-URL event, or handed over by another copy): once the game's up, into the
		// room or the match, as Online > Enter code (only the link's own form: links::parse), as VF1-VF3's. A room of
		// another version: said, as each version plays only its own (Game > Version starts the game again)
		if (link_on_loop) { std::string handed; if (frame % 60 == 0 && links::take(data, handed)) arg_link = handed; }
		else if (link_came.exchange(false)) { std::lock_guard<std::mutex> g(link_m); arg_link = link_handed; }
		if (!arg_link.empty() && frame >= 60 && menu.ready())
		{
			links::Link l;
			const std::string url = arg_link;
			arg_link.clear();
			if (!links::parse(url, l)) fprintf(stderr, "links: not a link this game takes: %s\n", Online::log_masked(url.substr(0, 40)).c_str());
			else if (const tr::line no = online_menu::link_refused(online); !no.empty()) { menu.toast(no.str()); fprintf(stderr, "links: %s %s: not now (%s)\n", l.action.c_str(), l.code.c_str(), no.en().c_str()); }
			else if (l.game != ver->set)
			{
				const games::Version *v = games::find(l.game);
				menu.toast(tr::fill(tr::LINK_IS_VERSION, {{"version", v ? v->name : l.game}}));
				fprintf(stderr, "links: %s %s: a room of %s, this is %s\n", l.action.c_str(), l.code.c_str(), l.game.c_str(), ver->set);
			}
			else
			{
				online_page();   // (the identity, as opening the Online page sets it)
				tr::line err;
				const bool ok = online_menu::follow_link(online, cfg.online, menu, [&] { cfg_dirty = true; }, l.action, l.code, [&] {
					if (menu.is_open()) menu.close();
					menu.open(main_page());
					menu.select_row(online_row);
					menu.push(online_page());
				}, err);
				fprintf(stderr, "links: %s %s%s%s\n", l.action.c_str(), l.code.c_str(), ok ? "" : (": " + err.en()).c_str(), ok && cfg.online.name.empty() && l.action != "watch" ? " (a name asked for first)" : "");
				SDL_RaiseWindow(win);
			}
		}
		// (tests: VF4PLAY_HOST=port hosts a match by address at pass 60, VF4PLAY_JOIN=address:port joins one, as
		// Online > Play by address; VF4PLAY_NAME the player's name, TEST if none)
		// (--host and --join, as VF1-VF3's: the same at pass 60, with the player's own name and port)
		static std::string host_port = arg_port ? std::to_string(arg_port) : std::to_string(cfg.online.port);
		static const char *test_host = getenv("VF4PLAY_HOST") ? getenv("VF4PLAY_HOST") : arg_host ? host_port.c_str() : nullptr;
		static const char *test_join = getenv("VF4PLAY_JOIN") ? getenv("VF4PLAY_JOIN") : !arg_join.empty() ? arg_join.c_str() : nullptr;
		if ((test_host || test_join) && frame == 60)
		{
			online_identity();
			const char *nm = getenv("VF4PLAY_NAME");
			if (nm || cfg.online.name.empty()) cfg.online.name = online_menu::clean_name(nm ? nm : "TEST");
			tr::line err;
			bool ok;
			if (test_host)
			{
				cfg.online.port = atoi(test_host);
				ok = online.host(cfg.online, err);
			}
			else
			{
				cfg.online.address = online_menu::clean_address(test_join);   // (address:port, as typed)
				ok = online.join(cfg.online, err);
			}
			fprintf(stderr, "online: (test) %s%s\n", test_host ? "hosting" : "joining", ok ? "" : (": " + err.en()).c_str());
		}
		// (tests: VF4PLAY_ROOM2_CREATE=1 creates a Rooms 2 room at field 60, as Online > Create room (its code in the log;
		// VF4PLAY_HOST_PUBLIC=1 listed in Rooms, VF4PLAY_ROOM2_RULE_CHANGE=1 Winner may change character on);
		// VF4PLAY_ROOM2_ENTER=CODE enters that room, as Online > Enter code (into its line, watching its match);
		// VF4PLAY_ROOM2_LEAVE_AT=N leaves it (Leave room) at field N; VF4PLAY_RANDOM=1 Quick match, as Online > Quick match)
		static const char *test_r2_create = getenv("VF4PLAY_ROOM2_CREATE"), *test_r2_enter = getenv("VF4PLAY_ROOM2_ENTER"), *test_random = getenv("VF4PLAY_RANDOM");
		// (VF4PLAY_ROOM2_AT_MS=N: then, not at field 60: after an offline game, as a player comes to it)
		static const uint64_t test_r2_ms = getenv("VF4PLAY_ROOM2_AT_MS") ? strtoull(getenv("VF4PLAY_ROOM2_AT_MS"), nullptr, 10) : 0;
		static bool test_r2_done = false;
		if ((test_r2_create || test_r2_enter || test_random) && (test_r2_ms ? !test_r2_done && SDL_GetTicks() >= test_r2_ms : frame == 60))
		{
			test_r2_done = true;
			online_identity();
			const char *nm = getenv("VF4PLAY_NAME");
			if (nm || cfg.online.name.empty()) cfg.online.name = online_menu::clean_name(nm ? nm : "TEST");
			tr::line err;
			if (getenv("VF4PLAY_HOST_PUBLIC")) cfg.online.room_who = 2;
			if (getenv("VF4PLAY_ROOM2_RULE_CHANGE")) cfg.online.rule_change = true;
			const bool ok = test_random ? online.find_random(cfg.online, err) : test_r2_enter ? online.room2_enter(cfg.online, test_r2_enter, err) : online.room2_create(cfg.online, err);
			if (ok && test_r2_enter && getenv("VF4PLAY_ROOM2_FULL_WATCH")) online.full_watches(getenv("VF4PLAY_ROOM2_FULL_WATCH"));   // (as the list's row gives it)
			fprintf(stderr, "online: (test) %s%s\n", test_random ? "quick match" : test_r2_enter ? "entering the room" : "creating a room", ok ? "" : (": " + err.en()).c_str());
		}
		if (static const char *la = getenv("VF4PLAY_ROOM2_LEAVE_AT"); la && frame == uint64_t(atoll(la)) && online.in_room2())
		{
			fprintf(stderr, "online: (test) Leave room\n");
			online.room2_leave(false);
		}
		// (tests: VF4PLAY_ROOM2_AGAIN=S: once left alone at the table by someone played, S seconds there, then Leave room and
		// Create room again: what one room leaves behind in the next)
		if (static const char *ag = getenv("VF4PLAY_ROOM2_AGAIN"); ag)
		{
			static uint64_t since = 0;
			static int step = 0;   // (0 nobody played yet, 1 played, 2 left, 3 made again)
			const RoomMember *m = online.room2();
			const uint64_t now = SDL_GetTicks();
			if (step == 0 && m && m->has_a && m->has_b && online.playing()) step = 1;
			const bool alone = step == 1 && m && !(m->has_a && m->has_b) && !online.playing();
			if (step == 1 && !alone) since = now;
			if (alone && now - since > uint64_t(atoi(ag)) * 1000) { fprintf(stderr, "online: (test) Leave room, to make another\n"); online.room2_leave(false); step = 2, since = now; }
			else if (step == 2 && now - since > 3000)
			{
				tr::line err;
				step = 3;
				fprintf(stderr, "online: (test) creating another room%s\n", online.room2_create(cfg.online, err) ? "" : (": " + err.en()).c_str());
			}
		}
		// (tests: VF4PLAY_ROOM2_WATCH=1 the room page's WATCH once in its line, its match on: watched from its start)
		if (static bool test_r2_watch = getenv("VF4PLAY_ROOM2_WATCH") != nullptr; test_r2_watch && online.in_room2() && frame % 60 == 0)
			if (const auto *m = online.room2(); m && m->pos > 0 && m->has_a && m->has_b && !online.watching())
			{
				fprintf(stderr, "online: (test) Watch\n");
				online.room2_watch(true);
				test_r2_watch = false;
			}
		online_pass();
		setup_poll();

		const bool *ks = SDL_GetKeyboardState(nullptr);
		// The free camera: over when the pause is (P, the menu, online); else flown by WASD + mouse (E/Space up,
		// Q/Ctrl down, Shift faster, Alt slower, the wheel its speed) or either pad's sticks (LT/RT down/up)
		// (over in a match of the player's own; through the menu and the pause it stays, as VF1-VF3's, flown only with
		// the menu closed)
		if (fc.on && match_on) set_freecam(false);
		if (static bool held = false; held != (fc.on && !menu.is_open()))
		{
			held = !held;
			SDL_SetWindowRelativeMouseMode(win, held);
		}
		if (fc.on && !menu.is_open())
		{
			const auto now = clk::now();
			const float dt = lockstep ? 1.0f / 60 : std::min(0.1f, std::chrono::duration<float>(now - fc_t).count());
			fc_t = now;
			auto held = [&](SDL_Scancode c) { return int(ks[c] || fc_keys[c]); };
			freecam::Step st;
			st.move[0] = float(held(SDL_SCANCODE_D) - held(SDL_SCANCODE_A));
			st.move[1] = float((held(SDL_SCANCODE_E) || held(SDL_SCANCODE_SPACE)) - (held(SDL_SCANCODE_Q) || held(SDL_SCANCODE_LCTRL) || held(SDL_SCANCODE_RCTRL)));
			st.move[2] = float(held(SDL_SCANCODE_W) - held(SDL_SCANCODE_S));
			// (as VF1-VF3's: 120 degrees a second for the arrows and a stick all the way, 0.12 a pixel of the mouse, a
			// stick's and trigger's deadzone 0.15 with the rest squared, LB and RB the speed a step)
			constexpr float TURN = 120, SENS = 0.12f;
			st.yaw = fc_mouse[0] * SENS + float(held(SDL_SCANCODE_RIGHT) - held(SDL_SCANCODE_LEFT)) * TURN * dt;
			st.pitch = -fc_mouse[1] * SENS + float(held(SDL_SCANCODE_UP) - held(SDL_SCANCODE_DOWN)) * TURN * dt;
			fc_mouse[0] = fc_mouse[1] = 0;
			static bool lb_was[2] = {}, rb_was[2] = {};
			for (int pi = 0; pi < 2; pi++)
				if (SDL_Gamepad *g = pads[pi])
				{
					auto stick = [&](SDL_GamepadAxis ax, SDL_GamepadAxis ay, float &x, float &y) {
						x = SDL_GetGamepadAxis(g, ax) / 32767.0f;
						y = SDL_GetGamepadAxis(g, ay) / 32767.0f;
						const float m = std::min(1.0f, std::sqrt(x * x + y * y));
						if (m < 0.15f) { x = y = 0; return; }
						const float k = (m - 0.15f) / 0.85f;
						x = x / m * k * k;
						y = y / m * k * k;
					};
					auto trigger = [&](SDL_GamepadAxis a) { const float v = SDL_GetGamepadAxis(g, a) / 32767.0f; return v < 0.15f ? 0.0f : std::pow((v - 0.15f) / 0.85f, 2.0f); };
					float lx, ly, rx, ry;
					stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, lx, ly);
					stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, rx, ry);
					st.move[0] += lx;
					st.move[2] -= ly;
					st.move[1] += trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
					st.yaw += rx * TURN * dt;
					st.pitch -= ry * TURN * dt;
					if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_STICK)) st.speed *= 4;
					const bool lb = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), rb = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
					const bool back = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK);   // (View + LB, RB: the scale's and shape's)
					if (lb && !lb_was[pi] && !back) fc_wheel -= 1;
					if (rb && !rb_was[pi] && !back) fc_wheel += 1;
					lb_was[pi] = lb, rb_was[pi] = rb;
				}
			for (float &m : st.move) m = std::clamp(m, -1.0f, 1.0f);
			if (held(SDL_SCANCODE_LSHIFT) || held(SDL_SCANCODE_RSHIFT)) st.speed *= 4;
			if (held(SDL_SCANCODE_LALT) || held(SDL_SCANCODE_RALT)) st.speed /= 4;
			if (fc_wheel != 0)
			{
				fc.speed = std::clamp(fc.speed * std::pow(1.25f, fc_wheel), freecam::Cam::SPEED_MIN, freecam::Cam::SPEED_MAX);
				fc_wheel = 0;
			}
			if (fc.step(st, dt)) fc_dirty = true;
		}
		if (fc.on)
		{
			std::lock_guard<std::mutex> lk(mtx);
			fc.matrix(fc_live_m);
		}
		// (a stopped game's picture drawn again from the camera; a running one's frames carry it)
		if (fc_dirty && (p_paused || menu.is_open() || booting)) fc_redraw();
		else fc_dirty = false;
		// The pads' View combos, as VF1-VF3's: View tapped opens the menu (or is a coin, Coin set as View, the arcade
		// way); View + Start the menu, View + LB the render scale, View + RB the picture shape, View + R3 the free camera
		{
			struct PadState { bool back_was = true, combo = true, start_was = true, lb_was = true, rb_was = true, r3_was = true, l3_was = true, trig_was = true; };
			static PadState ps[2];
			for (int p = 0; p < 2; p++)
			{
				if (pad_coin[p] > 0) pad_coin[p]--;
				SDL_Gamepad *g = pads[p];
				if (!g || menu.is_open()) { ps[p] = PadState{}; continue; }   // (all as held: nothing till let go)
				PadState &st = ps[p];
				auto btn = [&](SDL_GamepadButton x) { return SDL_GetGamepadButton(g, x); };
				const bool back = btn(SDL_GAMEPAD_BUTTON_BACK), start = btn(SDL_GAMEPAD_BUTTON_START);
				const bool lb = btn(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), rb = btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER), r3 = btn(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
				const bool l3 = btn(SDL_GAMEPAD_BUTTON_LEFT_STICK);
				// (Menu set as a trigger: an axis, no button's event for menu_pressed. Not while the free camera flies on them)
				const auto trig = [&](int code) { return (code == PAD_LT || code == PAD_RT) && player_controls::pad_down(g, code); };
				const bool trig_menu = trig(cfg.ctl[p].pad[C_MENU]) || trig(cfg.ctl[p].pad2[C_MENU]);
				if (trig_menu && !st.trig_was && !fc.on) open_menu();
				st.trig_was = trig_menu;
				if (back)
				{
					if (start && !st.start_was) { st.combo = true; open_menu(); }
					else if (lb && !st.lb_was) { st.combo = true; step_scale(); }
					else if (rb && !st.rb_was) { st.combo = true; step_shape(); }
					// (View + L3: P's pause from a pad, the same rules (not online), beside View + R3's camera: a photo's two
					// buttons. The owner's, 20 Dec, for rc10: issue 29's "can it be paused" on a handheld with no keyboard)
					else if (l3 && !st.l3_was)
					{
						st.combo = true;
						if (!match_on && (p_paused || online.phase() == Online::Phase::off))
						{
							p_paused = !p_paused;
							if (p_paused)
							{
								std::lock_guard<std::mutex> g(mtx);
								ticks = std::min(ticks, a_field.load() + 1);
							}
							sync_sound();
						}
					}
					else if (r3 && !st.r3_was)
					{
						st.combo = true;
						if (match_on && !fc.on) menu.toast(tr::FREECAM_NOT_ONLINE);
						else
						{
							set_freecam(!fc.on);
							if (fc.on) menu.toast(tr::FREECAM_ON_PAD);
						}
					}
				}
				else if (st.back_was && !st.combo)   // (View tapped on its own: whichever of Menu and Coin it's set as)
				{
					if (cfg.ctl[p].pad[C_MENU] == SDL_GAMEPAD_BUTTON_BACK) open_menu();
					else if (cfg.ctl[p].pad[C_COIN] == SDL_GAMEPAD_BUTTON_BACK && cfg.arcade) pad_coin[p] = 6;
				}
				if (!back) st.combo = false;
				st.back_was = back, st.start_was = start, st.lb_was = lb, st.rb_was = rb, st.r3_was = r3, st.l3_was = l3;
			}
		}
		for (int p = 0; p < 2; p++)
		{
			// (the free camera: the keys and pads fly it, none reach the game, as VF1-VF3's)
			u32 b = menu.is_open() || fc.on ? 0 : read_player(p, ks);
			const u32 theirs = b;   // (the player's own, read again below as the field begins)
			pad_kept[p] = 0;
			// the cabinet's own keys, as VF1-VF3's: 5 and 6 coins, F2 test, 9 service (never a player's control)
			if (!menu.is_open() && ks[p == 0 ? SDL_SCANCODE_5 : SDL_SCANCODE_6]) b |= NAOMI_COIN;
			// In the arcade's test menu, as VF1-VF3's: Down moves (the service button) and Start selects (the test
			// button), any pad or key
			{
				static bool down_was[2], start_was[2];
				const bool dn = a_in_test && !menu.is_open() && (b & NAOMI_DOWN), st = a_in_test && !menu.is_open() && (b & NAOMI_START);
				if (dn && !down_was[p]) hold_service = std::max(hold_service, 6);
				if (st && !start_was[p]) hold_test = std::max(hold_test, 6);
				down_was[p] = dn, start_was[p] = st;
			}
			if (p == 0 && (ks[SDL_SCANCODE_F2] || hold_test > 0)) b |= NAOMI_TEST;
			if (p == 0 && (ks[SDL_SCANCODE_9] || hold_service > 0)) b |= NAOMI_SERVICE;
			// (tests: VF4PLAY_BITS="start@900-906,right@1500,p@1950-1953", player 1's buttons held from one frame shown to
			// another, straight into the input: start, up, down, left, right, p, k, g; offline or online alike)
			if (p == 0)
			{
				struct Held { u32 bit; uint64_t from, to; };
				static const std::vector<Held> held = [] {
					std::vector<Held> v;
					const char *e = getenv("VF4PLAY_BITS");
					for (std::string s = e ? e : ""; !s.empty();)
					{
						const size_t c = s.find(',');
						const std::string it = s.substr(0, c);
						s = c == std::string::npos ? "" : s.substr(c + 1);
						const size_t at = it.find('@');
						if (at == std::string::npos) continue;
						const std::string n = it.substr(0, at);
						const u32 bit = n == "start" ? NAOMI_START : n == "up" ? NAOMI_UP : n == "down" ? NAOMI_DOWN : n == "left" ? NAOMI_LEFT :
						                n == "right" ? NAOMI_RIGHT : n == "p" ? NAOMI_BTN0 : n == "k" ? NAOMI_BTN1 : n == "g" ? NAOMI_BTN2 : 0;
						unsigned long long a = 0, z = 0;
						const int got = sscanf(it.c_str() + at + 1, "%llu-%llu", &a, &z);
						if (bit && got >= 1) v.push_back({bit, a, got == 2 ? z : a + 3});
					}
					return v;
				}();
				for (const Held &h : held)
					if (frame >= h.from && frame <= h.to) b |= h.bit;
			}
			// Final Tuned's cards, offline: at the character select, Start held and Left or Right picks the player's
			// profile (their card and looks); the stick's Left and Right kept from the game meanwhile
			{
				static bool lr_was[2];
				const bool lr = b & (NAOMI_LEFT | NAOMI_RIGHT);
				if (!match_on && !online.watching() && a_at_select && (b & NAOMI_START) && cfg.card_panels && cfg.card_style < 2)
				{
					if (lr && !lr_was[p])
					{
						step_profile(p, (b & NAOMI_RIGHT) ? 1 : -1);
						looks_dirty = cfg_dirty = true;
						share_looks();
						menu.toast(std::string(tr::get(p ? tr::G_LOOKS_P2 : tr::G_LOOKS_P1)) + ": " + profile_shown(p), 2);
					}
					b &= ~u32(NAOMI_LEFT | NAOMI_RIGHT);
					pad_kept[p] = NAOMI_LEFT | NAOMI_RIGHT;
				}
				lr_was[p] = lr;
			}
			if (latency_log)
			{
				static u32 was[2];
				const u32 pressed = b & ~was[p] & (NAOMI_BTN0 | NAOMI_BTN1 | NAOMI_BTN2);
				was[p] = b;
				if (pressed && lat_field < 0) { lat_t0 = SDL_GetTicksNS(); lat_field = a_field + 1; }
			}
			pad_bits[p] = b;
			pad_held[p] = b & ~theirs;
		}
		if (g_input_test) g_input_read = SDL_GetTicksNS();

		// How many fields are due: by the clock, at the machine's own field rate (the sound's 44,100 samples a second
		// over the samples it makes a field: 738, so 59.76 a second, not 60), so the game and its sound keep time
		// together whatever the display does; vsync only times the presents (a refresh missed shows a frame twice,
		// it doesn't slow the game). Without vsync the loop sleeps until the next field is due.
		// Smooth motion: k pictures a field (the frame's in-betweens, then the frame), shown 1/k of a field apart; k
		// from the rate pictures can be shown at (the screen's, or the frame limit's), 4 at most
		int n = 0, subs = 0;
		pass_parts.end(PART_LOOP);
		// With smooth motion (not cut by the governor, not a lockstep recording nor Tab held, the pictures a second at
		// least 90% of the fields'), a picture each refresh up to the frame limit and 4 a field, as VF1-VF3's, each at that
		// refresh's time: 2 a field, k, shown half a field apart, were 119.5 a second on a 120 Hz screen, a picture
		// shown twice and one dropped every 2 s (a hitch every 4 s at 60 Hz, 59.76 on 60). Fields by the clock all
		// the same, the pictures drawn for them as their times fall (the drawer's).
		// Offline, the sound queue keeps the game's clock, as VF1-VF3's: its average over half a second over three fields
		// and the fields run slower (up to 3%), under it faster (up to 1%); under a field queued the fields it's short run
		// at once (a slow picture held the loop up: the sound mustn't run dry); over 300 ms queued (a stalled or slow
		// device) none run this pass, the game waiting for the sound
		double sound_trim = 1;
		int sound_low = 0;
		bool sound_full = false;
		// (a match: ahead of the other side, the field clock a little slower till it's caught up (up to 6%), as VF1-VF3's;
		// none here before, 10 Dec, the side ahead kept so all match (testers' logs 1-2 frames, a slower PC's rollbacks
		// the longer for it), held back only by a frame waited at 2.5 ahead, or by stalls)
		const double pace = match_on ? 1 - online.slow_down() : 1.0;
		a_pace.store(pace, std::memory_order_relaxed);
		{
			const bool steer = match_on || online.watching();
			a_sound_steer.store(steer, std::memory_order_relaxed);
			static double queue_avg = -1;
			static auto queue_t = clk::now();
			const auto qnow = clk::now();
			const double qdt = std::min(0.25, std::chrono::duration<double>(qnow - queue_t).count());
			queue_t = qnow;
			if (audio && !steer && !lockstep && !a_ff && !booting)
			{
				const double fs = 44100.0 / field_rate.load(), q = SDL_GetAudioStreamQueued(audio) / 4.0 / fs;   // (in fields)
				queue_avg = queue_avg < 0 ? q : queue_avg + (q - queue_avg) * std::min(1.0, qdt / 0.5);
				// (the trim 1% near the mark, as VF1-VF3's, up to 3% far over it: at 1% ten fields too many took 17 s to
				// go; the fields it's short only under one, to two: the device takes its sound in chunks of a few fields,
				// and topping up to three at every chunk heaped it up)
				const double over = queue_avg - 3;
				sound_trim = 1 - std::clamp(over * (std::fabs(over) > 3 ? 0.004 : 0.003), -0.01, 0.03);
				if (q < 1) sound_low = int(std::ceil(2 - q));
				sound_full = q > 0.3 * field_rate.load();
			}
			else
				queue_avg = -1;
		}
		// (smooth motion's in-betweens not in an online match, as VF1-VF3's: a picture between two frames a rollback may
		// yet change, and the in-betweens' drawing time better spent on the match's frames on a slower machine)
		const bool smooth_now = cfg.smooth && !match_on;
		if (const bool net = match_on || online.watching(); net != net_pace) { net_pace = net; a_net = net || getenv("VF4PLAY_TEST_NET_DRAW"); set_vsync(cfg.vsync); }
		double pic_rate = 0;
		{
			const double fr = field_rate.load(), cap = pace_cap();
			const double base = std::min(per_refresh ? present_hz() : 1e9, cap < 1e8 ? cap : 4 * fr);
			const double real = presents_apart > 0 ? 1 / presents_apart : 0, passes = pass_rate;
			double want = per_refresh && real > 0 && std::fabs(real / base - 1) < 0.02 ? real : base;
			if (passes > 0 && passes < want * 0.95) want = passes;   // (the passes come no faster: one picture each)
			// (only on a screen faster than the game: at 60 Hz there's nothing to go between, and pictures paced to the
			// screen's 60 against the game's 59.8 cost the drawing for nothing, as smooth motion off. On from 1.1x the
			// field rate (72, 75, 85 Hz and up), off again only under 1.05x, so a rate measured near the line doesn't
			// switch it back and forth)
			// (and off because the passes came too slowly for it (a screen fast enough, the PC not): tried again only after
			// 10 s, then 20, 40 ... 5 minutes, since off the passes aren't measured and it would come straight back on)
			static double smooth_retry_at = 0, smooth_backoff = 10;
			const double now_s = double(SDL_GetTicks()) / 1000;
			static double smooth_on_since = 0;
			if (want >= 1.1 * fr)
			{
				if (!smooth_fast && now_s >= smooth_retry_at) smooth_fast = true, smooth_on_since = now_s;
				if (smooth_fast && now_s - smooth_on_since > 60) smooth_backoff = 10;   // (a minute on without trouble: the wait back to 10 s)
			}
			else if (want < 1.05 * fr)
			{
				if (smooth_fast && passes > 0 && base >= 1.1 * fr)
				{
					smooth_retry_at = now_s + smooth_backoff;
					smooth_backoff = std::min(smooth_backoff * 2, 300.0);
					fprintf(stderr, "smooth motion: off, the passes too slow for it (%.1f a second); tried again in %.0f s\n", passes, smooth_retry_at - now_s);
				}
				smooth_fast = false;
			}
			if (smooth_now && !smooth_busy && !lockstep && !a_ff && smooth_fast)   // (Tab: as before, the fields as fast as they go)
				pic_rate = std::min(4 * fr, want);
			a_pic_rate = pic_rate;
			if (pic_rate > 0)   // (pictures a field, for the governor, Customise's preview and the log: 2 at 120 Hz)
				if (const int k = std::clamp(int(pic_rate / fr + 0.15), 1, 4); k != a_pictures)
				{
					if (!booting && hitch_said[3]++ < 60)
						fprintf(stderr, "smooth motion: %d picture(s) a field, from %d (the passes %.0f a second, the screen's %.0f)\n", k, a_pictures.load(), passes, base < 1e8 ? base : 0.0);
					a_pictures = k;
				}
		}
		if (pic_rate > 0)
		{
			auto now = clk::now();
			if (per_refresh == 0 && pace_cap() >= 1e8)   // (no vsync nor frame limit to wait on: till the next picture)
			{
				const auto due = pass_t + std::chrono::nanoseconds((long long)((1 - pic_clock) / pic_rate * 1e9));
				if (due > now) std::this_thread::sleep_until(due), now = due;
			}
			const auto step = std::chrono::nanoseconds((long long)(1e9 / (field_rate.load() * sound_trim * pace)));
			while (next_tick <= now) next_tick += step, n++;
			if (n > 6) n = 1, next_tick = now + step;   // far behind (a stall): don't try to catch up
			double dt = std::chrono::duration<double>(now - pass_t).count();
			// (tests, with the drawing's: a pass of the display loop that took over 30 ms)
			if (static const bool pass_log = getenv("VF4PLAY_TEST_DRAWLOG") != nullptr; pass_log && dt > 0.03)
				fprintf(stderr, "(pass) %.1f ms at %llu\n", dt * 1000, (unsigned long long)SDL_GetTicks());
			pass_t = now;
			// (only while the passes come evenly, a whole number of pictures' time apart on average, by vsync or the
			// frame limit: not when they come as they can, a minimised or covered window)
			pass_avg += (std::min(dt, 0.25) - pass_avg) * 0.05;
			{   // (the passes counted over each whole second: pass_rate)
				const double t = std::chrono::duration<double>(now.time_since_epoch()).count();
				if (pass_win_t == 0) pass_win_t = t, pass_win_n = 0, pass_win_stall = false;
				pass_win_n++;
				pass_win_stall = pass_win_stall || dt > 0.1;
				if (t - pass_win_t >= 1)
				{
					if (pass_wins++ > 0 && !pass_win_stall) pass_rate = pass_win_n / (t - pass_win_t);
					pass_win_t = t, pass_win_n = 0, pass_win_stall = false;
				}
			}
			const double per = pass_avg * pic_rate, whole = std::round(per);
			if (whole >= 1 && std::fabs(per - whole) < 0.12 && dt < 0.25)
			{
				const double unit = 1 / pic_rate, st = std::max(1.0, std::round(dt * pic_rate)) * unit;
				even_real += dt;
				const double behind = even_real - even_shown;
				dt = std::max(0.0, std::fabs(behind - st) > 2 * unit ? behind : st + (behind - st) * 0.1);
				even_shown += dt;
				if (even_shown > 1e6) even_real -= even_shown, even_shown = 0;
			}
			else
				even_real = even_shown = 0;
			pic_clock += dt * pic_rate;
			subs = int(pic_clock);
			pic_clock -= subs;
			if (subs > 6) subs = 1;   // (a stall: not caught up)
			sub_phase = 0;
		}
		else
		{
			const double rate = std::min(per_refresh ? present_hz() : 1e9, pace_cap() < 1e8 ? pace_cap() : screen_hz());
			const int k = smooth_now ? std::clamp(int(rate / field_rate.load() + 0.15), 1, 4) : 1;
			if (k != a_pictures) a_pictures = k, sub_phase = 0;
			const int kk = smooth_busy ? 1 : k;
			auto now = clk::now();
			pass_t = now;
			pic_clock = 0;
			pass_win_t = 0, pass_rate = 0, pass_wins = 0;
			const auto step = std::chrono::nanoseconds((long long)(1e9 / (field_rate.load() * sound_trim * pace) / kk));
			if (per_refresh == 0 && next_tick > now)
			{
				// (to the instant: the field begins, and the stick is read, as it ends. A sleep can wake a millisecond or two late)
				if (old_input) std::this_thread::sleep_until(next_tick);
				else SDL_DelayPrecise(Uint64(std::chrono::duration_cast<std::chrono::nanoseconds>(next_tick - now).count()));
				now = next_tick;
			}
			while (next_tick <= now)
			{
				next_tick += step;
				subs++;
				if (++sub_phase >= kk) sub_phase = 0, n++;
			}
			if (subs > 6 * kk) n = 1, subs = kk, sub_phase = 0, next_tick = now + step;   // far behind (a stall): don't try to catch up
			if (lockstep) n = 1, subs = 1, sub_phase = 0;   // (one field a pass, its picture waited for below)
		}
		(void)tick_acc;
		if (sound_full) n = 0, sound_over++;
		else if (sound_low > n) n = sound_low, sound_short++;
		// (a match: two steps a pass at most. A late pass asked for up to six at once, each with its rollback: 60-90 ms
		// in one pass on a slower PC, the next pass late for it too. The fields not run leave this side behind, which
		// the session's time sync evens out: the other side's clock a little slower (slow_down), as for any lead)
		if (match_on && n > 2) n = 2, catch_capped++;
		if (!match_on && !online.watching() && (menu.is_open() || booting || p_paused))   // paused (or the boot running on its own): the display asks for no fields
		{
			n = subs = 0;
			// (no vsync to wait on: not a busy loop taking a core from the boot. The boot alone, unseen: a field's time. With
			// something to see, the rest of the frame's time: its turn's waited for before the present (pace_cap), or with
			// no limit there, here, to the screen's rate. A field's time was slept here each frame whatever it drew, on
			// every Windows and Linux PC, whose presents never wait (own_pace, or vsync off): the menus at 47 a second at
			// best, Customize in the 30s (16 Dec))
			if (per_refresh == 0)
			{
				static clk::time_point turn = clk::now();
				if (booting && !menu.is_open()) std::this_thread::sleep_for(std::chrono::milliseconds(16));
				else if (pace_cap() >= 1e8)
				{
					const auto now = clk::now();
					const auto period = std::chrono::nanoseconds((long long)(1e9 / std::clamp(screen_hz(), 60.0, 144.0)));
					turn = std::max(turn + period, now - period);
					if (turn > now) std::this_thread::sleep_until(turn);
				}
			}
			next_tick = clk::now();
		}
		if (test_pending && !booting && a_game_ran) { test_pending = false; hold_test = 10; }
		// (the test menu left by EXIT, the PC way: the game again at once, past the boot, as VF1-VF3's; the arcade
		// way: the board's own reboot, shown)
		if (a_test_left.exchange(false) && !cfg.arcade && reset_now) reset_now();
		for (int i = 0; i < n; i++)
		{
			if (hold_test > 0) hold_test--;
			if (hold_service > 0) hold_service--;
		}
		pass_parts.end(PART_WAIT);
		// The pads and the keys read again, now that the fields due begin. As read when the pass began they were older by the
		// wait above, 15 ms on average with a picture a field (V-Sync off, or on where the presents are paced here: Windows
		// and Linux), a whole field's delay, and read unevenly, by whatever the picture before took: a press a field long
		// was in none or in two some of the time. The arcade reads them a field apart, as each begins (22 Dec, matrix199x:
		// just inputs stricter than the arcade's). VF4PLAY_TEST_OLD_INPUT=1: as before
		if (n > 0 && !old_input && !menu.is_open() && !fc.on && !booting && !online.watching())
		{
			SDL_PumpEvents();   // (their state; the events themselves are the next pass's)
			const bool *held_keys = SDL_GetKeyboardState(nullptr);
			for (int p = 0; p < 2; p++) pad_bits[p] = (read_player(p, held_keys) & ~pad_kept[p]) | pad_held[p];
			if (g_input_test) g_input_read = SDL_GetTicksNS();
		}
		// An online match: its fields here, through the session (a step that can't run yet: the picture stays, the next
		// pass tries again); a watched one's too, from its start: its catching up runs here before it's shown (match_on
		// only once it's caught up, its notice's), as VF1-VF3's (online.playing())
		if (match_on || online.watching())
		{
			int ran = 0;
			for (int i = 0; i < n && (match_on || online.watching()); i++)
			{
				online.poll(double(SDL_GetTicksNS()) / 1e6);
				u32 both = (pad_bits[0] | pad_bits[1]) & ~u32(NAOMI_SERVICE);
				if ((both & NAOMI_LEFT) && (both & NAOMI_RIGHT)) both &= ~u32(NAOMI_LEFT | NAOMI_RIGHT);   // (the two pads' opposite ways: neither, as a real stick never sends both)
				if ((both & NAOMI_UP) && (both & NAOMI_DOWN)) both &= ~u32(NAOMI_UP | NAOMI_DOWN);
				uint16_t bits = uint16_t((menu.is_open() ? 0 : vf4net::pack(both)) | step_carry);   // (either pad, as VF1-VF3's: a second controller, or the same one seen twice, plays too)
				// (tests: VF4PLAY_ROOM2_FIGHT=win|lose, this player's input in a Rooms 2 room's matches: Start when the match
				// wants it, then random play (win) or nothing (lose: the other wins), and Start again as the loser (a rematch,
				// held back while the line moves on); VF4PLAY_ROOM2_REMATCH_AFTER=s that Start only s seconds after they're out;
				// VF4PLAY_ROOM2_WINNER_IDLE=1 no input once the match is decided; VF4PLAY_ROOM2_AWAY_AFTER=s no input at all
				// from s seconds after the start; VF4PLAY_ROOM2_SPAM_START=1 Start pressed over and over)
				static const double r2_away_after = getenv("VF4PLAY_ROOM2_AWAY_AFTER") ? atof(getenv("VF4PLAY_ROOM2_AWAY_AFTER")) * 1000 : -1;
				const bool r2_away = r2_away_after >= 0 && double(SDL_GetTicks()) >= r2_away_after;
				if (static const char *rf = getenv("VF4PLAY_ROOM2_FIGHT"); rf && !r2_away && ((online.in_room2() && online.room2()->in_seat) || (getenv("VF4PLAY_FIGHT_ANY") && !online.in_room2() && online.playing())) && !online.watching())   // (VF4PLAY_FIGHT_ANY=1: a Quick match's too)
				{
					static uint64_t rng = 0x9E3779B97F4A7C15ull ^ uint64_t(SDL_GetTicksNS());
					static int tap = 0, hold = 0;
					static uint16_t held = 0;
					const int w = online.start_wait();
					bits = 0;
					static const double rematch_after = getenv("VF4PLAY_ROOM2_REMATCH_AFTER") ? atof(getenv("VF4PLAY_ROOM2_REMATCH_AFTER")) * 1000 : 0;
					static uint64_t out_since = 0;
					if (w != 3) out_since = 0;
					else if (!out_since) out_since = SDL_GetTicks();
					if ((w == 1 || (w == 3 && double(SDL_GetTicks() - out_since) >= rematch_after)) && ++tap % 40 < 6) bits |= vf4net::START_BUTTON;
					if (!online.in_room2() && ++tap % 40 < 6) bits |= vf4net::START_BUTTON;   // (a Quick match's: Start into the game from its attract)
					static const bool winner_idle = getenv("VF4PLAY_ROOM2_WINNER_IDLE") != nullptr;
					if (strcmp(rf, "win") == 0 && w != 1 && !(winner_idle && w == 4))
					{
						if (hold-- <= 0)
						{
							rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
							held = uint16_t(((rng & 3) == 0 ? vf4net::STICK_LEFT : (rng & 3) == 1 ? vf4net::STICK_RIGHT : 0) |
							                (((rng >> 2) & 7) == 0 ? vf4net::STICK_UP : ((rng >> 2) & 7) == 1 ? vf4net::STICK_DOWN : 0) |
							                ((rng >> 5) & 1 ? vf4net::PUNCH : 0) | (((rng >> 6) & 3) == 0 ? vf4net::KICK : 0) | (((rng >> 8) & 7) == 0 ? vf4net::GUARD : 0));
							hold = 3 + int((rng >> 12) & 7);
						}
						bits |= held;
					}
					// (VF4PLAY_ROOM2_WINNER_HOLD=PKG: this player's input once a round's fight is over (the KO, the replay, the
					// win pose), these held: which win pose comes; each phase of the fight said)
					if (static const char *const winner_hold = getenv("VF4PLAY_ROOM2_WINNER_HOLD"); winner_hold && board)
					{
						const uint32_t phase = vf4_fight_phase(*board);
						static uint32_t phase_was = ~0u;
						if (phase != phase_was) phase_was = phase, fprintf(stderr, "test: fight phase %u at %llu ms\n", phase, (unsigned long long)SDL_GetTicks());
						if (phase >= 12 && phase <= 15)
						{
							bits = 0;
							for (const char *b = winner_hold; *b; b++) bits |= *b == 'P' ? vf4net::PUNCH : *b == 'K' ? vf4net::KICK : *b == 'G' ? vf4net::GUARD : 0;
						}
					}
				}
				static const bool room2_spam = getenv("VF4PLAY_ROOM2_SPAM_START") != nullptr;
				if (room2_spam && online.in_room2() && fields % 10 < 3) bits |= vf4net::START_BUTTON;
				if (r2_away) bits = 0;
				if (!online.step(bits))
				{
					step_carry = uint16_t(bits & vf4net::START_BUTTON);
					break;
				}
				step_carry = 0;
				ran++;
			}
			if (quit_after && fields >= quit_after) running = false;
			n = ran;
		}
		auto c1 = clk::now();
		bool got = false;
		{
			pass_parts.end(PART_FIELDS);
			std::unique_lock<std::mutex> lk(mtx);
			pass_parts.end(PART_LOCK);
			if (quit) running = false;
			ticks += n;
			// Tab held: as fast as it goes (the core runs ahead of the display, its sound dropped), as VF1-VF3's; never
			// online, paused, in the menu or the boot
			const bool ff = !match_on && online.phase() == Online::Phase::off && !menu.is_open() && !p_paused && !booting &&
			                SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_TAB];
			a_ff = ff;
			if (ff) ticks = std::max<int64_t>(ticks, a_field.load() + 8);
			// The core behind the clock offline (a field costing more than its time: a slower PC on a heavy stage): what
			// it owes kept to 3 fields and the rest let go. Owed without limit, a harbour's minute at 53 fields a second
			// was paid back on the next stage at 70-100 a second, its sound heaped up (a tester's log, 13 Dec): the game
			// slower while the PC can't keep up, never faster after. (A match's fields are the session's, a watched one's
			// its catching up's; a recording's each waited for.)
			if (!match_on && !online.watching() && !lockstep && !booting && !ff)
				if (const int64_t f = a_field.load(); ticks - f > 3 && !getenv("VF4PLAY_NO_DEBT_CAP")) let_go += (unsigned long long)(ticks - f - 3), ticks = f + 3;
			// (the core told now that its fields are due, not after the wait for a picture below: it slept through that wait,
			// up to half a refresh a field, so on a PC whose drawing is the slow part the game and the drawing took turns
			// instead of running together (an independent performance audit, 18 Dec). VF4PLAY_TEST_LATE_WAKE=1: as before)
			static const bool late_wake = getenv("VF4PLAY_TEST_LATE_WAKE") != nullptr;
			if (!late_wake) cv.notify_all();
			// a picture due and not drawn yet: up to half a refresh waited for it, so it's shown now rather than a
			// refresh later
			if (lockstep && subs > 0 && !booting)   // (the field run and whatever it drew, drawn)
				cv.notify_all(), cv.wait_for(lk, std::chrono::seconds(5), [&] { return quit || (a_field.load() >= ticks && jobs.empty() && !lock_drawing); });
			// (a watched match catching up: its frames run unseen draw nothing, so none is waited for; the wait was a
			// sixth of the catching up's time)
			else if (subs > 0 && images.empty() && !booting && !(online.watching() && online.watch_catching()))
			{
				// (half a refresh. VF4PLAY_TEST_SLACK_WAIT, a trial: more where the presents are seen to wait for the screen,
				// up to that idle time less 1.5 ms, 0.85 of a refresh at most, so a picture a little late is shown this
				// refresh. Hidden-window runs at 120 Hz, 11 Dec: late pictures 35 to 24-30 in 600 fields, but as many
				// shown twice (a longer wait missing its refresh): off till it's tried on a real screen)
				static const bool half_only = getenv("VF4PLAY_TEST_SLACK_WAIT") == nullptr;
				const double hz = std::max(per_refresh ? present_hz() : 0.0, field_rate.load());
				double budget = 0.5 / hz;
				if (per_refresh && slack_avg > 0 && !half_only) budget = std::clamp(slack_avg - 0.0015, budget, 0.85 / hz);
				const auto w0 = clk::now();
				if (!cv.wait_for(lk, std::chrono::microseconds((long long)(budget * 1e6)), [&] { return !images.empty() || quit; })) late_pics++;
				pic_waited = std::chrono::duration<double>(clk::now() - w0).count();
			}
			for (int i = 0; i < subs; i++)   // (a picture for each step due: the field's in-betweens, then its frame)
			{
				while (!images.empty() && images.front().gen != a_gen)   // (the game's before a reset: never shown)
				{
					spare_images.push_back(std::move(images.front()));
					images.pop_front();
				}
				if (!images.empty())
				{
					if (!img.px.empty() || img.surf) spare_images.push_back(std::move(img));
					img = std::move(images.front());
					images.pop_front();
					got = true;
					shown++;
				}
				else
					repeated++;
			}
			// (paused, P: no field is due, the only pictures made are the free camera's: each shown as it comes)
			if (p_paused && !match_on && subs == 0)
				while (!images.empty())
				{
					if (!img.px.empty() || img.surf) spare_images.push_back(std::move(img));
					img = std::move(images.front());
					images.pop_front();
					got = true;
				}
			// A backlog the display never catches up on (a slow start, a stall) is only delay: pictures queued past the
			// lead for 20 passes in a row, the oldest goes
			{
				static int backlog = 0;
				// (a picture each refresh: a field's pictures more kept, as they come together when its frame is drawn and
				// the fields start as the passes find them due, so how far ahead they are slides by a refresh or two;
				// with one more at 120 Hz, a picture was dropped every 10 s or so and one shown twice soon after)
				const size_t keep = size_t(ahead * (smooth_busy ? 1 : std::max(1, a_pictures.load()))) + size_t(a_pic_rate > 0 ? a_pictures.load() : 0);
				if (subs > 0 && images.size() > keep && !lockstep)   // (a recording keeps every picture)
				{
					if (++backlog >= 20)
					{
						spare_images.push_back(std::move(images.front()));
						images.pop_front();
						dropped++;
						backlog = 0;
					}
				}
				else if (subs > 0)
					backlog = 0;
			}
			cv.notify_all();
		}
		pass_parts.end(PART_PICTURE);
		free_surfs();
		SDL_Texture *show = tex;
		if (img.gpu && img.surf)
		{
			Surf &s = *img.surf;
			surf_texture(s);
			show = s.tex;
			tex_w = img.w;
			tex_h = img.h;
		}
		else if (got && (img.w != tex_w || img.h != tex_h || !tex))
		{
			if (tex) SDL_DestroyTexture(tex);
			tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, img.w, img.h);
			SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
			tex_w = img.w;
			tex_h = img.h;
		}
		if (got && tex && !img.gpu)
			SDL_UpdateTexture(tex, nullptr, img.px.data(), img.w * 4);
		if (!img.gpu) show = tex;
		// Customize's two boards let go, as VF1-VF3 Recomp let theirs (12 Dec: the preview's, a whole second machine with
		// its recompiler and kept states, and the swatches' a third, took the program from 1.2 GB to over 6 and kept it
		// till the game was closed: a tester's 4.8 GB, an 8 GB Mac's slow Customize). When the menu's closed or a match
		// is on, at once: leaving the menu is the signal, as theirs, and the next time it opens they boot again unseen.
		// With the menu left open on another page, or the game left paused, after two minutes unused (theirs keeps it
		// then: VF4's are three machines, not two). The preview is ended on a thread of its own (the reaper: joining
		// one still booting held the main loop 0.6 s in VF3). VF4PLAY_TEST_REST_MS: the menu-open wait, for tests;
		// VF4PLAY_NO_REST=1: kept, as before.
		{
			static const uint64_t rest_ms = getenv("VF4PLAY_TEST_REST_MS") ? uint64_t(atoll(getenv("VF4PLAY_TEST_REST_MS"))) : 10000;
			static const bool no_rest = getenv("VF4PLAY_NO_REST") != nullptr;
			const uint64_t tn = SDL_GetTicks();
			const bool away = !menu.is_open() || match_on || nvram_away || online.playing();
			// (left open: on the menu's first page only. With Customize under another page (a look's name being typed, its
			// options) or its window out of sight, its picture isn't drawn either, and it comes back to find its board)
			if (preview && !away && menu.depth() > 1) preview_wanted = tn;   // (the wait is time on the first page alone: back from another, it starts again)
			if (preview && !no_rest && (away || (menu.depth() <= 1 && tn - std::max(preview_wanted, preview_drawn) > rest_ms)))
			{
				const uint64_t t0 = SDL_GetTicksNS();
				preview_reaper.put(std::move(preview));
				preview.reset();
				preview_seq = 0;
				preview_side = 0;   // (a new board's own: told again)
				preview_said = -1;
				drop_preview_tex();   // (no picture of the old one over the new one's boot)
				preview_px = {};
				// (14 Dec, a GitHub report on rc4, an i7-3770: Customize left in the middle of an offline game, the fighter's
				// swatches a minute from made: the board worked on, the game at 8 fields a second, Windows called it hung
				// and it was closed. The menu closed is the game played again, online or not: at once then too)
				if (swatch_book && !away) swatch_book->rest(false);   // (the game on again: below, at once, its piece in hand left too)
				fprintf(stderr, "customize: the preview's board let go, %s (%.1f ms)\n", away ? (menu.is_open() ? "a match on" : "the menu closed") : "the menu left open, unused", double(SDL_GetTicksNS() - t0) / 1e6);
			}
			// The swatches' board as the menu's closed or a match starts, whether or not the preview's is still there (the menu
			// left open 10 s on its first page and then closed had it work on beside the game: a review's, 22 Dec): what
			// Customize asked for is dropped, and what the looks worn still need made gently, a third of the time, beside an
			// offline game and never with a match on or one being made (Book::worn). Looked at as well some seconds after the
			// start, for looks worn whose own colors were never measured
			static bool away_was = false;
			static int spare_was = -1;
			static const swatches::Book *book_was = nullptr;
			static const uint64_t spare_from = getenv("VF4PLAY_TEST_SPARE_MS") ? uint64_t(atoll(getenv("VF4PLAY_TEST_SPARE_MS"))) : 15000;
			const bool spare = !match_on && !nvram_away && online.phase() == Online::Phase::off && tn > spare_from;
			if (swatch_book && (int(spare) != spare_was || (away && !away_was) || book_was != swatch_book.get()))
			{
				swatch_book->worn(worn_needs(), spare);
				spare_was = spare, book_was = swatch_book.get();
			}
			if (swatch_book && !no_rest && away && !away_was) swatch_book->rest(true);
			away_was = away;
		}
		if (preview && SDL_GetTicks() - preview_drawn > 500) preview->hold(true);   // (Customise's screen not shown)
		// (tests: VF4PLAY_TEST_HELPS=1, a page of rows open: every help under the rows laid out in every language, once,
		// and those cut off said. rc10's of the free camera was, in English: 5 lines where 4 are shown)
		static bool helps_said = getenv("VF4PLAY_TEST_HELPS") == nullptr;
		if (!helps_said && menu.is_open() && menu.ready() && menu.depth() == 2)
		{
			helps_said = true;
			static const char *const names[] = {
#define T(id, english) #id,
#include "lang/en.inc"
#undef T
			};
			const tr::lang was = tr::current();
			int n = 0, cut = 0;
			for (int l = 0; l < tr::REAL_LANGS; l++)
			{
				tr::set(tr::lang(l));
				menu.set_language();
				for (int i = 0; i < int(tr::ids::COUNT_); i++)
				{
					if (!strstr(names[i], "_HELP")) continue;
					n++;
					if (const std::string why = menu.help_fit(tr::get(tr::text{uint16_t(i)})); !why.empty()) cut++, fprintf(stderr, "(test) help cut: %s %s: %s\n", tr::info(tr::lang(l)).code, names[i], why.c_str());
				}
			}
			tr::set(was);
			menu.set_language();
			std::string much;   // (and the check itself: a text far too long has to be said cut)
			for (int k = 0; k < 120; k++) much += "much too long ";
			fprintf(stderr, "(test) helps: %d laid out in %d languages, %d cut (one far too long: %s)\n", n, tr::REAL_LANGS, cut, menu.help_fit(much).empty() ? "NOT SEEN, the check is broken" : "seen");
		}
		SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
		SDL_Texture *crt = crt_target();
		if (crt) SDL_SetRenderTarget(ren, crt);
		SDL_RenderClear(ren);
		SDL_FRect shown{0, 0, 0, 0};
		if (got) blank = false;
		if (blank) show = nullptr;
		if (show)
		{
			// the picture fitted to the window, keeping the game's shape (shapes.h); an image of another shape
			// still in the queue after a switch keeps its own
			int ow = 0, oh = 0;
			SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
			const float shape = shape_aspect(a_shape);
			float sw = (float)ow, sh = ow / shape;
			if (sh > oh) sh = (float)oh, sw = oh * shape;
			const float iw = sh * ((float)tex_w / tex_h);
			(void)sw;
			SDL_FRect dst{(ow - iw) / 2, (oh - sh) / 2, iw, sh};
			upscaler.draw(ren, show, dst, tex_w, tex_h, cfg.upscale_sharp);
			// Final Tuned's stage select in widescreen (vf4_stage_select_up): its picture's edges carried out came
			// smeared, so the sides show the picture's 4:3 middle instead, stretched to the whole width, blurred (made
			// small twice, then drawn large) and darker; the picture itself stays as drawn in the middle
			if (img.blur_sides && tex_h > 0 && tex_w * 3 > tex_h * 4)
			{
				static SDL_Texture *small1 = nullptr, *small2 = nullptr;
				if (blur_lost)   // (the device reset: made again, as the window's own textures are)
				{
					if (small1) SDL_DestroyTexture(small1);
					if (small2) SDL_DestroyTexture(small2);
					small1 = small2 = nullptr;
					blur_lost = false;
				}
				if (!small1) small1 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 128, 96);
				if (!small2) small2 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 24, 18);
				if (small1 && small2)
				{
					SDL_SetTextureScaleMode(small1, SDL_SCALEMODE_LINEAR);
					SDL_SetTextureScaleMode(small2, SDL_SCALEMODE_LINEAR);
					SDL_Texture *was = SDL_GetRenderTarget(ren);
					const float cw = tex_h * 4.f / 3.f;
					const SDL_FRect mid{(tex_w - cw) / 2, 0, cw, (float)tex_h};
					SDL_SetRenderTarget(ren, small1);
					SDL_RenderTexture(ren, show, &mid, nullptr);
					SDL_SetRenderTarget(ren, small2);
					SDL_RenderTexture(ren, small1, nullptr, nullptr);
					SDL_SetRenderTarget(ren, was);
					SDL_SetTextureColorMod(small2, 170, 170, 170);
					const float side = dst.w * (1.f - cw / tex_w) / 2;
					const float sx = 24.f * side / dst.w;
					const SDL_FRect ls{0, 0, sx, 18}, rs{24 - sx, 0, sx, 18};
					const SDL_FRect ld{dst.x, dst.y, side, dst.h}, rd{dst.x + dst.w - side, dst.y, side, dst.h};
					SDL_RenderTexture(ren, small2, &ls, &ld);
					SDL_RenderTexture(ren, small2, &rs, &rd);
				}
			}
			shown = dst;
			if (shot_pending)
			{
				shot_pending = false;
				std::error_code ec;
				const std::string dir = data + "/Screenshots";
				std::filesystem::create_directories(dir, ec);
				char name[32];
				do snprintf(name, sizeof name, "/vf4_%04d.png", ++shot_n);
				while (std::filesystem::exists(dir + name, ec) && shot_n < 99999);   // (past 9999, five digits: vf4_10000.png)
				// (the last one there, never written over: the 9999th was, every time after, as VF1-VF3's review found)
				const bool free_name = !std::filesystem::exists(dir + name, ec);
				if (!free_name) fprintf(stderr, "screenshot: none taken, Screenshots has no free name left\n");
				const SDL_Rect area{int(std::lround(dst.x)), int(std::lround(dst.y)), int(std::lround(dst.w)), int(std::lround(dst.h))};
				if (SDL_Surface *su = free_name ? SDL_RenderReadPixels(ren, &area) : nullptr)
				{
					if (SDL_SavePNG(su, (dir + name).c_str())) fprintf(stderr, "screenshot %s\n", (dir + name).c_str());
					else fprintf(stderr, "screenshot: %s\n", SDL_GetError());
					SDL_DestroySurface(su);
				}
			}
		}
		if (crt)
		{
			SDL_SetRenderTarget(ren, nullptr);
			crt_paint.draw(ren, crt, nullptr, cfg.crt_colours, cfg.brightness, cfg.gamma);
		}
		if (show) draw_filter(shown);
		{   // (tests: VF4PLAY_TEST_RESET_AT=N: the menu's Reset once, as field N is reached)
			static const char *ra = getenv("VF4PLAY_TEST_RESET_AT");
			static bool reset_done = false;
			if (ra && !reset_done && a_field.load() >= atoll(ra)) { reset_done = true; fprintf(stderr, "(test: Reset at field %lld)\n", (long long)a_field.load()); reset_now(); }
		}
		// FPS (Display > Show FPS): the new pictures put on the screen in the last second (120 with smooth motion
		// at 120 Hz, though the game itself moves on 60 times a second)
		if (got) fps_pics++;
		if (double s = std::chrono::duration<double>(clk::now() - fps_t0).count(); s >= 1)
		{
			char b[32];
			snprintf(b, sizeof b, "%.0f FPS", fps_pics / s);
			menu.set_fps(cfg.show_fps ? b : "");
			fps_t0 = clk::now();
			fps_pics = 0;
			// the log, once a minute (and at the first second): the memory held
			static int mem_secs = 59;
			static const bool mem_fast = getenv("VF4PLAY_TEST_MEMORY_LINE") != nullptr;   // (tests: every second)
			if (++mem_secs >= (mem_fast ? 1 : 60))
			{
				mem_secs = 0;
				unsigned own_mb, ram_mb, most_mb;
				memory_held(own_mb, ram_mb, most_mb);
				const double mins = std::chrono::duration<double>(clk::now() - mem_t0).count() / 60;
				if (own_mb && g_limit_mb) log_say("memory: %u MB the program's own (the most so far %u MB), %u MB in RAM (the most in RAM so far %u MB), %.0f minutes in; the system has %u MB left to give of %u MB\n", own_mb, g_own_most_mb, ram_mb, most_mb, mins, g_left_mb, g_limit_mb);
				else if (own_mb) log_say("memory: %u MB the program's own, %u MB in RAM (the most in RAM so far %u MB), %.0f minutes in\n", own_mb, ram_mb, most_mb, mins);
				else if (ram_mb) log_say("memory: %u MB in RAM (the most so far %u MB), %.0f minutes in\n", ram_mb, most_mb, mins);
			}
		}
		// (nothing over the player's own game, paused, the free camera or the boot, as VF1-VF3's: no banner)
		// the title: the scale and shape, or (F9) the timings, as VF1-VF3's
		if (cfg.timings)
		{
			const uint64_t tn = SDL_GetTicksNS();
			if (t9.field0 < 0) t9.t0 = tn, t9.field0 = a_field.load(), t9.pics0 = fps_pics;
			else if (tn - t9.t0 >= 2000000000ull)
			{
				const double secs = double(tn - t9.t0) / 1e9;
				char t[200];
				snprintf(t, sizeof t, "%s  %dx  %.1f frames/s  %.1f pictures/s", ver->name, cfg.scale, double(a_field.load() - t9.field0) / secs,
				         double(fps_pics - t9.pics0) / secs);
				SDL_SetWindowTitle(win, t);
				fprintf(stderr, "%s\n", t);
				t9 = {};
			}
		}
		else
		{
			char t[128];
			if (cfg.shape > 0) snprintf(t, sizeof t, "%s  %dx  %s", ver->name, cfg.scale, shape_name(cfg.shape - 1));
			else snprintf(t, sizeof t, "%s  %dx  fit (%.2f:1)", ver->name, cfg.scale, shape_aspect(SHAPE_FIT));
			if (title_now != t) { title_now = t; SDL_SetWindowTitle(win, t); }
		}
		{
			// The card panels: each player at the keys, their profile's name and the fighter's rank and record (Progress),
			// where the arcade showed a VF.NET card's; online, the other side's as its handshake sent them, and both sides'
			// matches this session added (docs/CARD-PANELS-DATA.md). Not with the HUD off, the free camera on or the menu
			// open: they're the game's 2D
			Vf4Screen sc;
			std::array<std::array<std::array<int, 2>, VF4_FIGHTERS>, 2> tally{};
			{
				std::lock_guard<std::mutex> g(screen_m);
				sc = shared_screen;
				tally = net_tally;
			}
			if (!cfg.hud || fc.on || menu.is_open()) sc.screen = 0;
			const int own = match_on && !online.adapter.is_host ? 1 : 0;   // (online, the player this side is)
			// (Final Tuned offline, Card > Card style the game's own: it draws them, from the players' cards)
			const bool game_cards = (match_on ? online.adapter.cards_on : cfg.card_panels && cfg.card_style < 2) && vf4_cards_supported(*board);
			struct Side { bool on = false; std::string name; bool rec = false; int rank = 0, wins = 0, losses = 0; bool edited = false; };   // (edited: shown as EDITED, no rank or record)
			Side side[2];
			for (int pl = 0; pl < 2 && show && sc.screen; pl++)
			{
				if (!sc.human[pl]) continue;
				Side &d = side[pl];
				d.on = true;
				const int f = sc.fighter[pl];
				const bool fighter_ok = f >= 0 && f < VF4_FIGHTERS && f != 13;   // (Dural: no progress of hers)
				if (match_on && pl != own)
				{
					d.name = online.adapter.peer_profile;
					if (d.name.empty()) d.name = tr::get(tr::CU_PROFILE);
					if (fighter_ok)
					{
						const vf4net::Adapter::Record &r = online.adapter.peer_records[size_t(f)];
						d.rec = r.rank >= 0, d.rank = std::clamp(r.rank, 0, unlocks::RANKS - 1), d.wins = r.wins, d.losses = r.losses, d.edited = r.edited;
					}
				}
				else
				{
					const int prof = match_on && net_prof >= 0 ? net_prof : std::clamp(book.player[size_t(pl)], 0, looks::PROFILES - 1);   // (online: Game > Online profile's, as sent)
					d.name = book.profiles[size_t(prof)].name;
					if (d.name.empty()) d.name = std::string(tr::get(tr::CU_PROFILE)) + " " + std::to_string(prof + 1);
					if (fighter_ok)
					{
						const unlocks::Fighter &uf = unl.profiles[size_t(prof)].fighters[size_t(f)];
						d.rec = true, d.rank = unlocks::rank_of(uf.points), d.wins = uf.vs_wins, d.losses = uf.vs_losses;   // (the record: against people, as the card's)
						d.edited = unl.profiles[size_t(prof)].edited || !unlocks::plausible(uf);
					}
				}
				if (match_on && fighter_ok && (online.adapter.watching || pl != (online.adapter.is_host ? 0 : 1) || (cfg.online_profile < 0 && cfg.no_card[0])))   // (this session's online matches, the other side's: this side's are scored in its profile now)
					d.wins += tally[size_t(pl)][size_t(f)][0], d.losses += tally[size_t(pl)][size_t(f)][1];
			}
			game_menu::card_panel cp[2];
			for (int pl = 0; pl < 2; pl++)
			{
				const Side &d = side[pl];
				game_menu::card_panel &c = cp[pl];
				c.on = d.on;
				c.name = d.name;
				if (!d.rec) continue;
				if (d.edited) { c.record = "EDITED"; continue; }   // (progress changed outside the program: no rank or record of it shown; in English, as the card's text)
				const int games = d.wins + d.losses;
				unlocks::rank_badge(d.rank, c.badge, c.badge_small, c.word);
				c.rank = unlocks::rank_name(d.rank);
				c.record = tr::fill(tr::UN_PANEL_RECORD, {{"wins", std::to_string(d.wins)}, {"losses", std::to_string(d.losses)},
				                                          {"rate", std::to_string(games ? (d.wins * 100 + games / 2) / games : 0)}});
			}
			// in the arcade's own letters, digits and brush-written ranks (card_art.h, from the game image), else the
			// host's own panels
			static card_art::Art art;
			static const void *art_rom = nullptr;
			if (art_rom != board->cart.rom.data())   // (once for each game: a switch of version loads it again)
			{
				art_rom = board->cart.rom.data();
				art.load(ren, board->cart.rom);
			}
			if (art_lost) { art_lost = false; art.load(ren, board->cart.rom); }
			promo_art = art.ok() && art.has_promotion();
			const bool framed = vf4_custom_vf1(*board);   // (Final Tuned's select has the frames)
			if (art.ok() && !game_cards)
			{
				card_art::Panel ap[2];
				for (int pl = 0; pl < 2; pl++)
				{
					ap[pl].on = side[pl].on;
					ap[pl].name = side[pl].name;
					ap[pl].streak = match_on && online.in_room2() ? online.room2_streak(pl) : 0;   // (played or watched)
					ap[pl].card = cfg.card_panels;   // (off: a room's run of wins only)
					if (!side[pl].rec) continue;
					ap[pl].rank = side[pl].edited ? -1 : side[pl].rank;
					ap[pl].edited = side[pl].edited;
					ap[pl].rank_text = unlocks::rank_name(side[pl].rank);
					ap[pl].wins = side[pl].wins;
					ap[pl].losses = side[pl].losses;
				}
				// (the rank in the game's kanji; in its letters for a language they can write: VF4PLAY_CARD_LETTERS=1)
				static const bool letters = getenv("VF4PLAY_CARD_LETTERS") != nullptr;
				art.draw(ren, sc.screen, sc.round_start, ap, shown, framed, !letters);
				for (game_menu::card_panel &c : cp) c.on = false;
			}
			if (!cfg.card_panels) for (game_menu::card_panel &c : cp) c.on = false;   // (Card > Card panels off)
			if (game_cards) for (game_menu::card_panel &c : cp) c.on = false;   // (the game's own: Card > Card style)
			menu.set_panels(sc.screen, sc.round_start, cp, shown, framed);
			// the arcade's rank-up banner: 3.5 s, in over a quarter second and out over 0.4 (not with the HUD off, the
			// free camera on or the menu open, as the panels)
			{
				// (tests: VF4PLAY_TEST_PROMO=rank,ms: the banner for that rank (unlocks.h's 0-30) that long after the start)
				static const char *tp = getenv("VF4PLAY_TEST_PROMO");
				static bool tp_done = false;
				if (tp && !tp_done && SDL_GetTicks() >= Uint64(atoi(strchr(tp, ',') ? strchr(tp, ',') + 1 : "0")))
				{
					tp_done = true;
					fprintf(stderr, "(test) promo: art %d, its banner %d\n", int(art.ok()), int(art.has_promotion()));
					if (promo_art) promo = {atoi(tp), SDL_GetTicks()};
				}
				// (VF4PLAY_TEST_UNLOCK=ms: an item's and fight money's unlock cards that long after the start)
				static const char *tu = getenv("VF4PLAY_TEST_UNLOCK");
				static bool tu_done = false;
				if (tu && !tu_done && SDL_GetTicks() >= Uint64(atoi(tu)))
				{
					tu_done = true;
					menu.show_unlock({"07", tr::get(tr::CU_HEAD), tr::get(tr::UN_CARD_ITEM), "Navy Blue Bandana", customise::fighter_name(0), false}, 8);
					menu.show_unlock({"G", "", tr::get(tr::UN_CARD_MONEY), "+50 G", tr::fill(tr::UN_MONEY_TOTAL, {{"g", "1250"}}), false}, 8);
				}
			}
			if (promo.rank >= 0)
			{
				const float t = float(SDL_GetTicks() - promo.at) / 1000.0f;
				if (t >= 3.5f || !promo_art) promo.rank = -1;
				else if (!cfg.hud || fc.on || menu.is_open()) promo.at = SDL_GetTicks();   // (waits till it can be seen: the menu open, the HUD off)
				else art.promotion(ren, promo.rank, shown, std::min({1.0f, t / 0.25f, (3.5f - t) / 0.4f}));
			}
		}
		pass_parts.end(PART_DRAW);
		const auto mr0 = clk::now();
		menu.render(cfg.show_fps);
		const auto mr1 = clk::now();
		pass_parts.end(PART_MENU);
		for (auto &s : test_shots)   // (the first picture at or past its time, frames or ms as the keys: then done)
			if (s.first != UINT64_MAX && test_now >= s.first)
			{
				if (SDL_Surface *sf = SDL_RenderReadPixels(ren, nullptr))
				{
					SDL_SaveBMP(sf, s.second.c_str());
					SDL_DestroySurface(sf);
					fprintf(stderr, "(test) window saved at %llu: %s\n", (unsigned long long)test_now, s.second.c_str());
				}
				s.first = UINT64_MAX;
			}
		if (!rec_path.empty() && test_now >= rec_from && test_now <= rec_to)
			if (SDL_Surface *sf = SDL_RenderReadPixels(ren, nullptr))
			{
				if (SDL_Surface *c = SDL_ConvertSurface(sf, SDL_PIXELFORMAT_RGBA32))
				{
					if (!rec_pipe)
					{
						// (VF4PLAY_RECORD_STEADY: each picture shown is one frame at the rate given, for a run whose pictures come
						// evenly, with a frame_limit; else stamped as they arrive, which the pipe's bursts can merge into fewer)
						const int fps = getenv("VF4PLAY_RECORD_FPS") ? std::clamp(atoi(getenv("VF4PLAY_RECORD_FPS")), 1, 240) : 30;
						const int out_w = getenv("VF4PLAY_RECORD_W") ? std::clamp(atoi(getenv("VF4PLAY_RECORD_W")), 64, 7680) : 1280;
						const bool steady = getenv("VF4PLAY_RECORD_STEADY") != nullptr;
						const std::string cmd = "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgba -s " + std::to_string(c->w) + "x" + std::to_string(c->h) +
						                        (steady ? " -framerate " + std::to_string(fps) : std::string(" -use_wallclock_as_timestamps 1")) + " -i - -vf scale=" +
						                        std::to_string(out_w) + ":-2" + (steady ? std::string() : ",fps=" + std::to_string(fps)) +
						                        (getenv("VF4PLAY_RECORD_HW") ? " -c:v h264_videotoolbox -b:v 80M -pix_fmt yuv420p" : " -c:v libx264 -preset ultrafast -crf 14 -pix_fmt yuv420p") +
						                        " '" + rec_path + "'";
						rec_pipe = popen(cmd.c_str(), "w");
						fprintf(stderr, "(test) recording to %s\n", rec_path.c_str());
					}
					if (rec_pipe)
						for (int y = 0; y < c->h; y++) fwrite((const uint8_t *)c->pixels + size_t(y) * c->pitch, 4, size_t(c->w), rec_pipe);
					SDL_DestroySurface(c);
				}
				SDL_DestroySurface(sf);
			}
		if (rec_pipe && test_now > rec_to) { pclose(rec_pipe); rec_pipe = nullptr; rec_path.clear(); fprintf(stderr, "(test) recorded\n"); }
		test_was = test_now;
		{   // (Display > Frame limit: the presents on a grid of the cap's period, so its rate holds on average whether a
			// present waits for the screen's refresh or not; with vsync, a cap at the screen's own rate is that already)
			// (own_pace: the screen's refresh grid too, each wait to the nanosecond: SDL_DelayPrecise, as a sleep alone can
			// wake a millisecond or more late, a quarter of a refresh at 240 Hz)
			static clk::time_point due = clk::now();
			const double cap = pace_cap(), hz = screen_hz();
			const auto now = clk::now();
			if (cap < 1e8 && !(per_refresh && cap >= hz * 0.95))
			{
				const auto period = std::chrono::nanoseconds((long long)(1e9 / cap));
				if (due < now - period) due = now;   // (far behind: a stall, the menu: not caught up)
				if (now < due)
				{
					if (own_pace) SDL_DelayPrecise(Uint64(std::chrono::duration_cast<std::chrono::nanoseconds>(due - now).count()));
					else std::this_thread::sleep_until(due);
				}
				due += period;
			}
			else
				due = now;
		}
		const auto pr0 = clk::now();
		pass_parts.end(PART_WAIT);
		if (!naomi2::rend::gpu_lost()) SDL_RenderPresent(ren);   // (a lost device: not presented on, the loop's next turn closes the game)
		if (static const char *slow = getenv("VF4PLAY_TEST_SCREEN_HZ"); slow)   // (tests: a screen slower than it says, as Low Power Mode's)
		{
			static clk::time_point next = clk::now();
			const auto per = std::chrono::nanoseconds((long long)(1e9 / atof(slow)));
			while (next <= clk::now()) next += per;
			std::this_thread::sleep_until(next);
		}
		if (static const bool test_log = getenv("VF4PLAY_TEST_LOG") != nullptr; test_log && menu.is_open())
		{   // (test: where the window's frame goes with the menu open, every 2 s: the menu's drawing, the wait for its turn, the present, all else)
			static clk::time_point since = clk::now(), was = clk::now();
			static double m = 0, pace = 0, pres = 0, all = 0;
			static int n = 0;
			const auto now = clk::now();
			const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
			m += ms(mr1 - mr0), pace += ms(pr0 - mr1), pres += ms(now - pr0), all += ms(now - was), n++;
			was = now;
			if (ms(now - since) >= 2000)
			{
				fprintf(stderr, "(test) window: %.1f ms a frame: the menu %.1f, its turn waited for %.1f, the present %.1f, the rest %.1f\n", all / n, m / n, pace / n, pres / n, (all - m - pace - pres) / n);
				since = now, m = pace = pres = all = 0, n = 0;
			}
		}
		{   // (the screen's real rate with vsync: the presents' time apart, while they're what waits, the refresh)
			static clk::time_point last;
			static double apart = 0, waited = 0;
			static auto looked = clk::now();
			const auto pr1 = clk::now();
			const double iv = std::chrono::duration<double>(pr1 - last).count(), w = std::chrono::duration<double>(pr1 - pr0).count();
			last = pr1;
			pass_parts.end(PART_PRESENT);
			// (not of a window minimised, hidden or covered: its pictures come as the system lets them)
			if (iv > 0.05 && iv < 5 && !booting && !menu.is_open() && !(SDL_GetWindowFlags(win) & ((hidden_window ? 0 : SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED))) && hitch_said[2]++ < 100)
				log_say("hitch: %.0f ms from one picture shown to the next (the present itself waited %.0f; ms in: %s)\n", iv * 1000, w * 1000, pass_parts.said().c_str());
			// (tests: VF4PLAY_TEST_PASSES=FILE: every pass's time from the one before and where it went, written at the quit)
			if (pass_file && !booting)
			{
				char b[96];
				snprintf(b, sizeof b, "%lld %d %d %.2f", (long long)a_field.load(), int(got), int(menu.is_open()), iv * 1000);
				passes_said += b;
				for (int i = 0; i < pass_parts.n; i++) snprintf(b, sizeof b, " | %s %.2f", pass_parts.parts[i].name, pass_parts.parts[i].ms), passes_said += b;
				passes_said += '\n';
			}
			pass_parts.n = 0;
			if (per_refresh && iv < 0.25 && !menu.is_open())
			{
				apart += (iv - apart) * 0.05;
				waited += (w - waited) * 0.05;
				// (only presents that waited count as the screen's: one that came straight back says nothing of the refresh)
				slack_avg = waited > apart * 0.2 ? slack_avg + (w + pic_waited - slack_avg) * 0.05 : 0;
				// (smooth motion's pictures a second: a refresh's time, from presents a whole number of them apart)
				const double want = a_pic_rate > 0 ? a_pic_rate.load() : present_hz(), whole = std::max(1.0, std::round(iv * want));
				if (std::fabs(iv * want - whole) < 0.25)
					presents_apart = presents_apart > 0 ? presents_apart + (iv / whole - presents_apart) * 0.01 : iv / whole;
			}
			else if (!per_refresh)
				presents_apart = 0, slack_avg = 0;
			pic_waited = 0;
			if (std::chrono::duration<double>(pr1 - looked).count() >= 1)
			{
				static clk::time_point trust_until;   // (the screen seen taking a picture each refresh: no look again till then)
				static int slow_looks = 0;            // (seconds in a row the presents were 2 or more refreshes apart: a hitch is one)
				looked = pr1;
				const double hz = screen_hz(), per = apart * hz, whole = std::max(1.0, std::round(per));
				// presents 2 or more refreshes apart, most of it spent waiting for the screen: perhaps its real rate, or a
				// GPU that can't keep up with 2 pictures a field. One a field shows which: a screen that's really 120 Hz
				// then takes a picture each refresh (shown again: they cost nothing), and the screen's rate is trusted for
				// 30 s; at 60 a second it stays as it is
				if (!per_refresh || apart <= 0)
					shown_hz = 0;
				else if (shown_hz == 0)
				{
					slow_looks = whole >= 2 && waited > apart * 0.4 && pr1 >= trust_until ? slow_looks + 1 : 0;
					if (slow_looks >= 2)
					{
						slow_looks = 0;
						shown_hz = hz / whole;
						fprintf(stderr, "the screen takes %.0f pictures a second, not %.0f? (Low Power Mode, say): one a field to see\n", shown_hz, hz);
					}
				}
				else if (per < 1.3)
				{
					shown_hz = 0;
					trust_until = pr1 + std::chrono::seconds(30);
					fprintf(stderr, "the screen takes a picture each refresh (%.0f Hz)\n", hz);
				}
				else if (hz / whole != shown_hz)
				{
					shown_hz = hz / whole;
					fprintf(stderr, "the screen takes %.0f pictures a second\n", shown_hz);
				}
			}
		}
		std::lock_guard<std::mutex> lk(mtx);
		t_show += std::chrono::duration<double>(clk::now() - c1).count();
		presents++;
	}

	if (getenv("VF4PLAY_TEST_CARDS_SAY"))   // (tests: the card readers as the game left them)
		fprintf(stderr, "(test) cards: in %d %d, held %d %d\n", board->maple.card[0].inserted, board->maple.card[1].inserted, board->maple.card[0].locked, board->maple.card[1].locked);
	g_main_quitting = true;   // (freeze_watch: quitting isn't a freeze)
	if (pass_file) if (FILE *f = fopen(pass_file, "w")) fwrite(passes_said.data(), 1, passes_said.size(), f), fclose(f);
	fprintf(stderr, "quitting\n");   // (the log's last lines say how far quitting got: for reports of a game that won't close)
	crash_log_again();   // (a crash while quitting reported: two testers' logs end at "the threads told" with none)
	// (each step said as it's done: a report of a quit that hangs or crashes says where; 1 Dec, Windows, in a match)
	if (online.phase() != Online::Phase::off || online.in_room2()) { online.stop(); fprintf(stderr, "quitting: online stopped\n"); }   // (the other side told)
	Online::flush(300);
	if (link_watch.joinable())
	{
		{ std::lock_guard<std::mutex> g(link_m); link_end = true; }
		link_cv.notify_all();
		link_watch.join();
	}
	links::stopped(data);   // (links no longer handed to this copy)
	fprintf(stderr, "quitting: the lobby's requests let go (%d still on their way)\n", vfnet::http::active());
	{
		std::lock_guard<std::mutex> lk(mtx);
		quit = true;
		cv.notify_all();
	}
	fprintf(stderr, "quitting: the threads told\n");
	online.adapter.wide_before = nullptr, online.adapter.wide_after = nullptr;
	wide.close();
	// Each step waited for 4 s at most, and the log says which one didn't end (two Windows players' games hung here
	// on 1c76fb8, the 3D newly on the window's device). One that doesn't: what's to save still saved, then the
	// program ends (and starts again for Game > Version) without letting go of the GPU.
	bool stuck = false;
	auto ended = [&](std::atomic<bool> &d, const char *what) {
		for (int i = 0; i < 400 && !d; i++) SDL_Delay(10);
		if (!d) { fprintf(stderr, "quitting: %s didn't stop\n", what); stuck = true; }
		return d.load();
	};
	if (ended(core_done, "the game's thread")) core.join(); else core.detach();
#if defined(__APPLE__) && defined(__aarch64__)
	sampling = false;
	if (sampler.joinable()) sampler.join();
#endif
	fprintf(stderr, "quitting: the game's thread done\n");
#ifdef _WIN32
	ended(drawer_done, "the drawing thread");
	drawer.detach();   // (left standing on Windows: never ends, the drawing thread's quit)
#else
	if (ended(drawer_done, "the drawing thread")) drawer.join(); else drawer.detach();
#endif
	fprintf(stderr, "quitting: the drawing thread done\n");
	if (!stuck)
	{
		std::atomic<bool> gpu_done{false};
		std::thread let_go([&] { renderer.release_gpu(); gpu_done = true; });   // (its GPU device is SDL's: let go before SDL_Quit)
		if (ended(gpu_done, "letting go of the 3D's GPU work")) let_go.join(); else let_go.detach();
	}
	fprintf(stderr, stuck ? "quitting: saving anyway\n" : "quitting: the game's threads stopped\n");
	if (nvram_away)   // (quit in a match: this player's own saved, not the host's)
	{
		memcpy(board->maple.eeprom, own_eeprom, sizeof own_eeprom);
		memcpy(board->sram, own_sram, sizeof own_sram);
	}
	if (arcade_changed && vf4_settings_write(*board, arcade_set))
		fprintf(stderr, "Arcade: the game's settings changed, saved for its next start\n");
	if (nv_saver.joinable()) nv_saver.join();   // (the minute's save under way: done first, the same files)
	if (written_elsewhere(game_dir + "/eeprom.bin") || written_elsewhere(game_dir + "/sram.bin"))
		fprintf(stderr, "quitting: the game's battery RAM was saved by another copy since: left as it is\n");
	else
	{
		save_file(game_dir + "/eeprom.bin", board->maple.eeprom, sizeof board->maple.eeprom);
		save_file(game_dir + "/sram.bin", board->sram, sizeof board->sram);
	}
	if (saver.joinable()) saver.join();   // (a save under way: done before the last one, the same files)
	if (const int again = save_again.exchange(0)) looks_dirty = looks_dirty || (again & 1), unl_dirty = unl_dirty || (again & 2);
	if (looks_dirty) book.save(looks_path);
	if (unl_dirty) unl.save(unlocks_path);
	remember_window();
	marker_done(true);
	if (cfg_dirty || !written_elsewhere(settings_path)) cfg.save(settings_path);   // (nothing changed here, and another copy's written them since: theirs)
	fprintf(stderr, "quitting: saved\n");
	// (one start again only, whoever gets there: the watchdog below or the end)
	// (copies only: the watchdog may still be running as main's ending)
	static std::atomic<bool> relaunched{false};
	auto start_again = [again = restart && !getenv("VF4PLAY_NO_RELAUNCH"), game = cfg.game, argc, argv] {
		if (!again || relaunched.exchange(true)) return;
		fprintf(stderr, "starting again (%s)\n", game.c_str());
		fflush(stderr);
		if (!relaunch(argc, argv)) fprintf(stderr, "couldn't start the game again: start it yourself\n");
	};
	// Everything's saved: what's left only lets go of the menus, the sound, the pads and the GPU, which the system does
	// anyway. Testers' Windows games still hung at Quit after the waits above (30 Nov), so a watchdog ends the program
	// if that takes more than 3 s
	std::thread([start_again] {
		SDL_Delay(3000);
		fprintf(stderr, "quitting: letting go took over 3 s, ending here\n");
		start_again();
		keep_log_by_game();   // (this run's log under its game's name here too: the ends a hung quit takes went without)
		log_drain(), std::_Exit(0);
	}).detach();
	if (stuck)   // (SDL's GPU let go of would wait on what's stuck: the program ends here)
	{
		start_again();
		keep_log_by_game();
		log_drain(), std::_Exit(0);
	}
	menu_owner.reset();
	for (auto &p : pads)
		if (p) SDL_CloseGamepad(p);
	g_presses.end();
	if (test_js) SDL_CloseJoystick(test_js);
	if (audio) SDL_DestroyAudioStream(audio);
	if (tex) SDL_DestroyTexture(tex);
	// (the pictures on the shared device let go before the renderer and the device; Customize's board, which draws on it, ended)
	drop_preview_tex();
	preview.reset();
	preview_reaper.finish();
	img = Img{};
	images.clear();
	spare_images.clear();
	drawing.clear();
	free_surfs();
	if (glass) SDL_DestroyTexture(glass);
	if (crt_tex) SDL_DestroyTexture(crt_tex);
	crt_paint.release();
	upscaler.release();
	SDL_DestroyRenderer(ren);
	if (shared_gpu) SDL_DestroyGPUDevice(shared_gpu);
	SDL_DestroyWindow(win);
	SDL_Quit();
	start_again();
	fprintf(stderr, "quitting: done\n");
	crash_log_quit_done();
	// (and ended here, not by returning: main's locals let go of on the way out wait for their threads, Customize's swatch
	// maker the whole fighter it's making (20 s and more on testers' Windows PCs: the game hung at Quit after Customize)
	// and its preview's board. All's saved; the system takes back the rest)
	keep_log_by_game();
#ifdef VF4_PROFILE_DUMP   // (a profiling build's counts written: _Exit runs no exit handlers, tools/win/build.sh's profile)
	__gcov_dump();
#endif
	log_drain(), std::_Exit(0);
}
