// A crash's report in the log (Windows: the exception, where, and the stack, as addresses in the program to look up in
// its build's unstripped copy; an abort or std::terminate too. Linux: the signal and where, and an exit() that isn't
// the game quitting). Elsewhere it does nothing.
#pragma once
void crash_log_install();
void crash_log_again();   // (ours put back in front: a graphics driver may have set its own since, taking a crash's report)
// The log's file written by a thread of its own (Windows): the C library there writes stderr a character at a time, each a
// write to the drive, by whichever thread says something, the game's (holding the lock the picture's thread needs) and
// the picture's own among them, and a drive that kept one waiting held the picture and the sound up. What's said now goes
// to a pipe in memory, and this thread writes it to the file. Called once, with stderr on the log's file already.
void log_off_thread();
// A line for the log in one write (the lines said while playing: the counts, the memory, a hitch), not one a character
#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
void log_say(const char *format, ...);
void log_drain();   // (all that's been said is in the file, or 2 s have gone: before the program ends or the file's copied)
void crash_log_quit_done();   // (the game has quit: an exit after this is its own)
