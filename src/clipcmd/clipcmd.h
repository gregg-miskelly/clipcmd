#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace clipcmd
{
    using Paths = std::vector<std::wstring>;

    struct Error
    {
        std::wstring message;
    };

    std::wstring SystemMessage(DWORD code);
    [[noreturn]] void Fail(std::wstring_view operation, DWORD code = GetLastError());
    void WriteText(DWORD stream, std::wstring_view text);
    std::wstring JoinPaths(const Paths& paths);

    struct ClipboardData
    {
        Paths files;
        std::wstring text;
    };

    ClipboardData ReadClipboard();
    void WriteClipboard(std::wstring_view text, const Paths& files = {});

    Paths MatchPaths(const Paths& patterns);
    Paths RelativePaths(const Paths& paths);
    bool PasteFiles(const Paths& paths, bool move, bool yes, bool silent, bool verbose);
}
