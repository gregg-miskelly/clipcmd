#include "clipcmd.h"

#include <algorithm>
#include <climits>
#include <cwctype>
#include <utility>

namespace clipcmd
{
    std::wstring SystemMessage(DWORD code)
    {
        wchar_t buffer[1024];
        const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            nullptr, code, 0, buffer, ARRAYSIZE(buffer), nullptr);
        if (!length)
        {
            return L"Windows error " + std::to_wstring(code);
        }
        std::wstring message(buffer, length);
        message.erase(message.find_last_not_of(L"\r\n") + 1);
        return message;
    }

    void Fail(std::wstring_view operation, DWORD code)
    {
        throw Error{ std::wstring(operation) + L": " + SystemMessage(code) };
    }

    void WriteText(DWORD stream, std::wstring_view text)
    {
        if (text.empty())
        {
            return;
        }
        const HANDLE handle = GetStdHandle(stream);
        DWORD mode;
        if (GetConsoleMode(handle, &mode))
        {
            while (!text.empty())
            {
                DWORD written;
                if (!WriteConsoleW(handle, text.data(), static_cast<DWORD>((std::min)(text.size(), size_t{ 32768 })),
                    &written, nullptr))
                {
                    Fail(L"Writing to console");
                }
                text.remove_prefix(written);
            }
            return;
        }

        if (text.size() > INT_MAX)
        {
            throw Error{ L"Text is too large to write." };
        }
        const int length = static_cast<int>(text.size());
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
            nullptr, 0, nullptr, nullptr);
        if (!bytes)
        {
            Fail(L"Encoding output as UTF-8");
        }
        std::string output(bytes, '\0');
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
            output.data(), bytes, nullptr, nullptr))
        {
            Fail(L"Encoding output as UTF-8");
        }
        size_t offset = 0;
        while (offset < output.size())
        {
            DWORD written;
            if (!WriteFile(handle, output.data() + offset, static_cast<DWORD>(output.size() - offset),
                &written, nullptr))
            {
                Fail(L"Writing output");
            }
            offset += written;
        }
    }

    std::wstring JoinPaths(const Paths& paths)
    {
        std::wstring result;
        for (const std::wstring& path : paths)
        {
            if (!result.empty())
            {
                result += L"\r\n";
            }
            result += path;
        }
        return result;
    }

    namespace
    {
        constexpr const wchar_t* g_help = LR"(clipcmd [operation] [flags] [files]

Operations:
  /C  /Copy          Copy to the clipboard (default)
  /P  /Paste         Paste text to stdout or files into the current directory

Flags:
  /I  /StdIn         Read text from stdin (automatic with redirected input and no files)
  /T  /Text          Copy paths or paste the clipboard as text
  /R  /Rel           Copy paths relative to their Git roots (implies /Text)
  /F  /ForwardSlash  Copy paths with forward slashes (implies /Text)
  /M  /Move          Move files instead of copying (paste only)
  /Y  /Yes           Overwrite existing files without prompting (paste only)
  /V  /Verbose       Verbose output
  /S  /Silent        Reduced output
  /?  /Help          Show this screen

File arguments support wildcards in the last path component.
Short switches may be combined (for example, /rf). Use -- to end switches.
Pipe or redirect stdin to copy literal text: echo hello | clipcmd
)";

        struct Options
        {
            std::wstring flags;
            Paths patterns;

            bool Has(wchar_t flag) const { return flags.find(flag) != std::wstring::npos; }
        };

        Options ParseOptions(int argc, wchar_t* argv[])
        {
            using LongOption = std::pair<std::wstring_view, wchar_t>;
            constexpr LongOption longOptions[] = {
                { L"copy", L'c' }, { L"paste", L'p' }, { L"stdin", L'i' }, { L"text", L't' },
                { L"rel", L'r' }, { L"forwardslash", L'f' }, { L"move", L'm' }, { L"yes", L'y' },
                { L"verbose", L'v' }, { L"silent", L's' }, { L"help", L'?' }
            };
            Options options;
            bool parseFlags = true;
            for (int i = 1; i < argc; ++i)
            {
                const std::wstring_view arg = argv[i];
                if (parseFlags && arg == L"--")
                {
                    parseFlags = false;
                    continue;
                }
                if (parseFlags && arg.size() > 1 && (arg.front() == L'/' || arg.front() == L'-'))
                {
                    std::wstring name(arg.substr(1));
                    std::transform(name.begin(), name.end(), name.begin(),
                        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                    const LongOption* const longOption = std::ranges::find_if(longOptions,
                        [&name](const LongOption& option) { return option.first == name; });
                    if (longOption != std::end(longOptions))
                    {
                        options.flags += longOption->second;
                        continue;
                    }
                    if (name.find_first_not_of(L"cpitrfmyvs?") == std::wstring::npos)
                    {
                        options.flags += name;
                        continue;
                    }
                }
                options.patterns.emplace_back(arg);
            }
            return options;
        }

        bool RedirectedInput()
        {
            const DWORD type = GetFileType(GetStdHandle(STD_INPUT_HANDLE));
            return type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE;
        }

        std::wstring DecodeText(std::string_view input)
        {
            if (input.starts_with("\xff\xfe") || input.starts_with("\xfe\xff"))
            {
                if (input.size() % 2 != 0)
                {
                    throw Error{ L"Standard input contains incomplete UTF-16." };
                }
                const bool littleEndian = input.starts_with("\xff\xfe");
                std::wstring text;
                for (size_t i = 2; i < input.size(); i += 2)
                {
                    const unsigned char first = static_cast<unsigned char>(input[i]);
                    const unsigned char second = static_cast<unsigned char>(input[i + 1]);
                    text += static_cast<wchar_t>(littleEndian ? first | (second << 8) : (first << 8) | second);
                }
                return text;
            }
            const bool utf8Bom = input.starts_with("\xef\xbb\xbf");
            if (utf8Bom)
            {
                input.remove_prefix(3);
            }
            if (input.empty())
            {
                return {};
            }
            if (input.size() > INT_MAX)
            {
                throw Error{ L"Standard input is too large." };
            }
            const int length = static_cast<int>(input.size());
            UINT codePage = CP_UTF8;
            int size = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, input.data(), length, nullptr, 0);
            if (!size && !utf8Bom && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
            {
                codePage = CP_ACP;
                size = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, input.data(), length, nullptr, 0);
            }
            if (!size)
            {
                Fail(L"Decoding standard input");
            }
            std::wstring text(size, L'\0');
            if (!MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, input.data(), length, text.data(), size))
            {
                Fail(L"Decoding standard input");
            }
            return text;
        }

        std::wstring ReadInput()
        {
            const HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
            std::wstring text;
            DWORD mode;
            if (GetConsoleMode(handle, &mode))
            {
                wchar_t buffer[4096];
                DWORD count;
                do
                {
                    if (!ReadConsoleW(handle, buffer, ARRAYSIZE(buffer), &count, nullptr))
                    {
                        Fail(L"Reading standard input");
                    }
                    text.append(buffer, count);
                } while (count && text.find_first_of(L"\r\n") == std::wstring::npos);
            }
            else
            {
                std::string bytes;
                char buffer[8192];
                while (true)
                {
                    DWORD count;
                    if (!ReadFile(handle, buffer, sizeof(buffer), &count, nullptr))
                    {
                        const DWORD error = GetLastError();
                        if (error == ERROR_BROKEN_PIPE || error == ERROR_HANDLE_EOF)
                        {
                            break;
                        }
                        Fail(L"Reading standard input", error);
                    }
                    if (!count)
                    {
                        break;
                    }
                    bytes.append(buffer, count);
                }
                text = DecodeText(bytes);
            }
            if (text.find(L'\0') != std::wstring::npos)
            {
                throw Error{ L"Standard input contains a NUL character." };
            }
            const size_t newline = text.find_first_of(L"\r\n");
            if (newline != std::wstring::npos &&
                (newline + 1 == text.size() || std::wstring_view(text).substr(newline) == L"\r\n"))
            {
                text.resize(newline);
            }
            return text;
        }

        bool ReplaceUnpairedSurrogates(std::wstring& text)
        {
            bool replaced = false;
            for (size_t i = 0; i < text.size(); ++i)
            {
                wchar_t& unit = text[i];
                if (unit < 0xd800 || unit > 0xdfff)
                {
                    continue;
                }
                if (unit <= 0xdbff && i + 1 < text.size() && text[i + 1] >= 0xdc00 && text[i + 1] <= 0xdfff)
                {
                    ++i;
                    continue;
                }
                unit = L'\ufffd';
                replaced = true;
            }
            return replaced;
        }

        int Run(const Options& options)
        {
            const bool paste = options.Has(L'p');
            const bool relative = options.Has(L'r');
            const bool forward = options.Has(L'f');
            const bool text = options.Has(L't') || relative || forward;
            const bool move = options.Has(L'm');
            const bool yes = options.Has(L'y');
            const bool stdinFlag = options.Has(L'i');
            const bool verbose = options.Has(L'v');
            const bool silent = options.Has(L's');
            if ((paste && options.Has(L'c')) || (silent && verbose))
            {
                throw Error{ L"Conflicting switches. See clipcmd /?." };
            }
            if (options.Has(L'?'))
            {
                WriteText(STD_OUTPUT_HANDLE, g_help);
                return 0;
            }

            if (paste)
            {
                if (!options.patterns.empty() || relative || forward || stdinFlag || (text && move))
                {
                    throw Error{ L"Invalid arguments for paste. See clipcmd /?." };
                }
                const ClipboardData data = ReadClipboard();
                if (data.files.empty())
                {
                    WriteText(STD_OUTPUT_HANDLE, data.text);
                }
                else if (text)
                {
                    WriteText(STD_OUTPUT_HANDLE, JoinPaths(data.files) + L"\r\n");
                }
                else
                {
                    return PasteFiles(data.files, move, yes, silent, verbose) ? 0 : 1;
                }
                return 0;
            }

            if (move || yes || (stdinFlag && !options.patterns.empty()))
            {
                throw Error{ L"Invalid arguments for copy. See clipcmd /?." };
            }
            if ((relative || forward) && options.patterns.empty())
            {
                throw Error{ L"/Rel and /ForwardSlash require file arguments." };
            }
            if (stdinFlag || (options.patterns.empty() && RedirectedInput()))
            {
                std::wstring input = ReadInput();
                const bool replaced = ReplaceUnpairedSurrogates(input);
                WriteClipboard(input);
                if (verbose && replaced)
                {
                    WriteText(STD_ERROR_HANDLE, L"clipcmd: warning: Replaced unpaired UTF-16 surrogates with U+FFFD.\r\n");
                }
                return 0;
            }
            if (options.patterns.empty())
            {
                WriteText(STD_OUTPUT_HANDLE, g_help);
                return 0;
            }

            Paths paths = MatchPaths(options.patterns);
            if (relative)
            {
                paths = RelativePaths(paths);
            }

            if (forward)
            {
                for (std::wstring& path : paths)
                {
                    std::replace(path.begin(), path.end(), L'\\', L'/');
                }
            }

            const std::wstring joined = JoinPaths(paths);
            if (text)
            {
                WriteClipboard(joined);
            }
            else
            {
                WriteClipboard(joined, paths);
            }
            if ((!text && !silent) || verbose)
            {
                WriteText(STD_OUTPUT_HANDLE, joined + L"\r\n\t" +
                    std::to_wstring(paths.size()) + L" File(s) found\r\n");
            }
            return 0;
        }
    }
}

int wmain(int argc, wchar_t* argv[])
{
    try
    {
        return clipcmd::Run(clipcmd::ParseOptions(argc, argv));
    }
    catch (const clipcmd::Error& error)
    {
        try
        {
            clipcmd::WriteText(STD_ERROR_HANDLE, L"clipcmd: " + error.message + L"\r\n");
        }
        catch (const clipcmd::Error&)
        {
            // Stderr itself is unavailable.
        }
        return 1;
    }
}
