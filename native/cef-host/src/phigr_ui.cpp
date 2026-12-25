// PhigrOS CEF 宿主 —— 在 Winlogon 安全桌面承载 SaturnOS 登录界面
// 采用离屏渲染（OSR）+ GDI 贴屏；消息循环用 CEF 标准 CefRunMessageLoop。
// 用法: phigr_ui.exe --url=file:///C:/... --sec=30 --udf=C:\ProgramData\PhigrOSCP\cef_udf
// 日志: C:\ProgramData\PhigrOSCP\cefhost.log

#include <windows.h>
#include <timeapi.h>
#include <imm.h>
#include <powrprof.h>
#include <sddl.h>
#include <string>
#include <vector>
#include <algorithm>
#include <thread>
#include <cstdarg>
#include <cstdio>
#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_command_line.h"
#include "include/cef_display_handler.h"
#include "include/cef_life_span_handler.h"
#include <tlhelp32.h>
#include <dbghelp.h>
#include <psapi.h>
#include <d3d11.h>
#include <dcomp.h>
#include "include/cef_load_handler.h"
#include "include/cef_render_handler.h"
#include "include/cef_parser.h"
#include "include/cef_values.h"
#include "../../common/phigr_config.h"

static const wchar_t* kLogPath = L"C:\\ProgramData\\PhigrOSCP\\cefhost.log";
static ULONGLONG g_t0 = 0;
static ULONGLONG g_durMs = 0;
static HWND g_hwnd = nullptr;
static int g_w = 0, g_h = 0;
static std::wstring g_url;
static std::wstring g_udf;
static const int kMaxFps = 500;     // 与页面 config.json 的允许上限保持一致（CEF 160 已取消旧的 60fps 限制）
static int g_hostHz = 60;           // 当前显示模式支持的最高刷新率（Win32 枚举显示模式；自动帧率用）
static int g_fps = 60;              // 实际 OSR 帧率上限：fps="auto" → g_hostHz，数字 → 显式值，限制 1~kMaxFps
static std::wstring g_cfgQuery;     // "phigr_cfg=...&phigr_hz=<detected>"，追加到 g_url 交给页面
static PhigrConfig g_hostIni;       // config.ini（宿主模式主配置）
static bool g_useIni = false;
static CefRefPtr<CefBrowser> g_browser;
static std::vector<unsigned char> g_frame;
// 帧发布暂存区：先在锁外复制新帧，再只在 g_frameCs 内交换两张缓冲。
// OnPaint 与 WM_PAINT 都在 CEF UI 线程；这里只缩小锁范围、保持完整帧发布，不改变帧内容或 GDI 输出。
static std::vector<unsigned char> g_frameBack;
static std::vector<unsigned char> g_fxFrame;   // 错误脉冲时在宿主侧叠加红幕的帧缓冲（不写回 CEF 帧）
static int g_fw = 0, g_fh = 0;
static CRITICAL_SECTION g_frameCs;
static volatile LONG g_paintCount = 0;
static bool g_quitting = false;
static bool g_timerSet = false;
static bool g_shownFirstPaint = false;   // 已收到第一帧并发出显示信号
// v38：开机预热。--warm 实例在 Winlogon 桌面隐藏启动，等 CEF、资源、头像和首帧全部完成后
// 挂起渲染保存现场；真正锁屏时由凭据提供程序通过管道 WARM_SHOW 唤醒并显示。
// 这样切换输入不再重新加载 libcef/页面，也不会先显示黑窗、默认头像或半张页面。
static bool g_warmMode = false;
static volatile LONG g_warmClaimed = 0;       // CP 已认领，允许显示
static volatile LONG g_pageReadyForPaint = 0; // 页面报告当前画面（含头像）已绘制完成
static volatile LONG g_readyPaintCount = 0;   // 报告 ready 时宿主已有的 OnPaint 序号
static bool g_warmPreloaded = false;          // 首次预热完成（仅 UI 线程访问）
static bool g_warmWarming = false;            // 隐藏实例正在预演一次密码页打开动画（不播放声音）
static bool g_warmResumeLogged = false;
static HANDLE g_warmReadyEvent = nullptr;
static const wchar_t* kWarmReadyEventName = L"Local\\PhigrOS_WarmReady";
static bool g_onWinlogon = false;        // 本进程是否跑在 Winlogon 安全桌面（会话 1）
static bool g_hiddenForUnlock = false;   // 已解锁被隐藏（挂起渲染保活，下次锁屏直接恢复）
static bool g_seenWinlogon = false;      // 见过输入桌面=Winlogon（排除 LogonUI 启动瞬间输入桌面还是 Default 的抖动）
static bool g_unlockedByCp = false;      // CP 已报告登录成功（UNLOCK）：本实例立即隐藏，不再恢复
static volatile LONG g_coverMode = 0;    // v34：accept 后保持窗口置顶黑幕盖住原生“欢迎”页，等输入桌面切离 Winlogon 再自退
static ULONGLONG g_coverStart = 0;
static ULONGLONG g_coverSwitchTick = 0;  // 检测到输入桌面离开 Winlogon 的时刻（延迟 400ms 让 Shell 启动页先画上再退）
// v39：错误密码的整屏缩放脉冲改由宿主在最终合成时完成，页面不再逐帧缩放三个全屏图层。
static bool g_wrongFxActive = false;     // 仅 UI 线程访问
static ULONGLONG g_wrongFxStart = 0;
static const UINT_PTR kWrongFxTimerId = 1007;
static const ULONGLONG kWrongFxDurationMs = 1100;
// 页面首次出现 / 再次锁屏恢复时的纯黑 → 完整页面渐显（只作用于宿主最终合成，不改页面动画）。
static bool g_revealFxActive = false;      // 仅 UI 线程访问
static ULONGLONG g_revealFxStart = 0;
static const UINT_PTR kRevealFxTimerId = 1008;
static const ULONGLONG kRevealFadeMs = 320;
static void Log(const wchar_t* fmt, ...);   // 日志线程/实现定义在下方；渐显计时日志复用异步队列

// WrongPasswordOptics 动画曲线（与 index.html 的 OPTICS_KEYS 相同，这里是单个 0..1 段）。
static double WrongOpticsCurve(double t)
{
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    const double outX = 0.0016863406635820866;
    const double outY = 297.050048828125 * outX;
    const double inX = 0.0;
    const double inY = 1.0 - 0.00181258050724864;
    double s = t;
    for (int k = 0; k < 10; ++k)
    {
        double mt = 1.0 - s;
        double x = 3.0 * mt * mt * s * outX + 3.0 * mt * s * s * inX + s * s * s;
        double dx = 3.0 * mt * mt * outX + 6.0 * mt * s * (inX - outX) + 3.0 * s * s * (1.0 - inX);
        if (fabs(x - t) < 1e-6 || fabs(dx) < 1e-7) break;
        s -= (x - t) / dx;
        if (s < 0.0) s = 0.0;
        if (s > 1.0) s = 1.0;
    }
    double mt = 1.0 - s;
    return 3.0 * mt * mt * s * outY + 3.0 * mt * s * s * inY + s * s * s;
}

static double WrongFxZoomAt(ULONGLONG now)
{
    if (!g_wrongFxActive) return 1.0;
    double elapsed = (double)(now - g_wrongFxStart) / 1000.0;
    if (elapsed >= (double)kWrongFxDurationMs / 1000.0) return 1.0;
    double p = (elapsed - 0.1);
    double fov = 110.0;
    if (p > 0.0)
    {
        if (p > 1.0) p = 1.0;
        double ov = WrongOpticsCurve(p);
        if (ov < 0.0) ov = 0.0;
        if (ov > 1.0) ov = 1.0;
        fov = 110.0 * (1.0 - ov);
    }
    return 1.0 + 0.07 * (fov / 110.0);
}

// RedBG Image Fade 的 Unity 加权曲线（index.html 的 RED_FADE_KEYS），返回 0..1 的淡出进度。
static double WrongRedCurve(double t)
{
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    const double outX = 0.34907251596450806;
    const double outY = 1.0098320245742798 * outX;
    const double inX = 0.0;
    const double inY = 1.0 - 0.0017919159727171063;
    double s = t;
    for (int k = 0; k < 10; ++k)
    {
        double mt = 1.0 - s;
        double x = 3.0 * mt * mt * s * outX + 3.0 * mt * s * s * inX + s * s * s;
        double dx = 3.0 * mt * mt * outX + 6.0 * mt * s * (inX - outX) + 3.0 * s * s * (1.0 - inX);
        if (fabs(x - t) < 1e-6 || fabs(dx) < 1e-7) break;
        s -= (x - t) / dx;
        if (s < 0.0) s = 0.0;
        if (s > 1.0) s = 1.0;
    }
    double mt = 1.0 - s;
    return 3.0 * mt * mt * s * outY + 3.0 * mt * s * s * inY + s * s * s;
}

static double WrongFxRedAt(ULONGLONG now)
{
    if (!g_wrongFxActive) return 0.0;
    double elapsed = (double)(now - g_wrongFxStart) / 1000.0;
    double p = elapsed - 0.1;   // 原页面在 OnWrongPassword 后 100ms 才亮起红幕并开始 1s 淡出
    if (p < 0.0) return 0.0;
    if (p > 1.0) return 0.0;
    double cv = WrongRedCurve(p);
    if (cv < 0.0) cv = 0.0;
    if (cv > 1.0) cv = 1.0;
    return 0.6 * (1.0 - cv);
}

static double RevealFxAlphaAt(ULONGLONG now)
{
    if (!g_revealFxActive) return 1.0;
    ULONGLONG elapsed = now - g_revealFxStart;
    if (elapsed >= kRevealFadeMs) return 1.0;
    double t = (double)elapsed / (double)kRevealFadeMs;
    double inv = 1.0 - t;
    return 1.0 - inv * inv * inv;   // ease-out：一开始就有可见进展，后半段柔和落定
}

static void StartRevealFade(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    if (g_revealFxActive) return;   // 同一轮显示只启动一次，不因额外的就绪通知重置进度
    g_revealFxActive = true;
    g_revealFxStart = GetTickCount64();
    SetTimer(hwnd, kRevealFxTimerId, 15, nullptr);
    Log(L"reveal-fx: page fade-in from black started (%llums ease-out)", kRevealFadeMs);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void StopRevealFade(HWND hwnd)
{
    if (!g_revealFxActive) return;
    g_revealFxActive = false;
    if (hwnd && IsWindow(hwnd)) KillTimer(hwnd, kRevealFxTimerId);
}

// 宿主最终合成的两层轻量处理：
//  · redQ：与 #redbg 相同的径向红色 screen 混合（错误密码的 100ms 保持 + 1s 曲线淡出）；
//  · revealAlpha：页面出现时整帧乘亮度，0=纯黑、1=原画面（320ms ease-out）。
// 先按当前帧的系数生成 256 级/通道查表，逐像素只需一次 sqrt + 几次查表；不修改 CEF 原始帧，也不迫使浏览器重绘整页。
static void ApplyHostFrameFx(const unsigned char* src, unsigned char* dst, int w, int h, double q, double revealAlpha)
{
    static const int N = 128;
    static float baseR[N + 2], baseG[N + 2], baseB[N + 2];
    static std::vector<float> nx2;
    static unsigned char lutR[N + 2][256], lutG[N + 2][256], lutB[N + 2][256];
    static bool built = false;
    static int builtW = 0, builtH = 0;
    if (!built || builtW != w || builtH != h)
    {
        built = true; builtW = w; builtH = h;
        // index.html layout：RedBG 是 root 向四周扩 25% 的 1.5W×1.5H 盒子；
        // radial-gradient ellipse at 50% 45%，默认 farthest-corner。
        double rx = w * 1.114961;   // 对 16:9 的渐变盒精确解；row 的 y 半径随 h/w 同比例
        double ry = rx * (double)h / (double)w;
        double cx = w * 0.5, cy = h * 0.425;
        nx2.resize(w);
        for (int x = 0; x < w; ++x)
        {
            double nx = ((double)x + 0.5 - cx) / rx;
            nx2[x] = (float)(nx * nx);
        }
        for (int i = 0; i <= N + 1; ++i)
        {
            double r = (double)i / N;
            double sr, sg, sb, sa;
            if (r <= 0.55)
            {
                double f = r / 0.55;
                sr = 255.0 - 75.0 * f; sg = 40.0 * (1.0 - f); sb = sg; sa = 0.35 + 0.20 * f;
            }
            else
            {
                double f = (r - 0.55) / 0.45; if (f > 1.0) f = 1.0;
                sr = 180.0 - 100.0 * f; sg = 0.0; sb = 0.0; sa = 0.55 + 0.20 * f;
            }
            baseR[i] = (float)(sa * sr / 255.0);
            baseG[i] = (float)(sa * sg / 255.0);
            baseB[i] = (float)(sa * sb / 255.0);
        }
    }
    // 把红色 screen 系数和渐显亮度合成到 256 级/通道的查表里。
    if (revealAlpha < 0.0) revealAlpha = 0.0;
    if (revealAlpha > 1.0) revealAlpha = 1.0;
    for (int i = 0; i <= N + 1; ++i)
    {
        float kr = (float)(q * baseR[i]), kg = (float)(q * baseG[i]), kb = (float)(q * baseB[i]);
        for (int v = 0; v < 256; ++v)
        {
            int vr = (int)((v + kr * (255 - v)) * revealAlpha + 0.5f);
            int vg = (int)((v + kg * (255 - v)) * revealAlpha + 0.5f);
            int vb = (int)((v + kb * (255 - v)) * revealAlpha + 0.5f);
            lutR[i][v] = (unsigned char)(vr > 255 ? 255 : vr);
            lutG[i][v] = (unsigned char)(vg > 255 ? 255 : vg);
            lutB[i][v] = (unsigned char)(vb > 255 ? 255 : vb);
        }
    }
    const double rx = w * 1.114961;
    const double ry = rx * (double)h / (double)w;
    const double cy = h * 0.425;
    for (int y = 0; y < h; ++y)
    {
        double ny = ((double)y + 0.5 - cy) / ry;
        float ny2f = (float)(ny * ny);
        const unsigned char* sp = src + (size_t)y * w * 4;
        unsigned char* dp = dst + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x)
        {
            float rr = sqrtf(nx2[x] + ny2f);
            int i = (int)(rr * N);
            if (i > N + 1) i = N + 1;
            dp[0] = lutB[i][sp[0]];
            dp[1] = lutG[i][sp[1]];
            dp[2] = lutR[i][sp[2]];
            dp[3] = 255;
            sp += 4; dp += 4;
        }
    }
}
static DWORD WINAPI HardExitThread(LPVOID)
{
    Sleep(1500);
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
static volatile LONG g_shownSignal = 0;  // 已收到 CEF 的第一帧画面
static volatile DWORD g_mainTid = 0;     // UI/主线程 tid（= CEF 浏览器主线程）
// ---- UI 线程卡顿诊断：记录最近处理的两条窗口消息（1004 监督每 150ms 跑一次，发现间隔>2s 说明中间被什么堵住了）----
static volatile LONG g_lastMsgId = 0, g_prevMsgId = 0;
static volatile ULONGLONG g_lastMsgTick = 0, g_prevMsgTick = 0;

// ---- 异步日志 ----
// 2026-12-22 抓到卡死现场（v25 stacks.log）：浏览器主线程 tid=352 停在 ntdll!ZwWriteFile → KERNELBASE!WriteFile → ucrtbase，
// 子进程 15s 连不上 Mojo 自行退出，画面黑屏几十秒~数分钟。UI 线程（同时是 CEF 浏览器主线程）绝不能再做同步文件写入：
// Log() 只在内存队列里追加一行，真正写盘由 LogWriterThread 专职完成（写盘卡住也拖不住 UI 线程）。
static CRITICAL_SECTION g_logCs;
static bool g_logCsInit = false;
static volatile LONG g_logInitState = 0;
static std::vector<std::string> g_logPending;
static const size_t kLogPendingMax = 4000;

static DWORD WINAPI LogWriterThread(LPVOID)
{
    // 正式运行写固定 SYSTEM 日志；仅本地权限不足的回归/调试可用 PHIGR_LOG_PATH 重定向。
    wchar_t overridePath[1024] = {};
    DWORD overrideLen = GetEnvironmentVariableW(L"PHIGR_LOG_PATH", overridePath, 1024);
    std::wstring logPath = (overrideLen > 0 && overrideLen < 1024) ? std::wstring(overridePath, overrideLen) : std::wstring(kLogPath);
    for (;;)
    {
        Sleep(80);
        std::vector<std::string> batch;
        EnterCriticalSection(&g_logCs);
        batch.swap(g_logPending);
        LeaveCriticalSection(&g_logCs);
        if (batch.empty()) continue;
        std::string all;
        size_t total = 0;
        for (auto& s : batch) total += s.size();
        all.reserve(total);
        for (auto& s : batch) all += s;
        HANDLE h = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD w = 0; const char* p = all.data(); DWORD left = (DWORD)all.size();
            while (left > 0) { if (!WriteFile(h, p, left, &w, nullptr) || w == 0) break; p += w; left -= w; }
            CloseHandle(h);
        }
    }
    return 0;
}

// 日志脱敏：绝不把 "password":"..." 的明文写入 cefhost.log
static std::wstring RedactSensitiveForLog(const std::wstring& s)
{
    std::wstring out = s;
    size_t k = out.find(L"\"password\"");
    if (k == std::wstring::npos) return out;
    size_t colon = out.find(L':', k + 10);
    if (colon == std::wstring::npos) return out;
    size_t q1 = out.find(L'"', colon + 1);
    if (q1 == std::wstring::npos) return out;
    size_t i = q1 + 1;
    bool esc = false;
    for (; i < out.size(); ++i)
    {
        wchar_t c = out[i];
        if (esc) { esc = false; continue; }
        if (c == L'\\') { esc = true; continue; }
        if (c == L'"') break;
    }
    if (i >= out.size()) return out;
    return out.substr(0, q1 + 1) + L"***" + out.substr(i);
}

