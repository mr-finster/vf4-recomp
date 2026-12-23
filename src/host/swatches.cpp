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
// (only of what's measured: a set with just one half of it made leaves what was told of the other as it is)
void tell_made(int key, const Set &s)
{
	if (!s.making) for (int k = 0; k < 4; k++) naomi2::vf4_custom_made(key / 2, key % 2, k, s.colour[size_t(k)][0]);
	for (int p = 0; p < 2 && s.hair_made; p++)   // (bare's and each item's measured, once each: a texture's matched by what it holds)
	{
		std::vector<naomi2::TexMask> all = s.masks[size_t(p)];
		for (const auto &[at, m] : s.under)
			for (const naomi2::TexMask &x : m[size_t(p)])
				if (std::none_of(all.begin(), all.end(), [&x](const naomi2::TexMask &k) { return k.content == x.content; })) all.push_back(x);
		naomi2::vf4_custom_masks(key / 2, key % 2, p, std::move(all));
	}
	if (!s.making) for (int p = 2; p < 6; p++) naomi2::vf4_custom_masks(key / 2, key % 2, p, s.masks[size_t(p)]);   // (the colors' parts')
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
	std::vector<naomi2::TexMask> *soft_for = nullptr;   // (the mask a "soft" line's weights are for: the one just read)
	size_t soft_at = 0;
	for (size_t at = 0; at < text.size();)
	{
		const size_t nl = std::min(text.find('\n', at), text.size());
		const std::string ln = text.substr(at, nl - at);
		at = nl + 1;
		const char *line = ln.c_str();
		if (sscanf(line, "swatches %d", &format) == 1) continue;
		// (7's read too, and kept till each is measured again: own colors are drawn by the masks, so a match after an update
		// had none of them till Customize had been opened on every fighter)
		if (format != FORMAT && format != FORMAT_BEFORE && format != FORMAT_HAIR) break;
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
			auto &to = last_under < 0 ? sets_[last].masks[size_t(p)] : sets_[last].under[last_under][size_t(p)];
			to.push_back(std::move(m));
			soft_for = &to, soft_at = to.size() - 1;
			continue;
		}
		if (strncmp(line, "soft", 4) == 0)   // (the weights of the mask on the line before)
		{
			if (!soft_for || soft_at >= soft_for->size()) continue;
			std::vector<uint8_t> &bits = (*soft_for)[soft_at].bits;
			soft_for = nullptr;
			size_t i = 0;
			auto next = [&] { while (i < bits.size() && !bits[i]) i++; return i < bits.size(); };
			for (const char *q = line + 4; *q;)
			{
				while (*q == ' ') q++;
				if (*q == 'x')
				{
					for (q++; isxdigit((unsigned char)*q); q++)
						if (next()) bits[i++] = uint8_t(std::clamp(int(*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10), 1, 15) * 17);
				}
				else
				{
					char *e;
					const unsigned long run = strtoul(q, &e, 10);
					if (e == q) break;
					for (unsigned long k = 0; k < run && next(); k++) i++;
					q = e;
				}
			}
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
		s.old = format == FORMAT_BEFORE;
		s.hair_made = hair_eyes_;
		s.partial = s.making = format == FORMAT_HAIR;   // (its colors still to come)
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
		if (it != sets_.end() && made(key)) { out = it->second; return true; }
		// (a partial one, its colors or its hair and eyes only, shown meanwhile: made whole if it isn't being now, say it was left)
		rest_ = now_ = false;     // (Customize is looked at again: the board kept)
		if (job_ == key && job_at_ == ALL) kind_ = 0;   // (in hand: worn()'s, it's the shown one's now)
		else
		{
			asked_.assign(1, key);   // (the one on the screen now alone: one passed on the way to it is made when it's looked at again)
			static const bool none = getenv("VF4PLAY_TEST_NO_SWATCHES") != nullptr;   // (tests: Customize without this board's work beside it)
			if (none) return false;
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
			rest_ = now_ = false;
		}
		while (asked_under_.size() > 8) asked_under_.pop_back();
		if (asked && !th_.joinable()) th_ = std::thread([this] { run(); });
	}
	if (asked) cv_.notify_all();
	return all;
}

void Book::hair_first(int fighter, int costume, bool yes)
{
	static const bool colours_first = getenv("VF4PLAY_TEST_COLORS_FIRST") != nullptr;   // (tests: with everything else, as before 20 Dec)
	std::lock_guard<std::mutex> g(m_);
	own_hair_ = yes && hair_eyes_ && !colours_first ? fighter * 2 + (costume & 1) : -1;
}

