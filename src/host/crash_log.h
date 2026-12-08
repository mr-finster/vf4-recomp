// A crash's report in the log (Windows: the exception, where, and the stack, as addresses in the program to look up in
// its build's unstripped copy; an abort or std::terminate too). Elsewhere it does nothing.
#pragma once
void crash_log_install();
void crash_log_again();   // (ours put back in front: a graphics driver may have set its own since, taking a crash's report)
