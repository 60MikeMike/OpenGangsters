#include <cstdio>
#include <cstring>
#include <string>

#include "test_framework.h"

namespace goctest {
std::vector<Case>& registry() { static std::vector<Case> r; return r; }
int& failures() { static int f = 0; return f; }
int& checks() { static int c = 0; return c; }
}  // namespace goctest

// Usage: goc_tests [--filter substring]  (no args = run everything, as ctest does)
int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // keep output on crashes
    std::string filter;
    for (int i = 1; i + 1 < argc + 1; ++i) {
        if (i + 1 < argc && std::strcmp(argv[i], "--filter") == 0) filter = argv[i + 1];
    }
    int run = 0;
    for (auto& c : goctest::registry()) {
        if (!filter.empty() && c.name.find(filter) == std::string::npos) continue;
        std::printf("[ RUN  ] %s\n", c.name.c_str());
        const int before = goctest::failures();
        c.fn();
        ++run;
        std::printf("[ %s ] %s\n",
                    goctest::failures() == before ? " OK " : "FAIL", c.name.c_str());
    }
    std::printf("\n%d test(s), %d check(s), %d failure(s)\n",
                run, goctest::checks(), goctest::failures());
    return goctest::failures() == 0 ? 0 : 1;
}