void Book::worn(std::vector<std::pair<int, int>> needs, bool spare)
{
	{
		std::lock_guard<std::mutex> g(m_);
		static const bool none = getenv("VF4PLAY_TEST_NO_KEEP") != nullptr;   // (tests: as before 20 Dec, dropped as Customize closes)
		worn_ = std::move(needs);
		if (none) worn_.clear();
		// (the first VF4 has no hair or eye colors to measure, nor items' masks)
		if (!hair_eyes_) worn_.erase(std::remove_if(worn_.begin(), worn_.end(), [](const auto &n) { return n.second != ALL; }), worn_.end());
		spare_ = spare;
		if (spare_ && next_worn().first >= 0 && !th_.joinable()) th_ = std::thread([this] { run(); });
	}
	cv_.notify_all();
}

void Book::background(std::vector<int> keys, std::vector<std::pair<int, int>> unders)
{
	{
		std::lock_guard<std::mutex> g(m_);
		later_.assign(keys.begin(), keys.end());
		later_under_.clear();
		stopped_ = keys.empty() && unders.empty();   // (and the background's piece in hand left)
		if (!stopped_) rest_ = now_ = false;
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
		rest_ = now_ = false;   // (wanted again)
		if (warm_) return;
		// (every fighter's swatches in the file already: nothing for a board to make, none booted for it. Asked for
		// something after all, an item's masks, the worker boots one then)
		bool all = true;
		// (Dural left out, 15 Dec: Customize has none of hers, so this was never true and a board booted for nothing)
		for (int k = 0; k < naomi2::VF4_FIGHTERS * 2 && all; k++) all = k / 2 == 13 || made(k);
		if (all) return;
		warm_ = true;
		if (!th_.joinable()) th_ = std::thread([this] { run(); });
	}
	cv_.notify_all();
}

bool Book::all_made()
{
	std::lock_guard<std::mutex> g(m_);
	for (int k = 0; k < naomi2::VF4_FIGHTERS * 2; k++)
		if (!made(k) && k / 2 != 13) return false;   // (Dural: Customize has none of hers)
	return true;
}

bool Book::made(int key) const
{
	const auto it = sets_.find(key);
	return it != sets_.end() && !it->second.partial && !it->second.old;
}

bool Book::hair_known(int key) const
{
	const auto it = sets_.find(key);
	return !hair_eyes_ || (it != sets_.end() && it->second.hair_made);
}

bool Book::known(int key, int at) const
{
	if (at == HAIR) return hair_known(key);
	const auto it = sets_.find(key);
	if (it == sets_.end()) return false;
	return at == ALL ? !it->second.making : it->second.under.count(at) != 0;   // (ALL: its colors there, a format 7 file's too)
}

bool Book::wants_hair(int key) const { return key >= 0 && own_hair_ == key && !hair_known(key); }

bool Book::needed(int key, int at) const
{
	return spare_ && std::find(worn_.begin(), worn_.end(), std::make_pair(key, at)) != worn_.end();
}

std::pair<int, int> Book::next_worn() const
{
	for (auto [key, at] : worn_)
	{
		if (at >= 0 && !hair_known(key)) at = HAIR;   // (an item's masks are told apart from the fighter's own)
		if (!known(key, at) && std::find(failed_.begin(), failed_.end(), std::make_pair(key, at)) == failed_.end()) return {key, at};
	}
	return {-1, ALL};
}

void Book::rest(bool now)
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (!th_.joinable() || (rest_ && (now_ || !now))) return;
		rest_ = true;
		// (now: Customize closed or a match starting. What was asked for is dropped too, the piece in hand left: asked
		// again when Customize is next shown. What a look worn needs of it isn't lost: worn()'s)
		if (now) now_ = true, asked_.clear(), asked_under_.clear(), later_.clear(), later_under_.clear(), own_hair_ = -1;
	}
	cv_.notify_all();
}

