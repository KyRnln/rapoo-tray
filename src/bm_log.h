// ============================================================================
//  bm_log.h  —  BatteryMonitor 全量日志系统 (header-only)
// ----------------------------------------------------------------------------
//  设计目标（按需求）：
//    1. 全量记录：不设日志级别过滤，TRACE 级别也写入文件；不抽样、不丢点。
//    2. 不设文件大小上限：单文件持续追加，永不因体积而停止写入。
//    3. 不轮转：不按天/按大小切分，不覆盖、不截断、不删除历史记录。
//    4. 不丢弃：每条记录写入后立即 FlushFileBuffers 落盘，进程被强杀/崩溃也不丢。
//    5. 崩溃可见：注册 UnhandledExceptionFilter / terminate 处理器，
//       把访问违例、未捕获异常、CRT 致命错误写进日志，随后再交回系统处理。
//
//  日志位置：%LOCALAPPDATA%\BatteryMonitor\logs\app.log
//           若设置了环境变量 BATTERYMONITOR_LOG_DIR，则使用该目录（不追加子目录）。
//           原生层与托管层写同一个文件（每行一次 WriteFile，追加模式下不会撕行），
//           行首带 pid/tid，便于区分进程与线程。
//
//  用法（注意：*_W 宽字符宏遵循 C 标准 wprintf 语义，字符串参数必须用 %ls，
//         %s 会被当作窄字符 char* 解析）：
//      BmLog::Init(L"core");                 // rapoo_core.dll 入口调用一次
//      BMLOG_INFO("DEVICE", "扫描完成，设备数=%d", (int)out.size());
//      BMLOG_ERROR_W("VGN", L"查询失败 key=%ls", key.c_str());   // 宽字符版本一律用 %ls / %d
//      BMLOG_HEX("VGN-RX", "battery frame", frame, VGN_REPORT_LEN);
// ============================================================================
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cwchar>
#include <cstring>
#include <string>
#include <vector>
#include <exception>

namespace BmLog {

enum class Level : int {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
    Fatal = 5
};

inline const char* LevelName(Level lv) {
    switch (lv) {
        case Level::Trace: return "TRACE";
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO ";
        case Level::Warn:  return "WARN ";
        case Level::Error: return "ERROR";
        case Level::Fatal: return "FATAL";
    }
    return "INFO ";
}

struct State {
    SRWLOCK  lock;          // zero-init == SRWLOCK_INIT
    HANDLE   hFile;
    bool     enabled;
    bool     initDone;
    bool     crashing;
    DWORD    pid;
    ULONGLONG startTick;
    unsigned long long lines;
    unsigned long long bytes;
    wchar_t  filePath[1024];
    wchar_t  logDir[1024];
};

inline State& S() {
    static State s = State{};   // 零初始化，SRWLOCK 全 0 即 SRWLOCK_INIT
    return s;
}

inline bool Enabled() { return S().enabled; }

// ---------------------------------------------------------------------------
//  基础工具
// ---------------------------------------------------------------------------
inline std::string WideToUtf8(const wchar_t* w) {
    if (!w || !*w) return std::string();
    int need = ::WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (need <= 1) return std::string();
    std::string out((size_t)need - 1, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], need, NULL, NULL);
    return out;
}

inline void EnsureDir(const wchar_t* path) {
    if (!path || !*path) return;
    wchar_t buf[1024];
    ::lstrcpynW(buf, path, 1024);
    size_t n = wcslen(buf);
    for (size_t i = 3; i <= n; ++i) {          // 跳过 "C:\"
        if (buf[i] == L'\\' || buf[i] == L'\0') {
            wchar_t c = buf[i];
            buf[i] = L'\0';
            ::CreateDirectoryW(buf, NULL);
            buf[i] = c;
            if (c == L'\0') break;
        }
    }
}

inline void JoinPath(wchar_t* out, size_t cap, const wchar_t* dir, const wchar_t* name) {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    if (dir) ::lstrcpynW(out, dir, (int)cap);
    size_t n = wcslen(out);
    if (n > 0 && out[n - 1] != L'\\' && n + 1 < cap) {
        out[n] = L'\\';
        out[n + 1] = L'\0';
        n += 1;
    }
    if (name) ::lstrcpynW(out + n, name, (int)(cap - n));
}

