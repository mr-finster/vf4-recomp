// Game > Customize's color swatches (swatches.h)
#include "swatches.h"
#include "safe_write.h"
#include "vf4_preview.h"

#include <algorithm>
#include <functional>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace swatches {

using naomi2::Vf4Look;

namespace {
// (the parts' colours as made, for own colours on textured parts: vf4_custom_made)
void tell_made(int key, const Set &s)
{
	for (int k = 0; k < 4; k++) naomi2::vf4_custom_made(key / 2, key % 2, k, s.colour[size_t(k)][0]);
	for (int p = 0; p < 2; p++)   // (bare's and each item's measured, once each: a texture's matched by what it holds)
	{
		std::vector<naomi2::TexMask> all = s.masks[size_t(p)];
		for (const auto &[at, m] : s.under)
			for (const naomi2::TexMask &x : m[size_t(p)])
				if (std::none_of(all.begin(), all.end(), [&x](const naomi2::TexMask &k) { return k.content == x.content; })) all.push_back(x);
		naomi2::vf4_custom_masks(key / 2, key % 2, p, std::move(all));
	}
	for (int p = 2; p < 6; p++) naomi2::vf4_custom_masks(key / 2, key % 2, p, s.masks[size_t(p)]);   // (the colors' parts')
}
} // namespace

Book::Book(std::string zip, std::string path, int colours, bool hair_eyes)
	: zip_(std::move(zip)), path_(std::move(path)), colours_(std::clamp(colours, 1, 20)), hair_eyes_(hair_eyes)
{
	for (int f = 0; f < naomi2::VF4_FIGHTERS; f++)   // (another version's no longer)
		for (int c = 0; c < 2; c++)
		{
			for (int k = 0; k < 4; k++) naomi2::vf4_custom_made(f, c, k, -1);
			for (int p = 0; p < 6; p++) naomi2::vf4_custom_masks(f, c, p, {});
		}
	// the cache: "swatches 2" first (the hair and eyes measured finer: a file without it is made again), then a line a
	// fighter and costume, "F C" then 4 x 16 colors (or the "colours N" line's N), 3 hair, 4 eyes (RRGGBB, or - for
	// none); made for another count of colors: made again. After a fighter and costume's line, its masks: "mask P
	// CONTENT W H" (P 0 hair, 1 eyes; the texture's content hash in hex) and the runs of its pixels, unchanged first
	FILE *f = fopen(path_.c_str(), "r");
	if (!f) return;
	std::string text;
	for (int ch; (ch = fgetc(f)) != EOF;) text += char(ch);
	fclose(f);
	f = nullptr;
	int per = 16, format = 0, last = -1, last_under = -1;   // (last_under: the item the mask lines are for, -1 bare's)
	for (size_t at = 0; at < text.size();)
	{
		const size_t nl = std::min(text.find('\n', at), text.size());
		const std::string ln = text.substr(at, nl - at);
		at = nl + 1;
		const char *line = ln.c_str();
		if (sscanf(line, "swatches %d", &format) == 1) continue;
		if (format != FORMAT) break;
		if (strncmp(line, "mask ", 5) == 0)
		{
			int p = -1, n = 0;
			unsigned long long content = 0;
			unsigned w = 0, h = 0;
			if (last < 0 || sscanf(line, "mask %d %llx %u %u%n", &p, &content, &w, &h, &n) < 4 || p < 0 || p > (last_under < 0 ? 5 : 1) || w > 1024 || h > 1024) continue;
			naomi2::TexMask m{content, w, h, std::vector<uint8_t>(size_t(w) * h, 0)};
			size_t i = 0;
			uint8_t bit = 0;
			for (const char *q = line + n; *q;)
			{
				char *e;
				const unsigned long run = strtoul(q, &e, 10);
				if (e == q) break;
				for (unsigned long k = 0; k < run && i < m.bits.size(); k++) m.bits[i++] = bit;
				bit ^= 1;
				q = e;
			}
			(last_under < 0 ? sets_[last].masks[size_t(p)] : sets_[last].under[last_under][size_t(p)]).push_back(std::move(m));
			continue;
		}
		if (strncmp(line, "under ", 6) == 0)   // ("under F C P I": the masks after it are with item I in place P, Set::under)
		{
			int fi = -1, c = -1, pl = -1, it = -1;
			last = last_under = -1;
			if (sscanf(line, "under %d %d %d %d", &fi, &c, &pl, &it) == 4 && sets_.count(fi * 2 + c) && pl >= 0 && pl < 4 && it > 0 && it < 256)
			{
				last = fi * 2 + c, last_under = pl * 256 + it;
				sets_[last].under[last_under];   // (measured, if nothing follows)
			}
			continue;
		}
		if (sscanf(line, "colours %d", &per) == 1) continue;
		if (per != colours_) break;
		int fi = -1, c = -1, n = 0;
		if (sscanf(line, "%d %d%n", &fi, &c, &n) < 2 || fi < 0 || fi >= naomi2::VF4_FIGHTERS || c < 0 || c > 1) continue;
		Set s;
		const char *p = line + n;
		auto next = [&p](int32_t &v) {
			while (*p == ' ') p++;
			if (*p == '-') { v = -1; p++; return true; }
			char *e;
			const long x = strtol(p, &e, 16);
			if (e == p) return false;
			v = int32_t(x & 0xFFFFFF);
			p = e;
			return true;
		};
		bool ok = true;
		for (auto &part : s.colour) for (int v = 0; v < per; v++) ok = ok && next(part[size_t(v)]);
		for (int32_t &v : s.hair) ok = ok && next(v);
		for (int32_t &v : s.eyes) ok = ok && next(v);
		if (ok) sets_[fi * 2 + c] = s, last = fi * 2 + c, last_under = -1;
	}
	for (const auto &[key, s] : sets_) tell_made(key, s);
}