bool Book::urgent() const
{
	if (kind_ == 3) return !spare_ || !asked_.empty() || !asked_under_.empty();   // (worn()'s: a match, or Customize open again)
	// (rest(true): whatever's in hand left, but what a look worn needs of it; its colors for its hair, if that's needed too)
	if (now_ && job_at_ == ALL && !job_hair_ && needed(job_, HAIR) && !hair_known(job_)) return true;
	if (now_) return !(needed(job_, job_at_) || (job_hair_ && needed(job_, HAIR)));
	// (the shown fighter's colors in hand, and a hair or eye color of the player's own picked since: that first, a few
	// seconds. Waited for, it showed when all the colors were made, 20 s, and in no fight if Customize was left before)
	if (job_ == shown_ && job_at_ == ALL && !job_hair_ && wants_hair(job_)) return true;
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
	// (those still as format 7 had them under its own number after the rest, and last those with only their hair and eyes
	// measured, none of their colors: 22 Dec, so an own hair color isn't lost with the program closed before the colors)
	auto section = [](const Set &s) { return s.partial ? s.hair_made && s.making ? FORMAT_HAIR : 0 : s.old ? FORMAT_BEFORE : FORMAT; };
	for (const int form : {FORMAT, FORMAT_BEFORE, FORMAT_HAIR})
	{
	if (form != FORMAT && std::none_of(all.begin(), all.end(), [&](const auto &a) { return section(a.second) == form; })) continue;
	fprintf(f, "swatches %d\n", form);
	if (colours_ != 16) fprintf(f, "colours %d\n", colours_);
	for (const auto &[key, s] : all)
	{
		if (section(s) != form) continue;
		fprintf(f, "%d %d", key / 2, key % 2);
		for (const auto &part : s.colour) for (int v = 0; v < colours_; v++) put(form == FORMAT_HAIR ? -1 : part[size_t(v)]);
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
					// (its weights, if it has any: "soft", then along the mask's pixels in order a number, that many whole,
					// or x and a hex digit a weighted pixel, 1 to f: TexMask::bits 17 a step)
					if (std::any_of(m.bits.begin(), m.bits.end(), [](uint8_t b) { return b > 1; }))
					{
						fprintf(f, "soft");
						size_t whole = 0;
						bool in_soft = false;
						for (uint8_t b : m.bits)
						{
							if (!b) continue;
							if (b == 1) { whole++; in_soft = false; continue; }
							if (whole || !in_soft) { if (whole) fprintf(f, " %zu", whole); fprintf(f, " x"); whole = 0, in_soft = true; }
							fputc("0123456789abcdef"[std::clamp(int(b) / 17, 1, 15)], f);
						}
						fprintf(f, "\n");
					}
				}
		};
		masks(s.masks);
		for (const auto &[at, m] : s.under)
		{
			fprintf(f, "under %d %d %d %d\n", key / 2, key % 2, at / 256, at % 256);
			masks(m);
		}
	}
	}
	close_and_replace(f, tmp, path_);
}

