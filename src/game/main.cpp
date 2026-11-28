// Entry point. Usage:
//   gangsters [--game-root <path>] [--width N] [--height N] [--frames N]
// --game-root defaults to the GOG install; --frames >0 auto-exits (smoke test).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <filesystem>
#include <optional>
#include <system_error>

#include "game/app.h"
#include "game/install_paths.h"
#include "game/instance_guard.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN   // already set project-wide by CMake
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace {
const char* kDefaultGameRoot = "C:/Program Files (x86)/GOG.com/Gangsters";

#ifdef _WIN32
// Last-chance crash handler: writes %TEMP%\gangsters_crash.dmp so a crash
// on a user's machine leaves a debuggable artifact (WER often keeps none).
LONG WINAPI write_crash_dump(EXCEPTION_POINTERS* ep) {
    char path[MAX_PATH];
    const DWORD n = GetTempPathA(MAX_PATH, path);
    if (n == 0 || n >= MAX_PATH - 32) return EXCEPTION_CONTINUE_SEARCH;
    strcat_s(path, sizeof(path), "gangsters_crash.dmp");

    using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                              PMINIDUMP_EXCEPTION_INFORMATION,
                                              PMINIDUMP_USER_STREAM_INFORMATION,
                                              PMINIDUMP_CALLBACK_INFORMATION);
    HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
    if (!dbghelp) return EXCEPTION_CONTINUE_SEARCH;
    auto write_dump = reinterpret_cast<MiniDumpWriteDumpFn>(
        GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    if (!write_dump) return EXCEPTION_CONTINUE_SEARCH;

    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = ep;
        mei.ClientPointers = FALSE;
        write_dump(GetCurrentProcess(), GetCurrentProcessId(), file,
                   MiniDumpWithIndirectlyReferencedMemory, &mei, nullptr, nullptr);
        CloseHandle(file);
        std::fprintf(stderr, "[crash] unhandled exception 0x%08lX - dump: %s\n",
                     ep && ep->ExceptionRecord
                         ? ep->ExceptionRecord->ExceptionCode
                         : 0ul,
                     path);
    }
    return EXCEPTION_CONTINUE_SEARCH;   // let WER/debugger see it too
}
#endif

int parse_int(const char* s, int fallback) {
    if (!s) return fallback;
    char* end = nullptr;
    long v = std::strtol(s, &end, 10);
    return (end && *end == '\0') ? static_cast<int>(v) : fallback;
}

// --fixed-dt value: decimal seconds ("0.0166667") or a fraction
// ("1/60"). Returns 0 (= off) for anything unparsable or outside (0, 1].
double parse_fixed_dt(const char* s) {
    if (!s) return 0.0;
    char* end = nullptr;
    double v = std::strtod(s, &end);
    if (end && *end == '/') {
        const char* den_s = end + 1;
        char* den_end = nullptr;
        const double den = std::strtod(den_s, &den_end);
        if (den_end == den_s || *den_end != '\0' || den <= 0.0) return 0.0;
        v /= den;
    } else if (!end || end == s || *end != '\0') {
        return 0.0;
    }
    return (v > 0.0 && v <= 1.0) ? v : 0.0;
}

// The asset root when --game-root is not given: the setup install's folder
// when it holds the game, else the stock GOG folder when it holds the game,
// else the first registry entry that does. With none of those, the
// install's folder (or the stock one) is kept so the boot error names it.
std::filesystem::path pick_game_root(const std::optional<std::filesystem::path>& installed) {
    namespace g = goc::game;
    if (installed && g::looks_like_gangsters(*installed)) return *installed;
    if (g::looks_like_gangsters(kDefaultGameRoot)) return kDefaultGameRoot;
    if (auto found = g::first_gangsters_dir(g::registry_game_dirs())) return *found;
    if (installed && !installed->empty()) return *installed;
    return kDefaultGameRoot;
}
}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetUnhandledExceptionFilter(write_crash_dump);
#endif
#if defined(_WIN32) && defined(GOC_GUI_SUBSYSTEM)
    // A windowed build opens no console. Started from a terminal, it writes to
    // that terminal's console, so --dump-* output and the log still show;
    // output redirected to a file or a pipe is left where it was sent.
    {
        const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((out == nullptr || out == INVALID_HANDLE_VALUE ||
             GetFileType(out) == FILE_TYPE_UNKNOWN) &&
            AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stdout);
            freopen_s(&f, "CONOUT$", "w", stderr);
        }
    }