Book::~Book()
{
	{
		std::lock_guard<std::mutex> g(m_);
		quit_ = true;
	}
	cv_.notify_all();
	if (th_.joinable()) th_.join();
}

bool Book::get(int fighter, int costume, Set &out)
{
	const int key = fighter * 2 + (costume & 1);
	bool partial = false;
	{
		std::lock_guard<std::mutex> g(m_);
		shown_ = key;
		const auto it = sets_.find(key);
		if (it != sets_.end() && !it->second.partial) { out = it->second; return true; }
		// (a partial one, its colors only, shown meanwhile: made whole if it isn't being now, say it was left)
		if (!(busy_ && job_ == key))
		{
			if (auto q = std::find(asked_.begin(), asked_.end(), key); q != asked_.end()) asked_.erase(q);
			asked_.push_front(key);   // (the newest first: the one on the screen now, even if asked for before)
			rest_ = false;            // (Customize is looked at again: the board kept)
			if (!th_.joinable()) th_ = std::thread([this] { run(); });
		}
		if (it != sets_.end()) out = it->second, partial = true;
	}
	cv_.notify_all();
	return partial;
}

bool Book::want_under(int fighter, int costume, const Vf4Look &look)
{
	if (!hair_eyes_) return true;
	const int key = fighter * 2 + (costume & 1);
	bool all = true, asked = false;
	{
		std::lock_guard<std::mutex> g(m_);
		const auto it = sets_.find(key);
		for (int place = 0; place < 2; place++)   // (the head's and face's: the body's and legs' don't touch hair or eyes)
		{
			if (!look.item[size_t(place)]) continue;
			const int at = place * 256 + look.item[size_t(place)];
			if (it != sets_.end() && it->second.under.count(at)) continue;
			all = false;
			auto q = std::find_if(asked_under_.begin(), asked_under_.end(), [&](const Under &u) { return u.key == key && u.at == at; });
			if (q != asked_under_.end()) asked_under_.erase(q);
			asked_under_.push_front({key, at});   // (the newest first; a few kept: items only hovered over are left)
			asked = true;
			rest_ = false;
		}
		while (asked_under_.size() > 8) asked_under_.pop_back();
		if (asked && !th_.joinable()) th_ = std::thread([this] { run(); });
	}
	if (asked) cv_.notify_all();
	return all;
}

void Book::background(std::vector<int> keys, std::vector<std::pair<int, int>> unders)
{
	{
		std::lock_guard<std::mutex> g(m_);
		later_.assign(keys.begin(), keys.end());
		later_under_.clear();
		stopped_ = keys.empty() && unders.empty();   // (and the background's piece in hand left)
		if (!stopped_) rest_ = false;
		if (hair_eyes_)
			for (const auto &[key, at] : unders) later_under_.push_back({key, at});
		if ((later_.empty() && later_under_.empty()) || th_.joinable()) { cv_.notify_all(); return; }
		th_ = std::thread([this] { run(); });
	}
}

