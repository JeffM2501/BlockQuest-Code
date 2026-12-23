#pragma once
// Lines typed into (or piped to) the program's standard input, read on a thread so the caller
// never waits (Stage 16 milestone 10: the server console).
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

// Cuts a stream of bytes into lines: CR LF or LF, control characters dropped, blank lines skipped,
// and no line longer than kMaxLine (the rest of it is dropped).
class LineSplitter
{
public:
    static constexpr size_t kMaxLine = 1000;
    void feed(std::string_view bytes, std::vector<std::string>& lines);
    void finish(std::vector<std::string>& lines); // the input ended: what's left is a line

private:
    std::string m_line;
};

class ConsoleInput
{
public:
    ConsoleInput(); // starts reading; an input that is closed or missing just gives no lines
    ~ConsoleInput();
    ConsoleInput(const ConsoleInput&) = delete;
    ConsoleInput& operator=(const ConsoleInput&) = delete;

    std::vector<std::string> take(); // the lines since the last call, UTF-8

private:
    struct State;
    std::shared_ptr<State> m_state; // the thread's too: it may still be waiting for a line at exit
};

} // namespace bq