void Book::run()
{
	vf4preview::background_priority();
	for (;;)
	{
		int key = -1, at = ALL;   // (at: ALL the swatches, HAIR the hair and eyes alone, else an item's masks, Set::under)
		std::unique_ptr<vf4preview::Preview> resting;   // (the board being let go: ended outside the lock)
		bool beside = false;     // (beside the game: gently)
		{
			std::unique_lock<std::mutex> g(m_);
			if (pv_) pv_->hold(true);   // (nothing to do: no work on its board)
			// (with a board and nothing to do: IDLE_S, then it's let go as rest() would. A board is a whole machine,
			// about 1.5 GB with its kept states and code, and once a fighter's swatches are in the file it has nothing
			// to make: it stood by for as long as Customize was open, 13 Dec. Asked again, it boots again)
			const auto work = [this] { return !asked_.empty() || !asked_under_.empty() || !later_.empty() || !later_under_.empty() || (spare_ && next_worn().first >= 0); };
			const auto busy = [&] { return quit_ || work() || (warm_ && !pv_) || (rest_ && pv_); };
			static const int IDLE_S = getenv("VF4PLAY_TEST_SWATCH_IDLE_S") ? atoi(getenv("VF4PLAY_TEST_SWATCH_IDLE_S")) : 4;
			static const bool kept = getenv("VF4PLAY_NO_REST") != nullptr;   // (the boards kept, as before 12 Dec: the memory check's canary)
			if (!pv_ || kept) cv_.wait(g, busy);
			else if (!cv_.wait_for(g, std::chrono::seconds(IDLE_S), busy)) rest_ = true, idle_ = true;
			if (quit_) return;
			// (rest(): the board let go, once what was asked for before it is done; anything asked for since keeps it)
			if (rest_ && !work()) rest_ = now_ = false, resting = std::move(pv_), warm_ = false;
			// what's next: the shown fighter's (the look on the screen), its hair and eyes and then its items' first if it has
			// a hair or eye color of the player's own, its swatches, its item masks; then the others asked for (fighters
			// passed on the way to it), newest first; then the background's; then what the looks worn need
			auto under_of = [](std::deque<Under> &q, const std::function<bool(const Under &)> &f) {
				return std::find_if(q.begin(), q.end(), f);
			};
			const auto mine = under_of(asked_under_, [this](const Under &u) { return u.key == shown_ && (u.at == HAIR || hair_known(u.key)); });
			const auto q = std::find(asked_.begin(), asked_.end(), shown_);
			// (an item's masks, the fighter's own hair and eyes before them: they're told apart from those)
			auto take = [&](std::deque<Under> &from) {
				const Under u = from.front();
				key = u.key, at = u.at == HAIR || hair_known(u.key) ? u.at : HAIR;
				if (at == u.at) from.pop_front();   // (else it waits its turn)
			};
			if (q != asked_.end() && wants_hair(shown_))
				key = shown_, at = HAIR, kind_ = 0;   // (its colors after: still asked for)
			else if (mine != asked_under_.end() && (own_hair_ == shown_ || q == asked_.end() || made(shown_)))
				key = mine->key, at = mine->at, kind_ = 0, asked_under_.erase(mine);
			else if (q != asked_.end() && !made(shown_))
				key = shown_, kind_ = 0, asked_.erase(q);
			else if (!asked_.empty())
			{
				key = asked_.front(), kind_ = key == shown_ ? 0 : 1;
				asked_.pop_front();
			}
			else if (!asked_under_.empty()) take(asked_under_), kind_ = key == shown_ ? 0 : 1;   // (likewise)
			else if (!later_under_.empty()) take(later_under_), kind_ = 2;
			else if (!later_.empty())
			{
				key = later_.front(), kind_ = 2;
				later_.pop_front();
			}
			else if (spare_ && !resting)
				if (const auto next = next_worn(); next.first >= 0) key = next.first, at = next.second, kind_ = 3, rest_ = true;   // (the board let go after them)
			if (key >= 0 && (at == ALL ? made(key) : known(key, at))) continue;
			left_ = job_hair_ = false;
			job_ = key, job_at_ = at;
			beside = kind_ == 3 || now_;
		}
		if (resting)
		{
			// (said before as well as after: rc4's logs of a game that froze stop where this would be, 14 Dec)
			fprintf(stderr, "swatches: letting the board go\n");
			resting.reset();
			fprintf(stderr, "swatches: the board let go, nothing asked of it%s\n", idle_ ? " for a while" : "");
			idle_ = false;
			continue;
		}
		if (!pv_)
		{
			fprintf(stderr, "swatches: a board started\n");
			auto pv = std::make_unique<vf4preview::Preview>();
			pv->gently(beside);
			pv->unpaced = true;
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
		bool colours = false, hair = true, had_colours = false;   // (what there is to measure of it)
		{
			std::lock_guard<std::mutex> g(m_);
			const auto it = sets_.find(key);
			if (at >= 0)
			{
				s.masks = it->second.masks;   // (bare's: an item's own are the ones besides)
				with.item[size_t(at / 256)] = uint8_t(at % 256);
			}
			else
			{
				if (it != sets_.end()) s = it->second;   // (what's known of it stays)
				had_colours = it != sets_.end() && !s.making;
				colours = at == ALL && (!had_colours || s.old);
				hair = hair_eyes_ && !s.hair_made;
			}
		}
		const bool ok = make(key / 2, key % 2, s, at >= 0 ? &with : nullptr, colours, hair);
		busy_ = false;
		if (!ok)
		{
			std::lock_guard<std::mutex> g(m_);
			job_ = -1;
			if (left_ && (now_ || kind_ == 3)) {}   // (left for a match, or Customize closed or open again: dropped. What a look worn needs of it is taken up again)
			else if (left_)   // (left for something asked for: its turn again later, where it was)
			{
				if (kind_ == 2) { if (stopped_) {} else if (at != ALL) later_under_.push_front({key, at}); else later_.push_front(key); }   // (stopped: dropped)
				else if (at != ALL) asked_under_.push_back({key, at});
				else asked_.push_back(key);
			}
			else   // (failed: its item masks, waiting on it, not tried again and again)
			{
				failed_.push_back({key, at});
				if (at == HAIR && own_hair_ == key) own_hair_ = -1;
				for (auto *q : {&asked_under_, &later_under_})
					q->erase(std::remove_if(q->begin(), q->end(), [key](const Under &u) { return u.key == key; }), q->end());
			}
			continue;
		}
		{
			std::lock_guard<std::mutex> g(m_);
			job_ = -1;
			beside = kind_ == 3 || now_;
			if (at < 0)
			{
				s.hair_made = hair_eyes_;
				s.old = s.old && !colours;
				s.partial = s.making = at == HAIR && !had_colours;   // (its hair and eyes alone: its colors still to come)
				sets_[key] = s;
			}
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
		fprintf(stderr, "swatches: fighter %d costume %d%s made in %.1f s%s\n", key / 2, key % 2,
		        at >= 0 ? (" (item " + std::to_string(at % 256) + (at / 256 ? " on the face" : " on the head") + ")").c_str() : at == HAIR ? "'s hair and eyes" : "",
		        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), beside ? ", beside the game" : "");
		tell_made(key, s);
		save();
		done_++;
	}
}

bool Book::make(int fighter, int costume, Set &out, const Vf4Look *under, bool colours, bool hair)
{
	using clk = std::chrono::steady_clock;
	const auto begun = clk::now();
	int w = 0, h = 0;
	bool gently = false;
	// a look's first picture (the same moment of the stance for every look, so only what the look changes differs)
	auto shot = [&](const Vf4Look &l, std::vector<uint32_t> &px) {
		const uint64_t gen = pv_->want(fighter, costume, l);
		static const bool log = getenv("VF4PLAY_TEST_LOG") != nullptr;
		const auto t0 = clk::now();
		for (;;)
		{
			{
				std::lock_guard<std::mutex> g(m_);
				if (quit_) return false;
				if (urgent()) { left_ = true; return false; }   // (asked for meanwhile: that first, this later)
				gently = now_ || kind_ == 3;
			}
			pv_->gently(gently);   // (beside the game: most of the time left to it)
			if (pv_->first_picture_of(gen, px, w, h))
			{
				// (tests: VF4PLAY_TEST_SWATCH_DUMP=folder: each look's picture, by its colours, hair and eyes)
				if (static const char *dump = getenv("VF4PLAY_TEST_SWATCH_DUMP"); dump)
				{
					static int nth = 0;
					char nm[600];
					snprintf(nm, sizeof nm, "%s/%03d-%d%d-%d.%d.%d.%d-h%d-e%d.ppm", dump, nth++, fighter, costume, l.colour[0], l.colour[1], l.colour[2], l.colour[3], l.hair, l.eye);
					if (FILE *f = fopen(nm, "wb")) { fprintf(f, "P6 %d %d 255\n", w, h); for (uint32_t c : px) { const uint8_t b[3] = {uint8_t(c), uint8_t(c >> 8), uint8_t(c >> 16)}; fwrite(b, 1, 3, f); } fclose(f); }
				}
				if (log) fprintf(stderr, "(test) swatches: a look's picture in %.0f ms\n", std::chrono::duration<double, std::milli>(clk::now() - t0).count());
				return true;
			}
			// (beside the game it has a third of the time, and the first picture has the board's boot before it)
			if (pv_->state() == vf4preview::Preview::State::failed || clk::now() - t0 > std::chrono::seconds(gently ? 150 : 40)) return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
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
		// (15 of them, a quarter of a second at the game's pace, which this board isn't held to; no longer than that)
		const uint32_t from = pv_->fields();
		// (beside the game it's held to a third of the time: as many fields, so longer)
		for (const auto until = clk::now() + std::chrono::milliseconds(gently ? 1500 : 250); pv_->fields() - from < 16 && clk::now() < until;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		std::unordered_map<uint64_t, naomi2::TappedTex> by;   // (by content: each load puts them where it likes)
		for (auto &kv : pv_->tapped()) by[kv.second.content] = kv.second;
		return by;
	};
	std::vector<uint32_t> bare, px;
	const Vf4Look base = under ? *under : Vf4Look{};   // (the look each value's drawn on)
	std::unordered_map<uint64_t, naomi2::TappedTex> bare_tex;
	std::vector<uint32_t> at_eight;   // (every part at value 8, or the last there is)
	const int EIGHT = std::min(8, colours_ - 1);
	if (colours)
	{
		// (every part at once first: one of the pictures wanted below, and the preview learns from it by when all four
		// parts' colours are made, so every one after is the short way, 0.15 s and not 0.33. And before the plain look:
		// after this fighter's hair and eyes that's what is shown already, and asked for again its picture would come
		// back as it is, five times as fine and from in front)
		Vf4Look l;
		for (auto &c : l.colour) c = uint8_t(EIGHT);
		if (!shot(l, at_eight)) return false;
		pv_->tap(true);
		const bool ok = shot(Vf4Look{}, bare);
		if (ok) bare_tex = drawn();
		pv_->tap(false);
		if (!ok) return false;
	}
	// (the colors: a fighter's own run only, an item's masks have the bare look's)
	auto colours_part = [&]() -> bool
	{
		for (auto &p : out.colour) p.fill(-1);   // (an older file's, or those a run left so far)
		for (int k = 0; k < 4; k++) out.masks[size_t(2 + k)].clear();
		// each color's part: the pixels that change with it alone (a pixel two change: the one that changes it most)
		std::vector<uint8_t> part(bare.size(), 255);
		std::vector<int> best(bare.size(), CHANGED);
		// (and its textures, Set::masks 2-5: the ones it alone changes. The game shifts a part's textures whole, a copy
		// in the same place, for each value; value 8 shifts them all, or failing that value 3)
		// (value 8's picture kept: the part's pixels, below, come from it too)
		std::array<std::vector<uint32_t>, 4> eight;
		std::vector<std::vector<uint32_t>> values(static_cast<size_t>(colours_));
		if (at_eight.size() != bare.size()) return false;
		values[size_t(EIGHT)] = std::move(at_eight);
		auto all_parts = [&](int v) {
			if (!values[size_t(v)].empty()) return true;
			Vf4Look l;
			for (auto &c : l.colour) c = uint8_t(v);
			return shot(l, values[size_t(v)]) && values[size_t(v)].size() == bare.size();
		};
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
					// (still drawn, a few of its pixels read otherwise: 99% of them exactly the same, one in 65,536 for Jacky's
					// face, so its contents' number another: not a recoloured copy, which changes far more. Taken for one, the
					// player's own colour went over all of it, his face dark blue under a near-black belt's (a tester, rc3);
					// hands, teeth and buckles too)
					auto still = [&](const naomi2::TappedTex &u) {
						if (u.w != t.w || u.h != t.h || !u.texels || u.texels->size() != t.texels->size()) return false;
						size_t differ = 0;
						for (size_t i = 0; i < t.texels->size(); i++) differ += (*u.texels)[i] != (*t.texels)[i];
						return differ * 100 <= t.texels->size();
					};
					if (std::any_of(now.begin(), now.end(), [&](const auto &kv) { return still(kv.second); })) continue;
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
		// (a pixel of a part's has another color from one value to the next. One that only moved, loose cloth a little
		// further on in its swing than in the plain look's picture, is the same in them all: left out. Averaged in, a
		// small part came out one grey for every value (Lei-Fei's shoes in the first VF4, a tester), and a color with
		// no effect showed a row of dots all alike instead of saying so (Sarah's second))
		// (the colors of the values there so far)
		auto colours_of = [&](Set &to) {
			std::vector<uint8_t> its = part;
			for (size_t i = 0; i < its.size(); i++)
			{
				if (its[i] == 255) continue;
				int most = 0;
				for (int v = 2; v < colours_; v++) if (!values[size_t(v)].empty()) most = std::max(most, diff(values[size_t(v)][i], values[1][i]));
				if (most <= CHANGED) its[i] = 255;
			}
			for (int k = 0; k < 4; k++)
			{
				to.colour[size_t(k)][0] = mean(bare, its, uint8_t(k));
				for (int v = 1; v < colours_; v++) if (!values[size_t(v)].empty()) to.colour[size_t(k)][size_t(v)] = mean(values[size_t(v)], its, uint8_t(k));
			}
		};
		for (int v = 1; v < colours_; v++)
		{
			if (!all_parts(v)) return false;
			if (v < 3 || v == colours_ - 1) continue;
			// (shown on the chips as they come, one after another, not all at the end; not over a set made before)
			Set so_far;
			colours_of(so_far);
			so_far.partial = so_far.making = true;
			so_far.hair = out.hair, so_far.eyes = out.eyes, so_far.masks[0] = out.masks[0], so_far.masks[1] = out.masks[1];   // (measured before them: kept)
			so_far.hair_made = out.hair_made, so_far.under = out.under;
			std::lock_guard<std::mutex> g(m_);
			const auto it = sets_.find(fighter * 2 + costume);
			if (it != sets_.end() && (!it->second.partial || !it->second.making)) continue;   // (one made, or one with all its colors: never one with fewer)
			sets_[fighter * 2 + costume] = std::move(so_far);
			done_++;
		}
		colours_of(out);
		return true;
	};
	// hair and eyes: the pixels any of their values change, averaged in each. Drawn 5 times as fine, and from in front:
	// from the side at 640 x 480 the eyes were a few pixels, too few to tell (Sarah's, Jeffry's and Lau's eye colors
	// showed "No effect here"; Lion's fringe hides his, so his do). The plain look taken again after the others (asked
	// for again straight away, the picture it already has would come back)
	// The textures each value draws are kept too (Preview::tap): those whose pixels differ from value 1's, where, are
	// the part's masks (recolour.h), what an own hair or eye colour recolours
	std::vector<naomi2::TexMask> masks;
	bool hair_now = false;   // (the part being measured is the hair: its dark edge joins its masks, below; an eye's pupil doesn't)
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
			std::vector<uint16_t> most(one->texels->size(), 0);   // (and the most it changes by, in any of them: the roots, below)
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
				for (size_t i = 0; i < one->texels->size(); i++)
				{
					const int d = diff((*best->texels)[i], (*one->texels)[i]);
					times[i] += d > TEXEL_CHANGED;
					most[i] = uint16_t(std::max<int>(most[i], d));
				}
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
				if (getenv("VF4PLAY_TEST_MASK_DUMP") && hair_now) fprintf(stderr, "mask %016llx %ux%u: GUESSED whole (no value alike), %zu shown, known %d\n", (unsigned long long)c1, one->w, one->h, n, int(known));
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
			// (and the part's darkest pixels at its edge, with it: a hairline's near-black is the same in every one of the
			// game's hair values, so it changed in none and stayed black under a bright colour of the player's own, specks
			// along the scalp and the fringe (a tester's purple Pai, 13 Dec). A pixel not the part's yet, seen, nearly
			// black or changed in some value, with three or more of its 8 neighbours the part's: twice, two pixels out at
			// the most, so brows and lashes a fringe doesn't touch stay as they are. VF4PLAY_NO_HAIR_EDGE=1: as before)
			static const bool no_edge = getenv("VF4PLAY_NO_HAIR_EDGE") != nullptr;
			for (int pass = 0; pass < 2 && hair_now && paired && n >= 16 && !no_edge; pass++)
			{
				std::vector<size_t> add;
				for (int y = 0; y < Hh; y++)
					for (int x = 0; x < W; x++)
					{
						const size_t i = size_t(y * W + x);
						const uint32_t c = (*one->texels)[i];
						if (m.bits[i] || !(c >> 24)) continue;
						const unsigned luma = (299 * (c & 255) + 587 * (c >> 8 & 255) + 114 * (c >> 16 & 255)) / 1000;
						if (luma >= 40 && !times[i]) continue;
						int near = 0;
						for (int dy = -1; dy <= 1; dy++)
							for (int dx = -1; dx <= 1; dx++)
								if ((dx || dy) && x + dx >= 0 && x + dx < W && y + dy >= 0 && y + dy < Hh) near += m.bits[size_t((y + dy) * W + x + dx)];
						if (near >= 3) add.push_back(i);
					}
				for (size_t i : add) m.bits[i] = 1, n++;
			}
			// (and the roots painted on the skin where the hair begins: they change in some of the game's values, not in
			// all (black to dark brown, hardly), so under an own colour they stayed the value-1 texture's dark brown, a
			// band along the forehead (the owner's purple Pai, 14 Dec). They fade into the skin, so they join as
			// weights, not whole: a pixel some value changes, in a patch that touches the part's own pixels (lips and
			// brows a value repaints don't), weighs what it changes by against the most the texture's pixels do (their
			// 90th percentile), in 15 steps (TexMask::bits 17 to 255). Then the holes: a pixel with five or more of its
			// 8 neighbours in takes their mean, twice (a root's dark line no value changes). VF4PLAY_NO_HAIR_ROOTS=1: without)
			static const bool no_roots = getenv("VF4PLAY_NO_HAIR_ROOTS") != nullptr;
			if (hair_now && paired && n >= 16 && !no_roots)
			{
				std::vector<uint16_t> ds;
				for (size_t i = 0; i < m.bits.size(); i++) if (m.bits[i] == 1) ds.push_back(most[i]);
				std::sort(ds.begin(), ds.end());
				const float ref = float(std::max<int>(ds.empty() ? 0 : ds[ds.size() * 9 / 10], TEXEL_CHANGED * 2));
				auto can = [&](size_t i) { return !m.bits[i] && times[i] && ((*one->texels)[i] >> 24); };
				std::vector<int> stack, patch;
				std::vector<uint8_t> seen(m.bits.size(), 0);
				for (size_t s0 = 0; s0 < m.bits.size(); s0++)
				{
					if (seen[s0] || !can(s0)) continue;
					patch.clear();
					stack.assign(1, int(s0));
					seen[s0] = 1;
					bool touches = false;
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
								if (m.bits[q] == 1) touches = true;
								else if (!seen[q] && can(q)) seen[q] = 1, stack.push_back(int(q));
							}
					}
					if (!touches) continue;
					for (int p : patch)
						if (const int q = int(std::lround(std::clamp(float(most[size_t(p)]) / ref, 0.0f, 1.0f) * 15)); q > 0) m.bits[size_t(p)] = uint8_t(q * 17);
				}
				for (int pass = 0; pass < 2; pass++)
				{
					std::vector<std::pair<size_t, uint8_t>> add;
					for (int y = 0; y < Hh; y++)
						for (int x = 0; x < W; x++)
						{
							const size_t i = size_t(y * W + x);
							if (m.bits[i] || !((*one->texels)[i] >> 24)) continue;
							int near = 0, sum = 0;
							for (int dy = -1; dy <= 1; dy++)
								for (int dx = -1; dx <= 1; dx++)
									if ((dx || dy) && x + dx >= 0 && x + dx < W && y + dy >= 0 && y + dy < Hh)
										if (const uint8_t b = m.bits[size_t((y + dy) * W + x + dx)]) near++, sum += b == 1 ? 255 : b;
							if (near >= 5) add.push_back({i, uint8_t(std::clamp((sum / near + 8) / 17, 1, 15) * 17)});
						}
					for (const auto &[i, b] : add) m.bits[i] = b;
				}
			}
			// (tests: VF4PLAY_TEST_MASK_DUMP=folder: each hair mask's texture, what its pixels change by at most and its
			// weights as pictures there, and a line of numbers)
			if (static const char *dump = getenv("VF4PLAY_TEST_MASK_DUMP"); dump && hair_now && paired && n >= 16)
			{
				std::vector<uint16_t> ds;
				size_t whole = 0, shown = 0;
				for (size_t i = 0; i < m.bits.size(); i++) { shown += ((*one->texels)[i] >> 24) != 0; if (m.bits[i] == 1) ds.push_back(most[i]), whole++; }
				std::sort(ds.begin(), ds.end());
				auto pc = [&](int q) { return ds.empty() ? 0 : int(ds[std::min(ds.size() - 1, ds.size() * size_t(q) / 100)]); };
				fprintf(stderr, "mask %016llx %ux%u: whole %zu of %zu shown (%.0f%%), paired %d, most's 10/25/50/75/90/99: %d %d %d %d %d %d\n", (unsigned long long)c1, one->w, one->h,
				        whole, shown, shown ? 100.0 * double(whole) / double(shown) : 0.0, paired, pc(10), pc(25), pc(50), pc(75), pc(90), pc(99));
				char nm[600];
				snprintf(nm, sizeof nm, "%s/%016llx.ppm", dump, (unsigned long long)c1);
				if (FILE *f = fopen(nm, "wb"))
				{
					fprintf(f, "P6 %d %d 255\n", W * 3, Hh);
					for (int y = 0; y < Hh; y++)
						for (int part = 0; part < 3; part++)
							for (int x = 0; x < W; x++)
							{
								const size_t i = size_t(y * W + x);
								const uint32_t c = (*one->texels)[i];
								uint8_t px[3];
								if (part == 0) px[0] = uint8_t(c), px[1] = uint8_t(c >> 8), px[2] = uint8_t(c >> 16);
								else if (part == 1) px[0] = px[1] = px[2] = uint8_t(std::min<int>(255, most[i] / 2));
								else px[0] = px[1] = px[2] = uint8_t(m.bits[i] == 1 ? 255 : m.bits[i]);
								fwrite(px, 1, 3, f);
							}
					fclose(f);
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
	auto hair_part = [&]() -> bool {
		pv_->detail(5);
		pv_->tap(true);
		// (with an item: bare's masks known already, so only the item's own come new)
		masks = under ? out.masks[0] : std::vector<naomi2::TexMask>{};
		hair_now = true;
		bool ok = from_any(3, [](Vf4Look &l, int v) { l.hair = uint8_t(v); }, out.hair);
		hair_now = false;
		out.masks[0] = masks;
		masks = under ? out.masks[1] : std::vector<naomi2::TexMask>{};
		ok = ok && from_any(4, [](Vf4Look &l, int v) { l.eye = uint8_t(v); }, out.eyes);
		out.masks[1] = masks;
		pv_->tap(false);
		pv_->detail(1);
		pv_->camera(70, 2.8f, 0);
		return ok;
	};
	// (a look with a hair or eye color of the player's own has its fighter's hair and eyes measured before this, a job of
	// their own (HAIR): the owner, 20 Dec, such a color on a fighter never opened before showed only when everything was
	// made, 20 s, the colors 16 of them and the hair and eyes the last 4)
	if (colours)
	{
		if (!colours_part()) return false;
		if (!hair) return true;   // (none on the first VF4, or measured already)
		out.partial = true, out.making = out.old = false;
		{
			std::lock_guard<std::mutex> g(m_);
			sets_[fighter * 2 + costume] = out;
		}
		tell_made(fighter * 2 + costume, out);
		done_++;
		fprintf(stderr, "swatches: fighter %d costume %d's colors in %.1f s, its hair and eyes to come\n", fighter, costume, std::chrono::duration<double>(clk::now() - begun).count());
	}
	if (!under)
	{
		std::lock_guard<std::mutex> g(m_);
		job_hair_ = true;
	}
	return hair_part();
}

} // namespace swatches
