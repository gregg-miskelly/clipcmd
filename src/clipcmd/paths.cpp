#include "clipcmd.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>

namespace clipcmd
{
    namespace
    {
        namespace fs = std::filesystem;

        std::wstring NativePath(std::wstring_view path)
        {
            if (path.starts_with(L"\\\\"))
            {
                return L"\\\\?\\UNC\\" + std::wstring(path.substr(2));
            }
            return L"\\\\?\\" + std::wstring(path);
        }

        std::wstring AbsolutePath(std::wstring path)
        {
            std::replace(path.begin(), path.end(), L'/', L'\\');
            if (path.starts_with(L"\\\\?\\UNC\\"))
            {
                path = L"\\\\" + path.substr(8);
            }
            else if (path.starts_with(L"\\\\?\\") && path.size() >= 7 && path[5] == L':' && path[6] == L'\\')
            {
                path.erase(0, 4);
            }
            if (path.empty() || path.starts_with(L"\\\\?\\") || path.starts_with(L"\\\\.\\"))
            {
                throw Error{ L"Invalid file path: '" + path + L"'." };
            }

            const DWORD size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
            if (!size)
            {
                Fail(L"Resolving '" + path + L"'");
            }
            std::wstring full(size, L'\0');
            const DWORD length = GetFullPathNameW(path.c_str(), size, full.data(), nullptr);
            if (!length || length >= size)
            {
                Fail(L"Resolving '" + path + L"'", length ? ERROR_INSUFFICIENT_BUFFER : GetLastError());
            }
            full.resize(length);
            fs::path result(std::move(full));
            if (!result.has_filename() && result.has_relative_path())
            {
                result = result.parent_path();
            }
            return result.native();
        }

        DWORD Attributes(std::wstring_view path)
        {
            const DWORD attrs = GetFileAttributesW(NativePath(path).c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES)
            {
                const DWORD error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                {
                    Fail(L"Inspecting '" + std::wstring(path) + L"'", error);
                }
            }
            return attrs;
        }

        struct CloseFindHandle
        {
            void operator()(HANDLE handle) const { FindClose(handle); }
        };

        template<typename Visitor>
        void VisitMatches(const fs::path& pattern, Visitor visit)
        {
            WIN32_FIND_DATAW data;
            const HANDLE raw = FindFirstFileW(NativePath(pattern.native()).c_str(), &data);
            if (raw == INVALID_HANDLE_VALUE)
            {
                const DWORD error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND)
                {
                    return;
                }
                Fail(L"Matching '" + pattern.native() + L"'", error);
            }
            const std::unique_ptr<void, CloseFindHandle> find(raw);
            do
            {
                const std::wstring_view name(data.cFileName);
                if (name != L"." && name != L"..")
                {
                    visit(name);
                }
            } while (FindNextFileW(find.get(), &data));
            const DWORD error = GetLastError();
            if (error != ERROR_NO_MORE_FILES)
            {
                Fail(L"Reading matches for '" + pattern.native() + L"'", error);
            }
        }

        bool IsDirectory(DWORD attrs)
        {
            return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
        }

        struct CloseFileHandle
        {
            void operator()(HANDLE handle) const { CloseHandle(handle); }
        };

        using FileHandle = std::unique_ptr<void, CloseFileHandle>;

