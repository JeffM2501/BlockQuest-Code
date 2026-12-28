#include "bq/core/Crash.h"

#include "bq/core/Platform.h"
#include "bq/core/UtcText.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <iterator>
#include <stdexcept>
#include <fstream>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
// after windows.h
#include <dbghelp.h>
#include <csignal>
#pragma comment(lib, "dbghelp.lib")
#else
#include <csignal>
#include <cxxabi.h>
#include <execinfo.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// A crashing process can't be trusted with much: its heap may be damaged and any lock may be held,
// the logger's too. So everything a report needs is in fixed buffers made ready by install(), what
// is most likely to work is written first, and on Windows a thread of its own does the work (the
// crashed one may have no stack left).

#if defined(_MSC_VER)
#define BQ_NOINLINE __declspec(noinline)
#else
#define BQ_NOINLINE __attribute__((noinline))
#endif

namespace bq::crash
{
namespace
{
namespace fs = std::filesystem;

constexpr size_t kPathMax = 1024;
char g_about[1024];     // "Client (Release), protocol v38..."
char g_lastError[1024]; // the last error line logged
char g_what[512];       // an uncaught exception's own text
char g_secrets[32][512];
std::atomic<size_t> g_secretCount{0};
std::atomic<bool> g_crashed{false};

// Overwrites the secrets in g_what with stars, without the logger's lock or the heap.
void cleanWhat()
{
    for (size_t i = 0; i < std::min(g_secretCount.load(), std::size(g_secrets)); ++i)
        for (char* at = g_what; g_secrets[i][0] && (at = std::strstr(at, g_secrets[i])) != nullptr;) std::memset(at, '*', std::strlen(g_secrets[i]));
}

template <size_t N>
void copyText(char (&to)[N], std::string_view from)
{
    const size_t n = std::min(from.size(), N - 1);
    std::memcpy(to, from.data(), n);
    to[n] = 0;
}

std::vector<fs::path> reports(const fs::path& dir)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename().string().starts_with("crash_") && it->is_directory(ec)) out.push_back(it->path());
    std::sort(out.begin(), out.end()); // the names start with the time
    return out;
}

#if defined(_WIN32)

wchar_t g_dir[kPathMax];
wchar_t g_log[kPathMax];
wchar_t g_programDir[kPathMax]; // where the .pdb is, if there is one
HANDLE g_wake = nullptr, g_done = nullptr;
EXCEPTION_POINTERS* g_exception = nullptr;
DWORD g_thread = 0;

struct Out
{
    HANDLE file;
    void text(const char* s) const
    {
        DWORD n = 0;
        WriteFile(file, s, static_cast<DWORD>(std::strlen(s)), &n, nullptr);
    }
    template <class... Args>
    void line(const char* fmt, Args... args) const
    {
        char buf[1600];
        std::snprintf(buf, sizeof(buf), fmt, args...);
        text(buf);
    }
};

const char* nameOf(DWORD code)
{
    switch (code)
    {
        case EXCEPTION_ACCESS_VIOLATION: return "access violation (a bad pointer)";
        case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division by zero";
        case EXCEPTION_IN_PAGE_ERROR: return "a page couldn't be read";
        case EXCEPTION_BREAKPOINT: return "breakpoint";
        case 0xE06D7363: return "an exception nobody caught";
        case STATUS_NONCONTINUABLE_EXCEPTION: return "non-continuable exception";
        case 0xE0424151: return "the program gave up (abort)";
    }
    return "exception";
}
constexpr DWORD kAbortCode = 0xE0424151; // ours, for abort()

// "Client.exe+0x1234" for an address: enough to find the function later with the build's symbols.
void moduleOffset(DWORD64 address, char* out, size_t size)
{
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(address), &m))
        GetModuleFileNameA(m, path, MAX_PATH);
    const char* name = std::strrchr(path, '\\');
    std::snprintf(out, size, "%s+0x%llx", name ? name + 1 : path, static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(m)));
}

