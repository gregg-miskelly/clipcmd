#include "clipcmd.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")

namespace clipcmd
{
    namespace
    {
        class Clipboard
        {
        public:
            explicit Clipboard(HWND owner = nullptr)
            {
                for (int attempt = 0; attempt < 20; ++attempt)
                {
                    if (OpenClipboard(owner))
                    {
                        return;
                    }
                    if (attempt != 19)
                    {
                        Sleep(25);
                    }
                }
                Fail(L"Opening clipboard");
            }

            ~Clipboard() { CloseClipboard(); }
            Clipboard(const Clipboard&) = delete;
            Clipboard& operator=(const Clipboard&) = delete;
        };

        struct DestroyWindowHandle
        {
            using pointer = HWND;
            void operator()(HWND window) const { DestroyWindow(window); }
        };

        struct FreeGlobalMemory
        {
            void operator()(HGLOBAL memory) const { GlobalFree(memory); }
        };

        using GlobalMemory = std::unique_ptr<void, FreeGlobalMemory>;

        class LockedMemory
        {
        public:
            explicit LockedMemory(HGLOBAL memory) : m_memory(memory), m_data(GlobalLock(memory))
            {
                if (!m_data)
                {
                    Fail(L"Locking clipboard memory");
                }
            }

            ~LockedMemory() { GlobalUnlock(m_memory); }
            LockedMemory(const LockedMemory&) = delete;
            LockedMemory& operator=(const LockedMemory&) = delete;
            void* Data() const { return m_data; }

        private:
            const HGLOBAL m_memory;
            void* const m_data;
        };

        GlobalMemory Allocate(SIZE_T size)
        {
            GlobalMemory memory(GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size));
            if (!memory)
            {
                Fail(L"Allocating clipboard memory");
            }
            return memory;
        }

        void Publish(UINT format, GlobalMemory& memory)
        {
            if (!SetClipboardData(format, memory.get()))
            {
                Fail(L"Writing clipboard data");
            }
            memory.release();
        }

        GlobalMemory PrepareFiles(const Paths& files)
        {
            // CF_HDROP stores a DROPFILES header followed by a double-NUL-terminated path list.
            size_t characters = 1;
            for (const std::wstring& file : files)
            {
                characters += file.size() + 1;
            }
            GlobalMemory memory = Allocate(sizeof(DROPFILES) + characters * sizeof(wchar_t));
            const LockedMemory lock(memory.get());
            DROPFILES* drop = static_cast<DROPFILES*>(lock.Data());
            drop->pFiles = sizeof(DROPFILES);
            drop->fWide = TRUE;
            wchar_t* destination = reinterpret_cast<wchar_t*>(drop + 1);
            for (const std::wstring& file : files)
            {
                destination = std::copy(file.begin(), file.end(), destination) + 1;
            }
            return memory;
        }

        Paths ReadFiles()
        {
            const HDROP drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
            if (!drop)
            {
                Fail(L"Reading clipboard file list");
            }
            Paths paths;
            const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            paths.reserve(count);
            for (UINT i = 0; i < count; ++i)
            {
                const UINT length = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring path(length + 1, L'\0');
                if (!length || DragQueryFileW(drop, i, path.data(), length + 1) != length)
                {
                    throw Error{ L"Clipboard contains an invalid file list." };
                }
                path.resize(length);
                paths.push_back(std::move(path));
            }
            return paths;
        }
    }

    ClipboardData ReadClipboard()
    {
        const Clipboard clipboard;
        if (IsClipboardFormatAvailable(CF_HDROP))
        {
            Paths files = ReadFiles();
            if (!files.empty())
            {
                return { std::move(files), {} };
            }
        }
        if (IsClipboardFormatAvailable(CF_UNICODETEXT))
        {
            const HGLOBAL memory = GetClipboardData(CF_UNICODETEXT);
            if (!memory)
            {
                Fail(L"Reading clipboard text");
            }
            const LockedMemory lock(memory);
            const wchar_t* const begin = static_cast<const wchar_t*>(lock.Data());
            const wchar_t* const end = begin + GlobalSize(memory) / sizeof(wchar_t);
            const wchar_t* const terminator = std::find(begin, end, L'\0');
            if (terminator == end)
            {
                throw Error{ L"Clipboard contains invalid text." };
            }
            return { {}, std::wstring(begin, terminator) };
        }
        throw Error{ L"Clipboard does not contain text or files." };
    }

    void WriteClipboard(std::wstring_view text, const Paths& files)
    {
        GlobalMemory textMemory = Allocate((text.size() + 1) * sizeof(wchar_t));
        if (!text.empty())
        {
            const LockedMemory lock(textMemory.get());
            std::memcpy(lock.Data(), text.data(), text.size() * sizeof(wchar_t));
        }
        GlobalMemory filesMemory = files.empty() ? GlobalMemory{} : PrepareFiles(files);
        GlobalMemory dropEffectMemory;
        UINT dropEffectFormat = 0;
        if (filesMemory)
        {
            dropEffectFormat = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
            if (!dropEffectFormat)
            {
                Fail(L"Registering clipboard drop effect");
            }
            dropEffectMemory = Allocate(sizeof(DWORD));
            const LockedMemory lock(dropEffectMemory.get());
            *static_cast<DWORD*>(lock.Data()) = DROPEFFECT_COPY;
        }

        // A process may not have a console window (e.g. under a terminal or with redirected I/O).
        const std::unique_ptr<void, DestroyWindowHandle> owner(CreateWindowExW(0, L"STATIC", nullptr,
            0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr));
        if (!owner)
        {
            Fail(L"Creating clipboard owner window");
        }
        const Clipboard clipboard(owner.get());
        if (!EmptyClipboard())
        {
            Fail(L"Emptying clipboard");
        }
        if (filesMemory)
        {
            Publish(CF_HDROP, filesMemory);
            Publish(dropEffectFormat, dropEffectMemory);
        }
        Publish(CF_UNICODETEXT, textMemory);
    }
}
