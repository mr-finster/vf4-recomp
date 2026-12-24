// A match's boot made ahead, on a board of its own and its own thread (24 Dec): the game's start, unseen, that a match
// begins with (Adapter::begin) took the window's thread 18 s on a tester's 2012 processor, 4 s here. The lobby gives a new
// pair 25 s, the guest's boot and then the host's, so theirs ran out: the match void, the window not answering. A room's
// holder waiting alone has it made meanwhile; the match then loads it (Adapter::keep_boot), as it does one kept from before
#pragma once
#include "vf4_netplay.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vf4net {

class BootAhead
{
public:
	~BootAhead() { stop(); }
	// One boot started (any before it let go): the game's zip, the BIOS every online board has, the match's blob, and
	// whether a card's in the match
	void start(const std::string &zip, const std::vector<uint8_t> &bios, std::vector<uint8_t> blob, bool cards);
	void stop();   // (within a field)
	uint64_t key() const { return want; }           // (the boot under way or made: 0 none)
	bool running() const { return on.load(); }
	bool take(std::vector<uint8_t> &state);         // (made: its state, once)
	double seconds() const { return took; }

private:
	std::thread th;
	std::atomic<bool> on{false}, quit{false};
	std::mutex m;
	std::vector<uint8_t> made;
	uint64_t want = 0;
	double took = 0;
};

} // namespace vf4net
