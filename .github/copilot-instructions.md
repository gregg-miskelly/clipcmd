# Working on clipcmd

- `clipcmd.slnx` is a native Windows C++20 console solution. Open it in Visual Studio 2026 or run `powershell.exe -NoProfile -File .\Build.ps1` from the repository root. No external packages are required.
- `src\clipcmd\clipcmd.cpp` handles switches and standard I/O, `clipboard.cpp` owns Win32 clipboard formats and lifetimes, and `paths.cpp` handles file matching, Git-relative formatting, and file transfers.
- Keep filesystem and clipboard paths in UTF-16. Use normalized Windows paths in clipboard data and apply extended-length prefixes only for Win32 filesystem calls. Redirected text output is UTF-8 without a BOM. Keep paste-as-text stdout free of status messages.
- Copy mode treats command-line arguments as file patterns, including in `/Text` mode. Use stdin for literal text. `/Rel` finds the nearest `.git` file or directory for each match; complete path validation before replacing the clipboard.
- Run `powershell.exe -NoProfile -STA -File .\tests\Test-ClipCmd.ps1` after building Debug x64. Use `-Exe` to test a different executable. These tests use the real system clipboard and temporary files. Run them serially in an interactive Windows session and avoid using the clipboard until they finish.

## C++ coding guidance

- Avoid `auto` unless the type is completely obvious from the initializer (for example, `auto pMyClass = new MyClass();`) or deduction is required, such as in generic code where the type cannot be named directly.
- Prefer `const` data members when their values do not change after construction and the class does not need to assign to them.
- Prefix private data members with `m_`. Leave public data members unprefixed. Prefix namespace-scope variables with `g_`.
