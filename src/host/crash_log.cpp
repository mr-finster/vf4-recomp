// A crash's report in the log (crash_log.h)
#include "crash_log.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

void log_say(const char *format, ...)
{
	va_list a, b;
	va_start(a, format);
	va_copy(b, a);
	const int n = vsnprintf(nullptr, 0, format, a);
	va_end(a);
	if (n > 0)
	{
		std::string s(size_t(n) + 1, '\0');
		vsnprintf(s.data(), s.size(), format, b);
		fwrite(s.data(), 1, size_t(n), stderr);
	}
	va_end(b);
	// (tests, with VF4PLAY_TEST_LOG_DIRECT: a drive that keeps whoever says something waiting so long)
	static const char *const slow = getenv("VF4PLAY_TEST_LOG_DIRECT") ? getenv("VF4PLAY_TEST_SLOW_LOG_MS") : nullptr;
	if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(atoi(slow)));
}

#ifdef _WIN32
// Every fprintf one write, not one a character: MinGW's comes here (tools/win/build.sh's --wrap=__mingw_vfprintf; VF1-VF3's
// log_thread.h). A character at a time into the log's pipe, a line took 9 to 11 ms under Wine, 0.13 straight to the file
extern "C" __attribute__((used)) int __wrap___mingw_vfprintf(FILE *f, const char *format, va_list a)
{
	char b[1024];
	va_list again;
	va_copy(again, a);
	const int n = vsnprintf(b, sizeof b, format, a);
	if (n > 0 && size_t(n) < sizeof b) fwrite(b, 1, size_t(n), f);
	else if (n > 0)
	{
		std::string s(size_t(n) + 1, '\0');
		vsnprintf(s.data(), s.size(), format, again);
		fwrite(s.data(), 1, size_t(n), f);
	}
	va_end(again);
	return n;
}
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace {
int log_file = -1;            // (the log's own file: the pump's)
HANDLE log_pipe = nullptr;    // (the end it reads)
HANDLE log_told = nullptr;    // (set as it comes to a mark: log_drain's)
volatile LONG log_asked = 0, log_seen = 0;   // (marks put in, and come to)
constexpr char LOG_MARK = '\x01';

DWORD WINAPI log_pump(void *)
{
	static char in[65536], out[65536];
	const char *const slow = getenv("VF4PLAY_TEST_SLOW_LOG_MS");   // (tests: a drive that takes so long for each write)
	const DWORD slow_ms = slow ? DWORD(atoi(slow)) : 0;
	for (DWORD got = 0; ReadFile(log_pipe, in, sizeof in, &got, nullptr);)
	{
		int n = 0;
		LONG marks = 0;
		for (DWORD i = 0; i < got; i++)
			if (in[i] == LOG_MARK) marks++;
			else out[n++] = in[i];
		if (n)
		{
			// (a drive that kept a write waiting, said: before this thread each was the game's own wait, so a tester's log
			// shows whether their short freezes were these; issue 33)
			const auto t0 = std::chrono::steady_clock::now();
			if (slow_ms) Sleep(slow_ms);
			_write(log_file, out, unsigned(n));
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			static int said = 0;
			if (ms >= 15 && out[n - 1] == '\n' && said < 50)
			{
				said++;
				char b[96];
				const int k = snprintf(b, sizeof b, "log: the drive took %.0f ms to write the lines above (the game didn't wait)\n", ms);
				_write(log_file, b, unsigned(k));
			}
		}
		if (marks) InterlockedExchangeAdd(&log_seen, marks), SetEvent(log_told);
	}
	return 0;
}
// An address as the module it's in and the offset in it ("VirtuaFighter4.exe+0x1a2b3c")
void where(const char *what, DWORD64 pc)
{
	HMODULE m = nullptr;
	char name[MAX_PATH] = "?";
	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(pc), &m) && m)
	{
		GetModuleFileNameA(m, name, sizeof name);
		const char *base = name;
		for (const char *c = name; *c; c++) if (*c == '\\' || *c == '/') base = c + 1;
		fprintf(stderr, "crash:   %s %s+0x%llx\n", what, *base ? base : (m == GetModuleHandleA(nullptr) ? "VirtuaFighter4.exe" : "?"), (unsigned long long)(pc - DWORD64(reinterpret_cast<uintptr_t>(m))));
	}
	else
		fprintf(stderr, "crash:   %s 0x%llx (no module: the recompiled code's)\n", what, (unsigned long long)pc);
}

