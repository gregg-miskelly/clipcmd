[CmdletBinding()]
param(
    [string]$Exe
)

$ErrorActionPreference = 'Stop'
if ([Threading.Thread]::CurrentThread.GetApartmentState() -ne 'STA') {
    throw 'Run this test with powershell.exe -STA.'
}
if (-not $Exe) {
    $Exe = Join-Path (Split-Path -Parent $PSScriptRoot) 'x64\Debug\clipcmd.exe'
}
$Exe = (Resolve-Path -LiteralPath $Exe).Path
Add-Type -AssemblyName System.Windows.Forms
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class LongPathFixture
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern SafeFileHandle CreateFileW(string path, uint access, uint share,
        IntPtr security, uint disposition, uint flags, IntPtr template);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool CreateDirectoryW(string path, IntPtr security);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool DeleteFileW(string path);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool RemoveDirectoryW(string path);
}
'@

function Assert-Equal($Expected, $Actual, [string]$Case) {
    if ($Expected -cne $Actual) {
        throw "$Case`: expected [$Expected], got [$Actual]"
    }
}

function Invoke-Clipboard([scriptblock]$Action) {
    for ($attempt = 0; ; $attempt++) {
        try {
            return & $Action
        } catch [Runtime.InteropServices.ExternalException] {
            if ($attempt -eq 9) { throw }
            Start-Sleep -Milliseconds 50
        }
    }
}

function Run-Clip {
    param(
        [string]$CommandLine,
        [string]$Directory = $root,
        [byte[]]$InputBytes = @(),
        [int]$ExpectedExit = 0
    )
    $startInfo = New-Object Diagnostics.ProcessStartInfo
    $startInfo.FileName = $Exe
    $startInfo.Arguments = $CommandLine
    $startInfo.WorkingDirectory = $Directory
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardInput = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    $startInfo.StandardOutputEncoding = [Text.Encoding]::UTF8
    $startInfo.StandardErrorEncoding = [Text.Encoding]::UTF8
    $process = [Diagnostics.Process]::Start($startInfo)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $process.StandardInput.BaseStream.Write($InputBytes, 0, $InputBytes.Length)
        $process.StandardInput.BaseStream.Close()
        if (-not $process.WaitForExit(10000)) {
            $process.Kill()
            throw "clipcmd $CommandLine timed out."
        }
        Assert-Equal $ExpectedExit $process.ExitCode "clipcmd $CommandLine (stderr: $($stderr.Result))"
        [pscustomobject]@{ Out = $stdout.Result; Err = $stderr.Result }
    } finally {
        $process.Dispose()
    }
}

function Assert-ClipboardText([string]$Expected, [string]$Case) {
    $data = Invoke-Clipboard { [Windows.Forms.Clipboard]::GetDataObject() }
    Assert-Equal $true $data.GetDataPresent('UnicodeText', $false) "$Case has Unicode text"
    Assert-Equal $false $data.GetDataPresent('FileDrop', $false) "$Case is not a file drop"
    Assert-Equal $Expected $data.GetData('UnicodeText', $false) $Case
}

$root = Join-Path ([IO.Path]::GetTempPath()) ('clipcmd-test-' + [guid]::NewGuid().ToString('N'))
$backup = New-Object Windows.Forms.DataObject
$previous = Invoke-Clipboard { [Windows.Forms.Clipboard]::GetDataObject() }
if ($previous) {
    foreach ($format in $previous.GetFormats($false)) {
        $value = $previous.GetData($format, $false)
        if ($null -ne $value) {
            $backup.SetData($format, $false, $value)
        }
    }
}

