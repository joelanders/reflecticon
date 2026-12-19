# Install Reflecticon on Windows in one go: download a release's Windows archive, check it against its
# published .sha256, and copy the VST3 plugins and the apps where hosts and the Start menu find them.
#
# In PowerShell:
#
#   irm https://raw.githubusercontent.com/joelanders/reflecticon/main/install-windows.ps1 | iex
#
# installs every machine from the newest release. With options:
#
#   & ([scriptblock]::Create((irm https://raw.githubusercontent.com/joelanders/reflecticon/main/install-windows.ps1))) -Version v0.6.0-alpha.1 DP2 DPPro
#
#   (no machines)    every machine (the release's Reflecticon-All archive)
#   DP2 DPPro ...    only these, as the archives name them, with or without "Reflecticon"
#   -Version TAG     that release instead of the newest
#   -List            list the release's machines and install nothing
#   -Vst3Dir DIR     the VST3 plugins' folder (default C:\Program Files\Common Files\VST3, or REFLECTICON_VST3_DIR)
#   -AppDir DIR      the apps' folder (default %LOCALAPPDATA%\Programs\Reflecticon, or REFLECTICON_APP_DIR)
#   -NoShortcuts     no Start menu entries for the apps
#
# The VST3 folder needs administrator rights: Windows asks once, for the copy alone. The apps go in a
# per-user folder, with Start menu entries (Start menu > Reflecticon). A plugin or app of the same name
# already installed is replaced; nothing else is touched. Files downloaded here carry no "from the
# internet" mark, so SmartScreen does not stop the apps. This is only another way in: the archives and
# the steps by hand are unchanged.
#
# Windows PowerShell 5.1 (in Windows 10 and 11) or PowerShell 7. Run through iex, the script's settings
# stay inside it (everything is in a function); a failure stops it with a message. REFLECTICON_GITHUB_TOKEN,
# if set, goes with the calls to GitHub's own API, which limits calls without one per address (shared CI
# machines reach that).

param(
    [string]$Version = '',
    [switch]$List,
    [string]$Vst3Dir = '',
    [string]$AppDir = '',
    [switch]$NoShortcuts,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Machines = @()
)