LONG WINAPI on_crash(EXCEPTION_POINTERS *e)
{
	static volatile LONG once = 0;
	if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
	const EXCEPTION_RECORD *r = e->ExceptionRecord;
	fprintf(stderr, "crash: exception 0x%08lx on thread %lu", r->ExceptionCode, GetCurrentThreadId());
	if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
		fprintf(stderr, " (%s 0x%llx)", r->ExceptionInformation[0] == 1 ? "writing" : r->ExceptionInformation[0] == 8 ? "running" : "reading",
		        (unsigned long long)r->ExceptionInformation[1]);
	fprintf(stderr, "\n");
	// the stack, from the crash's own registers: each frame's unwind data, a frame without any (the recompiled code's, a
	// leaf) taken as returning to the address at the top of its stack
	CONTEXT c = *e->ContextRecord;
	for (int i = 0; i < 40 && c.Rip; i++)
	{
		where(i ? "called from" : "at", c.Rip);
		DWORD64 image = 0;
		PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c.Rip, &image, nullptr);
		if (fn)
		{
			void *handler = nullptr;
			DWORD64 frame = 0;
			RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, fn, &c, &handler, &frame, nullptr);
		}
		else
		{
			if (IsBadReadPtr(reinterpret_cast<void *>(c.Rsp), 8)) break;
			c.Rip = *reinterpret_cast<DWORD64 *>(c.Rsp);
			c.Rsp += 8;
		}
	}
	fprintf(stderr, "crash: (the addresses: the build's unstripped VirtuaFighter4.exe, addr2line -f -C -e)\n");
	fflush(stderr);
	log_drain();
	return EXCEPTION_CONTINUE_SEARCH;
}