$null = New-Item -ItemType Directory -Path $root
try {
    $repo = Join-Path $root repo
    $sub = Join-Path $repo sub
    $nested = Join-Path $repo worktree
    $destination = Join-Path $root destination
    $null = New-Item -ItemType Directory -Path $sub, $nested, $destination, (Join-Path $repo '.git')
    [IO.File]::WriteAllText((Join-Path $nested '.git'), 'gitdir: elsewhere')
    $fileA = Join-Path $sub 'one space.txt'
    $fileB = Join-Path $sub ('caf' + [char]0xe9 + '.txt')
    $nestedFile = Join-Path $nested nested.txt
    [IO.File]::WriteAllText($fileA, 'first')
    [IO.File]::WriteAllText($fileB, 'second')
    [IO.File]::WriteAllText($nestedFile, 'nested')
    [IO.File]::WriteAllText((Join-Path $root outside.txt), 'outside')

    $null = Run-Clip '/Text "repo/sub/../sub/one space.txt"'
    Assert-ClipboardText $fileA 'Normalized absolute path with no trailing newline'
    $null = Run-Clip '/t "repo\sub\one space.txt" "repo\sub\caf?.txt"'
    Assert-ClipboardText "$fileA`r`n$fileB" 'Multiple paths and wildcard expansion'
    $null = Run-Clip '/ForwardSlash "repo\sub\one space.txt"'
    Assert-ClipboardText ($fileA.Replace('\', '/')) 'Forward-slash absolute path'
    $null = Run-Clip '/Rel "sub\one space.txt"' -Directory $repo
    Assert-ClipboardText 'sub\one space.txt' 'Relative path from .git directory'
    $null = Run-Clip '/RF "repo\sub\one space.txt" repo\worktree\nested.txt'
    Assert-ClipboardText "sub/one space.txt`r`nnested.txt" 'Combined switches and nearest .git file'
    $failure = Run-Clip '/r repo\worktree\nested.txt outside.txt' -ExpectedExit 1
    Assert-Equal $true ($failure.Err -like '*not in a Git repository*outside.txt*') 'Non-repository diagnostic'
    $null = Run-Clip '/t missing.txt' -ExpectedExit 1
    Assert-ClipboardText "sub/one space.txt`r`nnested.txt" 'Invalid invocation leaves clipboard unchanged'
    Write-Host 'PASS: path normalization, wildcards, /Text, /Rel, /ForwardSlash, and bundled switches'

    $null = Run-Clip '' -InputBytes ([Text.Encoding]::ASCII.GetBytes("hello`r`n"))
    Assert-ClipboardText 'hello' 'Implicit pipe input without a trailing newline'
    Assert-Equal 'hello' (Run-Clip '/p').Out 'Paste text as-is'
    $utf8Text = "caf$([char]0xe9)`n"
    $null = Run-Clip '/StdIn' -InputBytes ([byte[]]([Text.Encoding]::UTF8.GetPreamble() + [Text.Encoding]::UTF8.GetBytes($utf8Text)))
    Assert-ClipboardText $utf8Text.TrimEnd("`n") 'UTF-8 BOM stripped'
    $multiline = "first`r`nsecond`r`n"
    $utf16 = [Text.Encoding]::Unicode
    $validCopy = Run-Clip '/iv' -InputBytes ([byte[]]($utf16.GetPreamble() + $utf16.GetBytes($multiline)))
    Assert-Equal '' $validCopy.Err 'Valid UTF-16 does not warn in verbose mode'
    Assert-ClipboardText $multiline 'UTF-16 BOM stripped and multiline input preserved'
    Assert-Equal $multiline (Run-Clip '/pt').Out 'Paste multiline text as-is'
    $replacement = [char]0xfffd
    $supplementary = [char]::ConvertFromUtf32(0x1f642)
    $repaired = "${replacement}A${replacement}${supplementary}${replacement}"
    $malformedLE = [byte[]](0xff, 0xfe, 0x00, 0xdc, 0x41, 0x00, 0x00, 0xd8, 0x3d, 0xd8, 0x42, 0xde, 0x00, 0xd8)
    $malformedBE = [byte[]](0xfe, 0xff, 0xdc, 0x00, 0x00, 0x41, 0xd8, 0x00, 0xd8, 0x3d, 0xde, 0x42, 0xd8, 0x00)
    Assert-Equal '' (Run-Clip '/i' -InputBytes $malformedLE).Err 'No malformed UTF-16 warning without /Verbose'
    Assert-Equal $repaired (Run-Clip '/pt').Out 'Little-endian UTF-16 replaces lone surrogates and preserves valid pairs'
    $verboseCopy = Run-Clip '/iv' -InputBytes $malformedBE
    Assert-Equal '' $verboseCopy.Out 'UTF-16 warning is not written to stdout'
    Assert-Equal 1 ([regex]::Matches($verboseCopy.Err, 'warning:.*U\+FFFD').Count) 'One malformed UTF-16 warning on stderr'
    Assert-Equal $repaired (Run-Clip '/pt').Out 'Big-endian UTF-16 replaces lone surrogates and preserves valid pairs'
    [IO.File]::WriteAllText((Join-Path $root 'stdin.txt'), "redirected`n")
    Push-Location -LiteralPath $root
    try {
        & $env:ComSpec /d /c ('""{0}" < stdin.txt"' -f $Exe)
        Assert-Equal 0 $LASTEXITCODE 'Redirected stdin file exit status'
    } finally {
        Pop-Location
    }
    Assert-ClipboardText 'redirected' 'Implicit disk input'
    Write-Host 'PASS: stdin pipes and file redirection, BOMs, malformed UTF-16, newline handling, and text paste'

    $null = Run-Clip '/cs "repo\sub\*.txt"'
    $drop = Invoke-Clipboard { [Windows.Forms.Clipboard]::GetFileDropList() }
    Assert-Equal 2 $drop.Count 'Wildcard file-drop count'
    Assert-Equal (($fileA, $fileB | Sort-Object) -join '|') (($drop | Sort-Object) -join '|') 'Explorer-compatible file drop'
    $data = Invoke-Clipboard { [Windows.Forms.Clipboard]::GetDataObject() }
    $effect = $data.GetData('Preferred DropEffect', $false)
    Assert-Equal 1 ([BitConverter]::ToUInt32($effect.ToArray(), 0)) 'Explorer preferred copy effect'
    $textPaste = Run-Clip '/p /Text' -Directory $destination
    Assert-Equal (($drop -join "`r`n") + "`r`n") $textPaste.Out 'File paste as text has no status summary'
    Assert-Equal 0 @(Get-ChildItem -LiteralPath $destination).Count '/P /Text does not copy files'

    $files = New-Object Collections.Specialized.StringCollection
    $null = $files.Add($fileA)
    Invoke-Clipboard { [Windows.Forms.Clipboard]::SetFileDropList($files) }
    $null = Run-Clip '/p' -Directory $destination
    $copied = Join-Path $destination 'one space.txt'
    Assert-Equal 'first' ([IO.File]::ReadAllText($copied)) 'Paste an external file drop'
    Assert-Equal $true (Test-Path -LiteralPath $fileA) 'Copy retains the source'
    [IO.File]::WriteAllText($copied, 'old')
    $prompt = Run-Clip '/p' -Directory $destination -InputBytes ([Text.Encoding]::ASCII.GetBytes("n`r`n"))
    Assert-Equal $true ($prompt.Out -like 'Overwrite *') 'Copy prompts before overwriting'
    Assert-Equal 'old' ([IO.File]::ReadAllText($copied)) 'Declining preserves destination'
    $null = Run-Clip '/pmy' -Directory $destination
    Assert-Equal 'first' ([IO.File]::ReadAllText($copied)) '/Move /Yes replaces the destination'
    Assert-Equal $false (Test-Path -LiteralPath $fileA) 'Move removes the source'
    $null = Run-Clip '/cs "destination\one space.txt" "repo\sub\caf?.txt"'
    $partial = Run-Clip '/p' -Directory $destination -ExpectedExit 1
    Assert-Equal $true ($partial.Err -like '*Source and destination are the same*one space.txt*') 'Failed file paste diagnostic'
    Assert-Equal 'first' ([IO.File]::ReadAllText($copied)) 'Failed self-paste preserves the source'
    Assert-Equal 'second' ([IO.File]::ReadAllText((Join-Path $destination ([IO.Path]::GetFileName($fileB))))) 'Paste continues after a failure'
    $null = Run-Clip '/s repo\worktree'
    $null = Run-Clip '/p' -Directory $destination
    Assert-Equal 'nested' ([IO.File]::ReadAllText((Join-Path $destination 'worktree\nested.txt'))) 'Recursive directory copy'
    Write-Host 'PASS: Explorer-compatible copy, /P /Text, actual copy/move, overwrite behavior, and partial paste failure'

    $longDirs = New-Object 'Collections.Generic.List[string]'
    $longDir = $root
    $longFile = $null
    try {
        foreach ($letter in 'a', 'b', 'c') {
            $longDir = Join-Path $longDir ($letter * 72)
            if (-not [LongPathFixture]::CreateDirectoryW("\\?\$longDir", [IntPtr]::Zero)) {
                throw "Could not create long-path fixture: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
            }
            $longDirs.Add($longDir)
        }
        $longFile = Join-Path $longDir 'long-name.txt'
        if ($longFile.Length -le 260) { throw 'Long path fixture must exceed MAX_PATH.' }
        $handle = [LongPathFixture]::CreateFileW("\\?\$longFile", 0, 0, [IntPtr]::Zero, 1, 128, [IntPtr]::Zero)
        try {
            if ($handle.IsInvalid) { throw 'Could not create long-path test file.' }
        } finally {
            $handle.Dispose()
        }
        $null = Run-Clip ('/t "{0}\*.txt"' -f $longDir)
        Assert-ClipboardText $longFile 'Long wildcard path'
        $null = Run-Clip ('/s "{0}"' -f $longFile)
        $null = Run-Clip '/p' -Directory $destination
        Assert-Equal $true (Test-Path -LiteralPath (Join-Path $destination 'long-name.txt')) 'Paste a long source path'
    } finally {
        if ($longFile -and -not [LongPathFixture]::DeleteFileW("\\?\$longFile")) {
            Write-Warning "Could not delete long-path fixture: $longFile"
        }
        for ($i = $longDirs.Count - 1; $i -ge 0; $i--) {
            if (-not [LongPathFixture]::RemoveDirectoryW("\\?\$($longDirs[$i])")) {
                Write-Warning "Could not delete long-path fixture directory: $($longDirs[$i])"
            }
        }
    }
    Write-Host 'PASS: wildcard and actual clipboard copy with a source path over MAX_PATH'
} finally {
    try {
        if ($backup.GetFormats($false).Count) {
            Invoke-Clipboard { [Windows.Forms.Clipboard]::SetDataObject($backup, $true) }
        } else {
            Invoke-Clipboard { [Windows.Forms.Clipboard]::Clear() }
        }
    } finally {
        Remove-Item -LiteralPath $root -Recurse -Force
    }
}