static void LogInit()
{
    if (InterlockedCompareExchange(&g_logInitState, 1, 0) == 0)
    {
        InitializeCriticalSection(&g_logCs);
        CreateDirectoryW(L"C:\\ProgramData\\PhigrOSCP", nullptr);
        g_logCsInit = true;
        HANDLE t = CreateThread(nullptr, 0, LogWriterThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    else
    {
        while (!g_logCsInit) Sleep(1);
    }
}

static void Log(const wchar_t* fmt, ...)
{
    wchar_t buf[2048];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = _snwprintf(buf, 2000, L"[%02d:%02d:%02d.%03d p%lu] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentProcessId());
    if (n < 0) n = 0;
    va_list ap; va_start(ap, fmt);
    int m = _vsnwprintf(buf + n, 2000 - n, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    n += m; if (n > 2000) n = 2000;
    buf[n++] = L'\n';
    char u8[8192];
    int len = WideCharToMultiByte(CP_UTF8, 0, buf, n, u8, sizeof(u8), nullptr, nullptr);
    if (len <= 0) return;
    LogInit();
    EnterCriticalSection(&g_logCs);
    if (g_logPending.size() < kLogPendingMax) g_logPending.emplace_back(u8, (size_t)len);
    LeaveCriticalSection(&g_logCs);
}

// v34：开屏时间轴同步文件（SYSTEM 宿主写，用户态 Shell 读）：密码正确后页面开屏开始时写入，
// Shell 以同一个 start_ms 作为动画时间原点，桌面切换后无缝接续（不重播）。
static void WriteSplashSync()
{
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ui; ui.LowPart = ft.dwLowDateTime; ui.HighPart = ft.dwHighDateTime;
    unsigned long long unixMs = (ui.QuadPart - 116444736000000000ULL) / 10000ULL;
    CreateDirectoryW(L"C:\\ProgramData\\PhigrOSCP", nullptr);
    std::string body = "start_ms=" + std::to_string(unixMs) + "\n";
    HANDLE h = CreateFileW(L"C:\\ProgramData\\PhigrOSCP\\splash_sync.txt", GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE)
    {
        DWORD w = 0;
        WriteFile(h, body.data(), (DWORD)body.size(), &w, nullptr);
        CloseHandle(h);
        Log(L"splash-start: wrote sync file start_ms=%llu", unixMs);
    }
    else
    {
        Log(L"splash-start: write sync file FAILED err=%lu", GetLastError());
    }
}

static void LogSlow(const wchar_t* what, ULONGLONG t0, ULONGLONG thrMs)
{
    ULONGLONG d = GetTickCount64() - t0;
    if (d > thrMs) Log(L"%s slow %llums", what, d);
}

static void QuitApp(const wchar_t* why)
{
    if (g_quitting) return;
    g_quitting = true;
    Log(L"quit: %s", why);
    if (g_browser.get() && g_browser->GetHost().get())
    {
        g_browser->GetHost()->CloseBrowser(true); // 走 CloseBrowser -> OnBeforeClose 再退出消息循环
    }
    else
    {
        if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
        CefQuitMessageLoop();
    }
}

// ---------------- 地图页「返回」→ 黑屏后退出本次自定义界面，回到 Windows 原生登录界面 ----------------
// 链路：页面 backToMenu() 盖黑幕 + 派发 Back_To_the_Menu → PhigrHost.event → console PHIGR_MSG
//       → OnConsoleMessage 识别 → 管道发 BYENATIVE 通知 CP「本次锁屏别再重拉宿主」→
//         等宿主帧缓冲真正全黑（最多 5s）→ WM_APP+15 → QuitApp。
// 下一次锁屏（Win+L / 注销 / 开机）会启动新的 LogonUI 进程，CP 状态复位，照常拉起自定义界面。
// 旧的「点返回→睡眠」方案（SetSuspendState）已按用户要求废弃。
static void PipeSendUtf8(const std::string& s);   // 定义在管道桥一节
static volatile LONG g_exitArmed = 0;

static bool FrameLooksBlack()
{
    bool black = true;
    EnterCriticalSection(&g_frameCs);
    if (g_fw <= 0 || g_fh <= 0 || g_frame.empty()) black = false;
    else
    {
        const unsigned char* p = g_frame.data();
        size_t n = (size_t)g_fw * g_fh, nb = 0, tot = 0;
        for (size_t i = 0; i < n; i += 97) { const unsigned char* q = p + i * 4; if ((int)q[0] + q[1] + q[2] > 24) nb++; tot++; }
        // 全屏黑幕（#RPCN_blackout opacity 1）：非黑像素应≈0；留 0.3% 容差
        black = (tot > 0 && nb * 1000 <= tot * 3);
    }
    LeaveCriticalSection(&g_frameCs);
    return black;
}

static DWORD WINAPI ExitAfterBlackThread(LPVOID p)
{
    LONG armedPaint = (LONG)(INT_PTR)p;
    ULONGLONG t0 = GetTickCount64();
    bool black = false;
    // 等宿主收到 Back 之后的至少一帧新画面且整屏全黑（黑幕 1s 淡入）
    for (;;)
    {
        if (InterlockedCompareExchange(&g_paintCount, 0, 0) > armedPaint && FrameLooksBlack()) { black = true; break; }
        if (GetTickCount64() - t0 > 5000) break;
        Sleep(60);
    }
    Sleep(120);   // 黑帧稳定
    Log(L"back: black=%d waited=%llums -> quit host (native LogonUI)", (int)black, GetTickCount64() - t0);
    if (g_hwnd && IsWindow(g_hwnd)) PostMessage(g_hwnd, WM_APP + 15, 0, 0);   // UI 线程走 QuitApp
    return 0;
}

static void ExitToNativeOnBackToMenu()
{
    if (InterlockedCompareExchange(&g_exitArmed, 1, 0) != 0) return;   // 只响应一次
    PipeSendUtf8("BYENATIVE\n");   // 先通知 CP：本次锁屏用户主动退回原生，ProbeKeeper 不要重拉宿主
    LONG pc = InterlockedCompareExchange(&g_paintCount, 0, 0);
    Log(L"back: Back_To_the_Menu seen (paintCount=%ld) -> BYENATIVE sent, exit after blackout", pc);
    HANDLE t = CreateThread(nullptr, 0, ExitAfterBlackThread, (LPVOID)(INT_PTR)pc, 0, nullptr);
    if (t) CloseHandle(t);
}

// ESC / F12 逃生口：与 Back 相同，通知 CP「本次锁屏退回原生」并清除守卫事件，再退出宿主。
// （此前直接 QuitApp 不发 BYENATIVE：CP ProbeKeeper 会把宿主重新拉起、守卫也会在间隙盖黑幕。）
static DWORD WINAPI EscToNativeThread(LPVOID)
{
    Sleep(250);   // 给 CP 命名管道线程处理 BYENATIVE / 清除 Local\PhigrOS_UnlockCover 的时间
    if (g_hwnd && IsWindow(g_hwnd)) PostMessage(g_hwnd, WM_APP + 16, 0, 0);
    return 0;
}

static void EscToNative(const wchar_t* why)
{
    if (InterlockedCompareExchange(&g_exitArmed, 1, 0) != 0) return;
    PipeSendUtf8("BYENATIVE\n");
    Log(L"esc: %s -> BYENATIVE sent, quit host (native LogonUI)", why);
    HANDLE t = CreateThread(nullptr, 0, EscToNativeThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

// ---------------- 与 Credential Provider 的命名管道桥 ----------------
// 页面 JS -> console.log('PHIGR_MSG {...}') -> 主机解析 -> 管道 "PHIGR {...}\n" -> CP
// CP -> 管道 "VERDICT wrong|accept\n" -> 主机 -> ExecuteJavaScript("window.__phigrVerdict('...')")
static volatile LONG g_pageAlive = 0;   // 页面 JS 是否已跑起来（收到过 console 消息或 load 完成）
static HANDLE g_pipe = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_pipeCs;
static bool g_pipeCsInit = false;
static const wchar_t* kCpPipe = L"\\\\.\\pipe\\PhigrOSCP_UI";

// ---------------- 卡死诊断：页面 12s/37s/62s 还没跑起来时，抓取所有 phigr_ui 进程各线程的调用栈 ----------------
// 输出到 C:\ProgramData\PhigrOSCP\stacks.log（模块名+偏移 [+符号名]），用来定位浏览器主线程卡在哪。
static FILE* g_stackF = nullptr;
static HANDLE g_stackProc = nullptr;

static void EnsureDebugPriv()
{
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
    {
        TOKEN_PRIVILEGES tp = {}; tp.PrivilegeCount = 1;
        if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid))
        {
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
        }
        CloseHandle(tok);
    }
}

static BOOL CALLBACK StackReadMem(HANDLE, DWORD64 addr, PVOID buf, DWORD size, LPDWORD read)
{
    SIZE_T rd = 0;
    BOOL ok = ReadProcessMemory(g_stackProc, (LPCVOID)addr, buf, (SIZE_T)size, &rd);
    if (read) *read = (DWORD)rd;
    return ok;
}

static void StackLogW(const wchar_t* fmt, ...)
{
    if (!g_stackF) return;
    wchar_t buf[1024];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = _snwprintf(buf, 900, L"[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    if (n < 0) n = 0;
    va_list ap; va_start(ap, fmt);
    _vsnwprintf(buf + n, 900 - n, fmt, ap);
    va_end(ap);
    wcscat(buf, L"\n");
    fputws(buf, g_stackF);
    fflush(g_stackF);
}

static void StackModAddr(HANDLE hProc, DWORD64 addr, wchar_t* out, int cch)
{
    HMODULE mods[1024]; DWORD need = 0;
    out[0] = 0;
    if (!EnumProcessModulesEx(hProc, mods, sizeof(mods), &need, LIST_MODULES_ALL)) return;
    int n = (int)(need / sizeof(HMODULE)); if (n > 1023) n = 1023;
    for (int i = 0; i < n; ++i)
    {
        MODULEINFO mi = {};
        if (!GetModuleInformation(hProc, mods[i], &mi, sizeof(mi))) continue;
        DWORD64 base = (DWORD64)mi.lpBaseOfDll;
        if (addr >= base && addr < base + mi.SizeOfImage)
        {
            wchar_t name[MAX_PATH] = {};
            GetModuleBaseNameW(hProc, mods[i], name, MAX_PATH);
            _snwprintf(out, cch, L"%s+0x%llx", name, (unsigned long long)(addr - base));
            return;
        }
    }
    _snwprintf(out, cch, L"0x%llx", (unsigned long long)addr);
}

static void DumpStacksOnce(const wchar_t* tag)
{
    CreateDirectoryW(L"C:\\ProgramData\\PhigrOSCP", nullptr);
    if (!g_stackF) g_stackF = _wfopen(L"C:\\ProgramData\\PhigrOSCP\\stacks.log", L"a, ccs=UTF-8");
    if (!g_stackF) { Log(L"stackwatch: stacks.log open FAILED"); return; }
    Log(L"stackwatch: stacks.log open ok, dumping [%ls]", tag);
    EnsureDebugPriv();
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    DWORD selfPid = GetCurrentProcessId();
    DWORD pids[32]; int np = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32W pe = {}; pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) do { if (_wcsicmp(pe.szExeFile, L"phigr_ui.exe") == 0 && np < 32) pids[np++] = pe.th32ProcessID; } while (Process32NextW(snap, &pe));
        CloseHandle(snap);
    }
    StackLogW(L"==== dump[%ls] pid=%lu procs=%d ====", tag, selfPid, np);
    for (int pi = 0; pi < np; ++pi)
    {
        DWORD pid = pids[pi];
        HANDLE h = (pid == selfPid) ? GetCurrentProcess()
                 : OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_SUSPEND_RESUME, FALSE, pid);
        if (!h) { StackLogW(L"pid=%lu open failed err=%lu", pid, GetLastError()); continue; }
        g_stackProc = h;
        if (!SymInitializeW(h, nullptr, FALSE)) StackLogW(L"pid=%lu SymInitialize failed err=%lu", pid, GetLastError());
        HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (ts != INVALID_HANDLE_VALUE)
        {
            THREADENTRY32 te = {}; te.dwSize = sizeof(te);
            if (Thread32First(ts, &te)) do
            {
                if (te.th32OwnerProcessID != pid || te.th32ThreadID == GetCurrentThreadId()) continue;
                HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
                if (!ht) { StackLogW(L"pid=%lu tid=%lu open thread failed err=%lu", pid, te.th32ThreadID, GetLastError()); continue; }
                if (SuspendThread(ht) == (DWORD)-1) { CloseHandle(ht); continue; }
                CONTEXT ctx = {}; ctx.ContextFlags = CONTEXT_FULL;
                if (GetThreadContext(ht, &ctx))
                {
                    wchar_t pc[256]; StackModAddr(h, ctx.Rip, pc, 255);
                    StackLogW(L"--- pid=%lu tid=%lu pc=%ls ---", pid, te.th32ThreadID, pc);
                    STACKFRAME64 sf = {};
                    sf.AddrPC.Offset = ctx.Rip; sf.AddrPC.Mode = AddrModeFlat;
                    sf.AddrFrame.Offset = ctx.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
                    sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;
                    for (int f = 0; f < 24; ++f)
                    {
                        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, h, ht, &sf, &ctx, StackReadMem, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
                        if (sf.AddrPC.Offset == 0) break;
                        wchar_t ma[256]; StackModAddr(h, sf.AddrPC.Offset, ma, 255);
                        wchar_t sw[256] = L"";
                        DWORD64 disp = 0;
                        BYTE sbuf[sizeof(SYMBOL_INFO) + 512];
                        SYMBOL_INFO* si = (SYMBOL_INFO*)sbuf; si->SizeOfStruct = sizeof(SYMBOL_INFO); si->MaxNameLen = 255;
                        if (SymFromAddr(h, sf.AddrPC.Offset, &disp, si))
                        {
                            for (int k = 0; k < 255 && si->Name[k]; ++k) sw[k] = (wchar_t)si->Name[k];
                            sw[255] = 0;
                        }
                        StackLogW(L"    #%02d %ls %ls", f, ma, sw);
                    }
                }
                ResumeThread(ht);
                CloseHandle(ht);
            } while (Thread32Next(ts, &te));
            CloseHandle(ts);
        }
        SymCleanup(h);
        if (h != GetCurrentProcess()) CloseHandle(h);
    }
    g_stackProc = nullptr;
    StackLogW(L"==== end dump[%ls] ====", tag);
}

static DWORD WINAPI StackWatchThread(LPVOID)
{
    Log(L"stackwatch: thread started (main tid=%lu)", g_mainTid);
    static const ULONGLONG kAt[4] = { 30000, 60000, 90000, 120000 };
    ULONGLONG t0 = GetTickCount64();
    for (int i = 0; i < 4; ++i)
    {
        ULONGLONG now = GetTickCount64();
        if (t0 + kAt[i] > now) Sleep((DWORD)(t0 + kAt[i] - now));
        LONG shown = InterlockedCompareExchange(&g_shownSignal, 1, 1);
        Log(L"stackwatch: tick i=%d shown=%ld", i, shown);
        if (shown) return 0;
        DumpStacksOnce(i == 0 ? L"stall30" : (i == 1 ? L"stall60" : (i == 2 ? L"stall90" : L"stall120")));
        Log(L"stackwatch: dump i=%d returned", i);
    }
    // 120s 仍没有任何画面内容：不再无限黑屏死等 —— 自杀，让 CP 的 ProbeKeeper 1.5s 内重拉一个全新实例（新 profile 目录）
    if (!InterlockedCompareExchange(&g_shownSignal, 1, 1))
    {
        Log(L"stackwatch: no content after 120s -> self terminate for relaunch");
        Sleep(150);   // 给异步日志线程一点落盘时间
        TerminateProcess(GetCurrentProcess(), 0);
    }
    return 0;
}

// 【2026-12-22 卡死根因】宿主与 CP 的命名管道原来用的是“同步句柄”：
//   PipeThreadProc 在该句柄上挂着阻塞式 ReadFile，UI 线程又在同一句柄上 WriteFile。
//   同步句柄的 I/O 是串行的：挂起的 ReadFile 没完成前，WriteFile 会一直阻塞在 ntdll!ZwWriteFile。
//   页面一启动 console.log('PHIGR_MSG host-ready') → OnConsoleMessage → PipeSendUtf8 → 卡死。
//   直到 CP 主动写了一行（UNLOCK/VERDICT，或用户恰好碰了原生密码框）完成宿主的 ReadFile，阻塞的写入才放行：
//   这就是“随机卡 10~200 秒后自己好了”的来历；本轮之前没被识别，是因为 2000 页的 host-ready 恰好赶在管道连上之前。
// 修复：句柄改用 FILE_FLAG_OVERLAPPED，读写都带自己的 EVENT+OVERLAPPED，互不阻塞；写最多等 800ms，绝不死锁 UI 线程。
static void PipeSendUtf8(const std::string& s)
{
    if (!g_pipeCsInit) return;
    EnterCriticalSection(&g_pipeCs);
    HANDLE h = g_pipe;
    if (h != INVALID_HANDLE_VALUE && h != nullptr)
    {
        std::string* data = new std::string(s);   // 堆上缓冲：取消时内核可能还在引用
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        OVERLAPPED ov = {}; ov.hEvent = ev;
        BOOL ok = WriteFile(h, data->data(), (DWORD)data->size(), nullptr, &ov);
        DWORD w = 0;
        if (!ok && GetLastError() == ERROR_IO_PENDING)
        {
            if (WaitForSingleObject(ev, 800) == WAIT_OBJECT_0) ok = GetOverlappedResult(h, &ov, &w, FALSE);
            else { CancelIoEx(h, &ov); GetOverlappedResult(h, &ov, &w, TRUE); ok = FALSE; }
        }
        else if (ok) { ok = GetOverlappedResult(h, &ov, &w, TRUE); }
        CloseHandle(ev);
        delete data;
    }
    LeaveCriticalSection(&g_pipeCs);
}

// 单实例：新实例启动时先把旧宿主“劝退”（WM_APP+11 → 旧实例走正常退出，桌面不会留下僵死帧），
// 超时未退再 TerminateProcess 兜底。
static void KillOtherInstances()
{
    HWND old = nullptr;
    int waited = 0;
    while ((old = FindWindowW(L"PhigrOSCefHostWnd", nullptr)) != nullptr && waited < 2000)
    {
        if (waited == 0) { Log(L"replace: asking old host hwnd=%p to quit", old); PostMessageW(old, WM_APP + 11, 0, 0); }
        Sleep(100);
        waited += 100;
    }
    if (old) Log(L"replace: old host still alive after %dms, terminate fallback", waited);

    DWORD me = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe; ZeroMemory(&pe, sizeof(pe)); pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe))
    {
        do
        {
            if (_wcsicmp(pe.szExeFile, L"phigr_ui.exe") == 0 && pe.th32ProcessID != me)
            {
                HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (h) { TerminateProcess(h, 0); CloseHandle(h); }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

static std::wstring InputDesktopName()
{
    HDESK h = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!h) return L"?";
    wchar_t name[128] = L"?"; DWORD need = 0;
    GetUserObjectInformationW(h, UOI_NAME, name, sizeof(name), &need);
    CloseDesktop(h);
    return name;
}

// ===================== v37：登录成功后的桌面平滑渐显 =====================
// 宿主窗口属于 Winlogon 桌面，输入桌面切到 Default 后它就不再可见，无法在桌面上做淡出。
// 因此接受密码后由宿主拉起一个轻量辅助进程，并让该进程直接运行在 Winlogon\WinSta0 的
// “Default”桌面：它先盖一层纯黑置顶、鼠标穿透的分层窗口，使 Winlogon 黑幕 → 用户桌面
// 之间保持连续黑色；确认桌面已切换且 Explorer 桌面窗口已可见后，再把黑色按 smoothstep
// 在 900ms 内渐隐到 0，露出完整桌面。辅助进程只画 GDI 黑色渐变，不初始化 CEF。
static const wchar_t* kFadeOverlayClass = L"PhigrOSDesktopFadeOverlay";
static const int kFadeOverlayMs = 900;
static const int kFadeShellWaitMs = 1800;
static const int kFadeSwitchWaitMs = 150000;

static LRESULT CALLBACK FadeOverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void PumpFadeMessages()
{
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

// v38：渐显不再由辅助进程逐帧改 USER32 透明度。旧路径在开机繁忙时会被调度，
// 真实登录日志里 900ms 只有 141 次透明度变化、6 个 >=12ms 的长间隔。
// 这里把纯黑表面交给 DirectComposition，只提交一次三次缓动动画；之后由 DWM
// 合成器按显示器刷新节拍自行插值，辅助进程不再参与每一帧。任何一步失败都回退旧路径。
static const wchar_t* kFadeDcompClass = L"PhigrOSDesktopFadeDComp";

struct DcompFadeObjects
{
    HWND hwnd = nullptr;
    ID3D11Device* d3d = nullptr;
    ID2D1Device* d2d = nullptr;
    IDCompositionDevice* device = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* visual = nullptr;
    IDCompositionSurface* surface = nullptr;
    IDCompositionEffectGroup* effect = nullptr;
    IDCompositionAnimation* opacity = nullptr;

    void Destroy()
    {
        if (opacity) { opacity->Release(); opacity = nullptr; }
        if (effect) { effect->Release(); effect = nullptr; }
        if (surface) { surface->Release(); surface = nullptr; }
        if (visual) { visual->Release(); visual = nullptr; }
        if (target) { target->Release(); target = nullptr; }
        if (device) { device->Release(); device = nullptr; }
        if (d2d) { d2d->Release(); d2d = nullptr; }
        if (d3d) { d3d->Release(); d3d = nullptr; }
        if (hwnd)
        {
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }
};

static LRESULT CALLBACK FadeDcompWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool PrepareDcompFade(DcompFadeObjects& o, HINSTANCE hi, int vx, int vy, int vw, int vh)
{
    const wchar_t* stage = L"register-class";
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = FadeDcompWndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kFadeDcompClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        Log(L"fade: DComp RegisterClassExW failed err=%lu -> layered GDI fallback", GetLastError());
        return false;
    }

    // WS_EX_NOREDIRECTIONBITMAP：窗口自身没有 GDI 背景，画面完全由下面的合成 visual 提供。
    // 鼠标点击由 WM_NCHITTEST=HTTRANSPARENT 穿透，不抢焦点。
    o.hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kFadeDcompClass, L"PhigrOS Desktop Fade", WS_POPUP,
        vx, vy, vw, vh, nullptr, nullptr, hi, nullptr);
    if (!o.hwnd)
    {
        Log(L"fade: DComp CreateWindowExW failed err=%lu -> layered GDI fallback", GetLastError());
        o.Destroy();
        return false;
    }

    stage = L"d3d11-device";
    D3D_FEATURE_LEVEL gotLevel = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &o.d3d, &gotLevel, nullptr);
    if (FAILED(hr))
    {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &o.d3d, &gotLevel, nullptr);
    }
    if (FAILED(hr) || !o.d3d)
    {
        Log(L"fade: DComp D3D11CreateDevice failed hr=0x%08lx -> layered GDI fallback", (unsigned long)hr);
        o.Destroy();
        return false;
    }

    stage = L"dxgi-query";
    IDXGIDevice* dxgiDevice = nullptr;
    hr = o.d3d->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice);
    if (FAILED(hr) || !dxgiDevice) goto failed;
    // 表面要用 ID2D1DeviceContext 绘制，DirectComposition 设备必须由关联的 D2D 设备创建；
    // 直接传 D3D 设备虽然能建对象，但 BeginDraw 会返回 E_INVALIDARG。
    stage = L"d2d-device";
    hr = D2D1CreateDevice(dxgiDevice, nullptr, &o.d2d);
    if (SUCCEEDED(hr) && o.d2d)
    {
        stage = L"dcomp-device";
        hr = DCompositionCreateDevice2(o.d2d, __uuidof(IDCompositionDevice), (void**)&o.device);
    }
    dxgiDevice->Release();
    if (FAILED(hr) || !o.device) goto failed;
    stage = L"target";
    hr = o.device->CreateTargetForHwnd(o.hwnd, TRUE, &o.target);
    if (FAILED(hr) || !o.target) goto failed;
    stage = L"visual";
    hr = o.device->CreateVisual(&o.visual);
    if (FAILED(hr) || !o.visual) goto failed;
    stage = L"surface";
    hr = o.device->CreateSurface((UINT)vw, (UINT)vh, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &o.surface);
    if (FAILED(hr) || !o.surface) goto failed;
    {
        // 在合成表面上铺一层不透明纯黑；alpha 由 visual 的 opacity 动画统一控制。
        const RECT rect = { 0, 0, vw, vh };
        POINT offset = { 0, 0 };
        ID2D1DeviceContext* dc = nullptr;
        stage = L"surface-begindraw";
        hr = o.surface->BeginDraw(&rect, __uuidof(ID2D1DeviceContext), (void**)&dc, &offset);
        if (FAILED(hr) || !dc) goto failed;
        const D2D1_COLOR_F black = { 0.0f, 0.0f, 0.0f, 1.0f };
        dc->Clear(black);
        dc->Release();
        stage = L"surface-enddraw";
        hr = o.surface->EndDraw();
        if (FAILED(hr)) goto failed;
    }
    stage = L"set-content";
    hr = o.visual->SetContent(o.surface);
    if (FAILED(hr)) goto failed;
    stage = L"effect-group";
    hr = o.device->CreateEffectGroup(&o.effect);
    if (FAILED(hr) || !o.effect) goto failed;
    stage = L"effect-opacity";
    hr = o.effect->SetOpacity(1.0f);
    if (FAILED(hr)) goto failed;
    stage = L"visual-effect";
    hr = o.visual->SetEffect(o.effect);
    if (FAILED(hr)) goto failed;
    stage = L"set-root";
    hr = o.target->SetRoot(o.visual);
    if (FAILED(hr)) goto failed;
    stage = L"commit";
    hr = o.device->Commit();
    if (FAILED(hr)) goto failed;
    Log(L"fade: DirectComposition surface ready %dx%d at (%d,%d)", vw, vh, vx, vy);
    return true;

failed:
    Log(L"fade: DirectComposition setup failed at %s hr=0x%08lx -> layered GDI fallback", stage, (unsigned long)hr);
    o.Destroy();
    return false;
}