inline void FormatStamp(char* out, size_t cap) {
    SYSTEMTIME st;
    ::GetLocalTime(&st);
    ::snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d.%03d",
               (int)st.wYear, (int)st.wMonth, (int)st.wDay,
               (int)st.wHour, (int)st.wMinute, (int)st.wSecond, (int)st.wMilliseconds);
}

// 一条记录 = 一次 WriteFile + 一次 FlushFileBuffers，保证落盘且不撕行
inline void WriteRecord(Level lv, const char* tag, const char* msg) {
    State& s = S();
    if (!s.enabled || s.hFile == INVALID_HANDLE_VALUE) return;
    if (!msg) msg = "";

    static thread_local bool reentering = false;
    if (reentering) return;                     // 防日志系统自身递归
    reentering = true;

    char stamp[40];
    FormatStamp(stamp, sizeof(stamp));

    std::string line;
    line.reserve(strlen(msg) + 96);
    line.append("[");
    line.append(stamp);
    char head[96];
    ::snprintf(head, sizeof(head), "] [pid:%lu tid:%lu] [%s] [%s] ",
               (unsigned long)::GetCurrentProcessId(),
               (unsigned long)::GetCurrentThreadId(),
               LevelName(lv), (tag && *tag) ? tag : "-");
    line.append(head);
    line.append(msg);
    if (line.empty() || line[line.size() - 1] != '\n') line.append("\r\n");

    ::AcquireSRWLockExclusive(&s.lock);
    if (s.hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        ::WriteFile(s.hFile, line.data(), (DWORD)line.size(), &written, NULL);
        ::FlushFileBuffers(s.hFile);            // 关键：立即落盘，崩溃也不丢
        s.lines++;
        s.bytes += written;
    }
    ::ReleaseSRWLockExclusive(&s.lock);

    if (::IsDebuggerPresent()) ::OutputDebugStringA(line.c_str());

    reentering = false;
}

// ---------------------------------------------------------------------------
//  格式化输出（窄字符）
// ---------------------------------------------------------------------------
inline void LogV(Level lv, const char* tag, const char* fmt, va_list ap) {
    if (!S().enabled || !fmt) return;
    char small[4096];
    va_list ap2;
    va_copy(ap2, ap);
    int n = ::vsnprintf(small, sizeof(small), fmt, ap);
    if (n < 0) { va_end(ap2); return; }
    if ((size_t)n < sizeof(small)) {
        WriteRecord(lv, tag, small);
        va_end(ap2);
        return;
    }
    // 超长内容不截断：按实际长度重新格式化
    std::vector<char> big((size_t)n + 1);
    ::vsnprintf(big.data(), big.size(), fmt, ap2);
    va_end(ap2);
    WriteRecord(lv, tag, big.data());
}

inline void Log(Level lv, const char* tag, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    LogV(lv, tag, fmt, ap);
    va_end(ap);
}

// ---------------------------------------------------------------------------
//  格式化输出（宽字符）
// ---------------------------------------------------------------------------
inline void LogVW(Level lv, const char* tag, const wchar_t* fmt, va_list ap) {
    if (!S().enabled || !fmt) return;
    size_t cap = 2048;
    std::wstring buf;
    for (int attempt = 0; attempt < 6; ++attempt) {
        buf.assign(cap, L'\0');
        va_list ap2;
        va_copy(ap2, ap);
        int n = ::vswprintf(&buf[0], cap, fmt, ap2);
        va_end(ap2);
        if (n >= 0 && (size_t)n < cap) {
            buf.resize((size_t)n);
            WriteRecord(lv, tag, WideToUtf8(buf.c_str()).c_str());
            return;
        }
        cap *= 4;
    }
    WriteRecord(lv, tag, "(宽字符消息格式化失败，可能含非法格式符)");
}

inline void LogW(Level lv, const char* tag, const wchar_t* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    LogVW(lv, tag, fmt, ap);
    va_end(ap);
}

// ---------------------------------------------------------------------------
//  章节标记：便于在超大日志里 g/re 定位
// ---------------------------------------------------------------------------
inline void Section(const char* tag, const char* note) {
    Log(Level::Info, tag, "==================== %s ====================", note ? note : "");
}

