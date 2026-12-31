# clipcmd

`clipcmd` is a Windows command-line utility for copying text or file paths to the clipboard and pasting clipboard text or files.

## Build

Build with Visual Studio 2026 or later and the **Desktop development with C++** workload:

```powershell
powershell.exe -NoProfile -File .\Build.ps1
```

By default, this builds Debug x64. To select a different configuration or platform:

```powershell
powershell.exe -NoProfile -File .\Build.ps1 -Configuration Release -Platform x64
```

The default build writes `x64\Debug\clipcmd.exe`; the Release x64 build writes `x64\Release\clipcmd.exe`. The executable manifest declares long-path awareness.

The executable's version resource uses the version number in `src\clipcmd\version.h`. Its `FileVersion` string also includes the Git commit, for example `1.0.0.0 commit:a34d580115f73175a74a2b8862661ee4fad57f29`. If Git is unavailable, the commit is `unknown`.

## Usage

```text
clipcmd [operation] [flags] [files]

Operations:
  /C, /Copy          Copy to the clipboard (default)
  /P, /Paste         Paste clipboard text to stdout or files to the current directory

Flags:
  /I, /StdIn         Read text from stdin
  /T, /Text          Copy paths or paste clipboard contents as text
  /R, /Rel           Copy paths relative to their Git repository (implies /Text)
  /F, /ForwardSlash  Copy paths with forward slashes (implies /Text)
  /M, /Move          Move files when pasting
  /Y, /Yes           Overwrite existing files without prompting
  /V, /Verbose       Show verbose output
  /S, /Silent        Reduce status output
  /?, /Help          Show help
```

Switches are case-insensitive. Short switches can be combined, for example `/rf` for relative paths with forward slashes. Use `--` to mark the end of switches.

## Copy

Without `/Text`, arguments are file or directory paths to put on the clipboard as a file drop, ready to paste into File Explorer or with `clipcmd /Paste`. Wildcards are supported in the last path component.

`/Text` copies normalized absolute paths instead. A single path has no trailing newline; multiple paths are separated by newlines. File arguments are treated as paths in both modes; use stdin to copy literal text.

`/Rel` makes each matched path relative to the nearest enclosing `.git` directory or worktree `.git` file. It fails if any matched path is outside a Git repository. `/ForwardSlash` changes path separators to `/`. Both switches imply `/Text` and can be combined.

With redirected stdin and no file arguments, `clipcmd` reads and copies the input automatically. `/StdIn` explicitly requests stdin. UTF-8 and UTF-16 BOMs are recognized, and a single line's final newline is removed:

```powershell
echo hello | clipcmd
clipcmd /StdIn < .\notes.txt
```

## Paste

`/Paste` writes clipboard text to stdout without adding a newline. If the clipboard contains files, `clipcmd` copies them into the current directory, preserving directory contents recursively. Existing files prompt before overwrite; `/Yes` skips the prompt. `/Move` moves instead of copying.

Use `/Text` with `/Paste` to write the clipboard file paths to stdout rather than copying the files. Path output is newline-separated and contains no status messages:

```powershell
clipcmd /Paste
clipcmd /Paste /Move /Yes
clipcmd /Paste /Text
```

## Tests

Build Debug x64, then run the integration tests in Windows PowerShell with STA enabled:

```powershell
powershell.exe -NoProfile -STA -File .\tests\Test-ClipCmd.ps1
```

The tests use the real Windows clipboard and temporary files to verify text and file-drop formats, path options, stdin, copying, moving, overwrites, and long paths. They save and restore the existing clipboard; run them serially and avoid using the clipboard while they run. To test Release x64, build it and pass its executable with `-Exe`:

```powershell
powershell.exe -NoProfile -File .\Build.ps1 -Configuration Release -Platform x64
powershell.exe -NoProfile -STA -File .\tests\Test-ClipCmd.ps1 -Exe .\x64\Release\clipcmd.exe
```