static int RunDesktopFadeOverlay()
{
    LogInit();
    Log(L"fade: helper start desktop-process (no CEF)");
    // 仅用于本地回归：跳过桌面切换/Shell 等待，立即演示淡出（真实宿主永远不带这个参数）。
    const bool selfTest = wcsstr(GetCommandLineW(), L" --fade-test") != nullptr;
    // 仅用于本地回归：强制旧分层窗口回退，验证备用实现没有被改坏（真实宿主永远不带）。
    const bool forceGdi = wcsstr(GetCommandLineW(), L" --fade-gdi") != nullptr;
    HINSTANCE hi = GetModuleHandleW(nullptr);

    typedef HRESULT (WINAPI *DwmFlushFn)();
    typedef HRESULT (WINAPI *DwmIsCompositionEnabledFn)(BOOL*);
    HMODULE dwmLib = LoadLibraryW(L"dwmapi.dll");
    DwmFlushFn dwmFlush = dwmLib ? (DwmFlushFn)GetProcAddress(dwmLib, "DwmFlush") : nullptr;
    DwmIsCompositionEnabledFn dwmIsEnabled = dwmLib ? (DwmIsCompositionEnabledFn)GetProcAddress(dwmLib, "DwmIsCompositionEnabled") : nullptr;
    BOOL compositionOn = TRUE;
    if (dwmIsEnabled && FAILED(dwmIsEnabled(&compositionOn))) compositionOn = TRUE;

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) { vx = 0; vy = 0; vw = GetSystemMetrics(SM_CXSCREEN); vh = GetSystemMetrics(SM_CYSCREEN); }

    DcompFadeObjects comp;
    bool useDcomp = compositionOn && !forceGdi && PrepareDcompFade(comp, hi, vx, vy, vw, vh);
    HWND hwnd = nullptr;
    if (useDcomp)
    {
        hwnd = comp.hwnd;
        // 合成表面已是全黑并提交，再显示窗口：桌面切换前绝不先露出桌面。
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd, HWND_TOPMOST, vx, vy, vw, vh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        PumpFadeMessages();
    }
    else
    {
        static const wchar_t* kGdiFadeClass = L"PhigrOSDesktopFadeOverlay";
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = FadeOverlayWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = kGdiFadeClass;
        RegisterClassExW(&wc);   // 本进程独立实例，注册失败只会是极端资源问题
        hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            kGdiFadeClass, L"PhigrOS Desktop Fade", WS_POPUP,
            vx, vy, vw, vh, nullptr, nullptr, hi, nullptr);
        if (!hwnd)
        {
            Log(L"fade: CreateWindowExW FAILED err=%lu", GetLastError());
            if (dwmLib) FreeLibrary(dwmLib);
            return 2;
        }
        // 先设置全黑再显示：在桌面切换前额外一层保险，切换瞬间绝不会先闪出桌面。
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd, HWND_TOPMOST, vx, vy, vw, vh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        UpdateWindow(hwnd);
        PumpFadeMessages();
    }
    ULONGLONG t0 = GetTickCount64();
    Log(L"fade: overlay shown %dx%d at (%d,%d) [%s], waiting for desktop switch", vw, vh, vx, vy, useDcomp ? L"DirectComposition" : L"layered GDI fallback");

    if (selfTest)
    {
        Log(L"fade: self-test mode, skip desktop/shell waits");
    }
    // 阶段 1：等输入桌面离开 Winlogon（Winlogon 上宿主窗口仍由页面渐暗，此处不用重复计时）。
    for (; !selfTest;)
    {
        PumpFadeMessages();
        std::wstring in = InputDesktopName();
        if (in != L"Winlogon" && in != L"?")
        {
            Log(L"fade: input desktop -> %s after %llums", in.c_str(), GetTickCount64() - t0);
            break;
        }
        if (GetTickCount64() - t0 > (ULONGLONG)kFadeSwitchWaitMs)
        {
            Log(L"fade: switch wait timeout (%dms), abort overlay", kFadeSwitchWaitMs);
            if (useDcomp) comp.Destroy(); else DestroyWindow(hwnd);
            if (dwmLib) FreeLibrary(dwmLib);
            return 0;
        }
        Sleep(12);
    }

    // 阶段 2：等 Explorer 的桌面窗口可见（最多 1.8s），避免刚切桌面时把未绘制桌面的空白/闪烁露出来。
    // 遮罩创建时已置顶，这里不再每轮 SetWindowPos：切换瞬间反复抢 z-order 会让 Explorer 图标重排、看起来顿一下。
    ULONGLONG switched = GetTickCount64();
    for (; !selfTest;)
    {
        PumpFadeMessages();
        HWND shell = GetShellWindow();
        if (shell && IsWindowVisible(shell))
        {
            Log(L"fade: shell window visible after %llums", GetTickCount64() - switched);
            break;
        }
        if (GetTickCount64() - switched >= (ULONGLONG)kFadeShellWaitMs)
        {
            Log(L"fade: shell wait timeout (%dms), start fade anyway", kFadeShellWaitMs);
            break;
        }
        Sleep(16);
    }

    // 阶段 3：纯黑 opacity 1 → 0，smoothstep 曲线，900ms。
    // DirectComposition 自带的动画在这类低负载/远控显示上会把整张桌面的合成节拍降到约 180Hz；
    // 改为由本进程在每次 DwmFlush 后提交下一帧透明度，让桌面保持原有输出节拍，不再另设帧率上限。
    bool framePaced = dwmFlush && compositionOn;
    if (framePaced)
    {
        for (int settle = 0; settle < 2; ++settle)
        {
            if (FAILED(dwmFlush())) { framePaced = false; break; }
        }
    }
    LARGE_INTEGER qpf, qStart, qNow;
    QueryPerformanceFrequency(&qpf);
    QueryPerformanceCounter(&qStart);

    if (useDcomp)
    {
        Log(L"fade: starting desktop reveal (%dms smoothstep, DirectComposition frame-synchronized opacity)", kFadeOverlayMs);
    }
    else
    {
        Log(L"fade: starting desktop reveal (%dms smoothstep, %s)", kFadeOverlayMs, framePaced ? L"DWM frame-paced layered GDI" : L"1ms timer layered GDI fallback");
    }

    timeBeginPeriod(1);
    int lastAlpha = 255;
    int updates = 0;
    int flushFrames = 0;
    int instantFlushes = 0;
    bool manualUpdateFailed = false;
    LARGE_INTEGER qPrevPresent = {};
    std::vector<double> presentGaps;
    for (;;)
    {
        PumpFadeMessages();
        QueryPerformanceCounter(&qNow);
        double ms = (double)(qNow.QuadPart - qStart.QuadPart) * 1000.0 / (double)qpf.QuadPart;
        double t = ms >= (double)kFadeOverlayMs ? 1.0 : ms / (double)kFadeOverlayMs;
        double eased = t * t * (3.0 - 2.0 * t);
        int alpha = (int)(255.0 * (1.0 - eased) + 0.5);
        if (alpha < 0) alpha = 0;
        if (alpha > 255) alpha = 255;
        if (alpha != lastAlpha)
        {
            if (useDcomp)
            {
                HRESULT uhr = comp.effect->SetOpacity((float)alpha / 255.0f);
                if (SUCCEEDED(uhr)) uhr = comp.device->Commit();
                if (FAILED(uhr) && !manualUpdateFailed)
                {
                    manualUpdateFailed = true;
                    Log(L"fade: DirectComposition opacity update failed hr=0x%08lx", (unsigned long)uhr);
                }
            }
            else
            {
                SetLayeredWindowAttributes(hwnd, 0, (BYTE)alpha, LWA_ALPHA);
            }
            lastAlpha = alpha;
            ++updates;
        }
        if (t >= 1.0) break;
        if (framePaced)
        {
            HRESULT hr = dwmFlush();
            if (FAILED(hr))
            {
                Log(L"fade: DwmFlush failed hr=0x%08lx -> 1ms timer fallback", (unsigned long)hr);
                framePaced = false;
                continue;
            }
            LARGE_INTEGER qPresent;
            QueryPerformanceCounter(&qPresent);
            ++flushFrames;
            if (flushFrames > 1)
            {
                double gap = (double)(qPresent.QuadPart - qPrevPresent.QuadPart) * 1000.0 / (double)qpf.QuadPart;
                if (gap < 0.25) ++instantFlushes;
                presentGaps.push_back(gap);
            }
            qPrevPresent = qPresent;
            // 远程/虚拟显示驱动不进行真正的垂直同步时可能立刻返回；退回高精度计时，避免空转。
            if (flushFrames >= 12 && instantFlushes >= flushFrames - 1)
            {
                Log(L"fade: DWM flush is not pacing frames -> 1ms timer fallback");
                framePaced = false;
            }
        }
        else
        {
            Sleep(1);
        }
    }
    if (selfTest && !presentGaps.empty())
    {
        std::vector<double> sorted = presentGaps;
        std::sort(sorted.begin(), sorted.end());
        double sum = 0;
        for (double gap : sorted) sum += gap;
        size_t at50 = (sorted.size() - 1) * 50 / 100;
        size_t at95 = (sorted.size() - 1) * 95 / 100;
        size_t at99 = (sorted.size() - 1) * 99 / 100;
        Log(L"fade: presentation cadence samples=%zu avg=%.2fms p50=%.2fms p95=%.2fms p99=%.2fms max=%.2fms",
            sorted.size(), sum / sorted.size(), sorted[at50], sorted[at95], sorted[at99], sorted.back());
    }
    double maxGapMs = 0.0;
    int longGaps = 0;
    for (double gap : presentGaps)
    {
        if (gap > maxGapMs) maxGapMs = gap;
        if (gap >= 12.0) ++longGaps;
    }
    Log(L"fade: desktop reveal done, elapsed=%llums (curve=%dms, renderer=%s, compositorDriven=0, updates=%d, dwmFrames=%d, cadence max=%.2fms longGaps=%d)",
        GetTickCount64() - t0, kFadeOverlayMs, useDcomp ? L"DirectComposition frame-synchronized opacity" : L"layered GDI", updates, flushFrames, maxGapMs, longGaps);
    timeEndPeriod(1);
    if (useDcomp)
    {
        comp.Destroy();
    }
    else
    {
        ShowWindow(hwnd, SW_HIDE);
        DestroyWindow(hwnd);
    }
    if (dwmLib) FreeLibrary(dwmLib);
    Sleep(150);   // 给异步日志线程留出落盘时间；窗口已销毁，用户看不到这段等待
    return 0;
}

