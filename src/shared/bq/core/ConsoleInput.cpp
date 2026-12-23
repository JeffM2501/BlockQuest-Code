#include "bq/core/ConsoleInput.h"

#include <atomic>
#include <chrono>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <poll.h>
#include <unistd.h>
#endif

namespace bq
{

void LineSplitter::feed(std::string_view bytes, std::vector<std::string>& lines)
{
    for (const char c : bytes)
    {
        if (c == '\n') finish(lines);
        else if ((static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) || c == '\t')
        {
            if (m_line.size() < kMaxLine) m_line += c == '\t' ? ' ' : c;
        }
    }
}

void LineSplitter::finish(std::vector<std::string>& lines)
{
    if (m_line.find_first_not_of(' ') != std::string::npos) lines.push_back(m_line);
    m_line.clear();
}

struct ConsoleInput::State
{
    std::mutex mutex;
    std::vector<std::string> lines;
    std::atomic<bool> stop{false};
};

namespace
{

enum class Read { Bytes, Nothing, End };

// Straight from the system, not through stdio: a thread stuck in getline holds stdin's lock, which
// the program's exit may wait for.
#if defined(_WIN32)
Read readInput(std::string& out)
{
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE) return Read::End;
    DWORD mode = 0;
    if (GetConsoleMode(in, &mode))
    {
        wchar_t wide[512];
        DWORD n = 0;
        if (!ReadConsoleW(in, wide, static_cast<DWORD>(std::size(wide)), &n, nullptr)) return Read::End;
        if (n == 0) return Read::Nothing; // Ctrl+C
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
        out.resize(static_cast<size_t>(bytes));
        WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(n), out.data(), bytes, nullptr, nullptr);
        return Read::Bytes;
    }
    char buf[512];
    DWORD n = 0;
    if (!ReadFile(in, buf, sizeof(buf), &n, nullptr) || n == 0) return Read::End;
    out.assign(buf, n);
    return Read::Bytes;
}
#else
Read readInput(std::string& out)
{
    pollfd p{STDIN_FILENO, POLLIN, 0};
    const int ready = poll(&p, 1, 200);
    if (ready < 0) return errno == EINTR ? Read::Nothing : Read::End;
    if (ready == 0) return Read::Nothing;
    // Started with & from a terminal: reading it would stop the whole program (SIGTTIN).
    if (isatty(STDIN_FILENO) && tcgetpgrp(STDIN_FILENO) != getpgrp()) return Read::Nothing;
    char buf[512];
    const ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
    if (n < 0) return errno == EINTR || errno == EAGAIN ? Read::Nothing : Read::End;
    if (n == 0) return Read::End;
    out.assign(buf, static_cast<size_t>(n));
    return Read::Bytes;
}
#endif

} // namespace

ConsoleInput::ConsoleInput()
    : m_state(std::make_shared<State>())
{
    // Detached: on Windows nothing wakes a thread that waits for a line, and the exit ends it.
    std::thread([state = m_state]
    {
        LineSplitter splitter;
        std::string bytes;
        std::vector<std::string> lines;
        for (Read r = Read::Nothing; r != Read::End && !state->stop;)
        {
            r = readInput(bytes);
            if (r == Read::Nothing) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            else if (r == Read::Bytes) splitter.feed(bytes, lines);
            else splitter.finish(lines);
            if (lines.empty()) continue;
            std::lock_guard lock(state->mutex);
            for (auto& l : lines) state->lines.push_back(std::move(l));
            lines.clear();
        }
    }).detach();
}

ConsoleInput::~ConsoleInput() { m_state->stop = true; }

std::vector<std::string> ConsoleInput::take()
{
    std::lock_guard lock(m_state->mutex);
    return std::exchange(m_state->lines, {});
}

} // namespace bq