// ---------------------------------------------------------------------------
//  十六进制转储：HID / VGN 报文用
// ---------------------------------------------------------------------------
// 返回可直接拼进日志行的十六进制字符串，便于在同一行记录报文
inline std::string HexString(const void* data, size_t len) {
    if (!data || len == 0) return std::string("(空)");
    const unsigned char* p = (const unsigned char*)data;
    std::string out;
    out.reserve(len * 3 + 8);
    char tmp[16];
    for (size_t i = 0; i < len; ++i) {
        ::snprintf(tmp, sizeof(tmp), "%02X ", p[i]);
        out.append(tmp);
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

inline void HexDump(const char* tag, const char* note, const void* data, size_t len) {
    if (!S().enabled) return;
    if (!data || len == 0) {
        Log(Level::Trace, tag, "%s: (空)", note ? note : "");
        return;
    }
    const unsigned char* p = (const unsigned char*)data;
    std::string out;
    out.reserve(len * 3 + 128);
    if (note) { out.append(note); out.append(": "); }
    char tmp[16];
    ::snprintf(tmp, sizeof(tmp), "%zu bytes | ", len);
    out.append(tmp);

    std::string ascii;
    for (size_t i = 0; i < len; ++i) {
        ::snprintf(tmp, sizeof(tmp), "%02X ", p[i]);
        out.append(tmp);
        ascii.push_back((p[i] >= 0x20 && p[i] < 0x7F) ? (char)p[i] : '.');
        if ((i + 1) % 16 == 0 && (i + 1) < len) {
            out.append("| ");
            ascii.push_back(' ');
            out.append(ascii);
            out.append(" ");
            ascii.clear();
            out.append("\r\n            ");   // 续行缩进，保持可读
        }
    }
    out.append("| ");
    out.append(ascii);
    WriteRecord(Level::Trace, tag, out.c_str());
}

// ---------------------------------------------------------------------------
//  Windows 错误码
// ---------------------------------------------------------------------------
inline const char* Win32Text(DWORD err, wchar_t* buf, DWORD cap) {
    buf[0] = L'\0';
    ::FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                     NULL, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buf, cap, NULL);
    size_t n = wcslen(buf);
    while (n > 0 && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' || buf[n - 1] == L' ')) buf[--n] = L'\0';
    return "FormatMessage";
}

inline void LogLastError(Level lv, const char* tag, const char* what, DWORD err) {
    if (!S().enabled) return;
    if (err == 0) err = ::GetLastError();
    wchar_t msg[1024];
    Win32Text(err, msg, 1024);
    Log(lv, tag, "%s 失败: GetLastError=%lu(0x%08X) %s", what ? what : "调用",
        (unsigned long)err, (unsigned)err, WideToUtf8(msg).c_str());
}

// ---------------------------------------------------------------------------
//  调用栈（无需 dbghelp：模块 + 偏移 + 地址）
// ---------------------------------------------------------------------------
inline std::string FrameText(void* addr) {
    char buf[512];
    HMODULE hMod = NULL;
    if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             (LPCWSTR)addr, &hMod) && hMod) {
        wchar_t path[MAX_PATH] = {0};
        ::GetModuleFileNameW(hMod, path, MAX_PATH);
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        uintptr_t off = (uintptr_t)addr - (uintptr_t)hMod;
        ::snprintf(buf, sizeof(buf), "%s+0x%llX [%p]",
                   WideToUtf8(name).c_str(), (unsigned long long)off, addr);
    } else {
        ::snprintf(buf, sizeof(buf), "[%p]", addr);
    }
    return std::string(buf);
}

inline void LogStack(Level lv, const char* tag, const char* note, int skip = 1, int depth = 24) {
    if (!S().enabled) return;
    if (depth > 62) depth = 62;
    if (depth < 1) depth = 1;
    void* frames[62];
    USHORT got = ::CaptureStackBackTrace((DWORD)skip, (DWORD)depth, frames, NULL);
    std::string out = note ? note : "调用栈";
    char tmp[32];
    ::snprintf(tmp, sizeof(tmp), " (%u 帧):", (unsigned)got);
    out.append(tmp);
    for (USHORT i = 0; i < got; ++i) {
        out.append("\r\n    #");
        ::snprintf(tmp, sizeof(tmp), "%02u ", (unsigned)i);
        out.append(tmp);
        out.append(FrameText(frames[i]));
    }
    WriteRecord(lv, tag, out.c_str());
}