function Install-Reflecticon {
    param([string]$Version, [bool]$List, [string]$Vst3Dir, [string]$AppDir, [bool]$NoShortcuts, [string[]]$Machines)

    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue'   # Windows PowerShell's progress bar slows downloads to a crawl
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $repo = 'joelanders/reflecticon'

    function Fail([string]$why) { throw "reflecticon install: $why" }
    $api = @{ UseBasicParsing = $true }
    if ($env:REFLECTICON_GITHUB_TOKEN) { $api.Headers = @{ Authorization = "Bearer $env:REFLECTICON_GITHUB_TOKEN" } }   # optional: GitHub's own API only

    if (-not $Vst3Dir) { $Vst3Dir = $env:REFLECTICON_VST3_DIR }
    if (-not $Vst3Dir) {
        $common = if ($env:CommonProgramW6432) { $env:CommonProgramW6432 } else { $env:CommonProgramFiles }   # 64-bit, from a 32-bit shell too
        $Vst3Dir = Join-Path $common 'VST3'
    }
    if (-not $AppDir) { $AppDir = $env:REFLECTICON_APP_DIR }
    if (-not $AppDir) { $AppDir = Join-Path $env:LOCALAPPDATA 'Programs\Reflecticon' }
    if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64' -or $env:PROCESSOR_ARCHITEW6432 -eq 'ARM64') {
        Write-Host 'Note: the Windows builds are x64. On Windows on ARM they load only in x64 hosts.'
    }

    if (-not $Version) {
        Write-Host "Finding the newest release of $repo..."
        foreach ($r in (Invoke-RestMethod @api "https://api.github.com/repos/$repo/releases?per_page=1")) { $Version = $r.tag_name; break }
        if (-not $Version) { Fail 'could not get the newest release from GitHub (try again, or give -Version)' }
    }
    Write-Host "Release $Version"

    # the release's Windows archives by product (Reflecticon224, ReflecticonDP2, ..., Reflecticon-All), with their sizes
    try { $release = Invoke-RestMethod @api "https://api.github.com/repos/$repo/releases/tags/$Version" }
    catch { Fail "found no release $Version" }
    $suffix = "-$Version-Windows-x64.zip"
    $products = [ordered]@{}
    foreach ($a in $release.assets) {
        if ($a.name.StartsWith('Reflecticon') -and $a.name.EndsWith($suffix)) {
            $products[$a.name.Substring(0, $a.name.Length - $suffix.Length)] = $a.size
        }
    }
    if ($products.Count -eq 0) { Fail "found no Windows archives in release $Version" }

    if ($List) {
        Write-Host "Machines in $Version (give any of these names to install only those):"
        foreach ($p in $products.Keys) { if ($p -ne 'Reflecticon-All') { Write-Host ('  ' + $p.Substring('Reflecticon'.Length)) } }
        return
    }

    # every name checked before any download; matched without regard to case ("dp2", "ReflecticonDP2")
    $names = @()
    if ($Machines.Count -eq 0) { $names = @('Reflecticon-All') }
    foreach ($m in $Machines) {
        $typed = $m -replace '^(?i)reflecticon', ''
        $hit = $products.Keys | Where-Object { $_ -ne 'Reflecticon-All' -and $_.Substring('Reflecticon'.Length) -eq $typed } | Select-Object -First 1
        if (-not $hit) { Fail "release $Version has no machine `"$m`" (-List shows them)" }
        $names += $hit
    }
    $names = @($names | Select-Object -Unique)

    $tmp = Join-Path ([IO.Path]::GetTempPath()) ('reflecticon-install-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    try {
        $unpacked = Join-Path $tmp 'unpacked'
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        foreach ($p in $names) {
            $archive = "$p$suffix"
            $url = "https://github.com/$repo/releases/download/$Version/$archive"
            Write-Host ('Downloading {0} ({1:N0} MB)' -f $archive, ($products[$p] / 1MB))
            $zip = Join-Path $tmp $archive
            try { Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip } catch { Fail "could not download $archive" }
            try { Invoke-WebRequest -UseBasicParsing -Uri "$url.sha256" -OutFile "$zip.sha256" } catch { Fail "could not download $archive.sha256 to check it" }
            $want = ((Get-Content -Raw "$zip.sha256").Trim() -split '\s+')[0]
            $got = (Get-FileHash -Algorithm SHA256 $zip).Hash
            if (-not $want -or $want -ne $got) { Fail "$archive does not match its published SHA-256; nothing was installed" }   # -ne ignores case
            Write-Host '  SHA-256 checked'
            [IO.Compression.ZipFile]::ExtractToDirectory($zip, (Join-Path $unpacked $p))
            Remove-Item $zip
        }

        # a folder per machine (Name.vst3, Name.exe), or the all-in-one's VST3\ and Standalone\ folders
        $plugins = @(Get-ChildItem -Path $unpacked -Recurse -Directory -Filter 'Reflecticon*.vst3' |
                     Where-Object { $_.Parent.Name -notlike '*.vst3' -and $_.FullName -notmatch '\.vst3\\Contents' })
        $apps = @(Get-ChildItem -Path $unpacked -Recurse -File -Filter 'Reflecticon*.exe')
        if ($plugins.Count + $apps.Count -eq 0) { Fail 'the archive held no plugins' }

        # The plugins: staged here, then copied by a separate PowerShell, elevated when the folder needs it
        # (Windows asks once); the same short script either way. A plugin a running host has loaded cannot
        # be replaced.
        if ($plugins.Count -gt 0) {
            $staged = Join-Path $tmp 'plugins'
            New-Item -ItemType Directory -Path $staged | Out-Null
            foreach ($b in $plugins) { Move-Item -LiteralPath $b.FullName -Destination (Join-Path $staged $b.Name) }
            $q = { param($t) "'" + ($t -replace "'", "''") + "'" }
            $copy = "`$ErrorActionPreference = 'Stop'; try { `$to = $(& $q $Vst3Dir); New-Item -ItemType Directory -Force -Path `$to | Out-Null; " +
                    "foreach (`$b in Get-ChildItem -LiteralPath $(& $q $staged) -Directory) { `$d = Join-Path `$to `$b.Name; " +
                    "if (Test-Path -LiteralPath `$d) { Remove-Item -LiteralPath `$d -Recurse -Force }; Copy-Item -LiteralPath `$b.FullName -Destination `$d -Recurse } } " +
                    "catch { [Console]::Error.WriteLine(`$_); exit 1 }"
            $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($copy))
            $exe = (Get-Process -Id $PID).Path   # this PowerShell (Windows PowerShell or pwsh)
            if ((Test-Writable $Vst3Dir) -and $env:REFLECTICON_ELEVATE -ne '1') {   # REFLECTICON_ELEVATE=1: always elevated (the CI's test of that path)
                & $exe -NoProfile -NonInteractive -EncodedCommand $encoded
                $code = $LASTEXITCODE
            } else {
                Write-Host "Asking for administrator rights to copy the plugins into $Vst3Dir..."
                try { $proc = Start-Process -FilePath $exe -ArgumentList "-NoProfile -NonInteractive -EncodedCommand $encoded" -Verb RunAs -PassThru }
                catch { Fail 'the plugins were not copied: administrator rights were refused (or choose a folder of your own with -Vst3Dir)' }
                $null = $proc.Handle   # kept, so the exit code can be read
                $proc.WaitForExit()
                $code = $proc.ExitCode
            }
            if ($code -ne 0) { Fail "the plugins could not be copied into $Vst3Dir (is a host that has them loaded still open?)" }
            foreach ($b in $plugins) { Write-Host "  installed $(Join-Path $Vst3Dir $b.Name)" }
        }

        if ($apps.Count -gt 0) {
            New-Item -ItemType Directory -Force -Path $AppDir | Out-Null
            $menu = Join-Path ([Environment]::GetFolderPath('Programs')) 'Reflecticon'
            $shell = $null
            foreach ($a in $apps) {
                $dest = Join-Path $AppDir $a.Name
                try { Copy-Item -LiteralPath $a.FullName -Destination $dest -Force } catch { Fail "could not replace $dest (is it running?)" }
                Unblock-File -LiteralPath $dest   # nothing to unblock after this download; for a copy that came another way
                Write-Host "  installed $dest"
                if (-not $NoShortcuts) {
                    if (-not $shell) { New-Item -ItemType Directory -Force -Path $menu | Out-Null; $shell = New-Object -ComObject WScript.Shell }
                    $lnk = $shell.CreateShortcut((Join-Path $menu ($a.BaseName + '.lnk')))
                    $lnk.TargetPath = $dest
                    $lnk.WorkingDirectory = $AppDir
                    $lnk.Save()
                }
            }
            if (-not $NoShortcuts) { Write-Host "  Start menu entries in $menu" }
        }

        if (Test-Path -LiteralPath (Join-Path $Vst3Dir 'Reflexion224.vst3')) {
            Write-Host "Note: $(Join-Path $Vst3Dir 'Reflexion224.vst3') is the 224 under its old name. Remove it: hosts get confused by two copies of one plugin."
        }
        Write-Host ''
        Write-Host ("Done: {0} plugin(s) and {1} app(s) from {2}. Restart your host, or rescan its plug-ins." -f $plugins.Count, $apps.Count, $Version)
        Write-Host 'Each plugin asks for your ROM files the first time it opens (the H910 needs none).'
    }
    finally {
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# whether this process can write in a folder (creating it first if it is missing)
function Test-Writable([string]$dir) {
    try {
        New-Item -ItemType Directory -Force -Path $dir -ErrorAction Stop | Out-Null
        $probe = Join-Path $dir ('.reflecticon-write-test-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType File -Path $probe -ErrorAction Stop | Out-Null
        Remove-Item -LiteralPath $probe -ErrorAction SilentlyContinue
        return $true
    } catch { return $false }
}

Install-Reflecticon -Version $Version -List $List.IsPresent -Vst3Dir $Vst3Dir -AppDir $AppDir -NoShortcuts $NoShortcuts.IsPresent -Machines $Machines