void Book::warm()
{
	{
		std::lock_guard<std::mutex> g(m_);
		rest_ = false;   // (wanted again)
		if (warm_) return;
		warm_ = true;
		if (!th_.joinable()) th_ = std::thread([this] { run(); });
	}
	cv_.notify_all();
}

bool Book::made(int key) const
{
	const auto it = sets_.find(key);
	return it != sets_.end() && !it->second.partial;
}

void Book::rest()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (!th_.joinable() || rest_) return;
		rest_ = true;
	}
	cv_.notify_all();
}

bool Book::urgent() const
{
	if (kind_ < 2 && job_ == shown_) return false;   // (the shown fighter's: never left)
	const bool shown_work = (shown_ >= 0 && !made(shown_) && std::find(asked_.begin(), asked_.end(), shown_) != asked_.end()) ||
	                        std::any_of(asked_under_.begin(), asked_under_.end(), [this](const Under &u) { return u.key == shown_; });
	return shown_work || (kind_ == 2 && (stopped_ || !asked_.empty() || !asked_under_.empty()));
}

void Book::save()
{
	std::map<int, Set> all;
	{
		std::lock_guard<std::mutex> g(m_);
		all = sets_;
	}
	const std::string tmp = path_ + ".new";
	FILE *f = fopen(tmp.c_str(), "w");
	if (!f) return;
	auto put = [f](int32_t v) { if (v < 0) fprintf(f, " -"); else fprintf(f, " %06X", unsigned(v)); };
	fprintf(f, "swatches %d\n", FORMAT);
	if (colours_ != 16) fprintf(f, "colours %d\n", colours_);
	for (const auto &[key, s] : all)
	{
		if (s.partial) continue;
		fprintf(f, "%d %d", key / 2, key % 2);
		for (const auto &part : s.colour) for (int v = 0; v < colours_; v++) put(part[size_t(v)]);
		for (int32_t v : s.hair) put(v);
		for (int32_t v : s.eyes) put(v);
		fprintf(f, "\n");
		auto masks = [f](const auto &ms) {
			for (int p = 0; p < int(ms.size()); p++)
				for (const naomi2::TexMask &m : ms[size_t(p)])
				{
					fprintf(f, "mask %d %016llx %u %u", p, (unsigned long long)m.content, m.w, m.h);
					uint8_t bit = 0;
					for (size_t i = 0; i < m.bits.size();)
					{
						size_t j = i;
						while (j < m.bits.size() && (m.bits[j] != 0) == (bit != 0)) j++;
						fprintf(f, " %zu", j - i);
						i = j;
						bit ^= 1;
					}
					fprintf(f, "\n");
				}
		};
		masks(s.masks);
		for (const auto &[at, m] : s.under)
		{
			fprintf(f, "under %d %d %d %d\n", key / 2, key % 2, at / 256, at % 256);
			masks(m);
		}
	}
	close_and_replace(f, tmp, path_);
}

