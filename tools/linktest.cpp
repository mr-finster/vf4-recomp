// linktest: the game's links from the Online page on the web (src/host/links.h, as VF1-VF3 Recomp's menutest checks
// theirs): only exactly their form taken, the code checked letter by letter, each of the five versions' sets and no
// other game's; on Linux, two copies on one data folder (the first stays the one links are handed to). No network, no
// window. Exits 1 if any check fails.
//   linktest [scratch folder]   (default /tmp: its links-data folder made and removed)
#include "../src/host/links.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#if !defined(_WIN32) && !defined(__APPLE__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int fails = 0;
static void check(bool ok, const std::string &what)
{
	if (!ok) { fprintf(stderr, "FAIL: %s\n", what.c_str()); fails++; }
}

int main(int argc, char **argv)
{
	const std::string out = argc > 1 ? argv[1] : "/tmp";
	(void)out;
	{   // the game's links (links.h): only exactly their form, the code checked letter by letter
		links::Link l;
		check(links::parse("vf4recomp://vf4tuned/join/ABC-DEF", l) && l.game == "vf4tuned" && l.action == "join" && l.code == "ABCDEF", "a link: vf4recomp://vf4tuned/join/ABC-DEF");
		check(links::parse("vf4recomp://vf4evoct/watch/ABCDEF/", l) && l.game == "vf4evoct" && l.action == "watch" && l.code == "ABCDEF", "a link: watch, a / at the end");
		check(links::parse("VF4RECOMP://VF4Cart/Join/kxq-4m7", l) && l.game == "vf4cart" && l.action == "join" && l.code == "KXQ4M7", "a link: any case, the code's dash");
		for (const char *g : { "vf4", "vf4cart", "vf4evo", "vf4evoct", "vf4tuned" })
			check(links::parse(std::string("vf4recomp://") + g + "/join/KXQ4M7", l) && l.game == g, std::string("a link: ") + g + "'s");
		check(links::is_link("vf4recomp://x") && links::is_link("VF4Recomp:") && !links::is_link("vf3recomp://vf3/join/KXQ4M7") && !links::is_link("vf4recomp"), "is_link: the scheme only");
		for (const char *bad : { "vf4recomp://vf4tuned/join/KXQ4M", "vf4recomp://vf4tuned/join/KXQ4M70", "vf4recomp://vf4tuned/join/KXQ4M0",
		                         "vf4recomp://vf4tuned/join/KXQ4MI", "vf4recomp://vf4tuned/join/KXQ4ML", "vf4recomp://vf4tuned/join/KXQ4M1",
		                         "vf4recomp://vf3/join/KXQ4M7", "vf4recomp://vf3tb/join/KXQ4M7", "vf4recomp://vf4ft/join/KXQ4M7", "vf4recomp://vf4evoc/join/KXQ4M7",
		                         "vf3recomp://vf4tuned/join/KXQ4M7", "vf4recomp://vf4tuned/host/KXQ4M7", "vf4recomp://vf4tuned/join/KXQ4M7?x=1",
		                         "vf4recomp://vf4tuned/join/KXQ4M7/x", "vf4recomp:vf4tuned/join/KXQ4M7", "http://vf4tuned/join/KXQ4M7",
		                         "vf4recomp://vf4tuned/join/../../KXQ4M7", "vf4recomp://vf4tuned//join/KXQ4M7", "vf4recomp://vf4tuned/join/KXQ--4M7",
		                         "vf4recomp://vf4tuned/join/KX-Q4M7", "vf4recomp://vf4tuned/join/", "vf4recomp://vf4tuned/join", "vf4recomp://",
		                         "vf4recomp://vf4tuned/join/KXQ4M7//", "vf4recomp://vf4tuned/watch/KXQ 4M7" })
			check(!links::parse(bad, l), std::string("not a link: ") + bad);
		check(!links::parse("vf4recomp://vf4tuned/join/KXQ4M7" + std::string(64, '/'), l), "not a link: too long");
	}
#if !defined(_WIN32) && !defined(__APPLE__)   // (a Mac's links come from the system to the running app: no pid file)
	{   // two copies on one data folder: the one running first stays the one links are handed to (a link never starts a
		// third); once it's gone, the other takes its place
		namespace fs = std::filesystem;
		const fs::path dir = fs::path(out) / "links-data";
		std::error_code ec;
		fs::create_directories(dir, ec);
		fs::remove(dir / "running.pid", ec);
		fs::remove(dir / "link.txt", ec);
		auto pid_in = [&] { std::ifstream f(dir / "running.pid"); long p = 0; f >> p; return p; };
		const pid_t first = fork();   // (a copy of this program, running)
		if (first == 0) { pause(); _exit(0); }
		{ std::ofstream f(dir / "running.pid"); f << long(first); }
		links::running(dir.string());
		check(pid_in() == long(first), "a second copy on the data folder: the first left as the one links go to");
		check(links::hand_over(dir.string(), "vf4recomp://vf4tuned/join/ABC-DEF"), "a link handed to the first");
		{ std::ifstream f(dir / "link.txt"); std::string s; f >> s; check(s == "vf4recomp://vf4tuned/join/ABCDEF", "the link handed: written again from what was read"); }
		{
			std::string none;
			check(!links::take(dir.string(), none) && fs::exists(dir / "link.txt", ec), "the second (started without a link) never takes the first's link");
		}
		kill(first, SIGKILL);
		waitpid(first, nullptr, 0);
		std::string url;
		check(links::take(dir.string(), url) && url == "vf4recomp://vf4tuned/join/ABCDEF", "the first gone: the second takes the link");
		check(pid_in() == long(getpid()), "the first gone: the second takes its place");
		links::stopped(dir.string());
		check(!fs::exists(dir / "running.pid", ec), "stopped: its running.pid gone");
		fs::remove_all(dir, ec);
	}
#endif
	if (fails) { fprintf(stderr, "linktest: %d failed\n", fails); return 1; }
	printf("linktest: ok\n");
	return 0;
}