// ---------------------------------------------------------------------------
//  异常码名称
// ---------------------------------------------------------------------------
inline const char* ExceptionCodeName(DWORD code) {
    switch (code) {
        case 0x80000003: return "EXCEPTION_BREAKPOINT";
        case 0x80000004: return "EXCEPTION_SINGLE_STEP";
        case 0xC0000005: return "EXCEPTION_ACCESS_VIOLATION";
        case 0xC0000006: return "EXCEPTION_IN_PAGE_ERROR";
        case 0xC0000008: return "EXCEPTION_INVALID_HANDLE";
        case 0xC000001D: return "EXCEPTION_ILLEGAL_INSTRUCTION";
        case 0xC0000025: return "EXCEPTION_NONCONTINUABLE_EXCEPTION";
        case 0xC000008C: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
        case 0xC0000094: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
        case 0xC0000096: return "EXCEPTION_PRIV_INSTRUCTION";
        case 0xC00000FD: return "EXCEPTION_STACK_OVERFLOW";
        case 0xC0000135: return "DLL_NOT_FOUND";
        case 0xC0000139: return "ENTRYPOINT_NOT_FOUND";
        case 0xC0000142: return "DLL_INIT_FAILED";
        case 0xC0000374: return "HEAP_CORRUPTION";
        case 0xC0000409: return "STACK_BUFFER_OVERRUN / FAST_FAIL";
        case 0xC000041D: return "FATAL_USER_CALLBACK_EXCEPTION";
        case 0xE06D7363: return "C++ EXCEPTION (MSVC __cxa_throw)";
        case 0xE0434352: return "CLR/.NET EXCEPTION";
        default: return "UNKNOWN";
    }
}

inline LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    State& s = S();
    if (s.crashing) return EXCEPTION_CONTINUE_SEARCH;   // 记录过程中又崩，直接放行
    s.crashing = true;

    EXCEPTION_RECORD* er = ep ? ep->ExceptionRecord : NULL;
    DWORD code = er ? er->ExceptionCode : 0;

    Section("CRASH", "捕获到未处理异常 (UnhandledExceptionFilter)");
    Log(Level::Fatal, "CRASH", "异常码=0x%08X (%s) 异常地址=%p 标志=0x%08X 线程=%lu",
        (unsigned)code, ExceptionCodeName(code),
        er ? er->ExceptionAddress : NULL,
        (unsigned)(er ? er->ExceptionFlags : 0),
        (unsigned long)::GetCurrentThreadId());

    if (code == 0xC0000005 && er && er->NumberParameters >= 2) {
        const char* kind = (er->ExceptionInformation[0] == 0) ? "读取" :
                           (er->ExceptionInformation[0] == 1) ? "写入" : "执行";
        Log(Level::Fatal, "CRASH", "访问违例: 试图%s地址 %p",
            kind, (void*)er->ExceptionInformation[1]);
    }
    if (er && er->NumberParameters > 0) {
        for (DWORD i = 0; i < er->NumberParameters && i < 15; ++i) {
            Log(Level::Fatal, "CRASH", "ExceptionInformation[%lu]=0x%p",
                (unsigned long)i, (void*)er->ExceptionInformation[i]);
        }
    }

    CONTEXT* ctx = ep ? ep->ContextRecord : NULL;
    if (ctx) {
#if defined(_M_X64) || defined(__x86_64__)
        Log(Level::Fatal, "CRASH",
            "寄存器 RIP=%p RSP=%p RBP=%p RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p",
            (void*)ctx->Rip, (void*)ctx->Rsp, (void*)ctx->Rbp,
            (void*)ctx->Rax, (void*)ctx->Rbx, (void*)ctx->Rcx, (void*)ctx->Rdx,
            (void*)ctx->Rsi, (void*)ctx->Rdi);
        Log(Level::Fatal, "CRASH",
            "寄存器 R8=%p R9=%p R10=%p R11=%p R12=%p R13=%p R14=%p R15=%p",
            (void*)ctx->R8, (void*)ctx->R9, (void*)ctx->R10, (void*)ctx->R11,
            (void*)ctx->R12, (void*)ctx->R13, (void*)ctx->R14, (void*)ctx->R15);
#else
        Log(Level::Fatal, "CRASH", "寄存器 EIP=%p ESP=%p EBP=%p",
            (void*)ctx->Eip, (void*)ctx->Esp, (void*)ctx->Ebp);
#endif
        LogStack(Level::Fatal, "CRASH", "崩溃点调用栈", 0, 32);
    } else {
        LogStack(Level::Fatal, "CRASH", "崩溃点调用栈", 0, 32);
    }

    Log(Level::Fatal, "CRASH", "日志已刷盘（%llu 行 / %llu 字节），交回系统继续处理（WER 仍生效）",
        s.lines, s.bytes);
    return EXCEPTION_CONTINUE_SEARCH;
}

