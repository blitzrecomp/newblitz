// Software graphics on Windows (1.0.12): a PC with no working Vulkan driver (an old laptop's Intel HD 3000: "Unable to
// initialize Vulkan") can still play, drawn on the processor by Mesa's lavapipe, a Vulkan driver that needs no GPU.
// Not bundled: the "can't start" offer (main.cpp's headless_export) downloads it once, on request, into
// <app folder>/lavapipe/, checked against the size and SHA-256 pinned below. The app then starts again with the Vulkan
// loader pointed at it (VK_DRIVER_FILES / VK_ICD_FILENAMES) and BLITZ_SOFTWARE_GFX=1, which holds the original resolution
// and no anti-aliasing for that run (graphics.json isn't touched). Later launches try the GPU first every time; only when
// that fails again, and the folder checks out, do they go straight to software graphics (offer_export_instead).
// lavapipe on the i7-3770 test PC (2026-12-06): ~29 fps at the original resolution with no MSAA, 12-15 at Auto.
// docs/WINDOWS_VULKAN.md.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "blitz_host.h"
#include "miniz.h"
#include "../common/sha256.h"
#include "ultramodern/config.hpp"
#include "util/file.h"

namespace {
    // The download (hosted by the project, Mesa 26.3.1's lavapipe from mesa-dist-win; the team approved it public, 2026-12-06).
    // BLITZ_LAVAPIPE_URL overrides the address for tests; the size and the hash below still have to match.
    constexpr const char* kUrl = "https://github.com/blitzrecomp/newblitz/releases/download/lavapipe-26.3.1/lavapipe-win64-26.3.1.zip";
    constexpr uint64_t kZipSize = 20811380;
    constexpr const char* kZipSha = "58145369e83b4b338c26f35143b279b8b09ef2231ad15df2c15112330b301657";
    // What it unpacks to: the two files the Vulkan loader uses, checked again at every launch that needs them.
    constexpr const char* kIcdName = "lvp_icd.x86_64.json";
    constexpr uint64_t kIcdSize = 173;
    constexpr const char* kIcdSha = "88e3d37e12ed0947950ee39416f3395bd17cd86d3e18f69d4f834bb0716b082b";
    constexpr const char* kDllName = "vulkan_lvp.dll";
    constexpr uint64_t kDllSize = 55954944;
    constexpr const char* kDllSha = "ed801c8c08f085ddc4b006fbd7f5e5470cfb9a371575b5595aa2d21941687b2f";

    std::filesystem::path folder() { return recompui::file::get_app_folder_path() / "lavapipe"; }

    // A file's SHA-256 (hex), read in pieces; empty if it can't be read or isn't `size` bytes.
    std::string file_sha(const std::filesystem::path& p, uint64_t size) {
        std::error_code ec;
        if (std::filesystem::file_size(p, ec) != size || ec) return {};
        std::ifstream f(p, std::ios::binary);
        if (!f) return {};
        blitzsha::Sha256 sha;
        std::vector<char> buf(1 << 20);
        uint64_t total = 0;
        while (f) {
            f.read(buf.data(), (std::streamsize)buf.size());
            std::streamsize n = f.gcount();
            if (n <= 0) break;
            sha.update(buf.data(), (size_t)n);
            total += (uint64_t)n;
        }
        if (total != size) return {};
        uint8_t out[32];
        sha.final(out);
        return blitzsha::hex(out, 32);
    }

    std::wstring widen(const std::string& s) {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
        return w;
    }

    // A small window with a line of text and a progress bar while the file comes down (the offer's process has no other
    // window). Closing it cancels.
    std::atomic<bool> cancelled{false};