static void LaunchDesktopFadeOverlay()
{
    wchar_t exe[32768] = {};
    DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
    if (n == 0 || n >= sizeof(exe) / sizeof(exe[0]))
    {
        Log(L"fade: GetModuleFileNameW failed err=%lu, desktop fade disabled", GetLastError());
        return;
    }
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --fade-overlay";
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.lpDesktop = const_cast<LPWSTR>(L"WinSta0\\Default");
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    if (ok)
    {
        Log(L"fade: launched Default-desktop fade overlay pid=%lu", pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    else
    {
        Log(L"fade: CreateProcessW on Default desktop FAILED err=%lu", GetLastError());
    }
}

// 把键盘焦点从 LogonUI 自己的登录控件抢回宿主窗口（否则打字/回车都进了系统密码框）。
// 注意：不能用 AttachThreadInput 同步调用——若 LogonUI 主线程此刻正卡在我们的 CP 回调里会死锁
// （15:43 实测：首帧回调里 Attach 后整个消息循环卡死、CPU 归零）。宿主是前台进程 LogonUI 的子进程，
// 直接 SetForegroundWindow 即可；另外点击窗口时系统会按 WM_MOUSEACTIVATE 自动激活。
static void ForceFocus()
{
    if (!g_hwnd || !IsWindow(g_hwnd)) return;
    ULONGLONG t0 = GetTickCount64();
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    BringWindowToTop(g_hwnd);
    SetForegroundWindow(g_hwnd);
    SetActiveWindow(g_hwnd);
    SetFocus(g_hwnd);
    if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->SetFocus(true);
    LogSlow(L"ForceFocus", t0, 300);
}

static void InjectHostJs()
{
    if (!g_browser.get() || !g_browser->GetMainFrame().get()) return;
    const wchar_t* js =
        L"(function(){ if (window.PhigrHost) return; "
        L"window.PhigrHost={submit:function(p){console.log('PHIGR_MSG '+JSON.stringify({type:'submit',password:String(p)}));},"
        L"event:function(n){console.log('PHIGR_MSG '+JSON.stringify({type:'event',name:String(n)}));}};"
        L"console.log('PHIGR_MSG '+JSON.stringify({type:'host-ready'})); })();"
        L"(function(){ function vt(){ if(document.getElementById('phigr-lite-css'))return; var st=document.createElement('style'); st.id='phigr-lite-css';"
        L"st.textContent='*{backdrop-filter:none!important;-webkit-backdrop-filter:none!important;}'; (document.head||document.documentElement).appendChild(st); }"
        L"var t=setInterval(function(){ try{ vt(); if(document.getElementById('phigr-lite-css')) clearInterval(t);}catch(e){} }, 50); setTimeout(function(){clearInterval(t);}, 15000); })();";
    Log(L"InjectHostJs");
    ULONGLONG t0 = GetTickCount64();
    g_browser->GetMainFrame()->ExecuteJavaScript(js, g_browser->GetMainFrame()->GetURL(), 0);
    Log(L"InjectHostJs done in %llums", GetTickCount64() - t0);
}

// ---- 当前 Windows 用户的真实账户头像 → data URI 注入页面中央六边形 ----
// 查找顺序：HKLM\...\AccountPicture\Users\<SID>\Image448..32 指向的图片 → 用户配置目录 AccountPictures 里最大的图片
// → C:\ProgramData\Microsoft\User Account Pictures\<user>.png → user.png（系统默认头像）。
// 头像字节只在此处扫描/编码一次，并把可直接注入页面的 data URI 持久化缓存到 ProgramData。
// 每次请求仍会核对当前头像来源的路径、大小、创建时间和修改时间；完全一致就命中缓存，
// 用户换了头像（来源或任何时间戳变化）才重新读取图片、base64 编码并覆盖缓存。
static std::wstring g_userName;   // CP 通过 --user= 传入的默认登录用户名（宿主以 SYSTEM 运行，不能靠 GetUserName）

static bool ReadWholeFileW(const std::wstring& path, std::vector<unsigned char>& out)
{
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 8LL * 1024 * 1024) { CloseHandle(h); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD got = 0;
    BOOL ok = ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr);
    CloseHandle(h);
    if (!ok || got != (DWORD)out.size()) { out.clear(); return false; }
    return true;
}

// ---- 每次系统启动只在第一次成功登录时显示 SaturnOS 开屏 ----
// 不能把“守卫进程的 bootDone”当展示条件（它还会随着遮挡状态变化）；这里按 Windows 启动时刻
// 生成一个本次启动内稳定的编号，并在接受密码时记下。后续锁屏解锁读到同一个编号就跳过开屏，
// 页面继续保持黑底直到底层切到用户桌面，避免加载页刚露一点就消失的闪动。
static unsigned long long SplashBootId()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ui;
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    ULONGLONG unixSec = (ui.QuadPart - 116444736000000000ULL) / 10000000ULL;
    ULONGLONG uptimeSec = GetTickCount64() / 1000ULL;
    return unixSec > uptimeSec ? unixSec - uptimeSec : 0ULL;
}

static std::wstring SplashShownPath()
{
    // 正式运行固定在 ProgramData；环境变量只供隔离回归把标记写到测试目录。
    wchar_t overridePath[1024] = {};
    DWORD n = GetEnvironmentVariableW(L"PHIGR_SPLASH_STATE", overridePath, 1024);
    if (n > 0 && n < 1024) return std::wstring(overridePath, n);
    return L"C:\\ProgramData\\PhigrOSCP\\boot_splash.id";
}

static bool TakeFirstBootSplash()
{
    const unsigned long long boot = SplashBootId();
    const std::string want = std::to_string(boot);
    const std::wstring path = SplashShownPath();
    std::vector<unsigned char> raw;
    if (ReadWholeFileW(path, raw))
    {
        // 只取标记里的十进制数字，容忍末尾换行与 UTF-8 BOM。
        std::string digits;
        for (unsigned char c : raw)
        {
            if (c >= '0' && c <= '9') digits.push_back((char)c);
            else if (!digits.empty()) break;
        }
        if (digits == want)
        {
            Log(L"boot-splash: already shown in boot %llu -> skip this unlock", boot);
            return false;
        }
    }

    CreateDirectoryW(L"C:\\ProgramData\\PhigrOSCP", nullptr);
    const std::wstring tmp = path + L".tmp";
    const std::string body = want + "\n";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = (h != INVALID_HANDLE_VALUE);
    if (ok)
    {
        DWORD written = 0;
        ok = WriteFile(h, body.data(), (DWORD)body.size(), &written, nullptr) != FALSE && written == body.size();
        CloseHandle(h);
        ok = ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (!ok) DeleteFileW(tmp.c_str());
    }
    if (ok) Log(L"boot-splash: first successful login in boot %llu -> show splash", boot);
    else Log(L"boot-splash: first successful login in boot %llu -> show splash (state save failed err=%lu)", boot, GetLastError());
    return true;
}

// ---------------- merged_ui/config.json（页面运行配置） ----------------
// 宿主只需要 fps 来设置 OSR 帧率；分辨率 / 音乐 / 音效由页面自己解析。
// 原始 JSON 通过 URL 参数 phigr_cfg 原样交给页面，宿主和页面不会出现两套解析规则。
static std::wstring UrlEncodeUtf8(const std::string& s)
{
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::wstring o;
    o.reserve(s.size() * 3);
    for (size_t i = 0; i < s.size(); ++i)
    {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            o.push_back((wchar_t)c);
        else { o.push_back(L'%'); o.push_back(hex[c >> 4]); o.push_back(hex[c & 15]); }
    }
    return o;
}

// 当前主显示器、与当前分辨率/色深匹配的非隔行显示模式中的最高刷新率。
// 例：1080p 显示器支持 60/120/144/240 → 240。只查显示模式，不修改系统显示设置。
static int DetectMaxRefreshRate()
{
    DEVMODEW cur = {};
    cur.dmSize = sizeof(cur);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &cur))
    {
        Log(L"display: EnumDisplaySettings(ENUM_CURRENT_SETTINGS) failed err=%lu -> fallback 60Hz", GetLastError());
        return 60;
    }
    int best = 0;
    int modeCount = 0;
    for (DWORD i = 0; i < 4096; ++i)
    {
        DEVMODEW dm = {};
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(nullptr, i, &dm)) break;
        if (dm.dmPelsWidth != cur.dmPelsWidth || dm.dmPelsHeight != cur.dmPelsHeight || dm.dmBitsPerPel != cur.dmBitsPerPel) continue;
        if (dm.dmDisplayFlags & DM_INTERLACED) continue;
        int hz = (int)dm.dmDisplayFrequency;
        if (hz <= 1 || hz > 1000) continue;
        ++modeCount;
        if (hz > best) best = hz;
    }
    int curHz = (int)cur.dmDisplayFrequency;
    if (best <= 0 && curHz > 1 && curHz <= 1000) best = curHz;
    if (best <= 0) best = 60;
    if (best > kMaxFps) best = kMaxFps;
    Log(L"display: current=%ux%u@%dHz bpp=%u, matching modes=%d, max refresh=%dHz -> auto fps cap=%d",
        (unsigned)cur.dmPelsWidth, (unsigned)cur.dmPelsHeight, curHz, (unsigned)cur.dmBitsPerPel, modeCount, best, best);
    return best;
}

static void LoadHostConfig(const std::wstring& path)
{
    g_cfgQuery.clear();
    g_useIni = false;
    g_hostHz = DetectMaxRefreshRate();
    g_fps = g_hostHz;                   // 缺省/自动：显示器最大刷新率
    std::wstring hzQuery = L"phigr_hz=" + std::to_wstring(g_hostHz) + L"&phigr_direct=1";
    {
        size_t dot = path.find_last_of(L'.');
        std::wstring ext = (dot == std::wstring::npos) ? L"" : path.substr(dot);
        if (_wcsicmp(ext.c_str(), L".ini") == 0)
        {
            g_hostIni = PhigrConfig::Load(path.c_str());
            g_useIni = true;
            const PhigrConfig& c = g_hostIni;
            g_fps = c.fpsAuto ? (g_hostHz > 240 ? 240 : g_hostHz) : c.fps;
            if (g_fps < 1) g_fps = 1;
            wchar_t bgv[32], sfv[32];
            swprintf(bgv, 32, L"%.3f", c.bgmVolume);
            swprintf(sfv, 32, L"%.3f", c.sfxVolume);
            g_cfgQuery = L"phigr_ini=1&phigr_hz=" + std::to_wstring(g_hostHz)
                + L"&phigr_fps=" + (c.fpsAuto ? std::wstring(L"auto") : std::to_wstring(g_fps))
                + L"&phigr_direct=1&phigr_res=" + c.resolution
                + L"&phigr_open=" + c.openMode
                + L"&phigr_warm=" + std::wstring(g_warmMode ? L"1" : L"0")
                + L"&phigr_audio=" + std::wstring(c.audioEnabled ? L"1" : L"0")
                + L"&phigr_bgm=" + std::wstring(c.bgmEnabled ? L"1" : L"0")
                + L"&phigr_bgmvol=" + bgv + L"&phigr_sfxvol=" + sfv
                + L"&phigr_lp=" + std::to_wstring(c.passwordLowpassHz)
                + L"&phigr_hidepw=" + std::wstring(c.hidePassword ? L"1" : L"0")
                + L"&phigr_par=" + std::wstring(c.parallaxEnabled ? L"1" : L"0")
                + L"&phigr_mapdepth=" + std::to_wstring(c.mapDepth)
                + L"&phigr_pbg=" + std::to_wstring(c.pBg) + L"&phigr_pgrid=" + std::to_wstring(c.pGrid)
                + L"&phigr_ptitle=" + std::to_wstring(c.pTitle) + L"&phigr_pside=" + std::to_wstring(c.pSide);
            Log(L"config: loaded INI %s -> fps=%d (%s), resolution=%s, openMode=%s, audio=%s/%s, lowpass=%dHz, hidePassword=%s, logLevel=%s",
                path.c_str(), g_fps, c.fpsAuto ? L"auto" : L"explicit", c.resolution.c_str(), c.openMode.c_str(),
                c.audioEnabled ? L"on" : L"off", c.bgmEnabled ? L"on" : L"off", c.passwordLowpassHz,
                c.hidePassword ? L"masked" : L"plain", c.logLevel.c_str());
            return;
        }
    }
    std::vector<unsigned char> data;
    if (!ReadWholeFileW(path, data))
    {
        g_cfgQuery = hzQuery;
        Log(L"config: not found or unreadable (%s) -> defaults fps=%d (display max refresh)", path.c_str(), g_fps);
        return;
    }
    std::string json((const char*)data.data(), data.size());
    if (json.size() >= 3 && (unsigned char)json[0] == 0xEF && (unsigned char)json[1] == 0xBB && (unsigned char)json[2] == 0xBF) json.erase(0, 3);
    CefRefPtr<CefValue> root = CefParseJSON(CefString(json), JSON_PARSER_RFC);
    if (!root || root->GetType() != VTYPE_DICTIONARY)
    {
        g_cfgQuery = hzQuery;
        Log(L"config: invalid JSON in %s -> defaults fps=%d (display max refresh)", path.c_str(), g_fps);
        return;
    }
    CefRefPtr<CefDictionaryValue> d = root->GetDictionary();
    int fps = g_hostHz;
    bool autoFps = true;
    if (d && d->HasKey("fps"))
    {
        CefValueType t = d->GetType("fps");
        bool valid = false;
        if (t == VTYPE_INT) { int v = d->GetInt("fps"); if (v > 0) { fps = v; valid = true; } }
        else if (t == VTYPE_DOUBLE) { int v = (int)d->GetDouble("fps"); if (v > 0) { fps = v; valid = true; } }
        else if (t == VTYPE_STRING)
        {
            std::wstring s = d->GetString("fps").ToWString();
            size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
            s = (a == std::wstring::npos) ? L"" : s.substr(a, b - a + 1);
            if (s.empty() || _wcsicmp(s.c_str(), L"auto") == 0 || _wcsicmp(s.c_str(), L"max") == 0)
            {
                autoFps = true;              // 自动 = 显示器最大刷新率
            }
            else
            {
                wchar_t* end = nullptr;
                long v = wcstol(s.c_str(), &end, 10);
                if (end != s.c_str() && *end == 0 && v > 0) { fps = (int)v; valid = true; }
            }
        }
        if (valid) { autoFps = false; }
        else if (t != VTYPE_STRING) Log(L"config: fps has unsupported/invalid value -> auto display max refresh (%d)", g_hostHz);
    }
    if (fps <= 0) fps = g_hostHz;
    if (fps > kMaxFps) fps = kMaxFps;
    g_fps = fps;
    g_cfgQuery = L"phigr_cfg=" + UrlEncodeUtf8(json) + L"&" + hzQuery;
    Log(L"config: loaded %s (%lu bytes) -> fps=%d (%s), display max=%dHz (JSON forwarded to page via URL)", path.c_str(), (unsigned long)data.size(), g_fps,
        autoFps ? L"auto" : L"explicit", g_hostHz);
}

static void AppendConfigToUrl()
{
    if (g_cfgQuery.empty() || g_url.empty()) return;
    size_t hash = g_url.find(L'#');
    std::wstring frag = (hash == std::wstring::npos) ? L"" : g_url.substr(hash);
    std::wstring base = (hash == std::wstring::npos) ? g_url : g_url.substr(0, hash);
    base += (base.find(L'?') == std::wstring::npos) ? L"?" : L"&";
    base += g_cfgQuery;
    if (g_useIni && g_warmMode && base.find(L"&phigr_warm=") == std::wstring::npos) base += L"&phigr_warm=1";
    g_url = base + frag;
}