inline void OnTerminate() {
    Section("CRASH", "std::terminate 被调用（未捕获的 C++ 异常或线程异常退出）");
    try {
        std::exception_ptr ep = std::current_exception();
        if (ep) {
            try {
                std::rethrow_exception(ep);
            } catch (const std::exception& ex) {
                Log(Level::Fatal, "CRASH", "std::exception: %s", ex.what());
            } catch (...) {
                Log(Level::Fatal, "CRASH", "未知类型的异常对象");
            }
        } else {
            Log(Level::Fatal, "CRASH", "current_exception 为空（terminate 由其他原因触发）");
        }
    } catch (...) {
        Log(Level::Fatal, "CRASH", "读取异常信息时再次抛出");
    }
    LogStack(Level::Fatal, "CRASH", "terminate 调用栈", 1, 30);
    Log(Level::Fatal, "CRASH", "即将 abort()，日志已刷盘");
    ::abort();
}

#ifdef _MSC_VER
inline void __cdecl OnPureCall() {
    Section("CRASH", "纯虚函数调用 (_purecall)");
    LogStack(Level::Fatal, "CRASH", "purecall 调用栈", 1, 24);
    ::TerminateProcess(::GetCurrentProcess(), 0xC0000409);
}

inline void __cdecl OnInvalidParameter(const wchar_t* expr, const wchar_t* func,
                                      const wchar_t* file, unsigned int line, uintptr_t) {
    Log(Level::Fatal, "CRASH", "CRT 无效参数: expr=%s func=%s file=%s line=%u",
        WideToUtf8(expr).c_str(), WideToUtf8(func).c_str(),
        WideToUtf8(file).c_str(), line);
    LogStack(Level::Fatal, "CRASH", "无效参数调用栈", 1, 24);
    ::TerminateProcess(::GetCurrentProcess(), 0xC0000409);
}
#endif

inline void InstallCrashHandler() {
    ::SetUnhandledExceptionFilter(CrashFilter);
    std::set_terminate(OnTerminate);
    Section("LOG", "崩溃处理器已安装 (UnhandledExceptionFilter + terminate)");
#ifdef _MSC_VER
    _set_purecall_handler(OnPureCall);
    _set_invalid_parameter_handler(OnInvalidParameter);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
}