void Book::run()
{
	vf4preview::background_priority();
	for (;;)
	{
		int key = -1, at = -1;   // (at: an item's masks, Set::under; -1 the swatches)
		std::unique_ptr<vf4preview::Preview> resting;   // (the board being let go: ended outside the lock)
		{
			std::unique_lock<std::mutex> g(m_);
			if (pv_) pv_->hold(true);   // (nothing to do: no work on its board)
			cv_.wait(g, [this] { return quit_ || !asked_.empty() || !asked_under_.empty() || !later_.empty() || !later_under_.empty() || (warm_ && !pv_) || (rest_ && pv_); });
			if (quit_) return;
			// (rest(): the board let go, once what was asked for before it is done; anything asked for since keeps it)
			if (rest_ && asked_.empty() && asked_under_.empty() && later_.empty() && later_under_.empty()) rest_ = false, resting = std::move(pv_), warm_ = false;
			// what's next: the shown fighter's swatches, then its item masks (the look on the screen); then the others
			// asked for (fighters passed on the way to it), newest first; then the background's
			auto under_of = [](std::deque<Under> &q, const std::function<bool(const Under &)> &f) {
				return std::find_if(q.begin(), q.end(), f);
			};
			const auto mine = under_of(asked_under_, [this](const Under &u) { return u.key == shown_ && made(u.key); });
			if (const auto q = std::find(asked_.begin(), asked_.end(), shown_); q != asked_.end() && !made(shown_))
				key = shown_, kind_ = 0, asked_.erase(q);
			else if (mine != asked_under_.end())
				key = mine->key, at = mine->at, kind_ = 0, asked_under_.erase(mine);
			else if (!asked_.empty())
			{
				key = asked_.front(), kind_ = key == shown_ ? 0 : 1;
				asked_.pop_front();
			}
			else if (!asked_under_.empty())
			{
				// (the swatches first: an item's masks go with them, and wait their turn)
				const Under u = asked_under_.front();
				key = u.key, kind_ = u.key == shown_ ? 0 : 1;   // (likewise)
				if (made(u.key)) at = u.at, asked_under_.pop_front();
			}
			else if (!later_under_.empty())
			{
				const Under u = later_under_.front();
				key = u.key, kind_ = 2;   // (its swatches first, if they aren't made: the item's masks wait, kept)
				if (made(u.key)) at = u.at, later_under_.pop_front();
			}
			else if (!later_.empty())
			{
				key = later_.front(), kind_ = 2;
				later_.pop_front();
			}
			if (key >= 0 && at < 0 && made(key)) continue;
			if (key >= 0 && at >= 0 && made(key) && sets_[key].under.count(at)) continue;
			left_ = false;
			job_ = key;
		}
		if (resting)
		{
			resting.reset();
			fprintf(stderr, "swatches: the board let go, nothing asked of it\n");
			continue;
		}
		if (!pv_)
		{
			auto pv = std::make_unique<vf4preview::Preview>();
			pv->scale = 1;   // (640 x 480: enough to average a part's pixels)
			std::string err;
			if (!pv->open(zip_, err)) { fprintf(stderr, "swatches: no board (%s)\n", err.c_str()); return; }
			pv->camera(70, 2.8f, 0);   // (from in front and a little to the side: every part of them in sight, tall hats too)
			// (warmed: a first look asked for so the board boots to the select and loads now; Akira bare, the cheapest)
			if (key < 0) pv->want(0, 0, Vf4Look{});
			pv_ = std::move(pv);
		}
		if (key < 0) continue;   // (warm(): the board's booting, nothing to make)
		const auto t0 = std::chrono::steady_clock::now();
		pv_->hold(false);
		busy_ = true;
		Set s;
		Vf4Look with;
		if (at >= 0)
		{
			std::lock_guard<std::mutex> g(m_);
			s.masks = sets_[key].masks;   // (bare's: an item's own are the ones besides)
			with.item[size_t(at / 256)] = uint8_t(at % 256);
		}
		const bool ok = make(key / 2, key % 2, s, at >= 0 ? &with : nullptr);
		busy_ = false;
		if (!ok)
		{
			std::lock_guard<std::mutex> g(m_);
			if (left_)   // (left for something asked for: its turn again later, where it was)
			{
				if (kind_ == 2) { if (stopped_) {} else if (at >= 0) later_under_.push_front({key, at}); else later_.push_front(key); }   // (stopped: dropped)
				else if (at >= 0) asked_under_.push_back({key, at});
				else asked_.push_back(key);
			}
			else   // (failed: its item masks, waiting on it, not tried again and again)
				for (auto *q : {&asked_under_, &later_under_})
					q->erase(std::remove_if(q->begin(), q->end(), [key](const Under &u) { return u.key == key; }), q->end());
			continue;
		}
		fprintf(stderr, "swatches: fighter %d costume %d%s made in %.1f s\n", key / 2, key % 2,
		        at >= 0 ? (" (item " + std::to_string(at % 256) + (at / 256 ? " on the face" : " on the head") + ")").c_str() : "",
		        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
		{
			std::lock_guard<std::mutex> g(m_);
			if (at < 0) sets_[key] = s;
			else
			{
				Set &kept = sets_[key];
				for (int p = 0; p < 2; p++)
				{
					auto &mine = kept.under[at][size_t(p)];
					for (naomi2::TexMask &m : s.masks[size_t(p)])
						if (std::none_of(kept.masks[size_t(p)].begin(), kept.masks[size_t(p)].end(), [&m](const naomi2::TexMask &k) { return k.content == m.content; }))
							mine.push_back(std::move(m));
				}
				s = kept;
			}
		}
		tell_made(key, s);
		save();
		done_++;
	}
}

bool Book::make(int fighter, int costume, Set &out, const Vf4Look *under)
{
	using clk = std::chrono::steady_clock;
	int w = 0, h = 0;
	// a look's first picture (the same moment of the stance for every look, so only what the look changes differs)
	auto shot = [&](const Vf4Look &l, std::vector<uint32_t> &px) {
		const uint64_t gen = pv_->want(fighter, costume, l);
		const auto give_up = clk::now() + std::chrono::seconds(40);
		for (;;)
		{
			{
				std::lock_guard<std::mutex> g(m_);
				if (quit_) return false;
				if (urgent()) { left_ = true; return false; }   // (asked for meanwhile: that first, this later)
			}
			if (pv_->first_picture_of(gen, px, w, h)) return true;
			if (pv_->state() == vf4preview::Preview::State::failed || clk::now() > give_up) return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto diff = [](uint32_t a, uint32_t b) {
		int d = 0;
		for (int k = 0; k < 24; k += 8) d += std::abs(int(a >> k & 255) - int(b >> k & 255));
		return d;
	};
	// the average of a picture's pixels where a mask is set (0xRRGGBB; the picture is RGBA in memory: R the low byte)
	auto mean = [](const std::vector<uint32_t> &px, const std::vector<uint8_t> &mask, uint8_t which, uint64_t least = 30) {
		uint64_t r = 0, g = 0, b = 0, n = 0;
		for (size_t i = 0; i < px.size(); i++)
			if (mask[i] == which) { r += px[i] & 255; g += px[i] >> 8 & 255; b += px[i] >> 16 & 255; n++; }
		if (n < least) return int32_t(-1);   // (too few to say)
		return int32_t((r / n) << 16 | (g / n) << 8 | (b / n));
	};
	constexpr int CHANGED = 48;
	constexpr int TEXEL_CHANGED = 40;   // (a texture's pixel changed between values: VQ copies of the same picture differ a little)   // (a pixel counted as changed: its three channels apart by this much in all)
	// (the textures the look shown now draws: forgotten once it's shown, then a few of its fields taken, so none
	// of the look before it's drawn in its last fields are among them)
	auto drawn = [&] {
		pv_->untap();
		std::this_thread::sleep_for(std::chrono::milliseconds(250));
		std::unordered_map<uint64_t, naomi2::TappedTex> by;   // (by content: each load puts them where it likes)
		for (auto &kv : pv_->tapped()) by[kv.second.content] = kv.second;
		return by;
	};
	std::vector<uint32_t> bare, px;
	const Vf4Look base = under ? *under : Vf4Look{};   // (the look each value's drawn on)
	std::unordered_map<uint64_t, naomi2::TappedTex> bare_tex;
	if (!under)
	{
		pv_->tap(true);
		const bool ok = shot(Vf4Look{}, bare);
		if (ok) bare_tex = drawn();
		pv_->tap(false);
		if (!ok) return false;
	}
	if (!under)   // (an item's masks only: the colors are the bare look's)
	{
		// each color's part: the pixels that change with it alone (a pixel two change: the one that changes it most)
		std::vector<uint8_t> part(bare.size(), 255);
		std::vector<int> best(bare.size(), CHANGED);
		// (and its textures, Set::masks 2-5: the ones it alone changes. The game shifts a part's textures whole, a copy
		// in the same place, for each value; value 8 shifts them all, or failing that value 3)
		// (value 8's picture kept: the part's pixels, below, come from it too)
		std::array<std::vector<uint32_t>, 4> eight;
		pv_->tap(true);
		for (int k = 0; k < 4; k++)
			for (const int v : {8, 3})
			{
				Vf4Look l;
				l.colour[size_t(k)] = uint8_t(v);
				if (!shot(l, px)) { pv_->tap(false); return false; }
				if (v == 8) eight[size_t(k)] = px;
				const auto now = drawn();
				auto &mine = out.masks[size_t(2 + k)];
				// (gone, and a copy of its size and kind drawn instead: not one only missing from these fields, a blink)
				auto copied = [&](const naomi2::TappedTex &t) {
					for (const auto &[c, u] : now) if (!bare_tex.count(c) && u.w == t.w && u.h == t.h && u.tcw >> 27 == t.tcw >> 27) return true;
					return false;
				};
				for (const auto &[c, t] : bare_tex)
				{
					if (now.count(c) || !t.texels || t.texels->size() != size_t(t.w) * t.h || !copied(t)) continue;
					naomi2::TexMask m{c, t.w, t.h, std::vector<uint8_t>(t.texels->size(), 0)};
					for (size_t i = 0; i < m.bits.size(); i++) m.bits[i] = (*t.texels)[i] >> 24 ? 1 : 0;
					mine.push_back(std::move(m));
				}
				if (!mine.empty()) break;
			}
		pv_->tap(false);
		for (int k = 0; k < 4; k++)
		{
			px = std::move(eight[size_t(k)]);
			if (px.size() != bare.size()) return false;
			for (size_t i = 0; i < px.size(); i++)
				if (const int d = diff(px[i], bare[i]); d > best[i]) { best[i] = d; part[i] = uint8_t(k); }
		}
		for (int k = 0; k < 4; k++) out.colour[size_t(k)][0] = mean(bare, part, uint8_t(k));
		for (int v = 1; v < colours_; v++)
		{
			Vf4Look l;
			for (auto &c : l.colour) c = uint8_t(v);
			if (!shot(l, px) || px.size() != bare.size()) return false;
			for (int k = 0; k < 4; k++) out.colour[size_t(k)][size_t(v)] = mean(px, part, uint8_t(k));
		}
	}
	// hair and eyes: the pixels any of their values change, averaged in each. Drawn 5 times as fine, and from in front:
	// from the side at 640 x 480 the eyes were a few pixels, too few to tell (Sarah's, Jeffry's and Lau's eye colors
	// showed "No effect here"; Lion's fringe hides his, so his do). The plain look taken again after the others (asked
	// for again straight away, the picture it already has would come back)
	// The textures each value draws are kept too (Preview::tap): those whose pixels differ from value 1's, where, are
	// the part's masks (recolour.h), what an own hair or eye colour recolours
	std::vector<naomi2::TexMask> masks;
	// (the textures the look shown now draws: forgotten once it's shown, then a few of its fields taken, so none
	// of the look before it's drawn in its last fields are among them)
	// (two textures' lumas' correlation: 1 the same light and shade. Over the pixels both show: a see-through one's
	// clear pixels hold any colour at all, Brad's spiky hair's)
	auto alike = [](const naomi2::TappedTex &a, const naomi2::TappedTex &b) {
		double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
		size_t n = 0;
		for (size_t i = 0; i < a.texels->size(); i++)
		{
			const uint32_t ca = (*a.texels)[i], cb = (*b.texels)[i];
			if (ca >> 24 == 0 || cb >> 24 == 0) continue;
			auto y = [](uint32_t c) { return 0.299 * (c & 255) + 0.587 * (c >> 8 & 255) + 0.114 * (c >> 16 & 255); };
			const double x = y(ca), z = y(cb);
			sa += x, sb += z, saa += x * x, sbb += z * z, sab += x * z, n++;
		}
		if (n < 16) return 0.0;
		const double va = saa - sa * sa / double(n), vb = sbb - sb * sb / double(n);
		return va <= 0 || vb <= 0 ? 0.0 : (sab - sa * sb / double(n)) / std::sqrt(va * vb);
	};
	auto choice = [&](int count, auto set, auto &dest) {
		std::vector<std::vector<uint32_t>> pics(static_cast<size_t>(count));
		std::vector<std::unordered_map<uint64_t, naomi2::TappedTex>> texs(static_cast<size_t>(count));
		for (int v = 1; v < count; v++)
		{
			Vf4Look l = base;
			set(l, v);
			if (!shot(l, pics[size_t(v)])) return false;
			texs[size_t(v)] = drawn();
		}
		if (!shot(base, pics[0])) return false;
		texs[0] = drawn();
		// (the preview held meanwhile: working the masks out takes a while, and drawing on unwatched its pictures,
		// 30 MB each at this detail, pile up: gigabytes)
		pv_->hold(true);
		struct Unhold { vf4preview::Preview *p; ~Unhold() { p->hold(false); } } unhold{pv_.get()};
		// (each load puts textures where it likes: they're matched by what they hold, not where. A texture every value
		// draws alike is left alone; one value 1 draws is paired, for each value that hasn't it, with the same-sized one
		// that value draws and value 1 hasn't that's most alike: in light and shade (their lumas' correlation over 0.85)
		// or mostly the same pixels, the same picture, recoloured. A texture that's all hair changes every pixel, so
		// there the shading tells; a small eye's iris may change its shading too. As made is one of the values, so it
		// may draw value 1's own)
		auto contents = [](const std::unordered_map<uint64_t, naomi2::TappedTex> &m) {
			std::unordered_map<uint64_t, const naomi2::TappedTex *> c;
			for (const auto &kv : m) c[kv.second.content] = &kv.second;
			return c;
		};
		std::vector<std::unordered_map<uint64_t, const naomi2::TappedTex *>> by(static_cast<size_t>(count));
		for (int v = 0; v < count; v++) by[size_t(v)] = contents(texs[size_t(v)]);
		for (const auto &[c1, one] : by[1])
		{
			if (!one->texels || one->texels->empty()) continue;
			naomi2::TexMask m{c1, one->w, one->h, std::vector<uint8_t>(one->texels->size(), 0)};
			std::vector<uint8_t> times(one->texels->size(), 0);   // (the values it changes in)
			int paired = 0, guessed = 0;   // (guessed: values with no texture alike enough, below)
			for (int v = 0; v < count; v++)
			{
				if (v == 1 || by[size_t(v)].count(c1)) continue;
				// (the only one of its size and kind each side has: the pair, however much it changes, Goh's small irises)
				auto kind = [&](const naomi2::TappedTex &t, const naomi2::TappedTex &u) { return t.w == u.w && t.h == u.h && t.tcw >> 27 == u.tcw >> 27; };
				auto only = [&](int a, int b, const naomi2::TappedTex &t) {
					const naomi2::TappedTex *found = nullptr;
					for (const auto &[c, u] : by[size_t(a)])
						if (!by[size_t(b)].count(c) && kind(*u, t)) { if (found) return (const naomi2::TappedTex *)nullptr; found = u; }
					return found;
				};
				const naomi2::TappedTex *best = nullptr;
				if (const naomi2::TappedTex *o = only(v, 1, *one); o && only(1, v, *one) == one) best = o;
				const bool sole = best != nullptr;
				double best_r = 0, near_r = -2;
				const naomi2::TappedTex *nearest = nullptr;   // (failing that: the most alike, whatever its score)
				for (const auto &[c, t] : by[size_t(v)])
				{
					if (sole) break;
					if (by[1].count(c) || t->w != one->w || t->h != one->h || t->texels->size() != one->texels->size() || t->tcw >> 27 != one->tcw >> 27) continue;
					size_t same = 0;
					for (size_t i = 0; i < t->texels->size(); i++) same += diff((*t->texels)[i], (*one->texels)[i]) <= TEXEL_CHANGED;
					const double r = alike(*t, *one), f = double(same) / double(t->texels->size());
					if ((r > 0.85 || f >= 0.5) && r + f > best_r) best_r = r + f, best = t;   // (alike in shading, or mostly the same)
					if (r + f > near_r) near_r = r + f, nearest = t;
				}
				// (none alike enough, but one of its kind that value draws and value 1 doesn't: below)
				if (!best && nearest) { guessed++; continue; }
				if (!best) continue;
				paired++;
				for (size_t i = 0; i < one->texels->size(); i++) times[i] += diff((*best->texels)[i], (*one->texels)[i]) > TEXEL_CHANGED;
			}
			// (no value alike enough, yet every other value draws one of its kind in its place: a texture that's all hair,
			// each value's own painting of it, several of one kind (Pai's bun, an item: three), black hair with hardly
			// any shading to correlate. Only value 1 draws it, so all of it that shows is the part's. A texture of a
			// moment, a blink, hasn't one in every value)
			if (!paired && guessed && guessed == count - 1)
			{
				size_t n = 0;
				for (size_t i = 0; i < m.bits.size(); i++) if ((*one->texels)[i] >> 24) m.bits[i] = 1, n++;
				const bool known = std::any_of(masks.begin(), masks.end(), [&m](const naomi2::TexMask &k) { return k.content == m.content; });
				if (n >= 16 && !known) masks.push_back(std::move(m));
				continue;
			}
			// (a pixel the part's: changed in every value paired, hair or iris; one only some change is the VQ's noise
			// or a touch of make-up (Sarah's lips). And not alone: two or more of its 8 neighbours changed too)
			size_t n = 0;
			const int W = int(one->w), Hh = int(one->h);
			for (int y = 0; paired && y < Hh; y++)
				for (int x = 0; x < W; x++)
				{
					if (times[size_t(y * W + x)] != paired) continue;
					int near = 0;
					for (int dy = -1; dy <= 1; dy++)
						for (int dx = -1; dx <= 1; dx++)
							if ((dx || dy) && x + dx >= 0 && x + dx < W && y + dy >= 0 && y + dy < Hh) near += times[size_t((y + dy) * W + x + dx)] == paired;
					if (near >= 2) m.bits[size_t(y * W + x)] = 1, n++;
				}
			// (nor in a small patch, touching corners counted: under 1/800 of the texture's pixels, 20 at the least. A
			// hair or an iris is more; the highlight on Sarah's lips, that her every hair value changes, is less)
			{
				std::vector<int> stack, patch;
				std::vector<uint8_t> seen(m.bits.size(), 0);
				for (size_t s0 = 0; s0 < m.bits.size(); s0++)
				{
					if (!m.bits[s0] || seen[s0]) continue;
					patch.clear();
					stack.assign(1, int(s0));
					seen[s0] = 1;
					while (!stack.empty())
					{
						const int p = stack.back();
						stack.pop_back();
						patch.push_back(p);
						const int px = p % W, py = p / W;
						for (int dy = -1; dy <= 1; dy++)
							for (int dx = -1; dx <= 1; dx++)
							{
								const int qx = px + dx, qy = py + dy;
								if (qx < 0 || qx >= W || qy < 0 || qy >= Hh) continue;
								const size_t q = size_t(qy * W + qx);
								if (m.bits[q] && !seen[q]) seen[q] = 1, stack.push_back(int(q));
							}
					}
					if (patch.size() < std::max<size_t>(20, m.bits.size() / 800))
						for (int p : patch) m.bits[size_t(p)] = 0, n--;
				}
			}
			// (a few: the VQ's own noise; kept from each view tried, a texture drawn in one maybe not in another)
			const bool known = std::any_of(masks.begin(), masks.end(), [&m](const naomi2::TexMask &k) { return k.content == m.content; });
			if (paired && n >= 16 && !known) masks.push_back(std::move(m));
		}
		std::vector<uint8_t> mask(pics[0].size(), 0);
		for (int v = 1; v < count; v++)
		{
			if (pics[size_t(v)].size() != pics[0].size()) return false;
			for (size_t i = 0; i < pics[0].size(); i++)
				if (diff(pics[size_t(v)][i], pics[0][i]) > CHANGED) mask[i] = 1;
		}
		for (int v = 0; v < count; v++) dest[size_t(v)] = mean(pics[size_t(v)], mask, 1, 12);
		return true;
	};
	if (!hair_eyes_) return true;   // (none on the first VF4: left -1)
	if (!under)   // (the colors for the chips now, the hair and eyes to come)
	{
		{
			std::lock_guard<std::mutex> g(m_);
			Set &p = sets_[fighter * 2 + costume];
			p = out;
			p.partial = true;
		}
		tell_made(fighter * 2 + costume, out);
		done_++;
	}
	// (each from in front, else from either side, the first that sees them change: a fighter's eyes show best from one
	// side or another, under a fringe or a headband)
	auto seen = [](const auto &a) { for (int32_t v : a) if (v >= 0) return true; return false; };
	auto from_any = [&](int count, auto set, auto &dest) {
		for (const float yaw : {90.0f, 70.0f, 130.0f})
		{
			pv_->camera(yaw, 2.8f, 0);
			if (!choice(count, set, dest)) return false;
			if (seen(dest)) break;
		}
		return true;
	};
	pv_->detail(5);
	pv_->tap(true);
	// (with an item: bare's masks known already, so only the item's own come new)
	masks = under ? out.masks[0] : std::vector<naomi2::TexMask>{};
	bool ok = from_any(3, [](Vf4Look &l, int v) { l.hair = uint8_t(v); }, out.hair);
	out.masks[0] = masks;
	masks = under ? out.masks[1] : std::vector<naomi2::TexMask>{};
	ok = ok && from_any(4, [](Vf4Look &l, int v) { l.eye = uint8_t(v); }, out.eyes);
	out.masks[1] = masks;
	pv_->tap(false);
	pv_->detail(1);
	pv_->camera(70, 2.8f, 0);
	return ok;
}

} // namespace swatches
