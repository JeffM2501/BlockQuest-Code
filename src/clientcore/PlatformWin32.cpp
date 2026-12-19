#include "Platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>

#include <cstring>

namespace bq::client
{

bool launchProcess(const std::vector<std::string>& args, void** outHandle)
{
    if (args.empty()) return false;
    std::string cmd;
    for (size_t i = 0; i < args.size(); ++i)
    {
        if (i > 0) cmd.push_back(' ');
        const bool quote = args[i].find_first_of(" \t\"") != std::string::npos;
        if (quote) cmd.push_back('"');
        cmd += args[i];
        if (quote) cmd.push_back('"');
    }
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    if (outHandle) *outHandle = pi.hProcess;
    else CloseHandle(pi.hProcess);
    return true;
}

bool pollProcess(void*& handle, int& exitCode)
{
    if (!handle) return false;
    HANDLE h = static_cast<HANDLE>(handle);
    if (WaitForSingleObject(h, 0) != WAIT_OBJECT_0) return false;
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    handle = nullptr;
    exitCode = static_cast<int>(code);
    return true;
}

std::optional<std::string> openFileDialog(const char* title, const char* filterDesc, const char* filterExts)
{
    char filter[512] = {};
    size_t pos = 0;
    auto append = [&](const char* s)
    {
        const size_t n = std::strlen(s);
        if (pos + n + 2 < sizeof(filter))
        {
            std::memcpy(filter + pos, s, n + 1);
            pos += n + 1;
        }
    };
    append(filterDesc ? filterDesc : "Files");
    append(filterExts ? filterExts : "*.*");
    append("All Files");
    append("*.*");
    filter[pos] = '\0';

    char fileBuf[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) return std::string(fileBuf);
    return std::nullopt;
}

} // namespace bq::client
