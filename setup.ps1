<#
  One-step setup for the Breath of the Wild recompilation (Windows).

  Double-click setup.bat (or run .\setup.ps1 in PowerShell). It:
    1. finds Visual Studio 2022 with Clang and sets up the build tools
    2. asks for YOUR dump of the game (base, update v208, optional DLC) and links it into game\
    3. builds the recompiler, generates the game code from your files into generated\
    4. builds the game and starts it (saves and settings live in play\)

  Options:
    -Fps        build with the included FPS++ pack (high frame rates; packs\FPS++)
    -NoFps      build without FPS++ (the console's 30 fps)
    -Regenerate generate the game code again even if it's already there (do this after turning on a mod with
                code patches, or changing its presets, in the game's Mods menu)
    -Copy       copy the game files into game\ instead of linking to them
    -NoLaunch   build only

  Nothing here downloads or provides game files: everything comes from your own dump.
#>
param(
    [switch]$Fps,
    [switch]$NoFps,
    [switch]$Regenerate,
    [switch]$Copy,
    [switch]$NoLaunch
)

# native tools report progress on stderr; failures are caught through $LASTEXITCODE instead
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root
$gameDir = Join-Path $root 'game'
$genDir = Join-Path $root 'generated'
$buildDir = Join-Path $root 'build-game'
$playDir = Join-Path $root 'play'
$optionsFile = Join-Path $genDir 'setup-options.txt'

function Say($text) { Write-Host "==> $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host "ERROR: $text" -ForegroundColor Red; Read-Host 'Press Enter to close'; exit 1 }

# ---- 1. build tools -------------------------------------------------------------------------------------------
Say 'Looking for Visual Studio 2022 with the Clang compiler'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { Fail 'Visual Studio 2022 is not installed. Install it with the "Desktop development with C++" workload plus "C++ Clang Compiler for Windows".' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath
if (-not $vs) { Fail 'Visual Studio was found, but without Clang. In the Visual Studio Installer, add "C++ Clang Compiler for Windows" and "MSBuild support for LLVM (clang-cl)".' }
if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) {
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
    $env:Path = (Join-Path $vs 'VC\Tools\Llvm\x64\bin') + ';' + $env:Path
    Set-Location $root
}
foreach ($tool in 'cmake', 'ninja', 'clang-cl', 'git') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { Fail "$tool was not found. See the README (Building on Windows) for what to install." }
}
if (-not $env:VULKAN_SDK) { Write-Host 'Note: the Vulkan SDK was not found (VULKAN_SDK is not set). If the build fails on Vulkan, install it from https://vulkan.lunarg.com/' -ForegroundColor Yellow }

# ---- 2. your game files ---------------------------------------------------------------------------------------
function Test-Base($d) { (Test-Path (Join-Path $d 'code')) -and (Test-Path (Join-Path $d 'content')) }
function Test-Update($d) { Test-Path (Join-Path $d 'code\U-King.rpx') }
function Test-Dlc($d) { Test-Path (Join-Path $d 'content') }

function Pick-Folder($description, $test, $optional) {
    Add-Type -AssemblyName System.Windows.Forms
    while ($true) {
        $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
        $dialog.Description = $description
        $dialog.ShowNewFolderButton = $false
        if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
            if ($optional) { return $null }
            Fail 'No folder chosen.'
        }
        if (& $test $dialog.SelectedPath) { return $dialog.SelectedPath }
        [System.Windows.Forms.MessageBox]::Show("That folder doesn't look right.`n`n$description", 'Breath of the Wild setup') | Out-Null
    }
}

function Place-Folder($source, $target) {
    if (Test-Path $target) {
        $item = Get-Item $target -Force
        if ($item.LinkType) { [System.IO.Directory]::Delete($target) }   # an old link: remove only the link
        elseif (@(Get-ChildItem $target -Force).Count -gt 0) { Fail "$target already has files in it. Move them away or delete them first." }
        else { Remove-Item $target -Force }
    }
    if ($Copy) {
        Say "Copying $source to $target (this can take a while)"
        Copy-Item -Path $source -Destination $target -Recurse
    } else {
        New-Item -ItemType Junction -Path $target -Target $source | Out-Null
    }
}