static std::string Base64OfBytes(const std::vector<unsigned char>& d)
{
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((d.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 3 <= d.size(); i += 3)
    {
        unsigned v = ((unsigned)d[i] << 16) | ((unsigned)d[i + 1] << 8) | d[i + 2];
        o.push_back(T[(v >> 18) & 63]); o.push_back(T[(v >> 12) & 63]);
        o.push_back(T[(v >> 6) & 63]);  o.push_back(T[v & 63]);
    }
    if (i < d.size())
    {
        unsigned v = (unsigned)d[i] << 16;
        if (i + 1 < d.size()) v |= (unsigned)d[i + 1] << 8;
        o.push_back(T[(v >> 18) & 63]); o.push_back(T[(v >> 12) & 63]);
        o.push_back(i + 1 < d.size() ? T[(v >> 6) & 63] : '=');
        o.push_back('=');
    }
    return o;
}

static const wchar_t* ImageMimeOf(const std::vector<unsigned char>& d)
{
    if (d.size() >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') return L"image/png";
    if (d.size() >= 3 && d[0] == 0xFF && d[1] == 0xD8) return L"image/jpeg";
    if (d.size() >= 2 && d[0] == 'B' && d[1] == 'M') return L"image/bmp";
    return nullptr;
}

static std::wstring RegStr(HKEY root, const std::wstring& sub, const wchar_t* name)
{
    HKEY hk = nullptr;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_READ, &hk) != ERROR_SUCCESS) return L"";
    wchar_t buf[2048]; DWORD cb = sizeof(buf) - 2; DWORD type = 0;
    std::wstring r;
    if (RegQueryValueExW(hk, name, nullptr, &type, (LPBYTE)buf, &cb) == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ))
    {
        buf[cb / sizeof(wchar_t)] = 0;
        r = buf;
        if (type == REG_EXPAND_SZ)
        {
            wchar_t ex[2048];
            DWORD n = ExpandEnvironmentStringsW(r.c_str(), ex, 2048);
            if (n > 0 && n < 2048) r = ex;
        }
    }
    RegCloseKey(hk);
    return r;
}