    LRESULT CALLBACK progress_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_CLOSE) {
            cancelled = true;
            return 0;
        }
        return DefWindowProcW(wnd, msg, wp, lp);
    }

    // The common controls, loaded by hand (no import: the version comes from visual_styles' activation context).
    void init_common_controls() {
        static bool done = false;
        if (done) return;
        done = true;
        if (HMODULE comctl = LoadLibraryW(L"comctl32.dll")) {
            using InitFn = BOOL(WINAPI*)(const INITCOMMONCONTROLSEX*);
            if (auto init = (InitFn)GetProcAddress(comctl, "InitCommonControlsEx")) {
                INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
                init(&icc);
            }
        }
    }

    struct ProgressWindow {
        HWND wnd = nullptr, label = nullptr, bar = nullptr;
        HFONT font = nullptr;

        ProgressWindow() {
            init_common_controls();
            HINSTANCE inst = GetModuleHandleW(nullptr);
            WNDCLASSW wc{};
            wc.lpfnWndProc = progress_proc;
            wc.hInstance = inst;
            wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
            wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
            wc.lpszClassName = L"NewBlitzSoftwareGfx";
            wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
            RegisterClassW(&wc);
            NONCLIENTMETRICSW ncm{};
            ncm.cbSize = sizeof(ncm);
            if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) font = CreateFontIndirectW(&ncm.lfMessageFont);
            RECT r{0, 0, 460, 110};
            const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
            AdjustWindowRect(&r, style, FALSE);
            const int w = r.right - r.left, h = r.bottom - r.top;
            RECT work{};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
            // BRANDING: the app's name on the software graphics download window
            wnd = CreateWindowExW(0, wc.lpszClassName, L"New Blitz", style, work.left + (work.right - work.left - w) / 2,
                                  work.top + (work.bottom - work.top - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
            if (wnd == nullptr) return;
            label = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 18, 420, 40, wnd, nullptr, inst, nullptr);
            bar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE, 20, 66, 420, 22, wnd, nullptr, inst, nullptr);
            if (font != nullptr) SendMessageW(label, WM_SETFONT, (WPARAM)font, TRUE);
            SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
            ShowWindow(wnd, SW_SHOWNORMAL);
            SetForegroundWindow(wnd);
            UpdateWindow(wnd);
        }
        ~ProgressWindow() {
            if (wnd != nullptr) DestroyWindow(wnd);
            if (font != nullptr) DeleteObject(font);
        }
        void set(const std::string& text, int permille) {
            if (wnd == nullptr) return;
            SetWindowTextW(label, widen(text).c_str());
            SendMessageW(bar, PBM_SETPOS, permille, 0);
        }
        // Handles the window's messages for up to `ms`.
        void pump(DWORD ms) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, ms, QS_ALLINPUT);
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        }
    };

    std::string megabytes(uint64_t bytes) {
        char s[32];
        snprintf(s, sizeof s, "%.1f MB", bytes / 1000000.0);
        return s;
    }

    // The zip's files under lavapipe/ into `dest` (no folders inside, no other paths).
    bool unpack(const std::string& zip_bytes, const std::filesystem::path& dest, std::string& problem) {
        mz_zip_archive zip{};
        if (!mz_zip_reader_init_mem(&zip, zip_bytes.data(), zip_bytes.size(), 0)) {
            problem = "the download isn't a zip file";
            return false;
        }
        bool ok = true;
        for (mz_uint i = 0; ok && i < mz_zip_reader_get_num_files(&zip); i++) {
            mz_zip_archive_file_stat st;
            if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
            std::string name = st.m_filename;
            if (name.rfind("lavapipe/", 0) != 0) continue;
            name = name.substr(9);
            if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name == "." || name == "..") continue;
            if (!mz_zip_reader_extract_to_file(&zip, i, (dest / name).string().c_str(), 0)) {
                problem = "the file couldn't be unpacked into " + dest.string();
                ok = false;
            }
        }
        mz_zip_reader_end(&zip);
        return ok;
    }
}

namespace blitz {
    void log_shutdown();  // app_log.cpp

