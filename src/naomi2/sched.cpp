#include "sched.h"

#include <algorithm>

namespace naomi2 {

namespace {
constexpr int SLICE = Scheduler::SLICE;
constexpr int MAIN_CLOCK = 200000000;
} // namespace

void Scheduler::reset()
{
	ffb = 0;
	next = 0;
	for (Event &e : ev)
		e.start = e.end = -1;
}

// Pick the event due soonest; a tie goes to the one earlier in the list
void Scheduler::ffts()
{
	uint32_t diff = 0xFFFFFFFF;
	int slot = -1;
	uint32_t now = now32();
	for (int i = 0; i < S_COUNT; i++)
	{
		uint32_t remaining = ev[i].end != -1 ? (uint32_t)(ev[i].end - (int32_t)now) : 0xFFFFFFFF;
		if (remaining < diff)
		{
			slot = i;
			diff = remaining;
		}
	}
	ffb -= next;
	next = slot != -1 ? (int32_t)diff : MAIN_CLOCK;
	ffb += next;
}

void Scheduler::request(Slot s, int cycles)
{
	Event &e = ev[s];
	e.start = (int32_t)now32();
	if (cycles == -1)
		e.end = -1;
	else
	{
		e.end = e.start + cycles;
		if (e.end == -1)
			e.end++;
	}
	ffts();
}

void Scheduler::tick(int cycles)
{
	uint32_t fztime = now32() - cycles;
	for (int i = 0; i < S_COUNT; i++)
	{
		Event &e = ev[i];
		int remaining = e.end != -1 ? (int)(uint32_t)(e.end - (int32_t)fztime) : -1;
		if (remaining < 0 || remaining > cycles)
			continue;
		int remain = e.end - e.start;
		int elapsed = (int)(now32() - (uint32_t)e.start);
		e.start = (int32_t)now32();
		int jitter = elapsed - remain;
		e.end = -1;
		int re = e.cb ? e.cb(remain, jitter) : 0;
		if (re > 0)
			request((Slot)i, std::max(0, re - jitter));
	}
	ffts();
}

void Scheduler::slice_end()
{
	next -= SLICE;
	if (next < 0)
		tick(SLICE);
}

} // namespace naomi2
