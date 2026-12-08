#include "games.h"
#include "../naomi2/gdrom.h"

#include <cstdio>

namespace games {

namespace {
bool exists(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	fclose(f);
	return true;
}
} // namespace

const std::vector<Version> &all()
{
	static const std::vector<Version> v = {
		{"vf4evoct", "Virtua Fighter 4 Evolution", false},
		{"vf4evo", "Virtua Fighter 4 Evolution (GD-ROM)", true},
		{"vf4tuned", "Virtua Fighter 4 Final Tuned", true},
		{"vf4cart", "Virtua Fighter 4", false},
		{"vf4", "Virtua Fighter 4 (GD-ROM)", true},
	};
	return v;
}

const Version *find(const std::string &set)
{
	for (const Version &v : all())
		if (set == v.set) return &v;
	return nullptr;
}

std::string set_of(const std::string &zip)
{
	size_t slash = zip.find_last_of("/\\");
	std::string s = zip.substr(slash == std::string::npos ? 0 : slash + 1);
	if (s.size() > 4 && (s.compare(s.size() - 4, 4, ".zip") == 0 || s.compare(s.size() - 4, 4, ".ZIP") == 0))
		s.resize(s.size() - 4);
	return s;
}

std::string folder_of(const std::string &path)
{
	size_t slash = path.find_last_of("/\\");
	return slash == std::string::npos ? std::string("./") : path.substr(0, slash + 1);
}

Where check(const std::string &zip, const Version *&v)
{
	v = find(set_of(zip));
	Where w;
	if (!v) { w.why = Where::NOT_A_SET; w.file = set_of(zip) + ".zip"; return w; }
	if (!exists(zip)) { w.why = Where::NOT_FOUND; w.file = std::string(v->set) + ".zip"; return w; }
	if (!exists(folder_of(zip) + "naomi2.zip")) { w.why = Where::NO_BIOS; w.file = "naomi2.zip"; return w; }
	if (v->disc && naomi2::gdrom_disc_path(zip).empty()) { w.why = Where::NO_DISC; w.file = naomi2::gdrom_disc_name(zip); return w; }
	w.zip = zip;
	w.why = Where::FOUND;
	return w;
}

Where locate(const Version &v, const std::vector<std::string> &folders, const std::string &added)
{
	Where first;   // (the first reason one found isn't playable, said if none is)
	bool seen = false;
	auto try_zip = [&](const std::string &zip) {
		if (!exists(zip)) return false;
		const Version *got = nullptr;
		Where w = check(zip, got);
		if (w.ok()) { first = w; return true; }
		if (!seen) first = w, seen = true;
		return false;
	};
	if (!added.empty() && try_zip(added)) return first;
	for (std::string f : folders)
	{
		if (f.empty()) continue;
		if (f.back() != '/') f += '/';
		if (try_zip(f + v.set + ".zip")) return first;
	}
	if (!seen) { first.why = Where::NOT_FOUND; first.file = std::string(v.set) + ".zip"; }
	return first;
}

} // namespace games