// The two crashes the filter above never sees, caught as they're first raised (rc3: a tester's log ended with no
// report at all). A stack that ran out leaves the filter no stack to run on: said here in a few bytes of it, by hand.
// A corrupted heap is ended by the system past every filter: its report made here. Nothing else is looked at (the
// recompiled code's own handled exceptions pass by).
LONG WINAPI on_first(EXCEPTION_POINTERS *e)
{
	const DWORD code = e->ExceptionRecord->ExceptionCode;
	if (code == EXCEPTION_STACK_OVERFLOW)
	{
		static char line[96] = "crash: the stack ran out on thread 0x00000000 at 0x0000000000000000\n";
		static volatile LONG once = 0;
		if (!InterlockedExchange(&once, 1))
		{
			static const char hex[] = "0123456789abcdef";
			DWORD t = GetCurrentThreadId();
			for (int i = 0; i < 8; i++) line[44 - i] = hex[(t >> (4 * i)) & 15];
			DWORD64 pc = e->ContextRecord->Rip;
			for (int i = 0; i < 16; i++) line[66 - i] = hex[(pc >> (4 * i)) & 15];
			_write(_fileno(stderr), line, 68);
			log_drain();
		}
	}
	else if (code == 0xC0000374)   // (STATUS_HEAP_CORRUPTION)
	{
		fprintf(stderr, "crash: the heap found corrupted (memory written past its end, or let go twice)\n");
		on_crash(e);
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

void on_abort(int)
{
	fprintf(stderr, "crash: abort (std::terminate or abort) on thread %lu\n", GetCurrentThreadId());
	CONTEXT c;
	RtlCaptureContext(&c);
	EXCEPTION_RECORD r{};
	r.ExceptionCode = 0xE0000001;
	EXCEPTION_POINTERS e{&r, &c};
	on_crash(&e);
	fflush(stderr);
	log_drain();
	_exit(3);
}
// (an exit() that isn't the game quitting, a library's or a driver's: said, as on Linux. 14 Dec, a GitHub report on
// rc4: the log stopped after Customize with no crash line, a kind of ending none of the handlers above sees)
volatile long quit_done = 0;
void on_exit_unasked()
{
	if (!quit_done) fprintf(stderr, "exit: the program ended without the game's own quit (an exit() of a library's or a driver's, or a start that failed)\n"), fflush(stderr);
}
} // namespace

void log_off_thread()
{
	if (getenv("VF4PLAY_TEST_LOG_DIRECT")) return;   // (tests: as before)
	int ends[2];
	const int file = _dup(_fileno(stderr));
	if (file < 0) return;
	if (_pipe(ends, 1 << 20, _O_BINARY | _O_NOINHERIT) != 0) { _close(file); return; }
	log_file = file;
	log_pipe = reinterpret_cast<HANDLE>(_get_osfhandle(ends[0]));
	log_told = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HANDLE t = log_told ? CreateThread(nullptr, 0, log_pump, nullptr, CREATE_SUSPENDED, nullptr) : nullptr;
	if (!t || _dup2(ends[1], _fileno(stderr)) != 0)   // (none: the log written as before)
	{
		if (t) TerminateThread(t, 0), CloseHandle(t);   // (never begun)
		_close(ends[0]), _close(ends[1]), _close(file);
		log_pipe = nullptr;
		return;
	}
	_close(ends[1]);
	_setmode(file, _O_TEXT);   // (its line ends as Windows' own, as before)
	ResumeThread(t);
	CloseHandle(t);
	atexit(log_drain);
}
void log_drain()
{
	if (!log_pipe) return;
	const LONG mine = InterlockedIncrement(&log_asked);   // (at least as many marks come to as were put in up to this one: all said before it is in the file)
	if (_write(_fileno(stderr), &LOG_MARK, 1) != 1) { InterlockedIncrement(&log_seen); return; }
	for (const ULONGLONG end = GetTickCount64() + 2000; log_seen - mine < 0 && GetTickCount64() < end;)
	{
		ResetEvent(log_told);
		if (log_seen - mine < 0) WaitForSingleObject(log_told, 50);
	}
}
void crash_log_install()
{
	atexit(on_exit_unasked);
	SetUnhandledExceptionFilter(on_crash);
	AddVectoredExceptionHandler(1, on_first);
	// (no vectored continue handler: it runs only for exceptions being continued, a handled one logged as a crash then
	// and the real one after it not at all)
	signal(SIGABRT, on_abort);
	std::set_terminate([] {   // (an uncaught exception: what it said first, as the runtime's own handler did)
		if (std::exception_ptr x = std::current_exception())
			try { std::rethrow_exception(x); }
			catch (const std::exception &ex) { fprintf(stderr, "crash: uncaught exception: %s\n", ex.what()); }
			catch (...) { fprintf(stderr, "crash: uncaught exception (not a std::exception)\n"); }
		on_abort(SIGABRT);
	});
}
void crash_log_again() { SetUnhandledExceptionFilter(on_crash); }
void crash_log_quit_done() { quit_done = 1; }
#elif defined(__linux__)
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <execinfo.h>
#include <initializer_list>
#include <unistd.h>

// Linux: a signal that ends the program (a bad address, an illegal instruction, an abort) said in the log with where
// it was, as addresses in the program ("./VirtuaFighter4(+0x1a2b3c)") to look up in its build's unstripped copy; then
// the signal again, the system's own way (its "Segmentation fault", a core dump). And an exit() that isn't the game
// quitting (a library's, a driver's) said too: a tester's Customize ended the game with nothing in the log or the
// terminal (14 Dec).
namespace {
volatile sig_atomic_t quit_done = 0;
void say(const char *t) { (void)!write(2, t, strlen(t)); }
void on_signal(int sig, siginfo_t *info, void *)
{
	char b[160];
	snprintf(b, sizeof b, "crash: signal %d (%s) at address %p\n", sig,
	         sig == SIGSEGV ? "a bad address" : sig == SIGBUS ? "a bus error" : sig == SIGILL ? "an illegal instruction" : sig == SIGFPE ? "arithmetic" : "abort",
	         info ? info->si_addr : nullptr);
	say(b);
	void *at[48];
	const int n = backtrace(at, 48);
	say("crash: where it was:\n");
	backtrace_symbols_fd(at, n, 2);
	say("crash: end of report\n");
	signal(sig, SIG_DFL);
	raise(sig);
}
void on_exit_unasked()
{
	if (!quit_done) say("exit: the program ended without the game's own quit (an exit() of a library's or a driver's, or a start that failed)\n");
}
} // namespace

void crash_log_install()
{
	static char stack[64 * 1024];   // (the handler's own: a thread out of stack has none left to report on)
	stack_t ss{};
	ss.ss_sp = stack;
	ss.ss_size = sizeof stack;
	sigaltstack(&ss, nullptr);
	struct sigaction sa{};
	sa.sa_sigaction = on_signal;
	sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
	sigemptyset(&sa.sa_mask);
	for (int sig : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT }) sigaction(sig, &sa, nullptr);
	atexit(on_exit_unasked);
}
void crash_log_again() {}
void crash_log_quit_done() { quit_done = 1; }
#else
void crash_log_install() {}
void crash_log_again() {}
#endif
#if !defined(_WIN32)
void log_off_thread() {}
void log_drain() {}
#endif
#if !defined(__linux__) && !defined(_WIN32)
void crash_log_quit_done() {}
#endif