    namespace swgfx {
        // Version 6 of the common controls for this process from here on (the offer's process, which has no window of its
        // own): SDL's message boxes then come up as task dialogs, which size their buttons to their words and to the
        // display's scaling. Without it SDL draws its own box with 88-unit buttons, and on the test PC's 4K screen at 150%
        // "Try Software Graphics" was cut to "Software Graph" (2026-12-06). The .exe's manifest doesn't ask for them, so
        // the game's own process is unchanged. False if it couldn't be done (the old boxes, then).
        bool visual_styles() {
            static int result = -1;
            if (result >= 0) return result == 1;
            result = 0;
            wchar_t temp[MAX_PATH];
            if (GetTempPathW(MAX_PATH, temp) == 0) return false;
            const std::filesystem::path manifest = std::filesystem::path(temp) / L"NewBlitz.common-controls.manifest";
            {
                std::ofstream f(manifest, std::ios::binary | std::ios::trunc);
                f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                     "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n"
                     "<dependency><dependentAssembly><assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" "
                     "version=\"6.0.0.0\" processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>"
                     "</dependentAssembly></dependency>\n</assembly>\n";
                if (!f) return false;
            }
            const std::wstring source = manifest.wstring();
            ACTCTXW ctx{};
            ctx.cbSize = sizeof(ctx);
            ctx.lpSource = source.c_str();
            HANDLE handle = CreateActCtxW(&ctx);
            if (handle == INVALID_HANDLE_VALUE) {
                fprintf(stderr, "[gfx] common controls 6: CreateActCtx failed (%lu)\n", GetLastError());
                return false;
            }
            ULONG_PTR cookie = 0;
            if (!ActivateActCtx(handle, &cookie)) {
                fprintf(stderr, "[gfx] common controls 6: ActivateActCtx failed (%lu)\n", GetLastError());
                return false;
            }
            init_common_controls();  // loads version 6 while the context is active
            result = 1;
            return true;
        }

        bool active() {
            const char* v = getenv("BLITZ_SOFTWARE_GFX");
            return v != nullptr && strcmp(v, "1") == 0;
        }

        bool ready() {
            const std::filesystem::path dir = folder();
            if (file_sha(dir / kIcdName, kIcdSize) != kIcdSha) return false;
            if (file_sha(dir / kDllName, kDllSize) != kDllSha) {
                fprintf(stderr, "[gfx] software graphics: %s doesn't match its check\n", (dir / kDllName).string().c_str());
                return false;
            }
            return true;
        }

        bool install(std::string& problem) {
            cancelled = false;
            const char* override_url = getenv("BLITZ_LAVAPIPE_URL");
            const std::string url = override_url != nullptr && *override_url ? override_url : kUrl;
            fprintf(stderr, "[gfx] software graphics: downloading %s\n", url.c_str());

            struct State {
                std::atomic<uint64_t> got{0}, total{0};
                std::atomic<bool> done{false};
                bool ok = false;
                int status = 0;
                std::string body;
            };
            auto state = std::make_shared<State>();
            // Its own thread, so the window answers; left behind if the window's closed (the process ends soon after).
            std::thread([state, url] {
                std::string body;
                int status = 0;
                bool ok = blitz::http_get_progress(url, body, status, [&state](uint64_t got, uint64_t total) {
                    state->got = got;
                    state->total = total;
                });
                state->body = std::move(body);
                state->status = status;
                state->ok = ok;
                state->done = true;
            }).detach();

            {
                ProgressWindow win;
                uint64_t shown = UINT64_MAX;
                while (!state->done && !cancelled) {
                    const uint64_t got = state->got, total = state->total ? state->total.load() : kZipSize;
                    if (got != shown) {
                        shown = got;
                        win.set("Downloading software graphics (once)...\n" + megabytes(got) + " of " + megabytes(total),
                                total ? (int)std::min<uint64_t>(1000, got * 1000 / total) : 0);
                    }
                    win.pump(100);
                }
                if (!cancelled) {
                    win.set("Checking and unpacking...", 1000);
                    win.pump(0);
                }
            }
            if (cancelled) {
                fprintf(stderr, "[gfx] software graphics: the download was cancelled\n");
                problem = "The download was cancelled.";
                return false;
            }
            if (!state->ok) {
                fprintf(stderr, "[gfx] software graphics: the download failed (HTTP %d)\n", state->status);
                problem = state->status ? "The download failed: the server answered " + std::to_string(state->status) + "."
                                        : std::string("The download failed: no connection to the server. Check the internet "
                                                      "connection and try again.");
                return false;
            }
            const std::string& zip = state->body;
            const std::string sha = blitzsha::sha256_hex(zip.data(), zip.size());
            if (zip.size() != kZipSize || sha != kZipSha) {
                fprintf(stderr, "[gfx] software graphics: the download doesn't match its check (%zu bytes, sha256 %s)\n", zip.size(),
                        sha.c_str());
                problem = "The download doesn't match its check (" + megabytes(zip.size()) + "), so it wasn't used. Try again later.";
                return false;
            }

            const std::filesystem::path dir = folder(), fresh = dir.parent_path() / "lavapipe.new";
            std::error_code ec;
            std::filesystem::remove_all(fresh, ec);
            std::filesystem::create_directories(fresh, ec);
            if (ec) {
                problem = "New Blitz couldn't make the folder " + fresh.string() + ".";
                return false;
            }
            std::string unpack_problem;
            if (!unpack(zip, fresh, unpack_problem)) {
                std::filesystem::remove_all(fresh, ec);
                problem = "The download was good, but " + unpack_problem + ".";
                return false;
            }
            std::filesystem::remove_all(dir, ec);
            std::filesystem::rename(fresh, dir, ec);
            if (ec || !ready()) {
                fprintf(stderr, "[gfx] software graphics: unpacked, but %s doesn't check out (%s)\n", dir.string().c_str(),
                        ec.message().c_str());
                problem = "The download was good, but the files in " + dir.string() + " don't check out after unpacking.";
                return false;
            }
            fprintf(stderr, "[gfx] software graphics (lavapipe): downloaded, checked and unpacked into %s\n", dir.string().c_str());
            return true;
        }