#endif
    // Unbuffered stdout: telemetry/log lines survive an external kill or crash
    // when output is redirected (MSVC CRT has no line-buffered mode).
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    goc::game::AppConfig cfg;
    cfg.game_root = kDefaultGameRoot;
    // Installed mode (game/install_paths.h): with installed.ini beside the
    // exe, the per-user data folder becomes the working directory before
    // anything reads or writes saves\ / settings.ini, and before the
    // instance guard keys on the directory.
    const std::optional<std::filesystem::path> installed_root =
        goc::game::read_installed_marker(goc::game::exe_dir());
    if (installed_root) {
        const std::filesystem::path data = goc::game::user_data_dir();
        std::error_code ec;
        if (!data.empty()) {
            goc::game::adopt_legacy_data_dir(data);
            std::filesystem::create_directories(data, ec);
            if (!ec) std::filesystem::current_path(data, ec);
        }
        if (data.empty() || ec)
            std::fprintf(stderr,
                         "[app] WARNING: could not use the per-user data folder; "
                         "saves and settings stay in the current directory\n");
    }
#ifdef _WIN32
    // Single-instance guard: a named mutex keyed on the working
    // directory (the scope of the shared saves\ quickslot + settings.ini).
    // A second instance PROCEEDS — concurrent QA legs are legitimate — but
    // warns loudly here (the log line; the in-game banner that echoed
    // cfg.second_instance went) that quicksaves/settings
    // are last-writer-wins. The handle is held
    // for the process lifetime (the OS releases it at exit).
    {
        // GetCurrentDirectoryA returns the size it NEEDS when
        // the path does not fit, and the old loop then hashed that many
        // bytes of a MAX_PATH buffer. Ask again with room; the key helper
        // never reads past what the call filled.
        std::string cwd(MAX_PATH, '\0');
        DWORD n = GetCurrentDirectoryA(static_cast<DWORD>(cwd.size()), cwd.data());
        if (n >= cwd.size()) {
            cwd.assign(static_cast<std::size_t>(n) + 1, '\0');
            n = GetCurrentDirectoryA(static_cast<DWORD>(cwd.size()), cwd.data());
        }
        const unsigned long long h =
            goc::game::instance_dir_key(cwd.data(), cwd.size(), n);
        char mname[64];
        std::snprintf(mname, sizeof(mname), "Local\\goc_recode_%016llx", h);
        const HANDLE guard = CreateMutexA(nullptr, FALSE, mname);
        if (guard != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
            cfg.second_instance = true;
            std::printf(
                "[app] WARNING: another instance is running from this "
                "folder - the save slots and settings.ini are "
                "last-writer-wins (R2-08)\n");
        }
    }
