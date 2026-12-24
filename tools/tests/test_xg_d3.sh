#!/bin/bash
# shim/include/xg_d3.h on the host: who may ask for the PCI function in D3 before a sleep, in either order, with each half
# refusing, over a dark wake, and with the two halves going down on two threads at the same time.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
cat > "$T/t.cpp" <<'C'
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
typedef const int *Obj;
static const int t_ = 1, f_ = 0;
#define kOSBooleanTrue (&t_)
#define kOSBooleanFalse (&f_)
enum { kPCIPMCSPowerStateD0 = 0, kPCIPMCSPowerStateD3 = 3, kIOReturnSuccess = 0 };
struct Dev {
	std::mutex m; std::map<std::string, Obj> p; std::atomic<int> asked{0}, calls{0}; int fail = 0;
	void setProperty(const char *k, Obj v) { std::lock_guard<std::mutex> g(m); p[k] = v; }
	Obj getProperty(const char *k) { std::lock_guard<std::mutex> g(m); auto i = p.find(k); return i == p.end() ? nullptr : i->second; }
	int enablePCIPowerManagement(unsigned s) { calls++; if (fail && s) return -1; asked = (int)s; return 0; }
};
#include "xg_d3.h"
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define G XG_D3_GPU
#define S XG_D3_SCREEN
int main()
{
	{ Dev d; CHECK(!xgD3Down(&d, G, S)); CHECK(d.asked == 0); CHECK(xgD3Down(&d, S, G)); CHECK(d.asked == 3);	/* the GPU first */
	  CHECK(xgD3Up(&d, S)); CHECK(d.asked == 0); CHECK(!xgD3Up(&d, G));
	  CHECK(!xgD3Down(&d, S, G)); CHECK(xgD3Down(&d, G, S)); CHECK(d.asked == 3);	/* the screen first, a second sleep */
	  CHECK(xgD3Up(&d, G)); CHECK(!xgD3Up(&d, S)); CHECK(d.asked == 0); }
	{ Dev d; for (int i = 0; i < 3; i++) { xgD3Down(&d, S, G); xgD3Up(&d, S); xgD3Up(&d, G); }	/* key off, or the GPU busy */
	  CHECK(d.calls == 0); }
	{ Dev d; for (int i = 0; i < 3; i++) { xgD3Down(&d, G, S); xgD3Up(&d, G); xgD3Up(&d, S); } CHECK(d.calls == 0); }	/* the screen stays up */
	{ Dev d; xgD3Down(&d, S, G); xgD3Down(&d, G, S); CHECK(d.asked == 3);	/* a dark wake brings only the GPU up */
	  xgD3Up(&d, G); CHECK(d.asked == 0);
	  Dev &e = d; CHECK(e.getProperty(S) == kOSBooleanTrue);
	  /* asleep again with the GPU refusing: nobody asks */ CHECK(d.asked == 0);
	  xgD3Up(&d, G); CHECK(xgD3Down(&d, G, S)); CHECK(d.asked == 3);	/* and once more with it down */
	  xgD3Up(&d, S); xgD3Up(&d, G); CHECK(d.asked == 0); }
	{ Dev d; d.fail = 1; xgD3Down(&d, S, G); CHECK(!xgD3Down(&d, G, S)); CHECK(d.asked == 0); CHECK(!xgD3Up(&d, G)); }	/* no PM capability */
	CHECK(!xgD3Down((Dev *)nullptr, G, S)); CHECK(!xgD3Up((Dev *)nullptr, G));
	for (int i = 0; i < 20000; i++) {
		Dev d; std::atomic<int> go{0}, n{0};
		auto half = [&](const char *a, const char *b) { go++; while (go < 2) {} if (xgD3Down(&d, a, b)) n++; };
		std::thread x(half, G, S), y(half, S, G); x.join(); y.join();
		CHECK(n >= 1 && d.asked == 3);
		go = 0; auto up = [&](const char *a) { go++; while (go < 2) {} xgD3Up(&d, a); };
		std::thread u(up, G), v(up, S); u.join(); v.join();
		CHECK(d.asked == 0 && d.getProperty(XG_D3_ASKED) == kOSBooleanFalse);
	}
	puts("xg_d3: ok");
}
C
/usr/bin/clang++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Werror -Wno-unused-lambda-capture -I"$R/shim/include" "$T/t.cpp" -o "$T/t" && "$T/t"