if (-not (Test-Update (Join-Path $gameDir 'update')) -or -not (Test-Base (Join-Path $gameDir 'base'))) {
    Say 'Choose your own dump of the game'
    Write-Host 'Each folder is a title folder from your dump (the one holding code, content and meta).'
    $base = Pick-Folder 'Base game folder (USA, title 00050000101C9400): contains code and content' ${function:Test-Base} $false
    $update = Pick-Folder 'Update v1.5.0 / v208 folder (title 0005000E101C9400): its code folder contains U-King.rpx' ${function:Test-Update} $false
    $dlc = Pick-Folder 'DLC folder (optional, title 0005000C101C9400): contains content. Cancel to skip.' ${function:Test-Dlc} $true
    New-Item -ItemType Directory -Force -Path $gameDir | Out-Null
    Place-Folder $base (Join-Path $gameDir 'base')
    Place-Folder $update (Join-Path $gameDir 'update')
    if ($dlc) { Place-Folder $dlc (Join-Path $gameDir 'dlc') }
} else {
    Say 'Game files found in game\'
}

# ---- 3. FPS++ choice ------------------------------------------------------------------------------------------
$previous = if (Test-Path $optionsFile) { (Get-Content $optionsFile -Raw).Trim() } else { '' }
if (-not $Fps -and -not $NoFps) {
    if ($previous -eq 'fps') { $Fps = $true }
    elseif ($previous -eq 'nofps') { $NoFps = $true }
    else {
        $answer = Read-Host 'Build with FPS++ for frame rates above 30 (recommended)? [Y/n]'
        if ($answer -match '^[nN]') { $NoFps = $true } else { $Fps = $true }
    }
}
$wanted = if ($Fps) { 'fps' } else { 'nofps' }

# ---- 4. build the recompiler, generate the game code ----------------------------------------------------------
New-Item -ItemType Directory -Force -Path $genDir | Out-Null
$genSlash = $genDir -replace '\\', '/'
Say 'Configuring the build'
cmake -S . -B $buildDir -G Ninja -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_BUILD_TYPE=Release "-DPPC_DIR=$genSlash" | Out-Null
if ($LASTEXITCODE) { Fail 'CMake configure failed. Run it again to see the messages, or check the README.' }
Say 'Building the recompiler'
cmake --build $buildDir --target cafe-recomp
if ($LASTEXITCODE) { Fail 'Building the recompiler failed (see the messages above).' }

$needGen = $Regenerate -or -not (Test-Path (Join-Path $genDir 'ppc_func_mapping.cpp')) -or ($previous -ne $wanted)
if ($needGen) {
    Say 'Generating the game code from your files'
    $recompArgs = @('game\update\code\U-King.rpx', $genDir, 'hooks.txt')
    if ($Fps) { $recompArgs += @('--patch', 'packs\FPS++', '--var', '$fpsLimitNormal=360') }
    # code patches of the mods turned on in the game's Mods menu (Cemu graphic packs with patch_*.asm)
    if (Test-Path (Join-Path $playDir 'mods')) {
        $recompArgs += @('--mods', (Join-Path $playDir 'mods'))
        if (Test-Path (Join-Path $playDir 'settings.ini')) { $recompArgs += @('--settings', (Join-Path $playDir 'settings.ini')) }
    }
    & (Join-Path $buildDir 'cafe-recomp.exe') @recompArgs
    if ($LASTEXITCODE) { Fail 'Generating the game code failed (see the messages above).' }
    Set-Content -Path $optionsFile -Value $wanted
} else {
    Say 'Game code already generated (use -Regenerate to redo it)'
}

# ---- 5. build and start the game ------------------------------------------------------------------------------
Say 'Building the game (the first build takes a while)'
cmake --build $buildDir --target botw
if ($LASTEXITCODE) { Fail 'Building the game failed (see the messages above).' }

New-Item -ItemType Directory -Force -Path $playDir | Out-Null
Say 'Done. Next time just double-click play.bat.'
if (-not $NoLaunch) {
    Set-Location $playDir
    Start-Process -FilePath (Join-Path $buildDir 'botw.exe') -WorkingDirectory $playDir -RedirectStandardError (Join-Path $playDir 'run.log') -NoNewWindow -Wait
}
