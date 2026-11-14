#include "core/sim/sim_log.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(_MSC_VER)
#include <share.h>   // _fsopen share modes (readers may tail the live log)
#endif

namespace goc::core {
namespace {

bool env_present(const char* name) {
#if defined(_MSC_VER)
    std::size_t len = 0;
    getenv_s(&len, nullptr, 0, name);
    return len != 0;
#else
    return std::getenv(name) != nullptr;
#endif
}

std::string env_value(const char* name) {
#if defined(_MSC_VER)
    char buf[512];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) != 0 || len == 0) return {};
    return std::string(buf);
#else
    const char* p = std::getenv(name);
    return p ? std::string(p) : std::string{};
#endif
}

std::FILE* mirror_file() {
    static std::FILE* f = []() -> std::FILE* {
        const std::string path = env_value("GOC_SIM_LOG_FILE");
        if (path.empty()) return nullptr;
        std::FILE* out = nullptr;
#if defined(_MSC_VER)
        // Share read access so QA can grep the log while the soak runs.
        out = _fsopen(path.c_str(), "a", _SH_DENYNO);
#else
        out = std::fopen(path.c_str(), "a");
#endif
        return out;   // leaked deliberately: lives for the process
    }();
    return f;
}

}  // namespace

bool sim_log_enabled() {
    static const bool on =
        env_present("GOC_SIM_DEBUG") || env_present("GOC_SIM_LOG_FILE");
    return on;
}

void sim_log(const char* fmt, ...) {
    if (!sim_log_enabled()) return;
    // Stack buffer for the common short line; a longer one (the GOC_STATE_HASH
    // rows carry every save section) is re-formatted at its full length — the
    // old fixed 512 bytes cut those rows after the `journeys` column.
    char small[512];
    va_list ap;
    va_start(ap, fmt);
    va_list again;
    va_copy(again, ap);
    const int n = std::vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    std::string big;
    const char* line = small;
    if (n >= static_cast<int>(sizeof(small))) {
        big.resize(static_cast<std::size_t>(n) + 1);
        std::vsnprintf(big.data(), big.size(), fmt, again);
        big.resize(static_cast<std::size_t>(n));
        line = big.c_str();
    }
    va_end(again);
    std::fprintf(stderr, "[sim] %s\n", line);
    if (std::FILE* f = mirror_file()) {
        std::fprintf(f, "[sim] %s\n", line);
        std::fflush(f);
    }
}

}  // namespace goc::core