// ---------------------------------------------------------------------------
//  初始化
// ---------------------------------------------------------------------------
inline void Init(const wchar_t* component = L"core") {
    State& s = S();
    if (s.initDone) return;
    s.initDone = true;
    s.pid = ::GetCurrentProcessId();
    s.startTick = ::GetTickCount64();

    wchar_t dir[1024] = {0};
    bool dirFromEnv = false;

    wchar_t envDir[1024] = {0};
    if (::GetEnvironmentVariableW(L"BATTERYMONITOR_LOG_DIR", envDir, 1024) > 0) {
        ::lstrcpynW(dir, envDir, 1024);
        dirFromEnv = true;
    } else {
        DWORD n = ::GetEnvironmentVariableW(L"LOCALAPPDATA", dir, 1024);
        if (n == 0 || n >= 1024) {
            wchar_t exe[MAX_PATH] = {0};
            ::GetModuleFileNameW(NULL, exe, MAX_PATH);
            ::lstrcpynW(dir, exe, 1024);
            wchar_t* p = wcsrchr(dir, L'\\');
            if (p) *p = L'\0';
        }
    }
    if (wcslen(dir) > 0 && dir[wcslen(dir) - 1] == L'\\') dir[wcslen(dir) - 1] = L'\0';
    if (!dirFromEnv) {
        if (wcslen(dir) + 20 < 1024) ::lstrcatW(dir, L"\\BatteryMonitor\\logs");
    }

    EnsureDir(dir);
    ::lstrcpynW(s.logDir, dir, 1024);

    wchar_t file[1024] = {0};
    JoinPath(file, 1024, dir, L"app.log");
    ::lstrcpynW(s.filePath, file, 1024);

    // FILE_APPEND_DATA + 共享读写：多次启动、多进程（旧 rapoo-tray.exe）都追加同一文件
    s.hFile = ::CreateFileW(file,
                            FILE_APPEND_DATA | SYNCHRONIZE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s.hFile == INVALID_HANDLE_VALUE) {
        // 兜底：可执行目录
        wchar_t exe[MAX_PATH] = {0};
        ::GetModuleFileNameW(NULL, exe, MAX_PATH);
        wchar_t* p = wcsrchr(exe, L'\\');
        if (p) *p = L'\0';
        wchar_t fallbackDir[1024] = {0};
        JoinPath(fallbackDir, 1024, exe, L"logs");
        EnsureDir(fallbackDir);
        ::lstrcpynW(s.logDir, fallbackDir, 1024);
        JoinPath(file, 1024, fallbackDir, L"app.log");
        ::lstrcpynW(s.filePath, file, 1024);
        s.hFile = ::CreateFileW(file,
                                FILE_APPEND_DATA | SYNCHRONIZE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (s.hFile == INVALID_HANDLE_VALUE) return;   // 无法写日志，保持 enabled=false（后续调用直接 return）
    s.enabled = true;

    // ---- 启动横幅（全量记录从这里开始）----
    Section("LOG", "BatteryMonitor 日志开始（全量记录 / 不轮转 / 不设上限 / 不丢弃）");
    Log(Level::Info, "LOG", "组件=%s", WideToUtf8(component).c_str());
    Log(Level::Info, "LOG", "日志文件=%s", WideToUtf8(s.filePath).c_str());

    wchar_t exePath[MAX_PATH] = {0};
    ::GetModuleFileNameW(NULL, exePath, MAX_PATH);
    Log(Level::Info, "LOG", "进程映像=%s", WideToUtf8(exePath).c_str());
    Log(Level::Info, "LOG", "pid=%lu", (unsigned long)s.pid);

    wchar_t dllPath[MAX_PATH] = {0};
    ::GetModuleFileNameW((HMODULE)::GetModuleHandleW(L"rapoo_core.dll"), dllPath, MAX_PATH);
    if (dllPath[0]) Log(Level::Info, "LOG", "rapoo_core.dll=%s", WideToUtf8(dllPath).c_str());

    OSVERSIONINFOW osv = {0};
    osv.dwOSVersionInfoSize = sizeof(osv);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    if (::GetVersionExW(&osv)) {
        Log(Level::Info, "LOG", "Windows %lu.%lu build %lu",
            (unsigned long)osv.dwMajorVersion, (unsigned long)osv.dwMinorVersion,
            (unsigned long)osv.dwBuildNumber);
    }
#pragma GCC diagnostic pop

    SYSTEM_INFO si = {0};
    ::GetSystemInfo(&si);
    Log(Level::Info, "LOG", "架构=%u 处理器数=%lu 页大小=%u",
        (unsigned)si.wProcessorArchitecture,
        (unsigned long)si.dwNumberOfProcessors, (unsigned)si.dwPageSize);

    wchar_t user[256] = {0}, computer[256] = {0};
    DWORD cap = 256;
    if (!::GetUserNameW(user, &cap)) user[0] = L'\0';
    cap = 256;
    if (!::GetComputerNameW(computer, &cap)) computer[0] = L'\0';
    Log(Level::Info, "LOG", "用户=%s 计算机=%s",
        WideToUtf8(user).c_str(), WideToUtf8(computer).c_str());
    Log(Level::Info, "LOG", "远程会话=%d", (int)::GetSystemMetrics(SM_REMOTESESSION));

    InstallCrashHandler();
    Log(Level::Info, "LOG", "日志初始化完成，后续所有记录立即刷盘");
}

inline void Shutdown(const wchar_t* reason = L"clean") {
    State& s = S();
    if (!s.enabled) return;
    Log(Level::Info, "LOG", "日志关闭: reason=%s 累计 %llu 行 / %llu 字节",
        WideToUtf8(reason).c_str(), s.lines, s.bytes);
    ::AcquireSRWLockExclusive(&s.lock);
    if (s.hFile != INVALID_HANDLE_VALUE) {
        ::FlushFileBuffers(s.hFile);
        ::CloseHandle(s.hFile);
        s.hFile = INVALID_HANDLE_VALUE;
    }
    ::ReleaseSRWLockExclusive(&s.lock);
    s.enabled = false;
}

}  // namespace BmLog

// ============================================================================
//  宏（简洁调用点）
// ============================================================================
#define BMLOG_ENABLED()                (::BmLog::Enabled())
#define BMLOG_TRACE(tag, ...)          do { if (::BmLog::Enabled()) ::BmLog::Log(::BmLog::Level::Trace, tag, __VA_ARGS__); } while (0)
#define BMLOG_DEBUG(tag, ...)          do { if (::BmLog::Enabled()) ::BmLog::Log(::BmLog::Level::Debug, tag, __VA_ARGS__); } while (0)
#define BMLOG_INFO(tag, ...)           do { if (::BmLog::Enabled()) ::BmLog::Log(::BmLog::Level::Info,  tag, __VA_ARGS__); } while (0)
#define BMLOG_WARN(tag, ...)           do { if (::BmLog::Enabled()) ::BmLog::Log(::BmLog::Level::Warn,  tag, __VA_ARGS__); } while (0)
#define BMLOG_ERROR(tag, ...)          do { if (::BmLog::Enabled()) ::BmLog::Log(::BmLog::Level::Error, tag, __VA_ARGS__); } while (0)
#define BMLOG_FATAL(tag, ...)          do { if (::BmLog::Enabled()) ::BmLog::Log(::BmLog::Level::Fatal, tag, __VA_ARGS__); } while (0)

#define BMLOG_TRACE_W(tag, ...)        do { if (::BmLog::Enabled()) ::BmLog::LogW(::BmLog::Level::Trace, tag, __VA_ARGS__); } while (0)
#define BMLOG_DEBUG_W(tag, ...)        do { if (::BmLog::Enabled()) ::BmLog::LogW(::BmLog::Level::Debug, tag, __VA_ARGS__); } while (0)
#define BMLOG_INFO_W(tag, ...)         do { if (::BmLog::Enabled()) ::BmLog::LogW(::BmLog::Level::Info,  tag, __VA_ARGS__); } while (0)
#define BMLOG_WARN_W(tag, ...)         do { if (::BmLog::Enabled()) ::BmLog::LogW(::BmLog::Level::Warn,  tag, __VA_ARGS__); } while (0)
#define BMLOG_ERROR_W(tag, ...)        do { if (::BmLog::Enabled()) ::BmLog::LogW(::BmLog::Level::Error, tag, __VA_ARGS__); } while (0)

#define BMLOG_SECTION(tag, note)       do { if (::BmLog::Enabled()) ::BmLog::Section(tag, note); } while (0)
#define BMLOG_HEX(tag, note, data, len) do { if (::BmLog::Enabled()) ::BmLog::HexDump(tag, note, data, (size_t)(len)); } while (0)
#define BMLOG_LASTERROR(level, tag, what) \
    do { if (::BmLog::Enabled()) ::BmLog::LogLastError(level, tag, what, ::GetLastError()); } while (0)
#define BMLOG_STACK(level, tag, note)  do { if (::BmLog::Enabled()) ::BmLog::LogStack(level, tag, note, 1, 24); } while (0)
