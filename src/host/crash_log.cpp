// A crash's report in the log (crash_log.h)
#include "crash_log.h"

#ifdef _WIN32
#include <windows.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace {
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
	_exit(3);
}
} // namespace

void crash_log_install()
{
	SetUnhandledExceptionFilter(on_crash);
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
#else
void crash_log_install() {}
void crash_log_again() {}
#endif