        FileHandle OpenForIdentity(const std::wstring& path)
        {
            const HANDLE handle = CreateFileW(NativePath(path).c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
            {
                Fail(L"Opening '" + path + L"'");
            }
            return FileHandle(handle);
        }

        bool SameFile(const std::wstring& first, const std::wstring& second)
        {
            const FileHandle firstHandle = OpenForIdentity(first);
            const FileHandle secondHandle = OpenForIdentity(second);
            BY_HANDLE_FILE_INFORMATION a, b;
            if (!GetFileInformationByHandle(firstHandle.get(), &a) ||
                !GetFileInformationByHandle(secondHandle.get(), &b))
            {
                Fail(L"Checking whether source and destination are the same file");
            }
            return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
                a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
        }

        std::wstring FinalDirectory(const std::wstring& path)
        {
            const FileHandle handle = OpenForIdentity(path);
            const DWORD size = GetFinalPathNameByHandleW(handle.get(), nullptr, 0, FILE_NAME_NORMALIZED);
            if (!size)
            {
                Fail(L"Resolving directory '" + path + L"'");
            }
            std::wstring result(size, L'\0');
            const DWORD length = GetFinalPathNameByHandleW(handle.get(), result.data(), size, FILE_NAME_NORMALIZED);
            if (!length || length >= size)
            {
                Fail(L"Resolving directory '" + path + L"'", length ? ERROR_INSUFFICIENT_BUFFER : GetLastError());
            }
            result.resize(length);
            if (result.back() != L'\\')
            {
                result += L'\\';
            }
            return result;
        }

        bool ConfirmOverwrite(const fs::path& name, bool& all)
        {
            WriteText(STD_OUTPUT_HANDLE, L"Overwrite " + name.native() + L"? (Yes/No/All): ");
            std::string answer;
            if (!std::getline(std::cin, answer) || answer.empty())
            {
                return false;
            }
            all = answer[0] == 'a' || answer[0] == 'A';
            return all || answer[0] == 'y' || answer[0] == 'Y';
        }

        bool Transfer(const fs::path& source, const fs::path& destination, bool move, bool& yes)
        {
            const DWORD sourceAttrs = Attributes(source.native());
            if (sourceAttrs == INVALID_FILE_ATTRIBUTES)
            {
                Fail(L"Reading '" + source.native() + L"'", ERROR_FILE_NOT_FOUND);
            }
            const DWORD destinationAttrs = Attributes(destination.native());
            const bool exists = destinationAttrs != INVALID_FILE_ATTRIBUTES;
            const bool directory = IsDirectory(sourceAttrs);
            if (exists && (IsDirectory(destinationAttrs) != directory ||
                (destinationAttrs & FILE_ATTRIBUTE_REPARSE_POINT)))
            {
                throw Error{ L"Cannot overwrite '" + destination.native() + L"' with this item." };
            }
            if (exists && SameFile(source.native(), destination.native()))
            {
                throw Error{ L"Source and destination are the same: '" + source.native() + L"'." };
            }
            const std::wstring from = NativePath(source.native());
            const std::wstring to = NativePath(destination.native());
            if (!directory)
            {
                if (exists && !yes && !ConfirmOverwrite(destination.filename(), yes))
                {
                    return false;
                }
                if (move)
                {
                    if (MoveFileExW(from.c_str(), to.c_str(), exists ? MOVEFILE_REPLACE_EXISTING : 0))
                    {
                        return true;
                    }
                    const DWORD error = GetLastError();
                    if (error != ERROR_NOT_SAME_DEVICE)
                    {
                        Fail(L"Moving '" + source.native() + L"'", error);
                    }
                }
                if (!CopyFileW(from.c_str(), to.c_str(), !exists))
                {
                    Fail(L"Writing '" + destination.native() + L"'");
                }
                if (move && !DeleteFileW(from.c_str()))
                {
                    Fail(L"Removing '" + source.native() + L"'");
                }
                return true;
            }

            if (sourceAttrs & FILE_ATTRIBUTE_REPARSE_POINT)
            {
                throw Error{ L"Cannot recursively paste directory link '" + source.native() + L"'." };
            }
            if (!exists)
            {
                if (move)
                {
                    if (MoveFileExW(from.c_str(), to.c_str(), 0))
                    {
                        return true;
                    }
                    const DWORD error = GetLastError();
                    if (error != ERROR_NOT_SAME_DEVICE)
                    {
                        Fail(L"Moving '" + source.native() + L"'", error);
                    }
                }
                if (!CreateDirectoryW(to.c_str(), nullptr))
                {
                    Fail(L"Creating '" + destination.native() + L"'");
                }
            }
            bool complete = true;
            Paths children;
            VisitMatches(source / L"*", [&](std::wstring_view name) { children.emplace_back(name); });
            for (const std::wstring& name : children)
            {
                if (!Transfer(source / name, destination / name, move, yes))
                {
                    complete = false;
                }
            }
            if (move && complete && !RemoveDirectoryW(from.c_str()))
            {
                Fail(L"Removing '" + source.native() + L"'");
            }
            return complete;
        }
    }