#endif

    bool root_from_cli = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        auto next = [&](void) -> const char* { return (i + 1 < argc) ? argv[++i] : nullptr; };
        if (std::strcmp(a, "--game-root") == 0) {
            if (const char* v = next()) {
                cfg.game_root = v;
                root_from_cli = true;
            }
        } else if (std::strcmp(a, "--scene") == 0) {
            if (const char* v = next()) cfg.scene = v;
        } else if (std::strcmp(a, "--width") == 0) {
            cfg.width = parse_int(next(), cfg.width);
            cfg.size_from_cli = true;
        } else if (std::strcmp(a, "--height") == 0) {
            cfg.height = parse_int(next(), cfg.height);
            cfg.size_from_cli = true;
        } else if (std::strcmp(a, "--frames") == 0) {
            cfg.max_frames = parse_int(next(), cfg.max_frames);
        } else if (std::strcmp(a, "--dump-frame") == 0) {
            if (const char* v = next()) cfg.dump_png = v;
        } else if (std::strcmp(a, "--sim-ticks") == 0) {
            cfg.sim_ticks = parse_int(next(), cfg.sim_ticks);
        } else if (std::strcmp(a, "--focus-col") == 0) {
            cfg.focus_col = parse_int(next(), cfg.focus_col);
        } else if (std::strcmp(a, "--focus-row") == 0) {
            cfg.focus_row = parse_int(next(), cfg.focus_row);
        } else if (std::strcmp(a, "--dump-menu") == 0) {
            if (const char* v = next()) cfg.dump_menu_png = v;
        } else if (std::strcmp(a, "--menu-page") == 0) {
            if (const char* v = next()) cfg.menu_page = v;
        } else if (std::strcmp(a, "--dump-portraits") == 0) {
            if (const char* v = next()) cfg.dump_portraits_png = v;
        } else if (std::strcmp(a, "--dump-help") == 0) {
            cfg.dump_help_topic = parse_int(next(), -1);   // reader
        } else if (std::strcmp(a, "--dump-clipboard") == 0) {
            if (const char* v = next()) cfg.dump_clipboard_png = v;
        } else if (std::strcmp(a, "--autoplay") == 0) {
            cfg.autoplay = true;   // straight into the loaded scene (perf/QA)
        } else if (std::strcmp(a, "--speed") == 0) {
            cfg.speed_level = parse_int(next(), cfg.speed_level);
        } else if (std::strcmp(a, "--shot-after") == 0) {
            cfg.shot_after = parse_int(next(), cfg.shot_after);
        } else if (std::strcmp(a, "--ai") == 0) {
            // QA: boot-session gang-AI difficulty override.
            if (const char* v = next()) {
                if (std::strcmp(v, "passive") == 0) cfg.ai_override = 0;
                else if (std::strcmp(v, "normal") == 0) cfg.ai_override = 1;
                else if (std::strcmp(v, "aggressive") == 0) cfg.ai_override = 2;
                else
                    std::fprintf(stderr,
                                 "[app] --ai '%s' ignored (want "
                                 "passive|normal|aggressive)\n", v);
            }
        } else if (std::strcmp(a, "--zoom") == 0) {
            if (const char* v = next())
                cfg.dump_zoom = static_cast<float>(std::atof(v));
        } else if (std::strcmp(a, "--cutaway") == 0) {
            cfg.dump_cutaway = true;
        } else if (std::strcmp(a, "--no-hud") == 0) {
            cfg.no_hud = true;     // dump-frame: pure city render (QA)
        } else if (std::strcmp(a, "--popup-col") == 0) {
            cfg.popup_col = parse_int(next(), cfg.popup_col);
        } else if (std::strcmp(a, "--popup-row") == 0) {
            cfg.popup_row = parse_int(next(), cfg.popup_row);
        } else if (std::strcmp(a, "--popup-racket") == 0) {
            cfg.popup_racket_gang = parse_int(next(), cfg.popup_racket_gang);
        } else if (std::strcmp(a, "--popup-level") == 0) {
            cfg.popup_racket_level = parse_int(next(), cfg.popup_racket_level);
        } else if (std::strcmp(a, "--popup-rate") == 0) {
            cfg.popup_rate = true;
        } else if (std::strcmp(a, "--qa-script") == 0) {
            if (const char* v = next()) cfg.qa_script = v;
        } else if (std::strcmp(a, "--new-game") == 0) {
            cfg.new_game = true;   // procedural city instead of a scenario
        } else if (std::strcmp(a, "--seed") == 0) {
            if (const char* v = next())
                cfg.new_game_seed =
                    static_cast<std::uint32_t>(std::strtoul(v, nullptr, 10));
        } else if (std::strcmp(a, "--map-w") == 0) {
            cfg.new_game_w = parse_int(next(), cfg.new_game_w);
        } else if (std::strcmp(a, "--map-h") == 0) {
            cfg.new_game_h = parse_int(next(), cfg.new_game_h);
        } else if (std::strcmp(a, "--dump-citygen") == 0) {
            if (const char* v = next()) cfg.dump_citygen = v;
        } else if (std::strcmp(a, "--fixed-dt") == 0) {
            // (QA only): constant per-frame dt, e.g. 1/60.
            const char* v = next();
            cfg.fixed_dt = parse_fixed_dt(v);
            if (cfg.fixed_dt > 0.0)
                std::printf("[app] --fixed-dt: QA fixed-step clock, %.9f s "
                            "per frame\n", cfg.fixed_dt);
            else
                std::fprintf(stderr,
                             "[app] --fixed-dt '%s' ignored (want seconds "
                             "in (0,1] or N/D, e.g. 1/60)\n",
                             v ? v : "");
        }
    }
    if (!root_from_cli) cfg.game_root = pick_game_root(installed_root);
    return goc::game::run(cfg);
}