static std::vector<std::wstring> RegSubKeys(HKEY root, const std::wstring& sub)
{
    std::vector<std::wstring> out;
    HKEY hk = nullptr;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_READ, &hk) != ERROR_SUCCESS) return out;
    for (DWORD i = 0;; ++i)
    {
        wchar_t nm[256]; DWORD cch = 256;
        if (RegEnumKeyExW(hk, i, nm, &cch, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        out.push_back(nm);
    }
    RegCloseKey(hk);
    return out;
}
static std::wstring BasenameOf(const std::wstring& p)
{
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}
// 把用户名解析成 SID 字符串：LookupAccountNameW 优先；失败时依次用 ProfileList（ProfileImagePath 叶子名）
// 与 AccountPicture\Users（LookupAccountSidW 反查账户名）兜底——LogonUI(SYSTEM)/会话0 下 LookupAccountNameW 可能失败。
static std::wstring ResolveUserSid(const std::wstring& userName)
{
    Log(L"userpic: arg user=[%s] len=%d", userName.c_str(), (int)userName.size());
    {
        DWORD sidSize = 0, domSize = 0; SID_NAME_USE use = SidTypeUnknown;
        LookupAccountNameW(nullptr, userName.c_str(), nullptr, &sidSize, nullptr, &domSize, &use);
        DWORD e1 = GetLastError();
        if (sidSize)
        {
            std::vector<unsigned char> sidBuf(sidSize);
            std::vector<wchar_t> dom(domSize + 2);
            DWORD ds = domSize + 1;
            if (LookupAccountNameW(nullptr, userName.c_str(), (PSID)sidBuf.data(), &sidSize, dom.data(), &ds, &use))
            {
                LPWSTR ss = nullptr;
                if (ConvertSidToStringSidW((PSID)sidBuf.data(), &ss) && ss) { std::wstring r = ss; LocalFree(ss); Log(L"userpic: sid via LookupAccountName=%s", r.c_str()); return r; }
            }
            else Log(L"userpic: LookupAccountName 2nd call failed err=%lu", GetLastError());
        }
        else Log(L"userpic: LookupAccountName 1st call failed err=%lu", e1);
    }
    auto pl = RegSubKeys(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList");
    Log(L"userpic: ProfileList subkeys=%d", (int)pl.size());
    for (auto& sk : pl)
    {
        std::wstring p = RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\" + sk, L"ProfileImagePath");
        if (_wcsicmp(BasenameOf(p).c_str(), userName.c_str()) == 0)
        {
            Log(L"userpic: sid via ProfileList=%s", sk.c_str());
            return sk;
        }
    }
    for (auto& sk : RegSubKeys(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users"))
    {
        PSID ps = nullptr;
        if (ConvertStringSidToSidW(sk.c_str(), &ps) && ps)
        {
            wchar_t nm[256] = { 0 }, dm[256] = { 0 }; DWORD cn = 256, cd = 256; SID_NAME_USE use;
            bool match = LookupAccountSidW(nullptr, ps, nm, &cn, dm, &cd, &use) && _wcsicmp(nm, userName.c_str()) == 0;
            LocalFree(ps);
            if (match) { Log(L"userpic: sid via AccountPicture LookupAccountSid=%s", sk.c_str()); return sk; }
        }
    }
    return L"";
}

// ---- 账户头像持久缓存（只缓存最终 data URI，命中时不再读原图、不再 base64 编码） ----
static const DWORD kAvatarCacheMagic = 0x56414850;   // "PHAV" (little-endian)
static const DWORD kAvatarCacheVersion = 1;
static const size_t kAvatarCacheMaxBytes = 2 * 1024 * 1024;
struct AvatarCacheHeader
{
    DWORD magic;
    DWORD version;
    ULONGLONG fileSize;
    ULONGLONG createTime;
    ULONGLONG writeTime;
    DWORD pathBytes;
    DWORD uriBytes;
};
struct AvatarCacheEntry
{
    bool loaded = false;
    bool valid = false;
    std::wstring source;
    ULONGLONG fileSize = 0;
    ULONGLONG createTime = 0;
    ULONGLONG writeTime = 0;
    std::wstring uri;
};
static AvatarCacheEntry g_avatarCache;

static std::wstring AvatarCachePath()
{
    // 正式运行固定在 ProgramData（SYSTEM 宿主有写权限）；环境变量仅供本机回归把缓存落到可写目录。
    wchar_t overridePath[1024] = {};
    DWORD n = GetEnvironmentVariableW(L"PHIGR_AVATAR_CACHE", overridePath, 1024);
    if (n > 0 && n < 1024) return std::wstring(overridePath, n);
    return L"C:\\ProgramData\\PhigrOSCP\\avatar_cache.bin";
}

static std::string AvatarCacheUtf8Of(const std::wstring& s)
{
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

static std::wstring AvatarCacheWideOf(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &out[0], n);
    return out;
}

static void EnsureAvatarCacheLoaded()
{
    if (g_avatarCache.loaded) return;
    g_avatarCache.loaded = true;
    std::wstring cachePath = AvatarCachePath();
    std::vector<unsigned char> blob;
    if (!ReadWholeFileW(cachePath, blob)) return;   // 首次运行还没有缓存文件：正常，不算错误
    AvatarCacheHeader hdr = {};
    if (blob.size() < sizeof(hdr))
    {
        Log(L"avatar-cache: ignored truncated cache (%lu bytes)", (unsigned long)blob.size());
        return;
    }
    memcpy(&hdr, blob.data(), sizeof(hdr));
    if (hdr.magic != kAvatarCacheMagic || hdr.version != kAvatarCacheVersion)
    {
        Log(L"avatar-cache: ignored incompatible cache (magic=%08lX version=%lu)", (unsigned long)hdr.magic, (unsigned long)hdr.version);
        return;
    }
    if (hdr.pathBytes == 0 || hdr.uriBytes == 0 || hdr.pathBytes > 32768 || hdr.uriBytes > kAvatarCacheMaxBytes ||
        (size_t)hdr.pathBytes + (size_t)hdr.uriBytes != blob.size() - sizeof(hdr))
    {
        Log(L"avatar-cache: ignored malformed cache (path=%lu uri=%lu total=%lu)", (unsigned long)hdr.pathBytes, (unsigned long)hdr.uriBytes, (unsigned long)blob.size());
        return;
    }
    const char* p = (const char*)blob.data() + sizeof(hdr);
    std::wstring source = AvatarCacheWideOf(std::string(p, hdr.pathBytes));
    std::wstring uri = AvatarCacheWideOf(std::string(p + hdr.pathBytes, hdr.uriBytes));
    if (source.empty() || uri.compare(0, 11, L"data:image/") != 0)
    {
        Log(L"avatar-cache: ignored invalid cache payload");
        return;
    }
    g_avatarCache.valid = true;
    g_avatarCache.source = source;
    g_avatarCache.fileSize = hdr.fileSize;
    g_avatarCache.createTime = hdr.createTime;
    g_avatarCache.writeTime = hdr.writeTime;
    g_avatarCache.uri = uri;
    Log(L"avatar-cache: loaded %s (%llu bytes source, %llu chars URI)", source.c_str(), hdr.fileSize, (unsigned long long)uri.size());
}

static void SaveAvatarCache(const std::wstring& source, ULONGLONG fileSize, ULONGLONG createTime, ULONGLONG writeTime, const std::wstring& uri)
{
    g_avatarCache.loaded = true;
    g_avatarCache.valid = true;
    g_avatarCache.source = source;
    g_avatarCache.fileSize = fileSize;
    g_avatarCache.createTime = createTime;
    g_avatarCache.writeTime = writeTime;
    g_avatarCache.uri = uri;

    std::string p8 = AvatarCacheUtf8Of(source), u8 = AvatarCacheUtf8Of(uri);
    if (p8.empty() || u8.empty() || p8.size() > 32768 || u8.size() > kAvatarCacheMaxBytes)
    {
        Log(L"avatar-cache: in-memory only (payload too large: path=%lu uri=%lu)", (unsigned long)p8.size(), (unsigned long)u8.size());
        return;
    }
    AvatarCacheHeader hdr = {};
    hdr.magic = kAvatarCacheMagic;
    hdr.version = kAvatarCacheVersion;
    hdr.fileSize = fileSize;
    hdr.createTime = createTime;
    hdr.writeTime = writeTime;
    hdr.pathBytes = (DWORD)p8.size();
    hdr.uriBytes = (DWORD)u8.size();
    std::vector<unsigned char> blob(sizeof(hdr) + p8.size() + u8.size());
    memcpy(blob.data(), &hdr, sizeof(hdr));
    memcpy(blob.data() + sizeof(hdr), p8.data(), p8.size());
    memcpy(blob.data() + sizeof(hdr) + p8.size(), u8.data(), u8.size());

    // 新文件首次落盘在部分机器上（实时防病毒扫描等）可能耗时几百毫秒。URI 此刻已经在内存中，
    // 不能为了持久化而把头像注入或界面线程卡住；后台线程写临时文件，完整写完后原子替换。
    // 缓存只是可重建的加速数据，不需要 FlushFileBuffers；进程提前退出最多留下 .tmp，下次覆盖。
    std::wstring dest = AvatarCachePath(), tmp = dest + L".tmp";
    const size_t uriChars = uri.size();
    const size_t blobSize = blob.size();
    try
    {
        std::thread([tmp, dest, source, fileSize, uriChars, blobSize, blob = std::move(blob)]() mutable
        {
            HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                Log(L"avatar-cache: background save FAILED (open err=%lu); current process still uses memory cache", GetLastError());
                return;
            }
            DWORD written = 0;
            BOOL ok = WriteFile(h, blob.data(), (DWORD)blob.size(), &written, nullptr);
            DWORD werr = ok ? 0 : GetLastError();
            CloseHandle(h);
            if (!ok || written != (DWORD)blob.size())
            {
                DeleteFileW(tmp.c_str());
                Log(L"avatar-cache: background save FAILED (write err=%lu, %lu/%lu bytes)", werr, (unsigned long)written, (unsigned long)blobSize);
                return;
            }
            if (!MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                DWORD merr = GetLastError();
                DeleteFileW(tmp.c_str());
                Log(L"avatar-cache: background replace FAILED (err=%lu); current process still uses memory cache", merr);
                return;
            }
            Log(L"avatar-cache: saved %s (%llu bytes source, %llu chars URI, %lu bytes on disk)", source.c_str(), fileSize, (unsigned long long)uriChars, (unsigned long)blobSize);
        }).detach();
        Log(L"avatar-cache: queued background save (%lu bytes on disk)", (unsigned long)blobSize);
    }
    catch (...)
    {
        Log(L"avatar-cache: could not start background save; current process still uses memory cache");
    }
}

static void InvalidateAvatarCache()
{
    if (!g_avatarCache.valid) return;
    Log(L"avatar-cache: source no longer available -> invalidate cached avatar");
    g_avatarCache.valid = false;
    g_avatarCache.source.clear();
    g_avatarCache.uri.clear();
    DeleteFileW(AvatarCachePath().c_str());
}

static std::wstring BuildUserPictureDataUri()
{
    if (g_useIni && g_hostIni.avatarSource == L"placeholder")
    {
        Log(L"userpic: login.avatarSource=placeholder -> page placeholder");
        return L"";
    }
    if (g_useIni && g_hostIni.avatarSource == L"custom")
    {
        std::wstring path = g_hostIni.avatarPath;
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) || (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            InvalidateAvatarCache();
            Log(L"userpic: custom avatar missing -> page placeholder");
            return L"";
        }
        ULONGLONG fileSize = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        ULONGLONG createTime = ((ULONGLONG)fad.ftCreationTime.dwHighDateTime << 32) | fad.ftCreationTime.dwLowDateTime;
        ULONGLONG writeTime = ((ULONGLONG)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
        EnsureAvatarCacheLoaded();
        if (fileSize > 0 && fileSize <= 8ULL * 1024 * 1024 && g_avatarCache.valid &&
            _wcsicmp(g_avatarCache.source.c_str(), path.c_str()) == 0 && g_avatarCache.fileSize == fileSize &&
            g_avatarCache.createTime == createTime && g_avatarCache.writeTime == writeTime)
        {
            Log(L"avatar-cache: HIT custom %s", path.c_str());
            return g_avatarCache.uri;
        }
        std::vector<unsigned char> bytes;
        std::wstring uri;
        const wchar_t* mime = nullptr;
        if (fileSize > 0 && fileSize <= 8ULL * 1024 * 1024 && ReadWholeFileW(path, bytes) && (mime = ImageMimeOf(bytes)) != nullptr)
        {
            std::string b64 = Base64OfBytes(bytes);
            uri = L"data:"; uri += mime; uri += L";base64,";
            uri += std::wstring(b64.begin(), b64.end());
            SaveAvatarCache(path, fileSize, createTime, writeTime, uri);
            Log(L"userpic: custom %s (%lu bytes)", path.c_str(), (unsigned long)bytes.size());
            return uri;
        }
        InvalidateAvatarCache();
        Log(L"userpic: custom avatar unreadable/unsupported -> page placeholder");
        return L"";
    }
    if (g_userName.empty())
    {
        // 预热宿主尚未被 CP 认领时还没有 --user。先使用上次同一头像缓存做首次绘制；
        // 接管时 CP 会传真实用户名，命中同一缓存则 URI 相同，页面不会重画/闪默认头像。
        if (g_warmMode)
        {
            EnsureAvatarCacheLoaded();
            if (g_avatarCache.valid && !g_avatarCache.uri.empty())
            {
                Log(L"avatar-cache: HIT for warm boot (last account avatar, before CP claim)");
                return g_avatarCache.uri;
            }
        }
        Log(L"userpic: no --user given, keep page default");
        return L"";
    }
    std::vector<std::wstring> cands;
    std::wstring sidStr, profileDir;
    sidStr = ResolveUserSid(g_userName);
    if (!sidStr.empty())
    {
        profileDir = RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\" + sidStr, L"ProfileImagePath");
        const std::wstring acctKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + sidStr;
        const wchar_t* names[] = { L"Image448", L"Image240", L"Image192", L"Image96", L"Image48", L"Image32" };
        std::wstring appDir = profileDir.empty() ? L"" : (profileDir + L"\\AppData\\Roaming\\Microsoft\\Windows\\AccountPictures");
        for (const wchar_t* nm : names)
        {
            std::wstring v = RegStr(HKEY_LOCAL_MACHINE, acctKey, nm);
            if (v.empty()) continue;
            if (v.find(L'\\') != std::wstring::npos || v.find(L':') != std::wstring::npos) cands.push_back(v);
            else
            {
                if (!appDir.empty()) cands.push_back(appDir + L"\\" + v);
                cands.push_back(L"C:\\ProgramData\\Microsoft\\User Account Pictures\\" + v);
                if (!profileDir.empty()) cands.push_back(profileDir + L"\\" + v);
            }
        }
        Log(L"userpic: user=%s sid=%s profile=%s regCands=%d", g_userName.c_str(), sidStr.c_str(), profileDir.c_str(), (int)cands.size());
    }
    // 扫描用户配置里的 AccountPictures 目录（注册表缺项/滞后时兜底）：取体积最大的图片文件
    if (!profileDir.empty())
    {
        std::wstring dirs[2] = { profileDir + L"\\AppData\\Roaming\\Microsoft\\Windows\\AccountPictures",
                                 profileDir + L"\\AppData\\Local\\Microsoft\\Windows\\AccountPictures" };
        for (auto& dir : dirs)
        {
            std::wstring best; ULONGLONG bestScore = 0;
            WIN32_FIND_DATAW fd;
            HANDLE hf = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (hf != INVALID_HANDLE_VALUE)
            {
                do {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    std::wstring fn = fd.cFileName;
                    size_t dot = fn.find_last_of(L'.');
                    if (dot == std::wstring::npos) continue;
                    std::wstring ext = fn.substr(dot);
                    if (_wcsicmp(ext.c_str(), L".png") && _wcsicmp(ext.c_str(), L".jpg") && _wcsicmp(ext.c_str(), L".jpeg") && _wcsicmp(ext.c_str(), L".bmp")) continue;
                    ULONGLONG score = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                    if (score > bestScore) { bestScore = score; best = dir + L"\\" + fn; }
                } while (FindNextFileW(hf, &fd));
                FindClose(hf);
            }
            if (!best.empty()) cands.push_back(best);
        }
    }
    cands.push_back(L"C:\\ProgramData\\Microsoft\\User Account Pictures\\" + g_userName + L".png");
    cands.push_back(L"C:\\ProgramData\\Microsoft\\User Account Pictures\\user.png");

    EnsureAvatarCacheLoaded();
    std::vector<unsigned char> data;
    for (auto& c : cands)
    {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (!GetFileAttributesExW(c.c_str(), GetFileExInfoStandard, &fad) || (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        ULONGLONG fileSize = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        ULONGLONG createTime = ((ULONGLONG)fad.ftCreationTime.dwHighDateTime << 32) | fad.ftCreationTime.dwLowDateTime;
        ULONGLONG writeTime = ((ULONGLONG)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
        if (fileSize == 0 || fileSize > 8ULL * 1024 * 1024) continue;
        // 命中条件严格到来源路径、大小、创建时间和修改时间全部一致；这里不打开原图、不重新编码。
        if (g_avatarCache.valid && _wcsicmp(g_avatarCache.source.c_str(), c.c_str()) == 0 &&
            g_avatarCache.fileSize == fileSize && g_avatarCache.createTime == createTime && g_avatarCache.writeTime == writeTime)
        {
            Log(L"avatar-cache: HIT %s (%llu bytes source, %llu chars URI; no re-read/re-encode)", c.c_str(), fileSize, (unsigned long long)g_avatarCache.uri.size());
            return g_avatarCache.uri;
        }
        Log(L"avatar-cache: MISS %s -> read and rebuild cached URI", c.c_str());
        if (!ReadWholeFileW(c, data)) continue;
        const wchar_t* mime = ImageMimeOf(data);
        if (!mime) { Log(L"userpic: skip unsupported format %s", c.c_str()); continue; }
        std::string b64 = Base64OfBytes(data);
        std::wstring uri = L"data:"; uri += mime; uri += L";base64,";
        uri += std::wstring(b64.begin(), b64.end());
        Log(L"userpic: picked %s (%lu bytes, %llu chars)", c.c_str(), (unsigned long)data.size(), (unsigned long long)uri.size());
        SaveAvatarCache(c, fileSize, createTime, writeTime, uri);
        return uri;
    }
    InvalidateAvatarCache();
    Log(L"userpic: no picture found for user=%s -> keep page default", g_userName.c_str());
    return L"";
}

static void InjectUserPicture()
{
    if (!g_browser.get() || !g_browser->GetMainFrame().get()) return;
    ULONGLONG t0 = GetTickCount64();
    std::wstring uri = BuildUserPictureDataUri();
    std::wstring js = L"(function(){ if (window.RPCN_setUserPicture) { window.RPCN_setUserPicture(\"" + uri + L"\"); return 'ok'; } return 'no-fn'; })();";
    g_browser->GetMainFrame()->ExecuteJavaScript(js, g_browser->GetMainFrame()->GetURL(), 0);
    Log(L"InjectUserPicture sent (%llums, %s)", GetTickCount64() - t0, uri.empty() ? L"empty -> page uses placeholder" : L"real avatar");
}

static DWORD WINAPI PipeThreadProc(LPVOID)
{
    for (;;)
    {
        HANDLE h = CreateFileW(kCpPipe, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) { Sleep(g_warmMode ? 15 : 300); continue; }
        EnterCriticalSection(&g_pipeCs); g_pipe = h; LeaveCriticalSection(&g_pipeCs);
        Log(L"cp pipe connected");
        if (g_warmMode)
        {
            // 告诉 CP 自己的 PID：CP 用它接管 ProbeKeeper/UnAdvise，而不是再 CreateProcess 一个冷宿主。
            std::string hello = "WARM_HELLO " + std::to_string(GetCurrentProcessId()) + "\n";
            PipeSendUtf8(hello);
        }
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        char buf[1024]; std::string acc;
        for (;;)
        {
            OVERLAPPED ov = {}; ov.hEvent = ev;
            ResetEvent(ev);
            BOOL r = ReadFile(h, buf, sizeof(buf), nullptr, &ov);
            if (!r && GetLastError() != ERROR_IO_PENDING) break;
            DWORD rd = 0;
            if (!GetOverlappedResult(h, &ov, &rd, TRUE) || rd == 0) break;
            acc.append(buf, rd);
            size_t p;
            while ((p = acc.find('\n')) != std::string::npos)
            {
                std::string line = acc.substr(0, p); acc.erase(0, p + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;
                int n = MultiByteToWideChar(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0);
                std::wstring* ws = new std::wstring(n, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, line.c_str(), (int)line.size(), &(*ws)[0], n);
                if (g_hwnd && IsWindow(g_hwnd)) PostMessage(g_hwnd, WM_APP + 10, 0, (LPARAM)ws);
                else delete ws;
            }
        }
        EnterCriticalSection(&g_pipeCs); if (g_pipe == h) g_pipe = INVALID_HANDLE_VALUE; LeaveCriticalSection(&g_pipeCs);
        CancelIoEx(h, nullptr);
        CloseHandle(ev);
        CloseHandle(h);
        if (g_warmMode && !InterlockedCompareExchange(&g_warmClaimed, 0, 0) && !InterlockedCompareExchange(&g_coverMode, 0, 0))
        {
            // 预热尚未被认领时 LogonUI 重启/退出：保持隐藏现场，继续等下一个 CP 管道。
            Log(L"warm: cp pipe gone while dormant -> keep preloaded, wait for next CP");
            Sleep(15);
            continue;
        }
        Log(L"cp pipe disconnected -> host quit (CP/LogonUI gone)");
        if (g_hwnd && IsWindow(g_hwnd)) PostMessage(g_hwnd, WM_APP + 13, 0, 0);
        return 0;
    }
    return 0;
}

static void StartPipeThread()
{
    if (!g_pipeCsInit) { InitializeCriticalSection(&g_pipeCs); g_pipeCsInit = true; }
    HANDLE t = CreateThread(nullptr, 0, PipeThreadProc, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}
// ---------------- 渲染处理器 ----------------
class RenderHandler : public CefRenderHandler
{
public:
    void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) override
    {
        rect = CefRect(0, 0, g_w > 0 ? g_w : 1920, g_h > 0 ? g_h : 1080);
    }
    void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects,
                 const void* buffer, int width, int height) override
    {
        if (type != PET_VIEW) return;
        if (!buffer || width <= 0 || height <= 0) return;
        ULONGLONG opT0 = GetTickCount64();
        const size_t bytes = (size_t)width * height * 4;
        // OnPaint 与 WM_PAINT 同在 UI 线程；写完暂存帧后仅在临界区交换，不通过双重拷贝延长锁占用。
        if (g_frameBack.size() != bytes) g_frameBack.resize(bytes);
        memcpy(g_frameBack.data(), buffer, bytes);
        ULONGLONG opCopied = GetTickCount64();
        EnterCriticalSection(&g_frameCs);
        ULONGLONG opLocked = GetTickCount64();
        g_fw = width; g_fh = height;
        g_frame.swap(g_frameBack);   // 发布完整帧；旧前缓冲回到暂存区，下一次 OnPaint 才覆写
        LeaveCriticalSection(&g_frameCs);
        LONG c = InterlockedIncrement(&g_paintCount);
        if (c == 1 || (c % 200) == 0) Log(L"OnPaint #%ld size=%dx%d dirty=%d", c, width, height, (int)dirtyRects.size());
        // 不在宿主侧额外盖等待黑幕：CEF 产出第一帧（即使只是页面的早期绘制阶段）就直接显示。
        // 页面自身的样式和后续渲染继续正常进行；登录成功后的桌面渐显是另一套机制，不在这里处理。
        if (InterlockedCompareExchange(&g_shownSignal, 1, 0) == 0)
        {
            Log(L"OnPaint first frame #%ld -> reveal directly", c);
            if (g_hwnd && IsWindow(g_hwnd)) PostMessage(g_hwnd, WM_APP + 12, 0, 0);
        }
        else if (g_warmMode && !g_shownFirstPaint &&
                 InterlockedCompareExchange(&g_warmClaimed, 1, 1) &&
                 InterlockedCompareExchange(&g_pageReadyForPaint, 1, 1) &&
                 c == InterlockedCompareExchange(&g_readyPaintCount, 0, 0) + 1)
        {
            // ready 消息可能比对应的最终帧 OnPaint 早到；等下一帧真实像素进入 g_frame 再显示。
            Log(L"warm: final frame OnPaint #%ld arrived -> reveal", c);
            if (g_hwnd && IsWindow(g_hwnd)) PostMessage(g_hwnd, WM_APP + 12, 0, 0);
        }
        if (g_hwnd && IsWindow(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
        ULONGLONG opDone = GetTickCount64();
        if (opDone - opT0 >= 100)
            Log(L"OnPaint timing #%ld total=%llums copy=%llums wait=%llums invalidate=%llums",
                c, (unsigned long long)(opDone - opT0), (unsigned long long)(opCopied - opT0),
                (unsigned long long)(opLocked - opCopied), (unsigned long long)(opDone - opLocked));
    }
    bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& screen_info) override
    {
        screen_info.device_scale_factor = 1.0f;
        return false;
    }
private:
    IMPLEMENT_REFCOUNTING(RenderHandler);
};

// ---------------- 生命周期 / 控制台 ----------------
class LifeSpanHandler : public CefLifeSpanHandler
{
public:
    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override
    {
        g_browser = browser;
        Log(L"OnAfterCreated id=%d", browser->GetIdentifier());
        ULONGLONG t0 = GetTickCount64();
        if (browser->GetHost()) browser->GetHost()->WasResized();
        Log(L"OnAfterCreated WasResized %llums", GetTickCount64() - t0);
        InjectHostJs();
    }
    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override
    {
        Log(L"OnBeforeClose id=%d", browser->GetIdentifier());
        g_browser = nullptr;
        if (g_quitting)
        {
            if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
            CefQuitMessageLoop();
        }
    }
    bool DoClose(CefRefPtr<CefBrowser> browser) override { return false; }
private:
    IMPLEMENT_REFCOUNTING(LifeSpanHandler);
};

class DisplayHandler : public CefDisplayHandler
{
public:
    bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message, const CefString& source, int line) override
    {
        std::wstring msg = message.ToWString();
        InterlockedExchange(&g_pageAlive, 1);
        if (msg.compare(0, 15, L"PHIGR_INTERNAL ") == 0)
        {
            std::wstring cmd = msg.substr(15);
            while (!cmd.empty() && (cmd.back() == L'\r' || cmd.back() == L' ')) cmd.pop_back();
            if (cmd == L"avatar-request")
            {
                Log(L"[internal] avatar-request -> inject user picture");
                InjectUserPicture();   // 真实头像或空串（无头像时让页面立即使用占位图，不再空等）
                return false;
            }
            if (cmd == L"ready")
            {
                LONG pc = InterlockedCompareExchange(&g_paintCount, 0, 0);
                InterlockedExchange(&g_readyPaintCount, pc);
                InterlockedExchange(&g_pageReadyForPaint, 1);
                Log(L"[internal] page complete frame reported (paint #%ld)", pc);
                if (g_warmMode)
                {
                    g_warmResumeLogged = false;
                    if (!g_warmPreloaded && !g_warmClaimed)
                    {
                        if (!g_warmWarming)
                        {
                            g_warmWarming = true;
                            Log(L"warm: first render ready -> warm up password-open layers while hidden");
                            if (g_browser.get() && g_browser->GetMainFrame().get())
                            {
                                std::wstring js = L"window.RPCN_Warmup && window.RPCN_Warmup.start();";
                                g_browser->GetMainFrame()->ExecuteJavaScript(js, g_browser->GetMainFrame()->GetURL(), 0);
                            }
                        }
                    }
                    else if (InterlockedCompareExchange(&g_warmClaimed, 0, 0) && g_hwnd && IsWindow(g_hwnd))
                    {
                        // 认领时如果头像有变化，页面会重新绘制；等 OnPaint 收到最后这一帧才显示。
                        PostMessage(g_hwnd, WM_APP + 12, 0, 0);
                    }
                }
                return false;
            }
            if (cmd == L"warmup-done")
            {
                if (g_warmMode && g_warmWarming && !g_warmClaimed)
                {
                    g_warmWarming = false;
                    g_warmPreloaded = true;
                    if (g_warmReadyEvent) SetEvent(g_warmReadyEvent);
                    Log(L"warm: preload complete (layers warmed) -> renderer suspended, waiting for lock");
                    if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->WasHidden(true);
                }
                return false;
            }
            if (cmd == L"ready-pending")
            {
                InterlockedExchange(&g_pageReadyForPaint, 0);
                Log(L"[internal] page is redrawing after the account avatar changed");
                return false;
            }
            Log(L"[internal] unknown: %s", cmd.c_str());
            return false;
        }
        if (msg.compare(0, 10, L"PHIGR_MSG ") == 0)
        {
            std::wstring payload = msg.substr(10);
            int n = WideCharToMultiByte(CP_UTF8, 0, payload.c_str(), (int)payload.size(), nullptr, 0, nullptr, nullptr);
            std::string u8(n, '\0');
            WideCharToMultiByte(CP_UTF8, 0, payload.c_str(), (int)payload.size(), &u8[0], n, nullptr, nullptr);
            PipeSendUtf8("PHIGR " + u8 + "\n");
            Log(L"[bridge->cp] %s", RedactSensitiveForLog(payload).c_str());
            if (payload.find(L"\"type\":\"splash-start\"") != std::wstring::npos)
            {
                WriteSplashSync();   // v34：开屏已在宿主窗口内开始 → 写时间轴给 Shell 接续
            }
            if (payload.find(L"\"type\":\"event\"") != std::wstring::npos && payload.find(L"\"name\":\"Back_To_the_Menu\"") != std::wstring::npos)
                ExitToNativeOnBackToMenu();   // 地图页点「返回」→ 黑幕已盖 → 退出宿主回原生登录界
            return false;
        }
        Log(L"[console] %s (%s:%d)", RedactSensitiveForLog(msg).c_str(), source.ToWString().c_str(), line);
        return false;
    }
private:
    IMPLEMENT_REFCOUNTING(DisplayHandler);
};

class LoadHandler : public CefLoadHandler
{
public:
    void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool isLoading, bool canGoBack, bool canGoForward) override
    {
        Log(L"OnLoadingStateChange isLoading=%d", (int)isLoading);
    }
    void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, TransitionType transition_type) override
    {
        if (frame && frame->IsMain()) Log(L"OnLoadStart main url=%s", frame->GetURL().ToWString().c_str());
    }
    void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int httpStatusCode) override
    {
        if (frame && frame->IsMain())
        {
            InterlockedExchange(&g_pageAlive, 1);
            Log(L"OnLoadEnd main status=%d url=%s", httpStatusCode, frame->GetURL().ToWString().c_str());
            InjectHostJs();
            InjectUserPicture();   // 真实 Windows 账户头像 → 页面中央六边形
        }
    }
    void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode, const CefString& errorText, const CefString& failedUrl) override
    {
        if (frame && frame->IsMain()) Log(L"OnLoadError code=%d %s url=%s", (int)errorCode, errorText.ToWString().c_str(), failedUrl.ToWString().c_str());
    }
private:
    IMPLEMENT_REFCOUNTING(LoadHandler);
};

class Client : public CefClient
{
public:
    explicit Client(CefRefPtr<RenderHandler> rh) : rh_(rh) {}
    CefRefPtr<CefRenderHandler> GetRenderHandler() override { return rh_; }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { if (!lsh_) lsh_ = new LifeSpanHandler(); return lsh_; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { if (!dh_) dh_ = new DisplayHandler(); return dh_; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { if (!lh_) lh_ = new LoadHandler(); return lh_; }
private:
    CefRefPtr<RenderHandler> rh_;
    CefRefPtr<LifeSpanHandler> lsh_;
    CefRefPtr<DisplayHandler> dh_;
    CefRefPtr<LoadHandler> lh_;
    IMPLEMENT_REFCOUNTING(Client);
};

// ---------------- 应用 ----------------
class App : public CefApp, public CefBrowserProcessHandler
{
public:
    void OnBeforeCommandLineProcessing(const CefString& process_type, CefRefPtr<CefCommandLine> cmd) override
    {
        cmd->AppendSwitch("no-sandbox");
        cmd->AppendSwitch("disable-gpu");
        cmd->AppendSwitch("disable-gpu-compositing");
        // Winlogon 安全桌面上 DComp 设备创建失败（cef.log: GetGpuDriverOverlayInfo failed / IDCompositionDevice4 不支持），
        // 疑似导致首次导航卡死 30~150s；彻底关掉 DirectComposition 路径，只用纯软件根窗口渲染
        cmd->AppendSwitch("disable-direct-composition");
        // 首屏直接读取安装目录里的原始 PNG（跳过 7.7MB base64 JS 资源的加载/解析）；
        // 只服务受信任的本地锁屏页面，网络解析已在下面全部阻断。
        cmd->AppendSwitch("allow-file-access-from-files");
        cmd->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
        // 切断 Chromium 启动期的后台联网/代理探测：Winlogon 会话里 WPAD 代理自动发现与组件更新
        // 的 SSL 重试会把首次渲染拖慢约 2 分 20 秒（日志 cef.log 里大量 handshake failed）
        cmd->AppendSwitch("no-proxy-server");
        // 页面全是 file://，不需要任何网络：把所有域名解析直接判失败，堵死 Chromium 启动期的联网尝试
        // （cef.log 里仍不时出现 ssl_client_socket_impl handshake failed -101，疑似 WPAD/证书吊销等把加载拖 30~150s）
        cmd->AppendSwitchWithValue("host-resolver-rules", "MAP * ~NOTFOUND");
        cmd->AppendSwitch("disable-background-networking");
        cmd->AppendSwitch("disable-component-update");
        cmd->AppendSwitch("disable-sync");
        cmd->AppendSwitch("disable-domain-reliability");
        cmd->AppendSwitch("disable-client-side-phishing-detection");
        cmd->AppendSwitch("no-first-run");
        cmd->AppendSwitch("disable-default-apps");
        cmd->AppendSwitch("disable-extensions");
        cmd->AppendSwitch("disable-background-timer-throttling");
        cmd->AppendSwitch("disable-renderer-backgrounding");
        cmd->AppendSwitch("disable-backgrounding-occluded-windows");
        cmd->AppendSwitch("metrics-recording-only");
        // 这是纯本地锁屏，不需要为网站预留空渲染进程，也不需要独立音频进程：
        // 关掉备用 renderer 和 AudioService，音效/BGM 改由 browser 进程承载。
        cmd->AppendSwitchWithValue("disable-features", "Translate,OptimizationHints,MediaRouter,DialMediaRouteProvider,CalculateNativeWinOcclusion,InterestFeedContentSuggestions,SpareRendererForSitePerProcess,AudioServiceOutOfProcess");
        // 页面没有网络请求；让仍然存在的 NetworkService 在 browser 进程内运行，
        // 不再额外常驻一个约 8~11MB 的 utility 进程（独立联网能力仍由上面的开关阻断）。
        cmd->AppendSwitchWithValue("enable-features", "NetworkServiceInProcess2");
        Log(L"OnBeforeCommandLineProcessing (is_browser_type=%d)", process_type.empty() ? 1 : 0);
    }
    void OnContextInitialized() override
    {
        Log(L"OnContextInitialized");
        CefWindowInfo wi;
        wi.windowless_rendering_enabled = true;
        wi.SetAsWindowless(0);
        CefBrowserSettings bs;
        bs.background_color = CefColorSetARGB(255, 0, 0, 0);
        bs.windowless_frame_rate = g_fps; // 锁屏 UI 限帧：来自 merged_ui/config.json；默认 auto=显示器最大刷新率（1~500）
        ULONGLONG tc = GetTickCount64();
        bool ok = CefBrowserHost::CreateBrowser(wi, new Client(g_rh), g_url, bs, nullptr, nullptr);
        Log(L"CreateBrowser ok=%d in %llums", ok ? 1 : 0, GetTickCount64() - tc);
    }
    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
    CefRefPtr<RenderHandler> g_rh;
private:
    IMPLEMENT_REFCOUNTING(App);
};

static void SendMouse(UINT msg, WPARAM wp, LPARAM lp)
{
    if (!g_browser.get()) return;
    CefRefPtr<CefBrowserHost> host = g_browser->GetHost();
    if (!host.get()) return;
    CefMouseEvent ev;
    ev.x = (int)(short)LOWORD(lp);
    ev.y = (int)(short)HIWORD(lp);
    ev.modifiers = 0;
    switch (msg)
    {
    case WM_MOUSEMOVE: host->SendMouseMoveEvent(ev, false); break;
    case WM_LBUTTONDOWN: host->SendMouseMoveEvent(ev, false); host->SendMouseClickEvent(ev, MBT_LEFT, false, 1); break;
    case WM_LBUTTONUP: host->SendMouseClickEvent(ev, MBT_LEFT, true, 1); break;
    case WM_RBUTTONDOWN: host->SendMouseClickEvent(ev, MBT_RIGHT, false, 1); break;
    case WM_RBUTTONUP: host->SendMouseClickEvent(ev, MBT_RIGHT, true, 1); break;
    case WM_MOUSEWHEEL:
    {
        POINT pt = { (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
        ScreenToClient(g_hwnd, &pt);
        ev.x = pt.x; ev.y = pt.y;
        int delta = (int)(short)HIWORD(wp);
        host->SendMouseWheelEvent(ev, 0, delta);
        break;
    }
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    g_prevMsgId = g_lastMsgId; g_prevMsgTick = g_lastMsgTick;
    g_lastMsgId = (LONG)msg; g_lastMsgTick = GetTickCount64();
    switch (msg)
    {
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MOUSEWHEEL:
    {
        ULONGLONG mt0 = GetTickCount64();
        if (msg == WM_LBUTTONDOWN && !g_hiddenForUnlock && GetFocus() != hwnd) ForceFocus();
        SendMouse(msg, wp, lp);
        LogSlow(L"SendMouse", mt0, 300);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;
    case WM_KEYDOWN: case WM_KEYUP:
    case WM_SYSKEYDOWN: case WM_SYSKEYUP:
    {
        if (g_browser.get() && g_browser->GetHost().get())
        {
            CefKeyEvent e;
            e.windows_key_code = (int)wp;
            e.native_key_code = (int)lp;
            e.modifiers = 0;
            e.is_system_key = (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP);
            e.type = (msg == WM_KEYUP || msg == WM_SYSKEYUP) ? KEYEVENT_KEYUP : KEYEVENT_RAWKEYDOWN;
            g_browser->GetHost()->SendKeyEvent(e);
        }
        if (msg == WM_KEYDOWN && (wp == VK_F12 || wp == VK_ESCAPE)) EscToNative(wp == VK_ESCAPE ? L"ESC" : L"F12");
        if (msg == WM_SYSKEYDOWN && wp == VK_F4 && (lp & (1 << 29))) EscToNative(L"Alt+F4");
        return 0;
    }
    case WM_CLOSE:
        if (!g_quitting) { EscToNative(L"WM_CLOSE"); return 0; }   // 被关窗也走 BYENATIVE 干净退回原生，避免 CP 重拉/黑幕
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_CLOSE && !g_quitting) { EscToNative(L"SC_CLOSE"); return 0; }
        break;
    case WM_CHAR:
    {
        // 密码页强制英文/ASCII：通过 IME 组字或非 ASCII 字符的 WM_CHAR 一律丢弃，只向 CEF 转可打印 ASCII
        if (wp < 0x20 || wp > 0x7E) return 0;
        if (g_browser.get() && g_browser->GetHost().get())
        {
            CefKeyEvent e;
            e.windows_key_code = (int)wp;
            e.native_key_code = (int)lp;
            e.character = (char16_t)wp;
            e.unmodified_character = (char16_t)wp;
            e.modifiers = 0;
            e.type = KEYEVENT_CHAR;
            g_browser->GetHost()->SendKeyEvent(e);
        }
        return 0;
    }
    // 密码页禁用输入法组字：不向 CEF 转发任何 WM_IME_* 消息，也不调用 DefWindowProc 让系统 IME 起组字窗口
    case WM_IME_STARTCOMPOSITION: case WM_IME_COMPOSITION: case WM_IME_ENDCOMPOSITION:
    case WM_IME_CHAR: case WM_IME_COMPOSITIONFULL: case WM_IME_SELECT: case WM_IME_CONTROL:
    case WM_IME_NOTIFY: case WM_IME_REQUEST:
        return 0;
    case WM_INPUTLANGCHANGEREQUEST:
        return 0;   // 拒绝切换到中文输入法
    case WM_SETFOCUS:
        ImmAssociateContext(hwnd, nullptr);   // 焦点回来也保持无 IME 上下文
        if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->SetFocus(true);
        return 0;
    case WM_KILLFOCUS:
        if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->SetFocus(false);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        ULONGLONG pt0 = GetTickCount64();
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        ULONGLONG ptBegan = GetTickCount64(), ptLocked = ptBegan, ptFx = ptBegan, ptDrawn = ptBegan;
        bool hadFrame = false;
        EnterCriticalSection(&g_frameCs);
        ptLocked = GetTickCount64();
        if (g_fw > 0 && g_fh > 0 && !g_frame.empty())
        {
            hadFrame = true;
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = g_fw;
            bi.bmiHeader.biHeight = -g_fh;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            bool drewZoomed = false;
            const unsigned char* drawSrc = g_frame.data();
            ULONGLONG fxNow = GetTickCount64();
            double redQ = g_wrongFxActive ? WrongFxRedAt(fxNow) : 0.0;
            double revealAlpha = RevealFxAlphaAt(fxNow);
            if (redQ > 0.0001 || revealAlpha < 0.9999)
            {
                g_fxFrame.resize(g_frame.size());
                ApplyHostFrameFx(g_frame.data(), g_fxFrame.data(), g_fw, g_fh, redQ, revealAlpha);
                drawSrc = g_fxFrame.data();
            }
            ptFx = GetTickCount64();
            if (g_wrongFxActive)
            {
                double zoom = WrongFxZoomAt(fxNow);
                int srcW = (int)(g_fw / zoom + 0.5);
                int srcH = (int)(g_fh / zoom + 0.5);
                if (srcW < g_fw && srcH < g_fh && srcW > 1 && srcH > 1)
                {
                    // 只放大、不缩小；中心取原画面中心，由 CEF 继续提供最新完整帧。
                    int srcX = (g_fw - srcW) / 2;
                    int srcY = (g_fh - srcH) / 2;
                    SetStretchBltMode(hdc, COLORONCOLOR);
                    int lines = StretchDIBits(hdc, 0, 0, g_fw, g_fh, srcX, srcY, srcW, srcH,
                                              drawSrc, &bi, DIB_RGB_COLORS, SRCCOPY);
                    drewZoomed = (lines > 0);
                }
            }
            if (!drewZoomed)
                SetDIBitsToDevice(hdc, 0, 0, (DWORD)g_fw, (DWORD)g_fh, 0, 0, 0, (UINT)g_fh, drawSrc, &bi, DIB_RGB_COLORS);
            ptDrawn = GetTickCount64();
        }
        else
        {
            // CEF 尚未送来第一帧时的窗口底色（不是页面等待遮罩）；第一帧一到，上面就绘制真实页面内容。
            RECT rc; GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
        }
        LeaveCriticalSection(&g_frameCs);
        EndPaint(hwnd, &ps);
        ULONGLONG ptDone = GetTickCount64();
        // 分离等待帧锁、宿主叠色、GDI贴屏和EndPaint的耗时。只在异常长帧记录，正常路径几乎零开销。
        if (ptDone - pt0 >= 100)
            Log(L"WM_PAINT timing total=%llums begin=%llums lockwait=%llums fx=%llums draw=%llums end=%llums frame=%d size=%dx%d",
                (unsigned long long)(ptDone - pt0), (unsigned long long)(ptBegan - pt0),
                (unsigned long long)(ptLocked - ptBegan), (unsigned long long)(ptFx - ptLocked),
                (unsigned long long)(ptDrawn - ptFx), (unsigned long long)(ptDone - ptDrawn),
                (int)hadFrame, g_fw, g_fh);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == 1001) { Log(L"timer reached"); QuitApp(L"timer"); }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->SetFocus(true);
        return 0;
    case WM_TIMER:
    {
        // 兜底：保证即使 WM_COMMAND 被拦截也按 --sec 退出
        if (wp == 1004)
        {
            // 桌面监督（150ms 轮询，绝不打日志刷屏）：
            //  离开 Winlogon（解锁）→ 立刻隐藏窗口 + WasHidden 挂起渲染；
            //  回到 Winlogon（再次锁屏）→ 恢复显示（黑幕或已就绪页面）+ 抢焦点；
            //  锁屏期间保持置顶盖住原生界面，焦点丢了就收回。
            {
                static ULONGLONG lastTick1004 = 0;
                ULONGLONG now = GetTickCount64();
                if (lastTick1004 && now - lastTick1004 > 2000)
                    Log(L"ui-thread lag: %llums (timer 1004 gap; prevMsg=0x%X prevAgo=%llums lastMsg=0x%X)",
                        now - lastTick1004, (unsigned)g_prevMsgId, now - g_prevMsgTick, (unsigned)g_lastMsgId);
                lastTick1004 = now;
            }
            std::wstring in = InputDesktopName();
            if (in == L"Winlogon") g_seenWinlogon = true;
            // 睡眠中的预热实例只由 CP 的 WARM_SHOW 唤醒；不能按普通宿主的桌面监督逻辑自行显示/恢复。
            if (g_warmMode && !InterlockedCompareExchange(&g_warmClaimed, 0, 0)) return 0;
            // 已被认领、正在等头像/最终帧时也跳过恢复逻辑：否则会把挂起前的旧帧提前显示，或重复恢复渲染器。
            // 真正显示由 WM_APP+12（complete frame ready）负责；显示后在该消息里清除 g_hiddenForUnlock。
            if (g_warmMode && !g_shownFirstPaint) return 0;
            if (InterlockedCompareExchange(&g_coverMode, 0, 0))
            {
                ULONGLONG now = GetTickCount64();
                // v34 欢迎页覆盖：accept 后窗口保持置顶黑幕盖住 LogonUI 的“欢迎”。
                // 输入桌面一旦切离 Winlogon（Welcome 结束、可见桌面已切到用户桌面，Shell 启动页就在那张桌面上），
                // 再等 400ms 让启动页先画上，然后宿主自退（不残留 Winlogon 桌面，避免下次锁屏意外弹出）。
                if (in != L"Winlogon" && in != L"?")
                {
                    if (!g_coverSwitchTick)
                    {
                        g_coverSwitchTick = now;
                        Log(L"cover: input desktop -> %s after %llums, release in 400ms", in.c_str(), now - g_coverStart);
                        // 输入桌面已经离开 Winlogon，开屏已不可见，接下来的渐显由 Default 桌面的轻量叠层完成。
                        // 仅停止不再可见的 CEF 绘制供 CPU 给渐显，不改帧输出路径，也不动进程/线程优先级。
                        KillTimer(hwnd, 1005);
                        if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->WasHidden(true);
                    }
                    else if (now - g_coverSwitchTick >= 400)
                    {
                        Log(L"cover: done after %llums total -> quit host", now - g_coverStart);
                        HANDLE ht = CreateThread(nullptr, 0, HardExitThread, nullptr, 0, nullptr);
                        if (ht) CloseHandle(ht);
                        QuitApp(L"cover done (desktop switched)");
                        return 0;
                    }
                }
                if (now - g_coverStart > 150000)
                {
                    Log(L"cover: timeout 150s (input=%s) -> quit host", in.c_str());
                    HANDLE ht = CreateThread(nullptr, 0, HardExitThread, nullptr, 0, nullptr);
                    if (ht) CloseHandle(ht);
                    QuitApp(L"cover timeout");
                    return 0;
                }
                return 0;   // 覆盖期间不跑后半段隐藏/焦点回收逻辑
            }
            bool onLockDesktop;
            if (!g_onWinlogon) onLockDesktop = true;           // 测试模式（非 Winlogon 桌面直接拉起）
            else if (g_unlockedByCp) onLockDesktop = false;    // CP 已确认登录成功 → 永不再显示（即使此刻输入桌面仍报 Winlogon）
            else if (in == L"Winlogon") onLockDesktop = true;
            else if (!g_seenWinlogon) onLockDesktop = false;   // 从未见过 Winlogon：不显示（见下方孤儿判断）
            else onLockDesktop = (in == L"?");                 // 见过 Winlogon 后偶发查询失败：仍当锁屏，绝不露出原生页

            // 孤儿实例：解锁后才被（错误地）拉起、输入桌面一直是 Default、永远见不到 Winlogon → 12s 后自退。
            // （v28 17:42 的 p6464 就是这种实例：g_seenWinlogon 始终 false，却把窗口显示出来盖在了已解锁的桌面上）
            if (g_onWinlogon && !g_seenWinlogon && !g_unlockedByCp && GetTickCount64() - g_t0 > 12000)
            {
                Log(L"supervise: never saw Winlogon input desktop in 12s (now=%s) -> orphan instance, quit", in.c_str());
                QuitApp(L"orphan");
                return 0;
            }
            if (!onLockDesktop)
            {
                if (!g_hiddenForUnlock)
                {
                    g_hiddenForUnlock = true;
                    StopRevealFade(hwnd);
                    ShowWindow(hwnd, SW_HIDE);
                    if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->WasHidden(true);
                    Log(L"supervise: input desktop=%s -> left lock screen, hide + suspend", in.c_str());
                }
                return 0;
            }
            if (g_hiddenForUnlock && !g_unlockedByCp)
            {
                g_hiddenForUnlock = false;
                if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->WasHidden(false);
                if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->WasResized();
                Log(L"supervise: input desktop=%s -> lock screen again, resume", in.c_str());
                InjectUserPicture();   // 重新锁屏时重读一次账户头像（用户中途换过头像也能跟上）
                StartRevealFade(hwnd);
                ForceFocus();
                return 0;
            }
            if (GetForegroundWindow() != hwnd || GetFocus() != hwnd)
            {
                static ULONGLONG lastFocusLog = 0;
                ULONGLONG now = GetTickCount64();
                if (now - lastFocusLog > 3000) { lastFocusLog = now; Log(L"supervise: focus lost (fg=%p) -> reclaim", GetForegroundWindow()); }
                ForceFocus();
            }
            return 0;
        }
        // v34：accept 后不退出，转为“欢迎覆盖”模式，见 timer 1005
        if (wp == 1005)
        {
            if (!InterlockedCompareExchange(&g_coverMode, 0, 0)) { KillTimer(hwnd, 1005); return 0; }
            // 和 LogonUI 的“欢迎”窗口抢 z-order：每 50ms 重新声明置顶（不激活、不抢输入焦点）
            if (IsWindow(hwnd))
            {
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
            return 0;
        }
        if (wp == kWrongFxTimerId)
        {
            ULONGLONG now = GetTickCount64();
            if (!g_wrongFxActive || now - g_wrongFxStart >= kWrongFxDurationMs)
            {
                if (g_wrongFxActive)
                {
                    g_wrongFxActive = false;
                    Log(L"wrong-fx: zoom pulse done (%llums)", now - g_wrongFxStart);
                }
                KillTimer(hwnd, kWrongFxTimerId);
                if (IsWindow(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return 0;
        }
        if (wp == kRevealFxTimerId)
        {
            ULONGLONG now = GetTickCount64();
            if (!g_revealFxActive || now - g_revealFxStart >= kRevealFadeMs)
            {
                if (g_revealFxActive)
                {
                    g_revealFxActive = false;
                    Log(L"reveal-fx: page fade-in done (%llums)", now - g_revealFxStart);
                }
                KillTimer(hwnd, kRevealFxTimerId);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            // 页面静止时 CEF 不会再送新帧；渐显期间由宿主 15ms 节拍用最后一帧完成合成，结束立即停表。
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        Log(L"WM_TIMER id=%d", (int)wp);
        KillTimer(hwnd, wp);
        if (wp == 1002) { QuitApp(L"accept"); return 0; }
        if (wp == 1003) { if (!InterlockedCompareExchange(&g_pageAlive, 1, 1)) { Log(L"watchdog: page not alive in 90s, quit"); QuitApp(L"watchdog"); } else { Log(L"watchdog: page alive"); } return 0; }
        QuitApp(L"timer-wm");
        return 0;
    }
    case WM_APP + 11:
        QuitApp(L"replaced by new instance");
        return 0;
    case WM_APP + 15:
        QuitApp(L"back to native logon");
        return 0;
    case WM_APP + 16:
        QuitApp(L"esc to native logon");
        return 0;
    case WM_APP + 13:
        if (InterlockedCompareExchange(&g_coverMode, 0, 0))
        {
            // 欢迎覆盖期间 LogonUI 退出（管道断开）不立即退出：继续盖到输入桌面切换（timer 1004）或 150s 超时
            Log(L"cp pipe gone during welcome-cover -> keep covering until desktop switch");
            return 0;
        }
        QuitApp(L"cp pipe gone");
        return 0;
    case WM_APP + 12:
        if (g_warmMode && !InterlockedCompareExchange(&g_warmClaimed, 0, 0)) return 0;
        if (g_warmMode && (!InterlockedCompareExchange(&g_pageReadyForPaint, 0, 0) ||
                           InterlockedCompareExchange(&g_paintCount, 0, 0) <= InterlockedCompareExchange(&g_readyPaintCount, 0, 0)))
            return 0;
        if (!g_shownFirstPaint)
        {
            g_shownFirstPaint = true;
            Log(g_warmMode ? L"warm: claimed and complete frame ready -> reveal preloaded page"
                           : L"first frame available -> reveal page directly");
            std::wstring in = InputDesktopName();
            if (in == L"Winlogon") g_seenWinlogon = true;
            if (!g_unlockedByCp && (!g_onWinlogon || in == L"Winlogon"))
            {
                g_hiddenForUnlock = false;
                StartRevealFade(hwnd);
                ForceFocus();
            }
            else
            {
                // 内容就绪时刚好已解锁：保持隐藏，等下次回到 Winlogon 再显示
                g_hiddenForUnlock = true;
                ShowWindow(hwnd, SW_HIDE);
                if (g_browser.get() && g_browser->GetHost().get()) g_browser->GetHost()->WasHidden(true);
                Log(L"content ready while unlocked (desktop=%s) -> stay hidden", in.c_str());
            }
        }
        return 0;
    case WM_APP + 10:
    {
        std::wstring* line = (std::wstring*)lp;
        if (line)
        {
            Log(L"[cp->bridge] %s", line->c_str());
            if (g_warmMode && line->compare(0, 9, L"WARM_SHOW") == 0)
            {
                if (!g_shownFirstPaint)
                {
                    size_t tab = line->find(L'\t');
                    if (tab != std::wstring::npos)
                    {
                        std::wstring uname = line->substr(tab + 1);
                        if (!uname.empty()) g_userName = uname;
                    }
                    InterlockedExchange(&g_warmClaimed, 1);
                    if (g_warmWarming)
                    {
                        g_warmWarming = false;
                        g_warmPreloaded = true;
                        Log(L"warm: early claim -> cancel hidden warm-up and restore resting page");
                        if (g_browser.get() && g_browser->GetMainFrame().get())
                        {
                            std::wstring js = L"window.RPCN_Warmup && window.RPCN_Warmup.cancel(true);";
                            g_browser->GetMainFrame()->ExecuteJavaScript(js, g_browser->GetMainFrame()->GetURL(), 0);
                        }
                    }
                    g_hiddenForUnlock = true;
                    g_seenWinlogon = true;
                    if (g_warmPreloaded && g_browser.get() && g_browser->GetHost().get())
                    {
                        // 恢复被 WasHidden 挂起的渲染器；先不显示窗口，页面确认头像并产出最终帧后才 ForceFocus。
                        g_browser->GetHost()->WasHidden(false);
                        g_browser->GetHost()->WasResized();
                        Log(L"warm: renderer resumed for claim");
                    }
                    // 强制再走一次头像确认：同一头像由页面立即回 ready；换了头像则等重绘后的下一帧。
                    InterlockedExchange(&g_pageReadyForPaint, 0);
                    Log(L"warm: claimed by CP for user=%s -> confirm avatar before reveal", g_userName.c_str());
                    InjectUserPicture();
                }
            }
            else if (*line == L"UNLOCK")
            {
                // v34：CP 不再发送 UNLOCK（accept 后要留窗口盖住欢迎页）；即使收到也不隐藏，等 VERDICT accept 进入覆盖模式
                Log(L"cp says UNLOCK (ignored in cover build, keep visible)");
            }
            else if (line->compare(0, 8, L"VERDICT ") == 0)
            {
                std::wstring kind = line->substr(8);
                if (kind == L"wrong" || kind == L"accept")
                {
                    const bool showBootSplash = (kind == L"accept") ? TakeFirstBootSplash() : true;
                    if (g_browser.get() && g_browser->GetMainFrame().get())
                    {
                        std::wstring js = L"window.__phigrVerdict && window.__phigrVerdict('" + kind + L"', "
                                          + (showBootSplash ? L"true" : L"false") + L");";
                        g_browser->GetMainFrame()->ExecuteJavaScript(js, g_browser->GetMainFrame()->GetURL(), 0);
                    }
                    if (kind == L"wrong")
                    {
                        g_wrongFxActive = true;
                        g_wrongFxStart = GetTickCount64();
                        Log(L"wrong-fx: start on verdict (zoom 1.07 -> 1.00, 100ms hold + 1000ms curve)");
                        // 不另外高频触发重绘：CEF 每个 OnPaint 已经会刷新窗口，只在脉冲结束时补一帧复位。
                        SetTimer(hwnd, kWrongFxTimerId, (UINT)kWrongFxDurationMs + 20, nullptr);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    // v34 欢迎页覆盖：accept 后不再定时退出，保持置顶黑幕盖住原生“欢迎”页，
                    // 直到输入桌面切到用户桌面（timer 1004 检测）再自退。
                    if (kind == L"accept")
                    {
                        StopRevealFade(hwnd);
                        if (g_wrongFxActive)
                        {
                            g_wrongFxActive = false;
                            KillTimer(hwnd, kWrongFxTimerId);
                        }
                        if (InterlockedCompareExchange(&g_coverMode, 1, 0) == 0)
                        {
                            g_coverStart = GetTickCount64();
                            g_coverSwitchTick = 0;
                            Log(L"accept: welcome-cover mode ON (stay topmost black until input desktop leaves Winlogon)");
                            SetTimer(hwnd, 1005, 50, nullptr);
                            LaunchDesktopFadeOverlay();
                        }
                    }
                }
            }
            delete line;
        }
        return 0;
    }
    case WM_DESTROY:
        if (!g_quitting) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int)
{
    // 轻量桌面渐显辅助进程：必须在 CEF 子进程入口、单实例查杀、日志/窗口初始化之前分流，
    // 否则它会被当作第二个 phigr_ui.exe 互相杀掉，或误初始化一份完整 CEF。
    if (wcsstr(GetCommandLineW(), L" --fade-overlay"))
    {
        return RunDesktopFadeOverlay();
    }
    g_t0 = GetTickCount64();
    ImmDisableIME(0);   // 宿主线程禁用 IME：密码页锁定英文直接输入，避免中文组字插入
    LogInit();
    g_mainTid = GetCurrentThreadId();
    const wchar_t* cmd = GetCommandLineW();
    auto getArg = [&](const wchar_t* key) -> std::wstring {
        const wchar_t* p = wcsstr(cmd, key);
        if (!p) return L"";
        p += wcslen(key);
        if (*p == L'"') { ++p; const wchar_t* e = p; while (*e && *e != L'"') ++e; return std::wstring(p, e - p); }
        const wchar_t* e = p; while (*e && *e != L' ') ++e;
        return std::wstring(p, e - p);
    };
    g_url = getArg(L"--url=");
    g_udf = getArg(L"--udf=");
    std::wstring cfgPath = getArg(L"--config=");
    std::wstring iniArg = getArg(L"--ini=");
    if (!iniArg.empty()) cfgPath = iniArg;
    g_userName = getArg(L"--user=");   // CP 传入的默认登录用户名（用于读取该用户的 Windows 账户头像）
    while (!g_userName.empty() && (g_userName.back() == L'"' || g_userName.back() == L' ')) g_userName.pop_back();   // 防止 --user 是整段带引号参数的末尾
    g_warmMode = wcsstr(cmd, L" --warm") != nullptr;
    std::wstring sec = getArg(L"--sec=");
    if (!sec.empty()) g_durMs = (ULONGLONG)wcstol(sec.c_str(), nullptr, 10) * 1000;
    if (g_udf.empty()) g_udf = L"C:\\ProgramData\\PhigrOSCP\\cef_udf";
    if (g_url.empty()) g_url = L"file:///C:/Project/cp_probe/wv/ui/index.html";
    // 固定 profile 目录（不再每次 _pid）：冷启动创建全新资料库 + 开机磁盘冷会让 CEF 首次初始化拖到 60~90s。
    // 单实例改为“劝退旧实例再启动”，不会再出现两实例同目录冲突。

    if (!wcsstr(GetCommandLineW(), L"--type="))
    {
        if (g_warmMode)
        {
            // 解锁后的新预热宿主与刚启动的桌面渐显 helper 同名（phigr_ui.exe）。
            // 旧逻辑按映像名清掉全部同名进程，会把正在淡出的 helper 一并终止，导致桌面突然跳亮。
            // 预热实例由守卫串行管理，无需查杀同名进程。
            Log(L"warm: keep other instances untouched (protect desktop fade helper)");
        }
        else KillOtherInstances();
    }
    // 子进程入口（CEF 多进程）
    CefMainArgs mainArgs(hInst);
    int exitCode = CefExecuteProcess(mainArgs, nullptr, nullptr);
    if (exitCode >= 0) return exitCode;

    InitializeCriticalSection(&g_frameCs);

    wchar_t exe[MAX_PATH] = {}; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (cfgPath.empty())
    {
        // 未传参数时按安装布局找：<root>\cef\phigr_ui.exe → <root>\config.ini，旧安装回退 config.json
        std::wstring d = exe;
        size_t sl = d.find_last_of(L"\\/");
        if (sl != std::wstring::npos) d = d.substr(0, sl);
        std::wstring root = d + L"\\..";
        std::wstring ini = root + L"\\config.ini";
        cfgPath = (GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES) ? ini : (root + L"\\merged_ui\\config.json");
    }
    LoadHostConfig(cfgPath);
    AppendConfigToUrl();
    wchar_t desk[128] = L"?"; DWORD need = 0;
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desk, sizeof(desk), &need);
    DWORD sid = 0; ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    g_onWinlogon = (_wcsicmp(desk, L"Winlogon") == 0 && sid == 1);
    Log(L"phigr_ui start pid=%lu tid=%lu desktop=%s session=%lu dur=%llu url=%s udf=%s", GetCurrentProcessId(), g_mainTid, desk, sid, g_durMs, g_url.c_str(), g_udf.c_str());

    StartPipeThread();
    if (g_warmMode)
    {
        g_warmReadyEvent = CreateEventW(nullptr, TRUE, FALSE, kWarmReadyEventName);
        if (g_warmReadyEvent) ResetEvent(g_warmReadyEvent);
        Log(L"warm: boot preloader started (hidden, no account claimed yet)");
    }
    // 先建全屏窗口（OSR 结果贴到它上面），但先不显示：等 CEF 首帧 OnPaint 后才 ShowWindow + 抢焦点，
    // 这样加载慢的时候露出的仍是系统默认登录页，而不是黑窗/旧画面残留。
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
    wc.lpszClassName = L"PhigrOSCefHostWnd";
    RegisterClassW(&wc);
    g_w = GetSystemMetrics(SM_CXSCREEN); g_h = GetSystemMetrics(SM_CYSCREEN);
    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"PhigrOS UI",
                             WS_POPUP, 0, 0, g_w, g_h, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) { Log(L"CreateWindowExW failed err=%lu", GetLastError()); return 3; }
    ImmAssociateContext(g_hwnd, nullptr);   // 主窗不关联 IME 上下文
    // 三张同尺寸工作区改到 CefInitialize 之后、进入消息循环之前再分配并触碰页表。
    // 这样 CEF 初始化/拉起子进程与工作区提交重叠，且仍早于第一张 OnPaint，展示期不会首次缺页。
    // 不是额外帧缓存或预渲染，PNG/文字/CEF 合成和 GDI 贴屏方式均未改变。
    const size_t frameWorkingBytes = (size_t)g_w * (size_t)g_h * 4;
    // 立刻置顶显示宿主窗口并抓键盘焦点，避免误打到 LogonUI 自带的密码框里。
    // CEF 一产出第一帧就直接贴上去，不等待头像/完整首帧，也不在宿主侧另加等待黑幕。
    // 但只有当输入桌面确实是 Winlogon（或测试模式）才显示：解锁后才被拉起的孤儿实例不能在用户桌面上弹出/抢焦点。
    if (g_warmMode)
    {
        g_hiddenForUnlock = true;
        Log(L"warm: window created %dx%d hidden -> CEF/page preload in background", g_w, g_h);
    }
    else
    {
        std::wstring inDesk0 = InputDesktopName();
        if (!g_onWinlogon || inDesk0 == L"Winlogon")
        {
            if (inDesk0 == L"Winlogon") g_seenWinlogon = true;
            ShowWindow(g_hwnd, SW_SHOW);
            UpdateWindow(g_hwnd);
            ForceFocus();
            Log(L"window created %dx%d (shown immediately; first CEF frame paints page directly)", g_w, g_h);
        }
        else
        {
            g_hiddenForUnlock = true;
            Log(L"window created %dx%d but input desktop=%s (not Winlogon) -> stay hidden", g_w, g_h, inDesk0.c_str());
        }
    }
    CreateThread(nullptr, 0, StackWatchThread, nullptr, 0, nullptr);   // 卡死诊断：12s 内页面没起来就抓调用栈

    CefSettings settings;
    settings.no_sandbox = true;
    settings.windowless_rendering_enabled = true;
    settings.multi_threaded_message_loop = false;
    settings.log_severity = LOGSEVERITY_INFO;
    CefString(&settings.log_file) = L"C:\\ProgramData\\PhigrOSCP\\cef.log";
    CefString(&settings.browser_subprocess_path) = exe;
    CefString(&settings.cache_path) = g_udf.c_str();
    CefString(&settings.locale) = L"zh-CN";

    CefRefPtr<App> app(new App());
    app->g_rh = new RenderHandler();
    Log(L"calling CefInitialize");
    if (!CefInitialize(mainArgs, settings, app.get(), nullptr))
    {
        Log(L"CefInitialize failed");
        return 2;
    }
    Log(L"CefInitialize ok");
    g_frame.assign(frameWorkingBytes, 0);
    g_frameBack.assign(frameWorkingBytes, 0);
    g_fxFrame.assign(frameWorkingBytes, 0);
    if (g_durMs > 0)
    {
        UINT t = (UINT)(g_durMs > 60000 ? 60000 : g_durMs);
        SetTimer(g_hwnd, 1001, t, nullptr); // 注意: 给 SetTimer(hwnd, id, elapse) 的 timeout 参数是 elapse，不是 id
        g_timerSet = true;
    }
    SetTimer(g_hwnd, 1003, 90000, nullptr); // 看门狗：90s 内页面首帧/JS 没跑起来才退出（冷启动 CEF 初始化可达 60~90s，18s 会误杀）
    SetTimer(g_hwnd, 1004, 150, nullptr);   // 桌面/焦点监督：150ms 轮询解锁与再锁屏，解锁瞬间立刻隐藏，不闪
    Log(L"entering CefRunMessageLoop");
    CefRunMessageLoop();
    Log(L"CefRunMessageLoop returned");
    // 注：该 CEF 版本在 CefShutdown 阶段会触发内部 CHECK (int3)，退出阶段直接结束进程即可
    Log(L"phigr_ui exit (skip CefShutdown)");
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