    Paths MatchPaths(const Paths& patterns)
    {
        Paths matches;
        for (const std::wstring& argument : patterns)
        {
            const fs::path pattern(AbsolutePath(argument));
            const size_t before = matches.size();
            if (pattern.native().find_first_of(L"*?") != std::wstring::npos)
            {
                const fs::path parent = pattern.parent_path();
                if (parent.native().find_first_of(L"*?") != std::wstring::npos)
                {
                    throw Error{ L"Wildcards are only supported in the last component: '" + argument + L"'." };
                }
                VisitMatches(pattern, [&](std::wstring_view name) { matches.push_back((parent / name).native()); });
            }
            else if (Attributes(pattern.native()) != INVALID_FILE_ATTRIBUTES)
            {
                matches.push_back(pattern.native());
            }
            if (matches.size() == before)
            {
                throw Error{ L"No files match '" + argument + L"'." };
            }
        }
        return matches;
    }

    Paths RelativePaths(const Paths& paths)
    {
        Paths result;
        for (const std::wstring& name : paths)
        {
            const fs::path path(name);
            fs::path root = IsDirectory(Attributes(name)) ? path : path.parent_path();
            while (!root.empty())
            {
                if (Attributes((root / L".git").native()) != INVALID_FILE_ATTRIBUTES)
                {
                    result.push_back(path.lexically_relative(root).native());
                    break;
                }
                const fs::path parent = root.parent_path();
                if (parent == root)
                {
                    root.clear();
                    break;
                }
                root = parent;
            }
            if (root.empty())
            {
                throw Error{ L"Path is not in a Git repository: '" + name + L"'." };
            }
        }
        return result;
    }

    bool PasteFiles(const Paths& paths, bool move, bool yes, bool silent, bool verbose)
    {
        const fs::path current(AbsolutePath(L"."));
        size_t pasted = 0;
        bool failed = false;
        for (const std::wstring& path : paths)
        {
            try
            {
                const fs::path source(AbsolutePath(path));
                if (source.filename().empty())
                {
                    throw Error{ L"Cannot paste a filesystem root." };
                }
                const fs::path destination = current / source.filename();
                const DWORD attrs = Attributes(source.native());
                const bool overwrite = !IsDirectory(attrs) &&
                    Attributes(destination.native()) != INVALID_FILE_ATTRIBUTES;
                if (IsDirectory(attrs))
                {
                    const std::wstring from = FinalDirectory(source.native());
                    const std::wstring into = FinalDirectory(current.native());
                    if (into.size() >= from.size() &&
                        CompareStringOrdinal(from.data(), static_cast<int>(from.size()), into.data(),
                            static_cast<int>(from.size()), TRUE) == CSTR_EQUAL)
                    {
                        throw Error{ L"Cannot paste a directory into itself." };
                    }
                }
                if (Transfer(source, destination, move, yes))
                {
                    ++pasted;
                    if (overwrite)
                    {
                        WriteText(STD_OUTPUT_HANDLE, L"Overwrote '" + source.filename().native() + L"' with '" + path + L"'\r\n");
                    }
                    else if (!silent)
                    {
                        WriteText(STD_OUTPUT_HANDLE, (move ? L"Moved '" : L"Copied '") + path + L"'\r\n");
                    }
                }
            }
            catch (const Error& error)
            {
                failed = true;
                WriteText(STD_ERROR_HANDLE, (move ? L"Moving '" : L"Copying '") + path + L"'... " +
                    error.message + L"\r\n");
            }
        }
        if (!silent)
        {
            WriteText(STD_OUTPUT_HANDLE, L"\t" + std::to_wstring(pasted) + L" file(s) pasted. " +
                std::to_wstring(paths.size() - pasted) + L" file(s) ignored.\r\n");
        }
        if (verbose && !failed && pasted == paths.size())
        {
            WriteText(STD_OUTPUT_HANDLE, L"Data successfully pasted from the clipboard.\r\n");
        }
        return !failed;
    }
}
