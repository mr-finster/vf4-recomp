// The files the game keeps for the player (settings, Customize's looks, ranks and items, the machine's battery RAM),
// opened to read. One that's there but can't be opened, held by a virus scanner or a sync tool (OneDrive) as the game
// starts, is waited for: two seconds a file, four in all. Still held, it's marked unread, and nothing is saved over it this
// run: what the game would write is a new player's, over all this one has. (Seen in 1.0.1 on Windows and a Mac:
// settings.ini held as the game started, and back at the defaults when it ended.)
#pragma once

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace kept {
struct State
{
	std::mutex m;
	std::set<std::string> unread;
	int waits_left = 80;
	bool logging = false;
	std::string said;   // (before the log is open)
};
inline State &state()
{
	static State s;
	return s;
}

inline void say(const std::string &l)
{
	State &s = state();
	std::lock_guard<std::mutex> g(s.m);
	if (s.logging) fprintf(stderr, "%s\n", l.c_str()); else s.said += l + "\n";
}
// The settings, the looks and the ranks are read before the log's file is open: what was said of them, said now
inline void log_is_open()
{
	State &s = state();
	std::lock_guard<std::mutex> g(s.m);
	s.logging = true;
	fputs(s.said.c_str(), stderr);
	s.said.clear();
}

// Not there at all: not one that's there and held
inline bool missing(const std::string &path)
{
	if (FILE *f = fopen(path.c_str(), "rb")) { fclose(f); return false; }
	return errno == ENOENT || errno == ENOTDIR;
}

// It couldn't be read this run: not to be saved over
inline bool unread(const std::string &path)
{
	State &s = state();
	std::lock_guard<std::mutex> g(s.m);
	return s.unread.count(path) != 0;
}

// Not to be saved over; true if it wasn't said yet
inline bool leave(const std::string &path)
{
	State &s = state();
	std::lock_guard<std::mutex> g(s.m);
	return s.unread.insert(path).second;
}

inline void mark_unread(const std::string &path, const char *why)
{
	if (leave(path)) say(path + " is there but couldn't be read (" + why + "): this run goes without it, and nothing is saved over it");
}

// Opened, or null: not there (a first start), or marked unread
inline FILE *open(const std::string &path, const char *mode)
{
	for (int i = 0;; i++)
	{
		if (FILE *f = fopen(path.c_str(), mode))
		{
			if (i) say(path + " was held by another program: read after " + std::to_string(i * 50) + " ms");
			return f;
		}
		const int e = errno;
		if (e == ENOENT || e == ENOTDIR) return nullptr;
		State &s = state();
		bool wait = false;
		{
			std::lock_guard<std::mutex> g(s.m);
			if (i < 40 && s.waits_left > 0) s.waits_left--, wait = true;
		}
		if (!wait) { mark_unread(path, strerror(e)); return nullptr; }
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
}

// After the last read, before it's closed: a read that failed part of the way (a file a sync tool couldn't fetch)
inline void check(FILE *f, const std::string &path)
{
	if (ferror(f)) mark_unread(path, "a read failed");
}
} // namespace kept