        bool relaunch(bool same_args) {
            const std::wstring icd = (folder() / kIcdName).wstring();
            _wputenv_s(L"VK_DRIVER_FILES", icd.c_str());
            _wputenv_s(L"VK_ICD_FILENAMES", icd.c_str());
            _wputenv_s(L"BLITZ_SOFTWARE_GFX", L"1");
            // The new run waits for this one to end (main.cpp), which still holds blitz.log: kept as blitz.prev.log then.
            _wputenv_s(L"BLITZ_WAIT_PID", std::to_wstring(GetCurrentProcessId()).c_str());
            wchar_t exe[MAX_PATH];
            if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;
            std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
            if (same_args) {
                // This run's own arguments: what follows the program's name on its command line.
                const wchar_t* line = GetCommandLineW();
                bool quoted = false;
                while (*line && (quoted || (*line != L' ' && *line != L'\t'))) {
                    if (*line == L'"') quoted = !quoted;
                    line++;
                }
                if (*line) cmd += line;
            }
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                fprintf(stderr, "[gfx] software graphics: CreateProcess failed: %lu\n", GetLastError());
                return false;
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            fprintf(stderr, "[gfx] software graphics (lavapipe): started again with them\n");
            return true;
        }

        void startup_log() {
            if (!active()) return;
            const char* icd = getenv("VK_DRIVER_FILES");
            fprintf(stderr, "[gfx] software graphics (lavapipe): %s; the original resolution and no anti-aliasing for this run "
                            "(the Graphics settings saved aren't changed)\n", icd != nullptr ? icd : "(no VK_DRIVER_FILES)");
        }

        // The original resolution and no anti-aliasing while software graphics run: before the renderer starts, and again
        // if the Graphics tab brings the saved choices back (main.cpp's update_gfx, a few times a second).
        void hold_config() {
            if (!active()) return;
            using namespace ultramodern::renderer;
            GraphicsConfig c = get_graphics_config();
            if (c.res_option == Resolution::Original && c.msaa_option == Antialiasing::None && c.ds_option <= 1) return;
            static bool said = false;
            if (!said) {
                said = true;
                fprintf(stderr, "[gfx] software graphics (lavapipe): resolution %d -> original, anti-aliasing %d -> none\n",
                        (int)c.res_option, (int)c.msaa_option);
            }
            c.res_option = Resolution::Original;
            c.msaa_option = Antialiasing::None;
            c.ds_option = 1;
            set_graphics_config(c);
        }
    }
}
