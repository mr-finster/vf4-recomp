// Game > Customise's screen (customise.h)
#include "customise.h"
#include "item_names.h"
#include "online.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <random>
#include <string>

namespace customise {

using naomi2::Vf4Look;
using naomi2::VF4_FIGHTERS;

namespace {

// The select's order (Dural not chosen there), and each fighter's name as the game's own screens print it
const int ORDER[] = {0, 5, 2, 9, 4, 7, 12, 14, 1, 6, 3, 8, 10, 11, 15};
const char *const NAMES[VF4_FIGHTERS] = {"Akira Yuki", "Sarah Bryant", "Lau Chan", "Shun Di", "Jeffry McWild", "Pai Chan",
                                         "Jacky Bryant", "Kage-Maru", "Lion Rafale", "Wolf Hawkfield", "Aoi Umenokoji",
                                         "Lei-Fei", "Vanessa Lewis", "Dural", "Goh Hinogami", "Brad Burns"};

// The items: the costume's two tabs, the six categories, the fighter's arrows, the profile, the fighter's saved looks
// and their options, then the grid's tiles (as many as the most a panel has: the colours' four rows, ROW apart, of 16
// values, or Final Tuned's 20, then Custom, a colour of the player's own; a panel shows only its own, the rest have no
// element)
constexpr int ROW = 21;
enum : int { TYPE_A = 0, TYPE_B = 1, CAT = 2, CATS = 7, PREV = CAT + CATS, NEXT, PROFILE, SLOT, OPTIONS = SLOT + looks::SLOTS, TILE,
             TILES = 4 * ROW, VF1 = TILE + TILES, STAGE, COUNT };
enum : int { C_HEAD, C_FACE, C_UPPER, C_LOWER, C_COLOURS, C_HAIR, C_MOVES };   // (C_MOVES: Final Tuned's only)
const tr::text CAT_NAME[CATS] = {tr::CU_HEAD, tr::CU_FACE, tr::CU_UPPER, tr::CU_LOWER, tr::CU_COLOURS, tr::CU_HAIR_EYES, tr::CU_MOVES};
// (the Moves' tiles: move A's option 1 and 2, then B's)

int at = 0, costume = 0, cat = 0;   // (the fighter, an index into ORDER; the costume shown; the category shown)
// The clipboard (a hidden test run keeps its own: the user's is left alone)
std::string test_clip;
void clip_set(const std::string &t) { if (getenv("VF4PLAY_HIDDEN")) test_clip = t; else SDL_SetClipboardText(t.c_str()); }
std::string clip_get()
{
	if (getenv("VF4PLAY_HIDDEN")) return test_clip;
	char *c = SDL_GetClipboardText();
	std::string t = c ? c : "";
	SDL_free(c);
	return t;
}
int prof = 0;                       // (the profile whose looks are changed: player 1's as the screen opens)
// (the shop's first press: the item it's for and when; a second on it buys. Forgotten as the screen opens and when the
// profile, fighter or costume changes)
int armed_prof = -1, armed_fighter = -1, armed_costume = -1, armed_cat = -1, armed_t = -1;
uint64_t armed_at = 0;

int wrap(int i, int n) { return ((i % n) + n) % n; }

// A stage's name (vf4_stages' numbers; the arcade shows none: named for what they show, after the game's own list's)
tr::text stage_name(int number)
{
	switch (number) {
	case 16: return tr::STAGE_DJO;
	case 5: return tr::STAGE_UMI;
	case 4: return tr::STAGE_YAM;
	case 3: return tr::STAGE_SUI;
	case 2: return tr::STAGE_CAS;
	case 0: return tr::STAGE_ROM;
	case 1: return tr::STAGE_NYC;
	case 17: return tr::STAGE_GDN;
	case 19: return tr::STAGE_HBR;
	case 20: return tr::STAGE_CAV;
	case 21: return tr::STAGE_NOH;
	case 22: return tr::STAGE_ARE;
	case 23: return tr::STAGE_BAN;
	case 18: return tr::STAGE_VIP;
	case 11: return tr::C_DURAL_STAGE;
	default: return tr::CU_STAGE;
	}
}
int fighter() { return ORDER[at]; }
std::string E(const std::string &s) { return menu_escape(s); }
std::string two(int n) { return (n < 10 ? "0" : "") + std::to_string(n); }
std::string hex6(uint32_t c) { char b[8]; snprintf(b, sizeof b, "%06X", unsigned(c) & 0xFFFFFF); return b; }

// The hints at the bottom: a pad's button or a keyboard's key, then what it does
std::string hint(const char *key, tr::text what)
{
	return "<div class=\"hint\"><div class=\"key\">" + E(key) + "</div><div>" + E(what) + "</div></div>";
}

bool is_place(int c) { return c <= C_LOWER; }
// the categories a version shows, in order: Moves (Final Tuned's) last, then Hair and Eyes (none on the first VF4)
int cats_shown(const Host &h) { return h.moves ? CATS : h.hair_eyes ? CATS - 1 : CATS - 2; }
// the item list's columns: two, or three for more than 28 (Final Tuned's longest lists, up to 45)
int list_cols(int n) { return n > 28 ? 3 : 2; }

// An item's name fitted to its place in the list, never cut off (a tester's "Silver Frame Sungla", 17 Dec): as big as the
// list has it, smaller if it's long, or on two lines where that keeps it bigger. The letters' widths are the menu's font's
// (Barlow Condensed SemiBold's, thousandths of its size, from the space on)
double name_width(const std::string &s)
{
	static const short W[95] = {200, 269, 306, 606, 434, 772, 581, 152, 279, 279, 361, 439, 199, 325, 211, 386, 450, 274, 425, 426, 459, 428, 429, 392, 434, 423, 252, 218, 439,
		439, 439, 413, 759, 456, 462, 457, 472, 435, 415, 462, 477, 224, 443, 477, 415, 538, 507, 467, 457, 455, 461, 434, 452, 478, 471, 665, 460, 456, 406, 330, 386, 330, 413,
		405, 206, 434, 437, 422, 437, 426, 291, 431, 439, 215, 211, 433, 199, 665, 439, 432, 441, 441, 313, 398, 282, 438, 415, 592, 417, 403, 368, 319, 171, 319, 480};
	int w = 0;
	for (const unsigned char c : s) w += c >= 32 && c < 127 ? W[c - 32] : c >= 0xC0 ? 500 : 0;   // (another letter: one a character, by its first byte)
	return w / 1000.0;
}
struct NameFit { double size = 0; size_t cut = 0; };   // (cut: where the second line starts, 0 none)
NameFit name_fit(const std::string &s, double base, double room, double high)
{
	NameFit f{std::min(base, room / std::max(name_width(s), 0.01)), 0};
	if (f.size >= std::min(base, 12.5)) return f;
	for (size_t i = s.find(' '); i != std::string::npos; i = s.find(' ', i + 1))
	{
		const double z = std::min({base, high / 2, room / std::max(name_width(s.substr(0, i)), name_width(s.substr(i + 1)))});
		if (z > f.size + 0.5) f = {z, i + 1};
	}
	return f;
}

// The picture's camera round the fighter (vf4_preview.h's camera()): turned with the right stick, A and D (or J and L) or
// the mouse dragged over the picture, nearer and further with the triggers, W and S (or I and K) or the wheel (W and S,
// A and D as the free camera has them, asked for by a tester, 8 Dec; the arrows stay the menu's) (nearer than PICTURE_AT, enlarged:
// the face, the hands), that close view moved up and down with the stick, U and M or a drag, back with R3 or Home.
struct Cam
{
	float yaw = 135, dist = 2.8f, height = 0.5f;   // (dist below PICTURE_AT: a closer look by enlarging; height: the point of
	                                               // the picture at the box's middle, 0 its top, 1 its foot)
	void clamp()
	{
		yaw = std::fmod(std::fmod(yaw, 360.0f) + 360.0f, 360.0f);   // (all the way round: the opponent's left out)
		dist = std::clamp(dist, 0.6f, 4.2f);
		height = std::clamp(height, 0.0f, 1.0f);
	}
	bool operator!=(const Cam &o) const { return yaw != o.yaw || dist != o.dist || height != o.height; }
};
Cam cam, cam_sent{-1, -1, -1};
// Where each fighter's eyes are in the picture from 2.8 away (from the top, a fraction of its height; Final Tuned's, in
// the Ready stance: glasses tried on, the rows they changed, build/gfx/eyes; Dural, with none, the middle of the rest).
// From 2.8 the 45° view spans 2.32 units, its top 1.92 over the floor: so the eyes' height over the floor, 1.92 - 2.32 v,
// from Jacky's 1.60 to Lion's 1.30.
constexpr float EYES_AT_2_8[VF4_FIGHTERS] = {0.174f, 0.181f, 0.200f, 0.226f, 0.160f, 0.222f, 0.138f, 0.193f,
                                             0.266f, 0.176f, 0.228f, 0.200f, 0.150f, 0.190f, 0.169f, 0.204f};
float eyes_over_floor(int f) { return 1.92f - 2.32f * EYES_AT_2_8[f >= 0 && f < VF4_FIGHTERS ? f : 0]; }
float shown = 1;   // (the part of the picture's height the box shows unenlarged: Host::shown)
// A view of fighter f: enlarged z times what's seen from 2.8 (z28; dist 2.8 / z28), the point `over` the floor at
// `down` of the way down the box. The picture's made from PICTURE_AT, where that point's at v = 0.5 - (0.5 - v28) k
// (k = 2.8 / PICTURE_AT) and the picture's enlarged z28 / k; the point at the box's middle (the camera's height) is
// v less the way from the middle to `down`, in the picture shown.
Cam view(float yaw, float z28, float over, float down)
{
	Cam c;
	c.yaw = yaw;
	c.dist = 2.8f / z28;
	const float k = 2.8f / PICTURE_AT, z = std::max(1.0f, z28 / k);
	const float v = 0.5f - (0.5f - (1.92f - over) / 2.32f) * k;
	c.height = std::clamp(v - (down - 0.5f) * shown / z, 0.0f, 1.0f);
	return c;
}
// Each category's own view, the camera moved there quickly (eased, a quarter of a second) when the category or the
// fighter changes: the head and hair close on the face, the eyes at the same place for every fighter; the upper body
// from the head; the lower body the legs and shoes, the floor at the same place; colors and moves the whole fighter.
// Each fighter fills the views alike: enlarged by 1.5 over their eyes' height (Akira's about), the head views by its
// square root (heads differ less than heights). The player's own turning or zoom takes over till the next change;
// Home and R3 go back to the category's view.
Cam framing(int c, int f, bool eye_row = false)
{
	const float eyes = eyes_over_floor(f), g = 1.5f / eyes, gh = std::sqrt(g);
	if (c == C_HAIR && eye_row) return view(160, 5.0f * gh, eyes, 0.45f);   // (the eye colors: the eyes close up)
	switch (c) {
	case C_HEAD: return view(135, 1.93f * gh, eyes, 0.40f);   // (room over the eyes for the tallest hats)
	case C_FACE: return view(150, 3.29f * gh, eyes, 0.42f);
	case C_HAIR: return view(155, 3.5f * gh, eyes, 0.42f);   // (hair and eyes)
	case C_UPPER: return view(135, 1.81f * g, eyes, 0.17f);
	case C_LOWER: return view(115, 1.6f * g, 0, 0.90f);
	default: return view(135, 1.0f * g, 0, 0.89f);   // (the whole fighter midway between the top and the hints)
	}
}
Cam cam_goal;
bool easing = false;
int cam_cat = -1, cam_fighter = -1;   // (the category and fighter whose view was last gone to)
bool cam_eyes = false;                // (and whether the eye colors' close-up: the cursor on their row)
float cam_shown = 0;                  // (and Host::shown then: the box's size changed, the view's worked out again)
bool easing_reset = false;   // (the ease is Reset's, asked for: the player's held keys don't cancel it)
void ease_to(const Cam &g, bool reset = false) { cam_goal = g; easing = true; easing_reset = reset; }
void steered() { if (!easing_reset) easing = false; }   // (the player's own move)
SDL_FRect cam_box{};            // (the picture's box, window pixels: where the mouse turns it)
bool dragging = false;
bool held_j = false, held_l = false, held_i = false, held_k = false, held_u = false, held_m = false;   // (from the screen's own key events)
bool held_a = false, held_d = false, held_w = false, held_s = false;   // (the same as J, L, I and K)

int hover = -1;                 // (the tile, in the category shown; -1: none)
Vf4Look sent{};                 // (the look last sent to the picture, for the fighter and costume sent)
uint64_t sent_made = 0;         // (and vf4_custom_made_changes then: own colours shown again as their swatches come)
int sent_fighter = -1, sent_costume = -1;
uint64_t cam_last = 0;          // (SDL_GetTicksNS at the last picture)

// The held keys and sticks, each picture: the camera moved by as long as they've been held
void steer(float dt)
{
	float turn = 0, zoom = 0, rise = 0;
	if (held_j || held_a) turn -= 1;
	if (held_l || held_d) turn += 1;
	if (held_i || held_w) zoom -= 1;
	if (held_k || held_s) zoom += 1;
	if (held_u) rise += 1;
	if (held_m) rise -= 1;
	int n = 0;
	if (SDL_JoystickID *ids = SDL_GetGamepads(&n)) {
		for (int i = 0; i < n; i++)
			if (SDL_Gamepad *g = SDL_GetGamepadFromID(ids[i])) {
				auto axis = [g](SDL_GamepadAxis a) {
					const float v = SDL_GetGamepadAxis(g, a) / 32767.0f;
					return std::fabs(v) < 0.2f ? 0.0f : v;
				};
				turn += axis(SDL_GAMEPAD_AXIS_RIGHTX);
				rise -= axis(SDL_GAMEPAD_AXIS_RIGHTY);
				zoom += axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) - axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
			}
		SDL_free(ids);
	}
	if (turn != 0 || zoom != 0 || rise != 0) steered();
	cam.yaw += turn * 120 * dt;   // (degrees a second)
	cam.dist += zoom * 1.6f * dt;
	cam.height -= rise * 0.45f * dt;
	cam.clamp();
}

// The panel's dark over the fighter's picture: #070b1c at 0.8 to 400dp, then fading out over 700dp on a smoothstep curve,
// the window's whole height. Colours at the corners of one mesh whose strips share them (boxes side by side left a
// faint seam). It was an image, fade.png, till 1.0.1: on a GTX 1060 (Vulkan) its last four texels were another
// memory's after quick fighter switches, a thin blue line down the window at 1100dp (issue 31). No image, nothing to spoil
void draw_shade(SDL_Renderer *r, float dp)
{
	int w = 0, h = 0;
	if (!(dp > 0) || !SDL_GetCurrentRenderOutputSize(r, &w, &h)) return;
	constexpr int N = 56;   // (12.5dp a strip)
	SDL_Vertex v[(N + 2) * 2];
	int idx[(N + 1) * 6];
	for (int i = 0; i < N + 2; i++)
	{
		const float t = i ? float(i - 1) / N : 0, x = i ? (400 + 700 * t) * dp : 0;
		const SDL_FColor c{0x07 / 255.f, 0x0B / 255.f, 0x1C / 255.f, 0.8f * (1 - t * t * (3 - 2 * t))};
		v[i * 2] = {{x, 0}, c, {}};
		v[i * 2 + 1] = {{x, float(h)}, c, {}};
	}
	for (int i = 0; i <= N; i++)
	{
		const int a = i * 2, q[6] = {a, a + 2, a + 1, a + 1, a + 2, a + 3};
		std::copy(q, q + 6, idx + i * 6);
	}
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
	SDL_RenderGeometry(r, nullptr, v, (N + 2) * 2, idx, (N + 1) * 6);
}

} // namespace

