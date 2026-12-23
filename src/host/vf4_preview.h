// Game > Customise's preview: a second board of the same version, run unseen on a thread of its own, taken to a fight
// with the fighter, costume and look being customised, and the first round's "Ready" (the fighters in their stance)
// drawn over and over as the showroom, through a camera of its own round player 1 (vf4_camera_set). Every change
// replays from a save made on the select (the items and colours are put on as the fight loads): the select's slot
// under player 1's cursor is given the fighter (as Cheats > Dural does), the costume picked with P (A) or Start+P (B),
// and the look written each field. The player keeps its own board; this one is only ever looked at.
#pragma once
#include "../naomi2/vf4_patch.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace vf4preview {

class Preview
{
public:
	Preview();
	~Preview();
	// Starts loading the version (its zip, as the player's) on the preview's own thread and returns at once (a disc's
	// image takes seconds): state() booting meanwhile, failed if it can't be had (and error() why). True; the error's
	// left as it was (kept for the callers' sake)
	bool open(const std::string &zip, std::string &error);
	std::string error() const;
	// What to show (the game's fighter number, costume 0 A / 1 B, the look): a change replays the fight's loading
	// Returns the request's number (first_picture_of's)
	uint64_t want(int fighter, int costume, const naomi2::Vf4Look &look);
	// The stage behind them (vf4_stages' numbers; -1 the one the game picks, its CPU route's first): a change replays
	// from the loading's start, as a look does (the stage's read after it). Returns the request's number, as want's
	uint64_t stage(int number);
	// The camera, round the fighter: yaw in degrees (0 from their left side, 90 from in front; the opponent's left out
	// of the picture), distance (about 2.8 shows them whole), height (raises the eye; only Final Tuned keeps it)
	void camera(float yaw, float distance, float height);
	// Where across the picture the fighter stands: -1 the left edge, 0 the middle, 1 the right (the camera moved
	// sideways with them, so the picture's still full: Customize's screen puts them beside its panel)
	void across(float x);
	// How much of the picture to show, its bottom middle (1 all of it): where the version won't take the camera's
	// height, the view's made wider and only this part's the framing asked for. The newest picture's (picture()'s): the
	// crop goes with the distance, and the picture shown may be a few fields behind the camera
	float crop() const;
	// The drawing resolution from now on (Renderer's scale, 1-12): the host raises it for an enlarged close view, so it
	// stays sharp, and lowers it again after
	void alone(bool on);   // the fighter on a plain backdrop, the stage neither drawn nor built
	void detail(int scale);
	uint32_t fields() const;   // (the fields run at Ready so far, each drawn)
	// The textures drawn, for finding which a look changes (swatches.cpp's masks): tap(true) keeps each texture word's
	// last, tapped() a copy, untap() forgets them (a look asked for after it: only its own come back)
	void tap(bool on);
	std::unordered_map<uint64_t, naomi2::TappedTex> tapped();
	void untap();
	// The newest picture, if newer than `seq` (which it updates): RGBA, as Renderer's
	// surf: with make_surface, the picture's texture instead (px left as it was), held by whoever shows it
	bool picture(std::vector<uint32_t> &px, int &w, int &h, uint64_t &seq, std::shared_ptr<void> *surf = nullptr);
	// Smooth motion: pictures a field (1 the game's frames only; 2 at 120-170 Hz, up to 4 at 240), as the player's:
	// each frame's in-betweens first, shown 1/k of a field apart by picture()
	void pictures(int k);
	// A place's items for a fighter (vf4_custom_items, read off this board once its first fight's loaded: the
	// player's own board may still be on the attract, its tables not loaded): empty till then
	std::vector<uint8_t> items(int fighter, int place);
	std::vector<uint8_t> items_not_on(int fighter, int costume);   // (vf4_items_not_on, as the preview's game has them)
	std::vector<uint8_t> awards(int fighter);   // (those of them Final Tuned gives one player itself, offline with a card: vf4_card_awards, no treasure)
	std::vector<uint8_t> sources(int fighter);  // (where each of its items comes from in Final Tuned's tables: vf4_item_sources; empty till then)
	// Held, it stops between pictures (the screen closed): no work till it's let go
	void hold(bool on);
	// The first picture of what's shown now: the same moment of the loop for every change (false till it's made), for
	// comparing two looks pixel by pixel (tools/vf4preview's thumbnails)
	bool first_picture(std::vector<uint32_t> &px, int &w, int &h);
	// The same, only once it's request `gen`'s (want's number): never an earlier look's
	bool first_picture_of(uint64_t gen, std::vector<uint32_t> &px, int &w, int &h);
	enum class State { off, booting, loading, showing, failed };
	State state() const { return state_.load(); }
	int scale = 2;       // (drawing resolution, set before open)
	int shape = 0;       // (shapes.h: the picture's shape, wider than 4:3 with the game's widescreen patch; before open)
	bool gpu = true;     // (Metal where there is one)
	// Where the select's save and what's learnt of the way to a fight are kept for the next time the program's started, and
	// what it's for (the build, the game's files): another's is made again. "": not kept
	std::string keep_file, keep_key;
	bool unpaced = false;     // (before open: run as fast as it goes, not at the game's pace: the swatches', which nobody watches)
	// (that, but beside a game being played: a third of the time at most, the rest left to it. Any time)
	void gently(bool on);
	bool looked_at = false;   // (before open: it's on the screen while not held, Customize's; the swatches' never is: its thread stays background work)
	// Before open, where the window's own SDL_GPUDevice draws the game: the pictures drawn on it too, each into a
	// texture make_surface gives (texture_of: its SDL_GPUTexture), and shown from there. Without, each is copied out
	// of the graphics card and up to it again, 15 MB a picture at 3x, the copy up 3.5 ms of the window's every frame
	void *gpu_device = nullptr;
	std::function<std::shared_ptr<void>(int, int)> make_surface;
	void *(*texture_of)(void *) = nullptr;

private:
	struct Impl;
	std::unique_ptr<Impl> d;
	std::atomic<State> state_{State::off};
};

// The calling thread as background work (the preview's and the swatches' boards): below the game's core and drawing
// threads, so a PC with few cores gives them its time first (opening the menu starts both boards, and on a 4-core
// PC they competed with the game equally, its frames uneven for a while after)
void background_priority();

} // namespace vf4preview