// what() of an uncaught std::exception. The x64 layout of a thrown object's description: offsets
// from the throwing module's base (ehdata.h).
void readWhat(const EXCEPTION_RECORD& r)
{
    __try
    {
        if (r.ExceptionCode != 0xE06D7363 || r.NumberParameters < 4 || !r.ExceptionInformation[2]) return;
        const auto base = static_cast<DWORD64>(r.ExceptionInformation[3]);
        const auto* info = reinterpret_cast<const int*>(r.ExceptionInformation[2]);
        const auto* types = reinterpret_cast<const int*>(base + static_cast<unsigned>(info[3]));
        for (int i = 0; i < types[0] && i < 16; ++i)
        {
            const auto* type = reinterpret_cast<const int*>(base + static_cast<unsigned>(types[1 + i]));
            const char* name = reinterpret_cast<const char*>(base + static_cast<unsigned>(type[1])) + 16;
            if (std::strcmp(name, ".?AVexception@std@@") != 0) continue;
            const auto* e = reinterpret_cast<const std::exception*>(r.ExceptionInformation[1] + static_cast<ULONG_PTR>(type[2]));
            std::snprintf(g_what, sizeof(g_what), "%s", e->what());
            return;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

void writeStack(const Out& out, const EXCEPTION_POINTERS& e)
{
    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
    const bool symbols = SymInitializeW(process, g_programDir, TRUE) != 0; // by itself it looks only in the working directory
    const HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, g_thread);
    CONTEXT c = *e.ContextRecord;
    STACKFRAME64 f{};
    f.AddrPC = {c.Rip, 0, AddrModeFlat};
    f.AddrFrame = {c.Rbp, 0, AddrModeFlat};
    f.AddrStack = {c.Rsp, 0, AddrModeFlat};
    for (int i = 0; i < 64; ++i)
    {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
        if (!f.AddrPC.Offset) break;
        char where[MAX_PATH + 32];
        moduleOffset(f.AddrPC.Offset, where, sizeof(where));
        alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 512]{};
        auto* s = reinterpret_cast<SYMBOL_INFO*>(buf);
        s->SizeOfStruct = sizeof(SYMBOL_INFO);
        s->MaxNameLen = 511;
        DWORD64 off = 0;
        DWORD column = 0;
        IMAGEHLP_LINE64 l{};
        l.SizeOfStruct = sizeof(l);
        // The address is where the call returns to: one before it is in the call's own line.
        const DWORD64 at = i ? f.AddrPC.Offset - 1 : f.AddrPC.Offset;
        const bool named = symbols && SymFromAddr(process, at, &off, s);
        const char* file = nullptr;
        if (named && SymGetLineFromAddr64(process, at, &column, &l))
        {
            file = std::strrchr(l.FileName, '\\');
            file = file ? file + 1 : l.FileName;
        }
        if (file) out.line("  %2d  %s  (%s:%lu)  %s\r\n", i, s->Name, file, l.LineNumber, where);
        else out.line("  %2d  %s  %s\r\n", i, named ? s->Name : "?", where);
    }
    if (thread) CloseHandle(thread);
}

void writeReport(EXCEPTION_POINTERS& e)
{
    SYSTEMTIME t;
    GetSystemTime(&t);
    static wchar_t folder[kPathMax + 64], path[kPathMax + 96];
    _snwprintf_s(folder, _TRUNCATE, L"%s\\crash_%04d%02d%02d_%02d%02d%02d_%lu", g_dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
    CreateDirectoryW(folder, nullptr);
    const auto in = [&](const wchar_t* name)
    {
        _snwprintf_s(path, _TRUNCATE, L"%s\\%s", folder, name);
        return path;
    };
    const auto create = [&](const wchar_t* name)
    { return CreateFileW(in(name), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); };

    const Out out{create(L"report.txt")};
    const EXCEPTION_RECORD& r = *e.ExceptionRecord;
    readWhat(r);
    cleanWhat();
    char where[MAX_PATH + 32];
    moduleOffset(reinterpret_cast<DWORD64>(r.ExceptionAddress), where, sizeof(where));
    out.text("BlockQuest crash report\r\n\r\n");
    out.line("%s\r\n", g_about);
    out.line("Time:       %04d-%02d-%02d %02d:%02d:%02d UTC\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    out.line("What:       %s (0x%08lX) at %s\r\n", nameOf(r.ExceptionCode), r.ExceptionCode, where);
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2)
        out.line("            %s address 0x%llx\r\n", r.ExceptionInformation[0] == 1 ? "writing" : (r.ExceptionInformation[0] == 8 ? "running" : "reading"),
            static_cast<unsigned long long>(r.ExceptionInformation[1]));
    if (g_what[0]) out.line("Message:    %s\r\n", g_what);
    if (g_lastError[0]) out.line("Last error: %s\r\n", g_lastError);
    out.line("Thread:     %lu\r\n", g_thread);

    if (g_log[0]) CopyFileW(g_log, in(L"last.log"), FALSE);
    if (const HANDLE h = create(L"unseen"); h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (const HANDLE dump = create(L"crash.dmp"); dump != INVALID_HANDLE_VALUE)
    {
        MINIDUMP_EXCEPTION_INFORMATION info{g_thread, &e, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump, static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules), &info, nullptr, nullptr);
        CloseHandle(dump);
    }
    out.text("\r\nStack, the innermost call first:\r\n");
    writeStack(out, e);
    CloseHandle(out.file);
}

DWORD WINAPI reportThread(void*)
{
    WaitForSingleObject(g_wake, INFINITE);
    __try
    {
        writeReport(*g_exception);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) // keep what is written so far
    {
    }
    SetEvent(g_done);
    return 0;
}

LONG WINAPI onException(EXCEPTION_POINTERS* e)
{
    // A second thread crashing meanwhile waits for the end with the first.
    if (g_crashed.exchange(true)) Sleep(INFINITE);
    g_exception = e;
    g_thread = GetCurrentThreadId();
    SetEvent(g_wake);
    WaitForSingleObject(g_done, 20000);
    TerminateProcess(GetCurrentProcess(), e->ExceptionRecord->ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

// abort(), failed assertions, std::terminate and the C runtime's own checks end here.
BQ_NOINLINE void reportAbort()
{
    static CONTEXT c;
    static EXCEPTION_RECORD r;
    RtlCaptureContext(&c);
    r.ExceptionCode = kAbortCode;
    r.ExceptionAddress = reinterpret_cast<void*>(c.Rip);
    EXCEPTION_POINTERS e{&r, &c};
    onException(&e);
}
void onAbort(int) { reportAbort(); }
void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t)
{
    copyText(g_what, "invalid parameter to a C runtime function");
    reportAbort();
}
void onPureCall()
{
    copyText(g_what, "pure virtual function call");
    reportAbort();
}

#else

char g_dir[kPathMax];
char g_log[kPathMax];
alignas(16) char g_signalStack[64 * 1024];

// Only calls that are safe in a signal handler from here on (and backtrace, loaded beforehand).
void put(int fd, const char* s)
{
    size_t n = std::strlen(s);
    while (n > 0)
    {
        const ssize_t w = write(fd, s, n);
        if (w <= 0) return;
        s += w;
        n -= static_cast<size_t>(w);
    }
}

void number(char* out, u64 v, int digits)
{
    out[digits] = 0;
    for (int i = digits - 1; i >= 0; --i, v /= 10) out[i] = static_cast<char>('0' + v % 10);
}

void putHex(int fd, u64 v)
{
    char s[19] = "0x";
    for (int i = 0; i < 16; ++i) s[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    s[18] = 0;
    put(fd, s);
}

// Days since 1970 to a date (Howard Hinnant's civil_from_days): gmtime isn't safe here.
void stamp(char (&out)[16], i64 seconds)
{
    const i64 days = seconds / 86400, rest = seconds % 86400;
    const i64 z = days + 719468, era = z / 146097, doe = z - era * 146097;
    const i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const i64 mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9;
    number(out, static_cast<u64>((yoe + era * 400 + (m <= 2)) * 10000 + m * 100 + doy - (153 * mp + 2) / 5 + 1), 8);
    out[8] = '_';
    number(out + 9, static_cast<u64>(rest / 3600 * 10000 + rest / 60 % 60 * 100 + rest % 60), 6);
}

const char* nameOf(int sig)
{
    switch (sig)
    {
        case SIGSEGV: return "SIGSEGV (a bad pointer, or stack overflow)";
        case SIGBUS: return "SIGBUS (a bad address)";
        case SIGFPE: return "SIGFPE (division by zero)";
        case SIGILL: return "SIGILL (illegal instruction)";
        case SIGABRT: return "SIGABRT (the program gave up)";
    }
    return "signal";
}

void onCrash(int sig, siginfo_t* info, void*)
{
    if (g_crashed.exchange(true))
    {
        // In the handler itself: stop at once. Another thread: the first one ends the process.
        static_assert(std::atomic<bool>::is_always_lock_free);
        signal(sig, SIG_DFL);
        raise(sig);
        sleep(20);
        return;
    }
    alarm(20); // should anything below hang, the process still ends
    static char folder[kPathMax + 64], path[kPathMax + 96];
    char when[16], pid[11];
    stamp(when, static_cast<i64>(time(nullptr)));
    number(pid, static_cast<u64>(getpid()), 10);
    const char* p = pid;
    while (*p == '0' && p[1]) ++p;
    const auto join = [](char* out, size_t size, std::initializer_list<const char*> parts)
    {
        size_t n = 0;
        for (const char* s : parts)
            for (; *s && n + 1 < size; ++s) out[n++] = *s;
        out[n] = 0;
    };
    join(folder, sizeof(folder), {g_dir, "/crash_", when, "_", p});
    mkdir(folder, 0700);
    const auto create = [&](const char* name)
    {
        join(path, sizeof(path), {folder, "/", name});
        return open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    };
    if (const int fd = create("report.txt"); fd >= 0)
    {
        put(fd, "BlockQuest crash report\n\n");
        put(fd, g_about);
        put(fd, "\nTime:       ");
        put(fd, when);
        put(fd, " UTC\nWhat:       ");
        put(fd, nameOf(sig));
        if (sig != SIGABRT)
        {
            put(fd, " at address ");
            putHex(fd, reinterpret_cast<u64>(info->si_addr));
        }
        if (g_what[0])
        {
            put(fd, "\nMessage:    ");
            put(fd, g_what);
        }
        if (g_lastError[0])
        {
            put(fd, "\nLast error: ");
            put(fd, g_lastError);
        }
        put(fd, "\n\nStack, the innermost call first (c++filt makes the names readable):\n");
        void* frames[64];
        const int n = backtrace(frames, 64);
        // This handler, the kernel's way in and the crash itself; from there on they are the places
        // calls return to, and one byte before is in the call (abort() returns nowhere: the next
        // function would be named).
        for (int i = 3; i < n; ++i) frames[i] = static_cast<char*>(frames[i]) - 1;
        backtrace_symbols_fd(frames, n, fd);
        close(fd);
    }
    if (const int from = g_log[0] ? open(g_log, O_RDONLY) : -1; from >= 0)
    {
        if (const int to = create("last.log"); to >= 0)
        {
            static char buf[16384];
            for (ssize_t n; (n = read(from, buf, sizeof(buf))) > 0;)
                if (write(to, buf, static_cast<size_t>(n)) != n) break;
            close(to);
        }
        close(from);
    }
    if (const int fd = create("unseen"); fd >= 0) close(fd);
    signal(sig, SIG_DFL); // and go as it would have: the signal's exit code, a core dump if wanted
    raise(sig);
}

#endif

// An exception nobody caught: keep its text, then abort() makes the report.
[[noreturn]] void onTerminate()
{
    if (const std::exception_ptr e = std::current_exception())
        try
        {
            std::rethrow_exception(e);
        }
        catch (const std::exception& x)
        {
            copyText(g_what, x.what());
            cleanWhat();
        }
        catch (...)
        {
            copyText(g_what, "an exception of an unknown type");
        }
    std::abort();
}

} // namespace

bool install(const Config& cfg)
{
    std::error_code ec;
    fs::create_directories(cfg.dir, ec);
    if (!fs::is_directory(cfg.dir, ec)) return false;
    const fs::path dir = fs::absolute(cfg.dir, ec);
    if (ec || dir.native().size() >= kPathMax) return false;
    copyText(g_about, cfg.about);
    std::copy_n(dir.c_str(), dir.native().size() + 1, g_dir);

    const auto old = reports(dir);
    for (size_t i = 0; i + static_cast<size_t>(std::max(1, cfg.keep)) < old.size(); ++i) fs::remove_all(old[i], ec);

#if defined(_WIN32)
    if (const fs::path program = platform::executableDir(); program.native().size() < kPathMax) std::copy_n(program.c_str(), program.native().size() + 1, g_programDir);
    ULONG spare = 64 * 1024; // stack kept back for the handler when the main thread's runs out
    SetThreadStackGuarantee(&spare);
    if (!g_wake)
    {
        g_wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const HANDLE thread = CreateThread(nullptr, 256 * 1024, reportThread, nullptr, 0, nullptr);
        if (!g_wake || !g_done || !thread) return false;
        CloseHandle(thread);
    }
    SetUnhandledExceptionFilter(onException);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, onAbort);
    _set_invalid_parameter_handler(onInvalidParameter);
    _set_purecall_handler(onPureCall);
#else
    void* warm[4];
    backtrace(warm, 4); // the first call loads libgcc: not possible inside a crash
    stack_t s{};
    s.ss_sp = g_signalStack;
    s.ss_size = sizeof(g_signalStack);
    sigaltstack(&s, nullptr);
    struct sigaction a{};
    a.sa_sigaction = onCrash;
    a.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&a.sa_mask);
    for (const int sig : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) sigaction(sig, &a, nullptr);
#endif
    std::set_terminate(onTerminate);
    return true;
}

std::optional<fs::path> unseenReport(const fs::path& dir)
{
    std::error_code ec;
    const auto all = reports(dir);
    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (fs::exists(*it / "unseen", ec)) return *it;
    return std::nullopt;
}

void markSeen(const fs::path& dir)
{
    std::error_code ec;
    for (const auto& r : reports(dir)) fs::remove(r / "unseen", ec);
}

void setLogFile(const fs::path& path)
{
    std::error_code ec;
    const fs::path full = path.empty() ? path : fs::absolute(path, ec);
    if (ec || full.native().size() >= kPathMax) return;
    std::copy_n(full.c_str(), full.native().size() + 1, g_log);
}

std::string lastError() { return g_lastError; }

void setLastError(std::string_view line)
{
    while (!line.empty() && line.back() == '\n') line.remove_suffix(1);
    copyText(g_lastError, line);
}

void hide(std::string_view secret)
{
    const size_t i = g_secretCount.fetch_add(1);
    if (i < std::size(g_secrets)) copyText(g_secrets[i], secret);
}

// Named for the reports in the tests; `volatile` keeps the optimizer from seeing through them.
BQ_NOINLINE void crashNullPointer()
{
    volatile int* volatile p = nullptr;
    *p = 17;
}
BQ_NOINLINE void crashAbort()
{
    std::abort();
}
BQ_NOINLINE void crashException()
{
    throw std::runtime_error("thrown on purpose with a-very-secret-token");
}
BQ_NOINLINE int crashStackOverflow(volatile int* above)
{
    volatile int here[256];
    here[0] = above ? *above + 1 : 0;
    here[255] = here[0];
    if (here[0] < 0) return 0;
    return crashStackOverflow(here) + here[255];
}

void onPurpose(std::string_view kind)
{
    if (kind == "null") crashNullPointer();
    if (kind == "abort") crashAbort();
    if (kind == "throw") crashException();
    if (kind == "overflow") crashStackOverflow(nullptr);
    if (kind == "thread") std::thread(crashNullPointer).join();
}

} // namespace bq::crash