menu_page page(Host &h)
{
	prof = std::clamp(h.book.player[0], 0, looks::PROFILES - 1);
	armed_prof = -1;
	if (cat >= cats_shown(h)) cat = 0;   // (Moves shown last on Final Tuned, Hair and Eyes before it: another version has none)
	auto profile = [&h]() -> looks::Profile & { return h.book.profiles[size_t(prof)]; };
	// (the look as the costume shown wears it, and a change put back to that costume only: Type A and Type B each made
	// on their own, 3 Dec (oneframekill); B wears A's till it's changed)
	auto look = [profile]() -> Vf4Look { return profile().worn(fighter()).as_costume(costume); };
	auto set_look = [profile](const Vf4Look &l) { profile().worn(fighter()).set_costume(costume, l); };
	auto slot = [profile]() -> looks::Slot & { looks::Profile &p = profile(); return p.slots[size_t(fighter())][p.active[size_t(fighter())]]; };
	// (a place's items, less those the costume shown has no model for: listed, they said On and nothing was worn)
	auto all = [&h](int place) {
		std::vector<uint8_t> v = h.items_work ? h.items(fighter(), place) : std::vector<uint8_t>{};
		if (h.items_not_on && !v.empty())
		{
			const std::vector<uint8_t> no = h.items_not_on(fighter(), costume);
			std::erase_if(v, [&no](uint8_t i) { return std::find(no.begin(), no.end(), i) != no.end(); });
		}
		return v;
	};
	// The fighter's progress in the profile shown (rank, record, items earned: always kept), and what's still locked
	// unless Cheats > All items open is on: an item not earned, the VF1 model below 1st dan, a change move's option 2
	// below 1st kyu (earned() null: nothing locked)
	auto progress = [&h]() -> const unlocks::Fighter * { return h.earned ? h.earned(prof, fighter()) : nullptr; };
	auto earned = [&h, progress]() -> const unlocks::Fighter * { return h.all_open && h.all_open() ? nullptr : progress(); };
	auto rank = [progress] { return progress() ? unlocks::rank_of(progress()->points) : unlocks::RANKS - 1; };
	auto locked = [all, earned, rank](int c, int t) {
		const unlocks::Fighter *e = earned();
		if (!e) return false;
		if (is_place(c)) {
			const std::vector<uint8_t> a = all(c);
			return t > 0 && t <= int(a.size()) && !e->owned.test(a[t - 1]);
		}
		return c == C_MOVES && t % 2 == 1 && rank() < unlocks::MOVES_RANK;
	};
	auto vf1_locked = [earned, rank] { return earned() && rank() < unlocks::VF1_RANK; };
	// (a locked item's price, the shop's: 0 not for sale, or not locked)
	auto price_of = [&h, all, locked](int c, int t) {
		if (!h.price || !h.money || !h.buy || !is_place(c) || !locked(c, t)) return 0;
		const std::vector<uint8_t> a = all(c);
		return t > 0 && t <= int(a.size()) ? h.price(fighter(), a[t - 1]) : 0;
	};
	auto gold = [&h] { return h.money ? h.money(prof) : 0LL; };
	auto game_item = [&h, all](int c, int t) {
		if (!is_place(c) || !h.game_gives) return false;
		const std::vector<uint8_t> a = all(c);
		return t > 0 && t <= int(a.size()) && h.game_gives(prof, fighter(), a[t - 1]);
	};
	// the categories shown: the version's, and with the VF1 model on only Moves (it has no items, colors, hair or eyes)
	auto vf1_model = [&h, look, vf1_locked] { return h.vf1 && look().vf1 && !vf1_locked(); };
	auto cat_shown = [&h, vf1_model](int c) { return c >= 0 && c < cats_shown(h) && (c == C_MOVES || !vf1_model()); };
	auto fix_cat = [cat_shown] { if (!cat_shown(cat)) cat = cat_shown(C_MOVES) ? C_MOVES : 0; };
	// (a place's items earned)
	auto owned_in = [all, earned](int c) {
		int n = 0;
		for (uint8_t i : all(c)) n += earned() && earned()->owned.test(i);
		return n;
	};
	// a tile's value in the category shown, and whether it's the one on now
	auto tiles = [all](int c) -> int {
		if (is_place(c)) return int(all(c).size()) + 1;
		return c == C_COLOURS ? 4 * ROW : 21;   // (Hair & eyes: hair 0-2 and 3 its own colour, eyes 16-19 and 20)
	};
	auto exists = [&h, tiles](int c, int t) {
		if (c == C_HAIR) return t < 3 || (t >= 16 && t < 20) || ((t == 3 || t == 20) && h.own_hair_eyes);
		if (c == C_MOVES) return h.moves && t >= 0 && t < 4;
		if (c == C_COLOURS) return t >= 0 && t < 4 * ROW && (t % ROW < h.colours || (t % ROW == h.colours && h.own_colours));   // (h.colours: Custom)
		return t < tiles(c);
	};
	auto is_on = [&h, look, all](int c, int t) {
		const Vf4Look &l = look();
		if (is_place(c)) return t == 0 ? l.item[c] == 0 : int(all(c).size()) >= t && l.item[c] == all(c)[t - 1];
		if (c == C_COLOURS) return t % ROW == h.colours ? l.rgb[t / ROW] != 0 : l.rgb[t / ROW] == 0 && l.colour[t / ROW] == t % ROW;
		if (c == C_MOVES) return (l.moves >> (t / 2) & 1) == t % 2;
		if (t == 3) return l.hair_rgb != 0;
		if (t == 20) return l.eye_rgb != 0;
		return t < 16 ? l.hair_rgb == 0 && l.hair == t : l.eye_rgb == 0 && l.eye == t - 16;
	};
	// a look with one tile of a category on
	auto with = [&h, all](Vf4Look l, int c, int t) {
		if (is_place(c)) {
			const std::vector<uint8_t> a = all(c);
			l.item[c] = t == 0 || t > int(a.size()) ? 0 : a[t - 1];
		}
		else if (c == C_COLOURS) {   // (Custom: typed, not tried on)
			if (t % ROW != h.colours) l.colour[t / ROW] = uint8_t(t % ROW), l.rgb[t / ROW] = 0;
		}
		else if (c == C_MOVES) l.moves = uint8_t((l.moves & ~(1 << (t / 2))) | (t % 2) << (t / 2));
		else if (t < 3) l.hair = uint8_t(t), l.hair_rgb = 0;   // (3 and 20, Custom: typed, not tried on)
		else if (t >= 16 && t < 20) l.eye = uint8_t(t - 16), l.eye_rgb = 0;
		return l;
	};
	auto send = [&h, earned](const Vf4Look &l0) {
		const Vf4Look l = earned() ? unlocks::allowed(*earned(), l0) : l0;
		const bool own = l.rgb[0] || l.rgb[1] || l.rgb[2] || l.rgb[3] || l.hair_rgb || l.eye_rgb;
		if (sent_fighter == fighter() && sent_costume == costume && sent == l && (!own || sent_made == naomi2::vf4_custom_made_changes())) return;
		sent = l, sent_fighter = fighter(), sent_costume = costume, sent_made = naomi2::vf4_custom_made_changes();
		h.show(fighter(), costume, l);
	};
	// the kept look, at once (a fighter, costume or look chosen): what's tried on goes with it
	auto show = [look, send] { hover = -1; send(look()); };
	auto put_on = [&h, look, set_look, with, send](int c, int t) {
		set_look(with(look(), c, t));
		h.changed();
		send(look());
	};
	auto random = [&h, look, set_look, all, show, earned, rank] {
		static std::mt19937 rng{std::random_device{}()};
		Vf4Look l = look();
		for (int k = 0; k < 4; k++) {   // (a place left bare a third of the time; earned items only, in the mode)
			std::vector<uint8_t> a = all(k);
			if (earned()) a.erase(std::remove_if(a.begin(), a.end(), [&](uint8_t i) { return !earned()->owned.test(i); }), a.end());
			l.item[k] = a.empty() || rng() % 3 == 0 ? 0 : a[rng() % a.size()];
		}
		for (uint8_t &c : l.colour) c = uint8_t(rng() % unsigned(h.colours));
		for (uint32_t &c : l.rgb) c = 0;
		l.hair = h.hair_eyes ? uint8_t(rng() % 3) : 0;
		l.eye = h.hair_eyes ? uint8_t(rng() % 4) : 0;
		l.hair_rgb = l.eye_rgb = 0;
		if (h.moves) l.moves = earned() && rank() < unlocks::MOVES_RANK ? 0 : uint8_t(rng() % 4);
		set_look(l);
		h.changed();
		show();
	};
	// a look's name as shown: its own, or its number
	auto slot_name = [profile](int i) {
		const std::string &n = profile().slots[size_t(fighter())][size_t(i)].name;
		return n.empty() ? tr::fill(tr::CU_LOOK_N, {{"n", std::to_string(i + 1)}}) : n;
	};
	// the look options: renamed (typed), copied into the next empty look, cleared, its share code copied, one pasted
	auto rename_look = [&h, slot] {
		h.menu.push(online_menu::text_page(h.menu, tr::CU_NAME_LOOK, tr::CU_NAME_SUB, slot().name, looks::MAX_NAME,
		                                   [&h, slot](const std::string &t, std::string &) { slot().name = t; h.changed(); return true; }));
	};
	auto rename_profile = [&h, profile] {
		h.menu.push(online_menu::card_name_page(h.menu, tr::CU_NAME_PROFILE, tr::CARD_NAME_SUB, profile().name, naomi2::VF4_CARD_NAME_BYTES, naomi2::vf4_card_name_bytes,   // (the profile's name is its card's)
		                                   [&h, profile](const std::string &t, std::string &problem) {
			                                   if (t.empty()) { problem = tr::NAME_NEEDS; return false; }
			                                   profile().name = t;
			                                   h.changed();
			                                   return true;
		                                   }));
	};
	auto copy_next = [&h, profile, show] {
		looks::Profile &p = profile();
		auto &slots = p.slots[size_t(fighter())];
		const int from = p.active[size_t(fighter())];
		for (int k = 1; k < looks::SLOTS; k++) {
			const int to = (from + k) % looks::SLOTS;
			if (!(slots[size_t(to)] == looks::Slot{})) continue;
			slots[size_t(to)] = slots[size_t(from)];
			p.active[size_t(fighter())] = uint8_t(to);
			h.changed();
			show();
			h.menu.toast(tr::fill(tr::CU_COPIED_TO, {{"n", std::to_string(to + 1)}}), 2);
			return;
		}
		h.menu.toast(tr::CU_LOOKS_FULL, 2);
	};
	auto clear_look = [&h, slot, show] { slot() = looks::Slot{}; h.changed(); show(); };
	auto share = [&h, look] {
		const std::string code = looks::share_code(fighter(), look());
		clip_set(code);
		h.menu.toast(tr::fill(tr::CU_CODE_COPIED, {{"code", code}}), 4);
	};
	auto paste = [&h, profile, show] {
		int f = -1;
		Vf4Look l;
		const bool ok = looks::read_code(clip_get(), f, l);
		const int i = ok ? int(std::find(std::begin(ORDER), std::end(ORDER), f) - std::begin(ORDER)) : -1;
		if (!ok || i >= int(std::size(ORDER)) || (h.in_game && !h.in_game(f))) { h.menu.toast(tr::CU_CODE_BAD, 3); return; }
		at = i;
		profile().worn(f).set_costume(costume, l);   // (into the costume shown)
		h.changed();
		show();
		h.menu.toast(tr::fill(tr::CU_CODE_PASTED, {{"fighter", NAMES[f]}}), 3);
	};
	auto options = [&h, rename_look, copy_next, clear_look, share, paste] {
		menu_page o{tr::CU_OPTIONS, "", {}};
		auto then = [&h](std::function<void()> f) { return [&h, f] { h.menu.pop(); f(); }; };
		o.items.push_back({tr::CU_RENAME, tr::CU_RENAME_HELP, {}, {}, then(rename_look)});
		o.items.push_back({tr::CU_COPY_NEXT, tr::CU_COPY_HELP, {}, {}, then(copy_next)});
		o.items.push_back({tr::CU_SHARE, tr::CU_SHARE_HELP, {}, {}, then(share)});
		o.items.push_back({tr::CU_PASTE, tr::CU_PASTE_HELP, {}, {}, then(paste)});
		o.items.push_back({tr::CU_CLEAR, tr::CU_CLEAR_HELP, {}, {}, then(clear_look)});
		o.items.push_back({tr::BACK, tr::BACK_HELP, {}, {}, [&h] { h.menu.pop(); }});
		h.menu.push(o);
	};
	// Custom on a colour's row: a colour of the player's own, typed as hex (begun from the one set, or the value worn's
	// swatch); it takes value 1's place (vf4_patch.h's Vf4Look::rgb). k 4: the eyes' (Vf4Look::eye_rgb), 5 the hair's
	auto custom = [&h, look, set_look, send](int k) {
		std::string from;
		const uint32_t own = k < 4 ? look().rgb[k] : k == 4 ? look().eye_rgb : look().hair_rgb;
		if (own) from = hex6(own);   // (none of the player's own yet: empty, to be typed, not the swatch's prefilled)
		h.menu.push(online_menu::hex_page(h.menu, tr::CU_CUSTOM_TITLE, tr::CU_CUSTOM_SUB, from,
		                                  [&h, look, set_look, send, k](const std::string &t, std::string &problem) {
			                                  if (t.size() != 6) { problem = tr::CU_HEX_SIX; return false; }
			                                  const uint32_t rgb = 0x01000000u | uint32_t(strtoul(t.c_str(), nullptr, 16) & 0xFFFFFF);
			                                  // (value 1's place: what a share code or another player sees)
			                                  Vf4Look l = look();
			                                  if (k < 4) l.rgb[k] = rgb, l.colour[k] = 1;
			                                  else if (k == 4) l.eye_rgb = rgb, l.eye = 1;
			                                  else l.hair_rgb = rgb, l.hair = 1;
			                                  set_look(l);
			                                  h.changed();
			                                  send(look());
			                                  return true;
		                                  }));
	};
	// the stage behind the fighter: the next or the one before, none (-1) before the first
	auto step_stage = [&h](int d) {
		if (h.stages.empty()) return;
		const auto it = std::find(h.stages.begin(), h.stages.end(), h.stage);
		const int i = wrap((it == h.stages.end() ? 0 : int(it - h.stages.begin()) + 1) + d, int(h.stages.size()) + 1);
		h.stage = i ? h.stages[size_t(i - 1)] : -1;
		if (h.stage_changed) h.stage_changed(h.stage);
		h.menu.refresh();
	};
	auto step_fighter = [&h, show](int d) {
		for (size_t n = 0; n < std::size(ORDER); n++)   // (Goh and Brad passed over in the first VF4: no items, nothing to show)
		{
			at = wrap(at + d, int(std::size(ORDER)));
			if (!h.in_game || h.in_game(fighter())) break;
		}
		show();
		h.menu.refresh();
	};

	// X / Delete. On a tile: its place (or its colour's row, the hair, the eyes) back as made
	auto remove_tile = [put_on](int t) { put_on(cat, is_place(cat) ? 0 : cat == C_COLOURS ? t / ROW * ROW : cat == C_MOVES ? t / 2 * 2 : t < 16 ? 0 : 16); };
	// on a category, all of it back as made; on any other row (the pointer moved off the tile put on, issue 31) the item
	// of the place shown, and nothing where the category shown is more than one thing (its colours aren't lost by chance)
	auto removes = [](int sel) { return (sel >= TILE && sel < TILE + TILES) || (sel >= CAT && sel < CAT + CATS) || is_place(cat); };
	auto remove = [&h, look, set_look, with, send, remove_tile, removes](int sel) {
		if (!removes(sel)) return;
		if (sel >= TILE && sel < TILE + TILES) { remove_tile(sel - TILE); return; }
		const int c = sel >= CAT && sel < CAT + CATS ? sel - CAT : cat;
		Vf4Look l = look();
		if (is_place(c)) l = with(l, c, 0);
		else if (c == C_COLOURS) for (int row = 0; row < 4; row++) l = with(l, c, row * ROW);
		else if (c == C_MOVES) for (int m = 0; m < 2; m++) l = with(l, c, m * 2);
		else l = with(with(l, c, 0), c, 16);
		if (l == look()) return;
		set_look(l);
		h.changed();
		send(look());
	};

	menu_page p{tr::G_CUSTOMISE, "", {}};
	p.items.resize(COUNT);
	p.items[TYPE_A].activate = [&h, show] { costume = 0; show(); h.menu.refresh(); };
	p.items[TYPE_B].activate = [&h, show] { costume = 1; show(); h.menu.refresh(); };
	p.items[VF1].activate = [&h, profile, show, vf1_locked, fix_cat] {
		if (!h.vf1) return;
		if (vf1_locked()) { h.menu.toast(tr::fill(tr::CU_FROM_RANK, {{"rank", unlocks::rank_name(unlocks::VF1_RANK)}}), 2); return; }
		Vf4Look &w = profile().worn(fighter());   // (the fighter's, both costumes)
		w.vf1 = !w.vf1;
		fix_cat();
		h.changed();
		show();
		h.menu.refresh();
	};
	for (int c = 0; c < CATS; c++) p.items[CAT + c].activate = [&h, c] { cat = c; h.menu.refresh(); };
	p.items[PREV].activate = [step_fighter] { step_fighter(-1); };
	p.items[PROFILE].change = [&h, show](int d) { prof = wrap(prof + d, looks::PROFILES); show(); h.menu.refresh(); };
	p.items[PROFILE].activate = [&h, rename_profile] { if (h.open_card) h.open_card(prof); else rename_profile(); };   // (its card: the name with the rest)
	for (int k = 0; k < looks::SLOTS; k++)
		p.items[SLOT + k].activate = [&h, profile, show, k] {
			profile().active[size_t(fighter())] = uint8_t(k);
			h.changed();
			show();
			h.menu.refresh();
		};
	p.items[OPTIONS].activate = options;
	p.items[STAGE].change = [step_stage](int d) { step_stage(d); };
	p.items[STAGE].activate = [step_stage] { step_stage(+1); };
	p.items[NEXT].activate = [step_fighter] { step_fighter(+1); };
	for (int t = 0; t < TILES; t++) {
		p.items[TILE + t].activate = [&h, put_on, custom, locked, price_of, gold, all, t] {
			if (cat == C_COLOURS && t % ROW == h.colours) { custom(t / ROW); return; }
			if (cat == C_HAIR && (t == 3 || t == 20)) { custom(t == 3 ? 5 : 4); return; }
			// (for sale: the first press says the price, a second on the same item buys it and puts it on)
			if (const int g = price_of(cat, t); g > 0) {
				// (again: the same item, the same profile, fighter and costume, a third of a second to 8 s after: never a
				// double click, nor one press after the screen was left)
				const uint64_t since = SDL_GetTicks() - armed_at;
				const bool again = armed_prof == prof && armed_fighter == fighter() && armed_costume == costume && armed_cat == cat && armed_t == t &&
				                   since >= 300 && since < 8000;
				const std::string price = std::to_string(g) + " G", have = std::to_string(gold()) + " G";
				if (gold() < g) { h.menu.toast(tr::fill(tr::CU_BUY_SHORT, {{"price", price}, {"have", have}}), 3); armed_prof = -1; return; }
				if (!again) {
					armed_prof = prof, armed_fighter = fighter(), armed_costume = costume, armed_cat = cat, armed_t = t, armed_at = SDL_GetTicks();
					h.menu.toast(tr::fill(tr::CU_BUY_CONFIRM, {{"price", price}, {"have", have}}), 4);
					return;
				}
				armed_prof = -1;
				const std::vector<uint8_t> a = all(cat);
				if (!h.buy(prof, fighter(), a[t - 1])) return;
				h.menu.toast(tr::fill(tr::CU_BOUGHT, {{"price", price}, {"have", std::to_string(gold()) + " G"}}), 3);
				put_on(cat, t);
				h.menu.refresh();
				return;
			}
			if (locked(cat, t)) {
				h.menu.toast(cat == C_MOVES ? tr::fill(tr::CU_FROM_RANK, {{"rank", unlocks::rank_name(unlocks::MOVES_RANK)}}) : std::string(tr::CU_LOCKED), 2);
				return;
			}
			put_on(cat, t);
			h.menu.refresh();
		};
	}
	for (int i = 0; i < COUNT; i++) p.items[i].clear = [&h, remove, i] { remove(i); h.menu.refresh(); };
	p.start = CAT + cat;
	// a category's opened by a click, Enter or A (or Right, into its grid), as an item's put on: the pointer passing over
	// one, on its way to the items, changes nothing (a tester's, 17 Dec); from the grid, Left comes back to the category shown
	p.on_select = [&h](int i) {
		hover = i >= TILE ? i - TILE : -1;
		h.menu.refresh();
	};
	p.on_event = [&h, random, step_fighter, step_stage, remove, exists, share, paste, profile, tiles, cat_shown](const SDL_Event &e) {
		// from a category, Right goes into its grid (the tabs above are nearer by the menu's measure) and Left stays
		{
			const int sel = h.menu.selected();
			const bool on_cat = sel >= CAT && sel < CAT + CATS;
			int across = 0;
			if (e.type == SDL_EVENT_KEY_DOWN && (e.key.key == SDLK_LEFT || e.key.key == SDLK_RIGHT)) across = e.key.key == SDLK_LEFT ? -1 : 1;
			if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT || e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT))
				across = e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? -1 : 1;
			if (on_cat && across) {
				if (across > 0) cat = sel - CAT;
				if (across > 0 && exists(cat, 0) && (!is_place(cat) || h.items_work)) h.menu.select_row(TILE);
				return true;
			}
			// and Up / Down go along the categories (the grid's first row was nearer than the next one down)
			int along = 0;
			if (e.type == SDL_EVENT_KEY_DOWN && (e.key.key == SDLK_UP || e.key.key == SDLK_DOWN)) along = e.key.key == SDLK_UP ? -1 : 1;
			if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP || e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN))
				along = e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : 1;
			// (Left from the panel's first column: back to the category shown, not the nearest thing that way)
			if (across < 0 && sel >= TILE && !on_cat) {
				const int t = sel - TILE;
				const int n = std::min(tiles(cat), int(TILES)), rows = (n + list_cols(n) - 1) / list_cols(n);
				const bool first = is_place(cat) ? t < rows : cat == C_COLOURS ? t % ROW == 0 : cat == C_MOVES ? true : (t == 0 || t == 16);
				if (first) { h.menu.select_row(CAT + cat); return true; }
			}
			// (the looks' row: Up to the profile above it, and Down from the profile or costume back to the look worn)
			if (along < 0 && sel >= SLOT && sel <= OPTIONS) { h.menu.select_row(PROFILE); return true; }
			if (along > 0 && (sel == PROFILE || sel == TYPE_A || sel == TYPE_B)) { h.menu.select_row(SLOT + profile().active[size_t(fighter())]); return true; }
			if (on_cat && along) {
				int next = sel - CAT + along;
				while (next >= 0 && next < cats_shown(h) && !cat_shown(next)) next += along;   // (the VF1 model's: Moves alone)
				if (next >= 0 && next < cats_shown(h)) h.menu.select_row(CAT + next);
				else if (next < 0) h.menu.select_row(SLOT + profile().active[size_t(fighter())]);   // (up to the look worn)
				return true;
			}
		}
		// the mouse over the picture: dragged, it turns the camera; the wheel takes it nearer or further
		auto in_box = [&h](float x, float y) {
			SDL_Window *w = h.menu.window();
			int ww = 0, wh = 0, pw = 0, ph = 0;
			if (!w || !SDL_GetWindowSize(w, &ww, &wh) || !SDL_GetWindowSizeInPixels(w, &pw, &ph) || ww <= 0) return false;
			const float sx = x * pw / ww, sy = y * ph / wh;
			return sx >= cam_box.x && sx < cam_box.x + cam_box.w && sy >= cam_box.y && sy < cam_box.y + cam_box.h;
		};
		switch (e.type) {
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			// (not on a row over the picture, the stage's: a click there is the row's)
			if (e.button.button == SDL_BUTTON_LEFT && in_box(e.button.x, e.button.y) && !h.menu.over_row()) { dragging = true; return true; }
			break;
		case SDL_EVENT_MOUSE_BUTTON_UP:
			if (dragging) { dragging = false; return true; }
			break;
		case SDL_EVENT_MOUSE_MOTION:
			if (dragging) {
				steered();
				cam.yaw += e.motion.xrel * 0.4f;
				cam.height -= e.motion.yrel * 0.003f;   // (dragged up: the picture goes up with the hand)
				cam.clamp();
				return true;
			}
			break;
		case SDL_EVENT_MOUSE_WHEEL: {
			float mx = 0, my = 0;
			SDL_GetMouseState(&mx, &my);
			if (in_box(mx, my)) { steered(); cam.dist -= e.wheel.y * 0.25f; cam.clamp(); return true; }
			break;
		}
		case SDL_EVENT_WINDOW_FOCUS_LOST:   // (a key let go in another window never comes here: none held now)
			held_j = held_l = held_i = held_k = held_u = held_m = false;
			held_a = held_d = held_w = held_s = false;
			dragging = false;
			return false;
		case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {   // (J, L, I and K held: the camera, each picture)
			bool *k = e.key.scancode == SDL_SCANCODE_J ? &held_j : e.key.scancode == SDL_SCANCODE_L ? &held_l
			        : e.key.scancode == SDL_SCANCODE_I ? &held_i : e.key.scancode == SDL_SCANCODE_K ? &held_k
			        : e.key.scancode == SDL_SCANCODE_U ? &held_u : e.key.scancode == SDL_SCANCODE_M ? &held_m
			        : e.key.scancode == SDL_SCANCODE_A ? &held_a : e.key.scancode == SDL_SCANCODE_D ? &held_d
			        : e.key.scancode == SDL_SCANCODE_W ? &held_w : e.key.scancode == SDL_SCANCODE_S ? &held_s : nullptr;
			if (k) { *k = e.type == SDL_EVENT_KEY_DOWN; return true; }
			break;
		}
		default: break;
		}
		if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
			switch (e.gbutton.button) {
			case SDL_GAMEPAD_BUTTON_RIGHT_STICK: ease_to(framing(cat, fighter(), cam_eyes), true); return true;
			case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: step_fighter(-1); return true;
			case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: step_fighter(+1); return true;
			case SDL_GAMEPAD_BUTTON_BACK: step_stage(+1); return true;   // (View: the stage, from anywhere)
			case SDL_GAMEPAD_BUTTON_NORTH: random(); h.menu.refresh(); return true;   // (Y: random; X, the west, removes)
			case SDL_GAMEPAD_BUTTON_WEST:
				remove(h.menu.selected());
				h.menu.refresh();
				return true;
			default: return false;
			}
		}
		if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
			switch (e.key.key) {
			case SDLK_Q: case SDLK_PAGEUP: step_fighter(-1); return true;
			case SDLK_E: case SDLK_PAGEDOWN: step_fighter(+1); return true;
			case SDLK_R: random(); h.menu.refresh(); return true;
			case SDLK_C: if (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) { share(); return true; } return false;
			case SDLK_V: if (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) { paste(); h.menu.refresh(); return true; } return false;
			case SDLK_HOME: ease_to(framing(cat, fighter(), cam_eyes), true); return true;
			case SDLK_TAB: step_stage(e.key.mod & SDL_KMOD_SHIFT ? -1 : +1); return true;   // (the stage, from anywhere)
			default: return false;
			}
		}
		return false;
	};
	p.picture = [&h, look, send](SDL_Renderer *r, const SDL_FRect &box) {
		const uint64_t now = SDL_GetTicksNS();
		send(look());   // (the kept look: nothing tried on as the cursor moves, only put on with A, since rc7)
		if (h.shown) shown = h.shown();
		const float dt = cam_last && now > cam_last ? std::min(0.1f, float(now - cam_last) / 1e9f) : 0;
		const bool eye_row = cat == C_HAIR && hover >= 16;   // (Hair & eyes' tiles: hair 0-2, eyes 16-19)
		if (cat != cam_cat || fighter() != cam_fighter || eye_row != cam_eyes || (std::fabs(shown - cam_shown) > 0.005f && (easing || !(cam != cam_goal)))) {
			cam_cat = cat, cam_fighter = fighter(), cam_shown = shown, cam_eyes = eye_row;
			ease_to(framing(cat, cam_fighter, eye_row));
		}
		if (dt > 0) steer(dt);
		if (easing && dt > 0) {   // (most of the way in 0.25 s: 1 - e^-12t; the yaw the short way round)
			const float k = 1 - std::exp(-12 * dt);
			const float turn = std::fmod(std::fmod(cam_goal.yaw - cam.yaw, 360.0f) + 540.0f, 360.0f) - 180;
			cam.yaw += turn * k;
			cam.dist += (cam_goal.dist - cam.dist) * k;
			cam.height += (cam_goal.height - cam.height) * k;
			if (std::fabs(turn) < 0.2f && std::fabs(cam_goal.dist - cam.dist) < 0.002f && std::fabs(cam_goal.height - cam.height) < 0.002f)
				cam = cam_goal, easing = easing_reset = false;
			cam.clamp();
		}
		cam_last = now;
		cam_box = box;
		if (cam != cam_sent && h.camera) { h.camera(cam.yaw, cam.dist, cam.height); cam_sent = cam; }
		if (h.picture) h.picture(r, box);
		draw_shade(r, box.x / 640);   // (#picture starts at 640dp: customise.rcss)
	};

	p.screen = [&h, look, removes, all, tiles, exists, is_on, profile, slot_name, earned, progress, rank, locked, game_item, vf1_locked, owned_in, cat_shown, fix_cat, price_of, gold](int sel, bool pad) {
		const int f = fighter();
		fix_cat();   // (a look, fighter or pasted code with the VF1 model on: Moves)
		std::string r = "<div class=\"cu\">";
		// the fighter fills the window (the host draws it first, under this), framed in the box left open for them, the
		// "picture"; the panel over the left of it, dark and partly clear
		// (the words only while there's no picture: the first boot, or none to be had; a change after, the spinner alone)
		const int pic = h.status();
		r += "<div class=\"cu-pic\" id=\"picture\">";
		if (pic == 0 || pic == 3) r += "<div class=\"cu-wait\">" + E(pic == 3 ? std::string(tr::CU_NO_PREVIEW) : std::string(tr::CU_GETTING_READY)) + "</div>";
		r += "</div>";
		r += "<div class=\"cu-strip\"></div>";   // (the dark behind the hints along the bottom, over the fighter's legs)
		// the stage behind them, over the picture's top right: its key, then "Stage  < Dojo >"
		if (!h.stages.empty()) {
			const auto it = std::find(h.stages.begin(), h.stages.end(), h.stage);
			r += "<div class=\"cu-stage\"><div class=\"key\">" + std::string(pad ? "View" : "Tab") + "</div><div class=\"cu-label\">" + E(tr::CU_STAGE) + "</div>";
			r += "<div " + menu_row(STAGE, sel, "cu-tab stage") + "><span class=\"tri back\"></span>" + E(it == h.stages.end() ? tr::OFF : stage_name(h.stage)) + "<span class=\"tri\"></span></div></div>";
		}
		r += "<div class=\"cu-camhints\">" + (pad ? hint("RS", tr::HINT_ROTATE) + hint("LT/RT", tr::HINT_ZOOM) + hint("R3", tr::HINT_RESET)
		                                       : hint("A/D", tr::HINT_ROTATE) + hint("W/S", tr::HINT_ZOOM) + hint("U/M", tr::HINT_PAN) + hint("Home", tr::HINT_RESET)) + "</div>";
		// the title (how the picture's doing shows over it: a spinner while it loads, the words while there's none)
		r += "<div class=\"cu-title\">" + E(tr::G_CUSTOMISE) + "</div>";
		// the fighter: LB, an arrow, the name, an arrow, RB
		r += "<div class=\"cu-fighter\">";
		r += "<div class=\"key\">" + std::string(pad ? "LB" : "Q") + "</div>";
		r += "<div " + menu_row(PREV, sel, "cu-arrow back") + "></div>";
		r += "<div class=\"cu-name\">" + E(NAMES[f]) + "</div>";
		r += "<div " + menu_row(NEXT, sel, "cu-arrow") + "></div>";
		r += "<div class=\"key\">" + std::string(pad ? "RB" : "E") + "</div>";
		if (progress()) r += "<div class=\"cu-rank\">" + E(unlocks::rank_name(rank())) + "</div>";   // (their rank in this profile)
		r += "</div>";
		// the costume shown
		// whose looks: the profile (Left / Right, A renames)
		r += "<div class=\"cu-prof\"><div class=\"cu-label\">" + E(tr::CU_PROFILE) + "</div>";
		r += "<div " + menu_row(PROFILE, sel, "cu-tab prof") + "><span class=\"tri back\"></span>" + E(profile().name) + "<span class=\"tri\"></span></div></div>";
		// the fighter's saved looks, the one worn chosen, and their options
		r += "<div class=\"cu-slots\"><div class=\"cu-label\">" + E(tr::CU_LOOK) + "</div>";
		const int act = profile().active[size_t(f)];
		for (int k = 0; k < looks::SLOTS; k++) {
			const bool used = !(profile().slots[size_t(f)][size_t(k)] == looks::Slot{});
			r += "<div " + menu_row(SLOT + k, sel, "cu-slot" + std::string(k == act ? " on" : "") + (used ? " used" : "")) + ">" + std::to_string(k + 1) + "</div>";
		}
		r += "<div " + menu_row(OPTIONS, sel, "cu-tab opts") + ">" + E(tr::CU_OPTIONS) + "</div>";
		r += "<div class=\"cu-slotname\">" + E(slot_name(act)) + "</div></div>";
		r += "<div class=\"cu-costume\"><div class=\"cu-label\">" + E(tr::CU_COSTUME) + "</div>";
		r += "<div " + menu_row(TYPE_A, sel, "cu-tab" + std::string(costume == 0 ? " on" : "")) + ">" + E(tr::CU_TYPE_A) + "</div>";
		r += "<div " + menu_row(TYPE_B, sel, "cu-tab" + std::string(costume == 1 ? " on" : "")) + ">" + E(tr::CU_TYPE_B) + "</div>";
		if (h.vf1)   // (Final Tuned: the VF1 model, on or off for this look)
			r += "<div " + menu_row(VF1, sel, "cu-tab vf1" + std::string(look().vf1 && !vf1_locked() ? " on" : "") + (vf1_locked() ? " locked" : "")) + ">" + E(tr::CU_VF1) + "</div>";
		r += "</div>";
		// the categories, each with how many it has
		r += "<div class=\"cu-cats\">";
		// (a disc's item lists come from the preview's board: empty, every one, until it's ready; "0/0" then read as
		// nothing to earn, so they're shown as loading)
		bool loading = h.items_work;
		for (int c = 0; c < cats_shown(h) && loading; c++)
			if (is_place(c) && !all(c).empty()) loading = false;
		for (int c = 0; c < cats_shown(h); c++) {   // (Moves: Final Tuned's only; Hair and Eyes: not the first VF4's)
			if (!cat_shown(c)) continue;
			const bool none = is_place(c) && !h.items_work;
			const std::string n = none ? "-" : is_place(c) && loading ? "\u2026" : is_place(c) ? (earned() ? std::to_string(owned_in(c)) + "/" : std::string()) + std::to_string(tiles(c) - 1) : c == C_COLOURS ? "4" : "2";
			r += "<div " + menu_row(CAT + c, sel, "cu-cat" + std::string(c == cat ? " on" : "") + (none ? " none" : "")) + "><div class=\"cu-catname\">" +
			     E(CAT_NAME[c]) + "</div><div class=\"cu-count\">" + n + "</div></div>";
		}
		r += "</div>";
		// the panel: the category's name and size, then its grid
		r += "<div class=\"cu-panel\"><div class=\"cu-head\"><div class=\"cu-headname\">" + E(CAT_NAME[cat]) + "</div><div class=\"cu-headcount\">";
		if (is_place(cat) && !loading)
			r += E(!h.items_work ? std::string(tr::CU_DISC_ONLY)
			       : earned() ? tr::fill(tr::CU_EARNED_N, {{"n", std::to_string(owned_in(cat))}, {"all", std::to_string(tiles(cat) - 1)}}) +
			                        (h.price && h.money ? "   \xC2\xB7   " + std::to_string(gold()) + " G" : std::string())
			                  : tr::fill(tr::CU_ITEMS_N, {{"n", std::to_string(tiles(cat) - 1)}}));
		r += "</div></div>";
		if (is_place(cat) && !h.items_work)
			r += "<div class=\"cu-empty\">" + E(h.hair_eyes ? tr::CU_HELP_CART : tr::CU_HELP_CART_COLOURS) + "</div>";
		else if (is_place(cat) && loading)
			r += "<div class=\"cu-empty\">" + E(tr::CU_GETTING_READY) + "</div>";
		else if (cat == C_MOVES) {
			// the two change moves, each its two options by name ("1  Mid Punch (6P)"; a number alone where none's known)
			r += "<div class=\"cu-moves\">";
			for (int k = 0; k < 2; k++) {
				r += "<div class=\"cu-mvlabel\">" + E(k ? tr::CU_MOVE_B : tr::CU_MOVE_A) + "</div>";
				for (int o = 0; o < 2; o++) {
					const int t = 2 * k + o;
					const char *nm = move_name(f, k, o + 1);
					const bool lk = locked(cat, t);
					r += "<div " + menu_row(TILE + t, sel, "cu-mvopt" + std::string(is_on(cat, t) ? " on" : "") + (lk ? " locked" : "")) + "><div class=\"cu-mvnum\">" +
					     std::to_string(o + 1) + "</div><div class=\"cu-mvname\">" + E(nm ? std::string(nm) : tr::fill(tr::CU_OPTION_N, {{"n", std::to_string(o + 1)}})) + "</div>";
					if (lk) r += "<div class=\"cu-ilock\">" + E(tr::fill(tr::CU_FROM_RANK, {{"rank", unlocks::rank_name(unlocks::MOVES_RANK)}})) + "</div>";
					else if (is_on(cat, t)) r += "<div class=\"cu-ion\">" + E(tr::CU_ON) + "</div>";
					r += "</div>";
				}
			}
			r += "</div>";
		}
		else if (is_place(cat)) {
			// a list of the items by name in two columns (down the first, then the second), "07  Bandana Semi-Long"; three
			// for Final Tuned's longer lists
			const int n = std::min(tiles(cat), int(TILES)), cols = list_cols(n), cw = cols == 3 ? 124 : 188;
			const int rows = (n + cols - 1) / cols;
			const int rh = std::min(36, 300 / std::max(rows, 1));   // (dp: the panel's 300 under its head)
			const std::vector<uint8_t> a = all(cat);
			r += "<div class=\"cu-list" + std::string(rh < 26 ? " tight" : "") + (cols == 3 ? " three" : "") + "\">";
			for (int t = 0; t < n; t++) {
				const int col = t / rows, rw = t % rows;
				const char *nm = t > 0 && t <= int(a.size()) ? item_name(f, a[t - 1], costume) : nullptr;
				const bool lk = locked(cat, t);
				const std::string name = t == 0 ? E(tr::CU_NONE) : lk ? std::string("???") : nm ? E(nm) : E(tr::fill(tr::CU_ITEM, {{"n", two(t)}}));
				r += "<div " + menu_row(TILE + t, sel, "cu-item" + std::string(is_on(cat, t) && !lk ? " on" : "") + (lk ? " locked" : "")) + " style=\"left: " + std::to_string(col * cw) +
				     "dp; top: " + std::to_string(rw * rh) + "dp; height: " + std::to_string(rh - 3) + "dp; line-height: " + std::to_string(rh - 3) + "dp;\">";
				// (its name's room, dp, by customise.rcss: the item's width less its edge, the number and the right; with On beside it)
				bool on_said = is_on(cat, t) && !lk;
				std::string shown = name, fit_style;
				if (nm && !lk) {
					const double room = cols == 3 ? 120 - 3 - 26 - 4 : 184 - 3 - (rh < 26 ? 28 : 34) - 4, base = cols == 3 ? 13 : rh < 26 ? 14 : 17;
					NameFit ft = name_fit(nm, base, room, rh - 3);
					// (On beside it only where the name's as big with it: else its yellow says it)
					if (on_said) { const NameFit with = name_fit(nm, base, room - 20, rh - 3); if (with.size >= ft.size - 0.5) ft = with; else on_said = false; }
					if (ft.size < base || ft.cut) {
						char b[96];
						snprintf(b, sizeof b, " style=\"font-size: %.1fdp; line-height: %.1fdp; right: 0;\"", ft.size, ft.cut ? (rh - 3) / 2.0 : double(rh - 3));
						fit_style = b;
						if (ft.cut) shown = E(std::string(nm).substr(0, ft.cut - 1)) + "<br/>" + E(std::string(nm).substr(ft.cut));
					}
				}
				r += "<div class=\"cu-inum\">" + (t == 0 ? std::string("–") : two(t)) + "</div><div class=\"cu-iname\"" + fit_style + ">" + shown + "</div>";
				if (const int g = lk ? price_of(cat, t) : 0; g > 0)   // (for sale: its price, dim if there's not enough)
					r += "<div class=\"cu-iprice" + std::string(gold() < g ? " short" : "") + "\">" + std::to_string(g) + " G</div>";
				// (not a locked one's: a look can name an item not earned yet, which isn't worn (as the line under the list
				// has it), and its "On" sat over its price)
				if (on_said) r += "<div class=\"cu-ion\">" + E(tr::CU_ON) + "</div>";
				r += "</div>";
			}
			r += "</div>";
		}
		else {
			// rows of chips: a label, then the values, each its color on this fighter where it's been seen (the
			// swatches: made in the background the first time; meanwhile numbers), a dash on the first: as made
			swatches::Set sw;
			bool have = h.swatch && h.swatch(f, costume, sw);
			auto hex = [](int32_t c) { char b[8]; snprintf(b, sizeof b, "%06X", unsigned(c) & 0xFFFFFF); return std::string(b); };
			auto row = [&](const std::string &label, int first, int count, bool wide, const int32_t *colours, int part, bool so_far) {
				bool any = !have || so_far;   // (so_far: not all measured yet, one with none isn't one with no effect)
				for (int v = 0; have && v < count; v++) any = any || colours[v] >= 0;
				r += "<div class=\"cu-chiprow" + std::string(wide ? " wide" : "") + (count > 16 ? " many" : "") + (any ? "" : " unused") + "\"><div class=\"cu-chiplabel\"><div class=\"cu-chipname\">" + E(label) + "</div>";
				if (!any) r += "<div class=\"cu-unused\">" + E(tr::CU_NO_EFFECT) + "</div>";
				r += "</div><div class=\"cu-chips\">";
				for (int v = 0; v < count; v++) {
					const int t = first + v;
					const bool swatch = have && colours[v] >= 0;
					r += "<div " + menu_row(TILE + t, sel, "cu-chip" + std::string(is_on(cat, t) ? " on" : "") + (swatch ? " sw" : "")) + ">";
					if (swatch) r += "<div class=\"cu-swatch\" style=\"background-color: #" + hex(colours[v]) + ";\"></div>";
					r += "<div class=\"cu-chipnum" + std::string(v == 0 ? " cu-asmade" : "") + "\">" + (v == 0 ? std::string("–") : std::to_string(v)) + "</div></div>";
				}
				if (part >= 0) {   // (Custom: "#", on its colour once one's set)
					const int t = first + count;
					const uint32_t own = part < 4 ? look().rgb[part] : part == 4 ? look().eye_rgb : look().hair_rgb;
					r += "<div " + menu_row(TILE + t, sel, "cu-chip cu-custom" + std::string(is_on(cat, t) ? " on" : "") + (own ? " sw" : "")) + ">";
					if (own) r += "<div class=\"cu-swatch\" style=\"background-color: #" + hex6(own) + ";\"></div>";
					r += "<div class=\"cu-chipnum\">#</div></div>";
				}
				r += "</div></div>";
			};
			if (cat == C_COLOURS) {
				// (the hair and eyes measured first, 20 Dec: none of the colors yet, so still "Matching the colors")
				bool some = !sw.making;
				for (const auto &p : sw.colour) for (int32_t v : p) some = some || v >= 0;
				have = have && some;
				for (int k = 0; k < 4; k++) row(tr::fill(tr::CU_COLOUR, {{"n", std::to_string(k + 1)}}), ROW * k, h.colours, false, sw.colour[size_t(k)].data(), h.own_colours ? k : -1, sw.making);
			}
			else {
				have = have && (!sw.partial || sw.hair_made);   // (the colors' made first: the hair and eyes still to come)
				row(tr::CU_HAIR_COLOR, 0, 3, true, sw.hair.data(), h.own_hair_eyes ? 5 : -1, false);
				row(tr::CU_EYE_COLOR, 16, 4, true, sw.eyes.data(), h.own_hair_eyes ? 4 : -1, false);
			}
			if (!have && h.swatch) r += "<div class=\"cu-matching\">" + E(tr::CU_MATCHING) + "</div>";
		}
		r += "</div>";
		// the bar under it: what's selected, and where it is in its row
		std::string what, where;
		const Vf4Look &l = look();
		if (sel >= TILE && exists(cat, sel - TILE)) {
			const int t = sel - TILE;
			if (is_place(cat)) {
				// (its name where it has one: "Head · 03 Hyper Wild Hair")
				const std::vector<uint8_t> a = all(cat);
				const char *nm = t > 0 && t <= int(a.size()) ? item_name(f, a[t - 1], costume) : nullptr;
				what = E(CAT_NAME[cat]) + " · " + (t == 0 ? E(tr::CU_NONE) : locked(cat, t) ? two(t) + "  " + E(tr::CU_LOCKED) +
				                                       (price_of(cat, t) > 0 ? "   \xC2\xB7   " + std::to_string(price_of(cat, t)) + " G" : std::string())
				                                   : nm ? two(t) + "  " + E(nm) : E(tr::fill(tr::CU_ITEM, {{"n", two(t)}})));
				where = std::to_string(t) + " / " + std::to_string(tiles(cat) - 1);
			}
			else if (cat == C_MOVES) {
				const char *nm = move_name(f, t / 2, t % 2 + 1);
				what = E(t / 2 ? tr::CU_MOVE_B : tr::CU_MOVE_A) + " · " + std::to_string(t % 2 + 1) + (nm ? "  " + E(nm) : std::string());
				where = std::to_string(t % 2 + 1) + " / 2";
			}
			else if (cat == C_COLOURS) {
				const bool own = t % ROW == h.colours;
				what = E(tr::fill(tr::CU_COLOUR, {{"n", std::to_string(t / ROW + 1)}})) + " · " + (own ? E(tr::CU_CUSTOM) : t % ROW ? std::to_string(t % ROW) : E(tr::CU_AS_MADE));
				where = own ? (l.rgb[t / ROW] ? "#" + hex6(l.rgb[t / ROW]) : std::string()) : std::to_string(t % ROW) + " / " + std::to_string(h.colours - 1);
			}
			else if (t == 3 || t == 20) {
				const uint32_t own = t == 3 ? l.hair_rgb : l.eye_rgb;
				what = E(t == 3 ? tr::CU_HAIR_COLOR : tr::CU_EYE_COLOR) + " · " + E(tr::CU_CUSTOM);
				where = own ? "#" + hex6(own) : std::string();
			}
			else {
				const int v = t < 16 ? t : t - 16;
				what = E(t < 16 ? tr::CU_HAIR_COLOR : tr::CU_EYE_COLOR) + " · " + (v ? std::to_string(v) : E(tr::CU_AS_MADE));
				where = std::to_string(v) + " / " + (t < 16 ? "2" : "3");
			}
			if (is_on(cat, t) && !locked(cat, t)) what += " <span class=\"cu-onword\">" + E(tr::CU_ON) + "</span>";
		}
		else if (sel == TYPE_A || sel == TYPE_B)
			what = E(tr::CU_COSTUME) + " · " + E(sel == TYPE_A ? tr::CU_TYPE_A : tr::CU_TYPE_B);
		else if (sel == VF1)
			what = E(tr::CU_VF1) + " · " + (l.vf1 ? "<span class=\"cu-onword\">" + E(tr::ON) + "</span>" : E(tr::OFF));
		else if (sel == STAGE && !h.stages.empty()) {
			const auto it = std::find(h.stages.begin(), h.stages.end(), h.stage);
			what = E(tr::CU_STAGE) + " · " + E(h.stage < 0 ? tr::OFF : stage_name(h.stage));
			where = it == h.stages.end() ? std::string() : std::to_string(int(it - h.stages.begin()) + 1) + " / " + std::to_string(h.stages.size());
		}
		else if (sel == PROFILE)
			what = E(tr::CU_PROFILE) + " · " + E(profile().name), where = std::to_string(prof + 1) + " / " + std::to_string(looks::PROFILES);
		else if (sel >= SLOT && sel < OPTIONS)
			what = E(NAMES[f]) + " · " + E(slot_name(sel - SLOT)), where = std::to_string(sel - SLOT + 1) + " / " + std::to_string(looks::SLOTS);
		else if (sel == OPTIONS)
			what = E(NAMES[f]) + " · " + E(slot_name(profile().active[size_t(f)])) + " · " + E(tr::CU_OPTIONS);
		else if (progress()) {   // (the fighter's rank and record in this profile)
			what = E(NAMES[f]) + " · " + E(unlocks::rank_name(rank()));
			where = E(tr::fill(tr::CU_RECORD, {{"won", std::to_string(progress()->vs_wins)}, {"lost", std::to_string(progress()->vs_losses)}}));
		}
		else {
			what = E(NAMES[f]);
			int set = 0;
			for (int k = 0; k < 4; k++) set += l.item[k] != 0;
			where = std::to_string(set) + " / 4";
		}
		r += "<div class=\"cu-info\"><div class=\"cu-what\">" + what + "</div><div class=\"cu-where\">" + where + "</div></div>";
		// the help and the hints, along the bottom
		const tr::text help = sel == TYPE_A || sel == TYPE_B ? tr::CU_HELP_COSTUME
		                      : sel == VF1 ? tr::CU_HELP_VF1
		                      : sel == PROFILE ? tr::CU_HELP_PROFILE
		                      : sel == STAGE ? tr::CU_HELP_STAGE
		                      : sel >= SLOT && sel < OPTIONS ? tr::CU_HELP_SLOT
		                      : sel == OPTIONS ? tr::CU_HELP_OPTIONS
		                      : sel >= TILE && locked(cat, sel - TILE) && cat != C_MOVES ? (game_item(cat, sel - TILE) ? tr::CU_HELP_LOCKED_GAME : tr::CU_HELP_LOCKED)
		                      : is_place(cat) ? (h.items_work ? tr::CU_HELP_ITEM : h.hair_eyes ? tr::CU_HELP_CART : tr::CU_HELP_CART_COLOURS)
		                      : cat == C_COLOURS ? (sel >= TILE && (sel - TILE) % ROW == h.colours ? tr::CU_HELP_CUSTOM : tr::CU_HELP_COLOUR)
		                      : cat == C_MOVES ? tr::CU_HELP_MOVES : tr::CU_HELP_HAIR;
		// (an item for sale: its price and the profile's money, and how to buy it)
		const int for_sale = sel >= TILE ? price_of(cat, sel - TILE) : 0;
		const std::string help_text = for_sale > 0 ? tr::fill(tr::CU_HELP_BUY, {{"price", std::to_string(for_sale) + " G"}, {"have", std::to_string(gold()) + " G"}})
		                                           : std::string(tr::get(help));
		r += "<div class=\"cu-foot\"><div class=\"cu-help\">" + E(help_text) + "</div><div class=\"cu-hints\">";
		if (pad) r += hint("Y", tr::HINT_RANDOM) + (removes(sel) ? hint("X", tr::HINT_REMOVE) : "") + hint("B", tr::HINT_BACK) + hint("A", tr::HINT_PUT_ON);
		else r += hint("R", tr::HINT_RANDOM) + (removes(sel) ? hint("Del", tr::HINT_REMOVE) : "") + hint("Esc", tr::HINT_BACK) + hint("Enter", tr::HINT_PUT_ON);
		r += "</div></div></div>";
		return r;
	};
	sent_fighter = -1;
	show();
	cam_sent = Cam{-1, -1, -1};   // (sent again with the first picture)
	cam = framing(cat, fighter()), cam_cat = cat, cam_fighter = fighter(), easing = easing_reset = false;   // (opened: straight to the category's view)
	cam_goal = cam, cam_shown = shown;   // (that view the goal: worked out again as the box's real size comes)
	cam_last = 0;
	dragging = false;
	held_j = held_l = held_i = held_k = held_u = held_m = false;
	held_a = held_d = held_w = held_s = false;
	return p;
}

const char *fighter_name(int fighter) { return fighter >= 0 && fighter < VF4_FIGHTERS ? NAMES[fighter] : ""; }

std::vector<int> fighter_order() { return {std::begin(ORDER), std::end(ORDER)}; }

} // namespace customise
