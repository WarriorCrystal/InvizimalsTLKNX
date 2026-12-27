<#
Builds Invizimals: The Lost Kingdom for PC and Switch from your own disc image and PS3 firmware (see README.md).

  .\build.ps1 -Disc path\to\game.iso -Firmware path\to\PS3UPDAT.PUP                  PC and Switch
  .\build.ps1 -Disc ... -Firmware ... -Target pc                                     PC only
  .\build.ps1 -Disc ... -Firmware ... -Keys path\to\prod.keys                        also the installable Switch NSP

-Disc also takes the folder of a dumped disc (the one with PS3_GAME in it).
Everything it downloads or makes stays in this folder: tools\ (toolchains), work\ (logs), game\, exe\,
firmware\, firmware_lift\ (what comes from your disc and firmware), story\, arena\, port\spu\ (the recompiled code), build\
and dist\ (the results). Steps already done are skipped on the next run; -Clean redoes them all (tools\ is kept).
#>
param(
    [Parameter(Mandatory)][string]$Disc,
    [Parameter(Mandatory)][string]$Firmware,
    [ValidateSet('all', 'pc', 'switch')][string]$Target = 'all',
    [string]$Keys,
    [int]$Jobs = 0,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Root = $PSScriptRoot
$Tools = Join-Path $Root 'tools'
$Work = Join-Path $Root 'work'
$Dist = Join-Path $Root 'dist'
$Pc = $Target -ne 'switch'
$Switch = $Target -ne 'pc'

# pinned toolchains and sources
$Downloads = @{
    LlvmMingw = 'https://github.com/mstorsjo/llvm-mingw/releases/download/20261202/llvm-mingw-20261202-ucrt-x86_64.zip'
    CMake     = 'https://github.com/Kitware/CMake/releases/download/v4.5.2/cmake-4.5.2-windows-x86_64.zip'
    Ninja     = 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip'
    Python    = 'https://www.python.org/ftp/python/3.13.1/python-3.13.1-embed-amd64.zip'
    Pillow    = 'https://files.pythonhosted.org/packages/d7/ed/1b16fb66a37e1b9e41370b93b2c614c7da761a5b2a41dc333f7af4639962/pillow-13.0.0-cp313-cp313-win_amd64.whl'
    Crypto    = 'https://files.pythonhosted.org/packages/18/78/7c05b41d2c10b764dddb04be31efa327ba7ce233fd0dec52d022126e5ad7/pycryptodome-4.8.1-cp39-abi3-win_amd64.whl'
    Ffmpeg    = 'https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip'
    FfmpegSrc = 'https://ffmpeg.org/releases/ffmpeg-8.0.1.tar.xz'
    Rpcs3     = 'https://github.com/RPCS3/rpcs3-binaries-win/releases/download/build-291ceaf049480e54ccd23936c05811ef90934062/rpcs3-v0.0.44-20781-291ceaf0_win64_msvc.7z'
    Ps3recomp = 'https://codeload.github.com/sp00nznet/ps3recomp/zip/e85647a33ce5f9391788f0e3f52ab395a7fe6a89'
    Glslang   = 'https://codeload.github.com/KhronosGroup/glslang/zip/09a3ada069909a4d14d9a52567fff79a36237400'
    Spirv     = 'https://codeload.github.com/KhronosGroup/SPIRV-Cross/zip/41c2648c7d1d45b9c97922af2f6ad75e26802c29'
    Mesa      = 'https://codeload.github.com/devkitPro/mesa/zip/05fc4b1d449b8fe12cf1a47b46c4a1c1f4e4e3a6'
    Drm       = 'https://codeload.github.com/devkitPro/libdrm_nouveau/zip/137265185c95cf58ce94c7afecba14f895dac2a7'
    Msys2     = 'https://github.com/msys2/msys2-installer/releases/download/nightly-x86_64/msys2-base-x86_64-latest.sfx.exe'
    HacBrew   = 'https://github.com/rlaphoenix/hacBrewPack/archive/745b16ecfc9ce055743067d200572204cb2aac6c.zip'
}

function Step([string]$Text) { Write-Host ''; Write-Host "==> $Text" -ForegroundColor Cyan }
function Fail([string]$Text) { Write-Host "ERROR: $Text" -ForegroundColor Red; exit 1 }

# Runs a native program; stops the build if it fails. Its stderr is not treated as an error by itself.
function Run([string]$Exe, [string[]]$Arguments, [string]$Log, [switch]$MayFail) {
    $eap = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    try {
        if ($Log) { & $Exe @Arguments *> $Log } else { & $Exe @Arguments }
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $eap }
    if ($code -ne 0 -and -not $MayFail) {
        if ($Log) { Get-Content $Log -Tail 30 | Write-Host }
        Fail "$([IO.Path]::GetFileName($Exe)) failed (exit code $code)$(if ($Log) { ", log: $Log" })"
    }
}

# Runs a command in MSYS2's bash, in this folder. The command goes through a script file: Windows
# PowerShell 5.1 does not quote arguments with double quotes in them correctly for native programs.
function PosixPath([string]$Path) { $p = $Path -replace '\\', '/'; if ($p -match '^([A-Za-z]):(.*)$') { $p = '/' + $Matches[1].ToLower() + $Matches[2] }; return $p }
function Bash([string]$Command, [string]$Log, [switch]$MayFail, [string]$Dir = $Root) {
    $env:MSYSTEM = 'MSYS'; $env:CHERE_INVOKING = '1'
    $sh = Join-Path $Work 'step.sh'
    [IO.File]::WriteAllText($sh, "set -e`ncd '$(PosixPath $Dir)'`n$Command`n")
    Run (Join-Path $Tools 'msys64\usr\bin\bash.exe') @('-l', (PosixPath $sh)) $Log -MayFail:$MayFail
}

function Download([string]$Url, [string]$Name) {
    $dl = Join-Path $Tools 'dl'
    New-Item -ItemType Directory -Force $dl | Out-Null
    $file = Join-Path $dl $Name
    if (-not (Test-Path $file)) {
        Write-Host "    downloading $Name"
        Run "$env:SystemRoot\System32\curl.exe" @('-L', '-f', '-sS', '--retry', '3', '-o', "$file.part", $Url)
        Move-Item "$file.part" $file -Force
    }
    return $file
}

# Unpacks an archive to tools\$As. If it holds a single top folder, that folder becomes tools\$As.
function Unpack([string]$Archive, [string]$As) {
    $tmp = Join-Path $Tools 'unpack.tmp'
    if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
    New-Item -ItemType Directory $tmp | Out-Null
    Run "$env:SystemRoot\System32\tar.exe" @('-xf', $Archive, '-C', $tmp)
    $top = @(Get-ChildItem $tmp)
    $src = if ($top.Count -eq 1 -and $top[0].PSIsContainer) { $top[0].FullName } else { $tmp }
    $to = Join-Path $Tools $As
    New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
    Move-Item $src $to
    if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
}

# A source tree with our patch on it; fetched again when the patch changes.
function Source([string]$Url, [string]$As, [string]$Patch) {
    $to = Join-Path $Tools $As; $stamp = "$to.stamp"
    $id = $Url + $(if ($Patch) { ' ' + (Get-FileHash (Join-Path $Root "patches\$Patch")).Hash })
    if ((Test-Path $stamp) -and (Get-Content $stamp) -eq $id) { return }
    if (Test-Path $to) { Remove-Item -Recurse -Force $to }
    Unpack (Download $Url "$(Split-Path $As -Leaf).zip") $As
    if ($Patch) { Run $Python @((Join-Path $Root 'scripts\apply_patch.py'), (Join-Path $Root "patches\$Patch"), $to) (Join-Path $Work "patch_$(Split-Path $As -Leaf).log") }
    Set-Content $stamp $id
}

# ---------------------------------------------------------------------------------------------- checks
if (-not (Test-Path -LiteralPath $Disc)) { Fail "no disc image at $Disc" }
if (-not (Test-Path -LiteralPath $Firmware)) { Fail "no firmware file at $Firmware" }
$Disc = (Resolve-Path -LiteralPath $Disc).ProviderPath; $Firmware = (Resolve-Path -LiteralPath $Firmware).ProviderPath
if ($Keys) { if (-not (Test-Path -LiteralPath $Keys)) { Fail "no keys file at $Keys" }; $Keys = (Resolve-Path -LiteralPath $Keys).ProviderPath; $Switch = $true }
if ($Root -match '[^A-Za-z0-9_.:\\-]') { Fail "the folder path may only have plain letters, digits, - _ and . in it ($Root): move the project" }
$mem = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB
if ($mem -lt 15) { Write-Host "warning: $([int]$mem) GB of RAM; the compilers want 16 GB" -ForegroundColor Yellow }
$free = (New-Object IO.DriveInfo ($Root.Substring(0, 1))).AvailableFreeSpace / 1GB
if ($free -lt 30 -and -not (Test-Path (Join-Path $Root 'game'))) { Fail "$([int]$free) GB free on this drive; the build needs about 30" }
if ($Jobs -lt 1) { $Jobs = [Math]::Max(1, [Math]::Min([Environment]::ProcessorCount - 1, [int][Math]::Floor($mem / 4))) }
if ($Clean) {
    foreach ($d in 'work', 'exe', 'firmware', 'firmware_lift', 'story', 'arena', 'port\spu', 'build') {
        $p = Join-Path $Root $d; if (Test-Path $p) { Remove-Item -Recurse -Force $p }
    }
}
New-Item -ItemType Directory -Force $Tools, $Work | Out-Null
Set-Location $Root
# nothing from the system's own Python, compilers or settings
foreach ($v in 'PYTHONPATH', 'PYTHONHOME', 'CC', 'CXX', 'CFLAGS', 'CXXFLAGS', 'LDFLAGS', 'MSYS2_ARG_CONV_EXCL', 'MSYS2_ENV_CONV_EXCL') { Remove-Item "Env:$v" -ErrorAction SilentlyContinue }
$env:PYTHONDONTWRITEBYTECODE = '1'

# ---------------------------------------------------------------------------------------------- toolchains
Step 'Toolchains (first run only; about 2 GB of downloads)'
$Python = Join-Path $Tools 'python\python.exe'
if (-not (Test-Path (Join-Path $Tools 'python\Lib\site-packages\Crypto'))) {
    if (Test-Path (Join-Path $Tools 'python')) { Remove-Item -Recurse -Force (Join-Path $Tools 'python') }
    Unpack (Download $Downloads.Python 'python.zip') 'python'
    Remove-Item (Join-Path $Tools 'python\python313._pth')          # it would keep scripts from finding the files beside them
    $sp = Join-Path $Tools 'python\Lib\site-packages'
    New-Item -ItemType Directory -Force $sp | Out-Null
    foreach ($w in (Download $Downloads.Pillow 'pillow.whl.zip'), (Download $Downloads.Crypto 'pycryptodome.whl.zip')) { Run "$env:SystemRoot\System32\tar.exe" @('-xf', $w, '-C', $sp) }
}
if (-not (Test-Path (Join-Path $Tools 'llvm-mingw\bin\clang.exe'))) { Unpack (Download $Downloads.LlvmMingw 'llvm-mingw.zip') 'llvm-mingw' }
if (-not (Test-Path (Join-Path $Tools 'cmake\bin\cmake.exe'))) { Unpack (Download $Downloads.CMake 'cmake.zip') 'cmake' }
if (-not (Test-Path (Join-Path $Tools 'ninja\ninja.exe'))) { Unpack (Download $Downloads.Ninja 'ninja.zip') 'ninja' }
if (-not (Test-Path (Join-Path $Tools 'ffmpeg\bin'))) { Unpack (Download $Downloads.Ffmpeg 'ffmpeg.zip') 'ffmpeg' }
$Rpcs3 = Join-Path $Tools 'rpcs3'
if (-not (Test-Path (Join-Path $Rpcs3 'rpcs3.exe'))) { Unpack (Download $Downloads.Rpcs3 'rpcs3.7z') 'rpcs3' }
New-Item -ItemType Directory -Force (Join-Path $Rpcs3 'portable') | Out-Null       # keeps RPCS3's files in there, not in the user's profile
Source $Downloads.Ps3recomp 'ps3recomp' 'ps3recomp.diff'
Source $Downloads.Glslang 'glslang'
Source $Downloads.Spirv 'SPIRV-Cross'
if ($Switch) {
    Source $Downloads.Mesa 'src\mesa' 'mesa-nouveau.diff'
    Source $Downloads.Drm 'src\libdrm_nouveau'
    $Msys = Join-Path $Tools 'msys64'
    if (-not (Test-Path (Join-Path $Tools 'msys2.stamp')) -or -not (Test-Path (Join-Path $Msys 'usr\bin\bash.exe'))) {
        if (-not (Test-Path (Join-Path $Msys 'usr\bin\bash.exe'))) { Run (Download $Downloads.Msys2 'msys2-base.sfx.exe') @('-y', "-o$Tools\") (Join-Path $Work 'msys2_unpack.log') }
        Bash '[ -d /etc/pacman.d/gnupg ] || { pacman-key --init; pacman-key --populate msys2; }' (Join-Path $Work 'msys2_start.log')     # the first start does this itself
        Bash 'pacman -Syuu --noconfirm' (Join-Path $Work 'msys2_update1.log') -MayFail    # ends itself after updating MSYS2's core
        Bash 'pacman -Syuu --noconfirm' (Join-Path $Work 'msys2_update2.log')
        Set-Content (Join-Path $Tools 'msys2.stamp') 'updated'
    }
    if (-not (Test-Path (Join-Path $Msys 'opt\devkitpro\portlibs\switch\lib\libEGL.a'))) {
        Write-Host '    devkitPro (devkitA64, libnx, SDL2, mesa for Switch)'
        $dkp = @(
            'grep -q "^\[dkp-libs\]" /etc/pacman.conf || {',
            '  pacman-key --recv BC26F752D25B92CE272E0F44F7FD5492264BB9D0 --keyserver keyserver.ubuntu.com &&',
            '  pacman-key --lsign BC26F752D25B92CE272E0F44F7FD5492264BB9D0 &&',
            '  pacman -U --noconfirm https://pkg.devkitpro.org/devkitpro-keyring.pkg.tar.zst &&',
            '  printf "\n[dkp-libs]\nServer = https://pkg.devkitpro.org/packages\n\n[dkp-windows]\nServer = https://pkg.devkitpro.org/packages/windows/\$arch/\n" >> /etc/pacman.conf; } &&',
            'pacman -Sy --noconfirm &&',
            'pacman -S --noconfirm --needed make devkitA64 libnx switch-tools general-tools devkita64-binutils switch-pkg-config devkit-env switch-sdl2 switch-mesa switch-libdrm_nouveau switch-zlib'
        ) -join ' '
        Bash $dkp (Join-Path $Work 'devkitpro.log')
        Bash 'gpgconf --homedir /etc/pacman.d/gnupg --kill all' (Join-Path $Work 'gpg_end.log') -MayFail     # or they stay and keep this folder from being deleted
    }
    $link = Join-Path $Tools 'devkitpro'
    if (-not (Test-Path $link)) { New-Item -ItemType Junction -Path $link -Value (Join-Path $Msys 'opt\devkitpro') | Out-Null }
    if (-not (Test-Path (Join-Path $Tools 'src\ffmpeg\configure'))) {
        $f = Download $Downloads.FfmpegSrc 'ffmpeg-src.tar.xz'
        if ((Get-FileHash $f).Hash -ne '05EE0B03119B45C0BDB4DF654B96802E909E0A752F72E4FE3794F487229E5A41') { Remove-Item $f; Fail 'the FFmpeg source did not download correctly; run this again' }
        Bash 'mkdir -p tools/src/ffmpeg && tar -xf tools/dl/ffmpeg-src.tar.xz -C tools/src/ffmpeg --strip-components=1' (Join-Path $Work 'ffmpeg_unpack.log')
    }
    if ($Keys -and -not (Test-Path (Join-Path $Tools 'hacbrewpack.exe'))) {
        Write-Host '    hacBrewPack (builds the NSP)'
        if (-not (Test-Path (Join-Path $Tools 'src\hacBrewPack'))) { Unpack (Download $Downloads.HacBrew 'hacBrewPack.zip') 'src\hacBrewPack' }
        Bash 'cp -n config.mk.template config.mk; export PATH="$PWD/../../llvm-mingw/bin:$PATH"; make CC=x86_64-w64-mingw32-clang' (Join-Path $Work 'hacbrewpack.log') -Dir (Join-Path $Tools 'src\hacBrewPack')
        Copy-Item (Join-Path $Tools 'src\hacBrewPack\hacbrewpack.exe') $Tools
    }
}

# ---------------------------------------------------------------------------------------------- your disc and firmware
$Bdvd = Join-Path $Root 'game\dev_bdvd'
$Usr = Join-Path $Bdvd 'PS3_GAME\USRDIR'
$Sums = Join-Path $Root 'scripts\checksums.txt'
$Check = Join-Path $Root 'scripts\check.py'
Step 'Reading the disc'
if (-not (Test-Path (Join-Path $Root 'game\disc.stamp'))) {
    if (Test-Path -LiteralPath $Disc -PathType Container) {
        if (-not (Test-Path -LiteralPath (Join-Path $Disc 'PS3_GAME\USRDIR'))) { Fail "$Disc has no PS3_GAME\USRDIR in it" }
        Run $Python @((Join-Path $Root 'scripts\link_tree.py'), (Join-Path $Disc 'PS3_GAME'), (Join-Path $Bdvd 'PS3_GAME'))
        Copy-Item -LiteralPath (Join-Path $Disc 'PS3_DISC.SFB') $Bdvd
    } else { Run $Python @((Join-Path $Root 'scripts\disc.py'), $Disc, $Bdvd) }
    Run $Python @($Check, $Sums, (Join-Path $Usr 'EBOOT.BIN'), (Join-Path $Usr 'ARENA.SELF')) -MayFail
    if ($LASTEXITCODE) { Fail 'this is not the European disc (BLES00000), or the image is still encrypted (see README.md)' }
    Set-Content (Join-Path $Root 'game\disc.stamp') 'BLES00000'
}

Step 'Reading the PS3 firmware'
$Fw = Join-Path $Root 'firmware'
$Exe = Join-Path $Root 'exe'
$fwFiles = @((Join-Path $Fw 'prx\libsre.prx'), (Join-Path $Fw 'prx\libspurs_jq.prx'), (Join-Path $Fw 'dev_flash\sys\external\flashATRAC.pic'))
$exeFiles = @((Join-Path $Exe 'EBOOT.elf'), (Join-Path $Exe 'ARENA.elf'))
function Missing([string[]]$Files) { return @($Files | Where-Object { -not (Test-Path $_) }).Count -gt 0 }
if (Missing $fwFiles) {
    $flash = Join-Path $Rpcs3 'portable\dev_flash'
    $stamp = Join-Path $flash 'installed.stamp'
    if (-not (Test-Path $stamp)) {
        Run $Python @($Check, $Sums, $Firmware) -MayFail
        if ($LASTEXITCODE) { Fail 'the port needs PS3 system software 4.93, as Sony offers it (PS3UPDAT.PUP; keep that name)' }
        Write-Host '    RPCS3 opens and asks whether to install the firmware: answer Yes. It is closed by itself when done.' -ForegroundColor Yellow
        $p = Start-Process (Join-Path $Rpcs3 'rpcs3.exe') -ArgumentList '--installfw', "`"$Firmware`"" -WorkingDirectory $Rpcs3 -PassThru
        $seen = -1; $same = 0                    # done when files stopped coming; what RPCS3 says or asks after that does not matter
        while (-not $p.HasExited -and $same -lt 5) {
            Start-Sleep 2
            $n = @(Get-ChildItem $flash -Recurse -File -ErrorAction SilentlyContinue).Count
            if ($n -gt 0 -and $n -eq $seen) { $same++ } else { $same = 0 }
            $seen = $n
        }
        if (-not $p.HasExited) { Stop-Process -Id $p.Id; $p.WaitForExit() }
        if (-not (Test-Path (Join-Path $flash 'sys\external\flashATRAC.pic'))) { Fail 'the firmware was not installed; run this again and answer Yes' }
        Set-Content $stamp '4.93'
    }
    New-Item -ItemType Directory -Force (Join-Path $Fw 'prx'), (Join-Path $Fw 'dev_flash\sys\external') | Out-Null
    Copy-Item (Join-Path $flash 'sys\external\flashATRAC.pic') (Join-Path $Fw 'dev_flash\sys\external')
    foreach ($m in 'libsre', 'libspurs_jq') { Copy-Item (Join-Path $flash "sys\external\$m.sprx") (Join-Path $Fw 'prx') }
}
# RPCS3 undoes the encryption of the programs, one file a call; the result lands beside the file.
New-Item -ItemType Directory -Force $Exe | Out-Null
foreach ($n in 'EBOOT.BIN', 'ARENA.SELF') { if (-not (Test-Path (Join-Path $Exe ([IO.Path]::GetFileNameWithoutExtension($n) + '.elf')))) { Copy-Item (Join-Path $Usr $n) $Exe } }
foreach ($f in @(Get-ChildItem $Exe -File | Where-Object { $_.Extension -in '.BIN', '.SELF' }) + @(Get-ChildItem (Join-Path $Fw 'prx') -Filter '*.sprx')) {
    Start-Process (Join-Path $Rpcs3 'rpcs3.exe') -ArgumentList '--decrypt', "`"$($f.FullName)`"" -WorkingDirectory $Rpcs3 -Wait
    Remove-Item $f.FullName
}
Run $Python (@($Check, $Sums) + $exeFiles + $fwFiles)
foreach ($f in $exeFiles) { Copy-Item $f $Usr }

Step 'Icon'
if (-not (Test-Path (Join-Path $Root 'game\icon.ico'))) { Run $Python @((Join-Path $Root 'scripts\make_icon.py')) }

# ---------------------------------------------------------------------------------------------- recompile
Step 'Translating the programs to C (a few minutes)'
$inputs = @(Get-ChildItem (Join-Path $Root 'scripts') -Filter '*.py' | Where-Object { $_.Name -match '^(lift|ppu_|spu_|gen_lle)' } | Sort-Object Name | ForEach-Object FullName)
$inputs += (Join-Path $Root 'port\spu_entries.json'), (Join-Path $Root 'patches\ps3recomp.diff')
$id = ($inputs | ForEach-Object { (Get-FileHash $_).Hash }) -join ' '
$stamp = Join-Path $Work 'lift.stamp'
if (-not (Test-Path $stamp) -or (Get-Content $stamp) -ne $id) {
    Run $Python @((Join-Path $Root 'scripts\lift.py'))
    Set-Content $stamp $id
}

# ---------------------------------------------------------------------------------------------- build
$CMake = Join-Path $Tools 'cmake\bin\cmake.exe'
$U = $Root -replace '\\', '/'
function BuildPc([string]$Game) {
    $story = $Game -eq 'story'
    $path = $env:PATH
    $env:PATH = "$Tools\python;$Tools\ninja;$Tools\llvm-mingw\bin;$env:SystemRoot\System32;$env:SystemRoot"
    $a = @('-S', "$U/port", '-B', "$U/build/$Game", '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_C_COMPILER=clang', '-DCMAKE_CXX_COMPILER=clang++',
        "-DPORT_NAME=$(if ($story) { 'InvizimalsStory' } else { 'InvizimalsArena' })", "-DPORT_EDGE_ZLIB=$(if ($story) { 'ON' } else { 'OFF' })",
        "-DPS3RECOMP_DIR=$U/tools/ps3recomp", "-DRECOMP_DIR=$U/$Game/recompiled", "-DSPU_DIR=$U/$(if ($story) { 'port' } else { 'arena' })/spu",
        '-DCMAKE_C_FLAGS=-D_WIN32_WINNT=0x0A00 -Wa,-mbig-obj', '-DCMAKE_CXX_FLAGS=-D_WIN32_WINNT=0x0A00 -Wa,-mbig-obj', '-DPORT_RSX_GL=OFF',
        '-DPORT_WINDOWED=ON', "-DPython3_EXECUTABLE=$U/tools/python/python.exe", '-DPS3RECOMP_FFMPEG_RUNTIME=ON', "-DPS3RECOMP_FFMPEG_INCLUDE_DIR=$U/tools/ffmpeg/include")
    Run $CMake $a (Join-Path $Work "cmake_$Game.log")
    Run $CMake @('--build', "$U/build/$Game", '-j', "$Jobs") (Join-Path $Work "build_$Game.log")
    $env:PATH = $path
}
if ($Pc) {
    Step "Building for PC ($Jobs files at once)"
    BuildPc 'story'
    BuildPc 'arena'
    Step 'Putting the PC version together in dist\pc'
    $d = Join-Path $Dist 'pc'
    New-Item -ItemType Directory -Force $d, (Join-Path $d 'firmware') | Out-Null
    Copy-Item (Join-Path $Root 'build\story\InvizimalsStory.exe') (Join-Path $d 'Invizimals.exe')
    Copy-Item (Join-Path $Root 'build\arena\InvizimalsArena.exe') (Join-Path $d 'BattleMode.exe')
    Copy-Item (Join-Path $Tools 'ffmpeg\bin\av*.dll'), (Join-Path $Tools 'ffmpeg\bin\sw*.dll') $d
    foreach ($f in 'settings.ini', 'keymap.ini') { if (-not (Test-Path (Join-Path $d $f))) { Copy-Item (Join-Path $Root $f) $d } }     # the player's own stay
    foreach ($f in 'libsre_image.bin', 'libspurs_jq_image.bin') { Copy-Item (Join-Path $Root "firmware_lift\$f") (Join-Path $d 'firmware') }
    Run $Python @((Join-Path $Root 'scripts\link_tree.py'), (Join-Path $Fw 'dev_flash'), (Join-Path $d 'dev_flash'))
    Run $Python @((Join-Path $Root 'scripts\link_tree.py'), $Bdvd, (Join-Path $d 'game\dev_bdvd'), 'cache')
}
if ($Switch) {
    $sd = Join-Path $Dist 'switch\sd\switch\invizimals'
    New-Item -ItemType Directory -Force (Join-Path $sd 'firmware') | Out-Null
    if (-not (Test-Path (Join-Path $Root 'build\ffmpeg-switch\lib\libavcodec.a'))) {
        Step 'Building FFmpeg for Switch (the movies)'
        Bash "bash port/switch/ffmpeg.sh tools/src/ffmpeg build/ffmpeg-switch tools/llvm-mingw $Jobs" (Join-Path $Work 'build_ffmpeg-switch.log')
    }
    foreach ($g in 'story', 'arena') {
        Step "Building for Switch: $g ($Jobs files at once)"
        Bash "JOBS=$Jobs bash port/switch/build.sh $g" (Join-Path $Work "build_switch-$g.log")
    }
    Step 'Preparing the shaders for the Switch'
    $path = $env:PATH
    $env:PATH = "$Tools\python;$Tools\ninja;$Tools\llvm-mingw\bin;$env:SystemRoot\System32;$env:SystemRoot"
    Run $CMake @('-S', "$U/port/gl", '-B', "$U/build/recipe", '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_C_COMPILER=clang', '-DCMAKE_CXX_COMPILER=clang++') (Join-Path $Work 'cmake_recipe.log')
    Run $CMake @('--build', "$U/build/recipe", '-j', "$Jobs", '--target', 'shader_recipe') (Join-Path $Work 'build_recipe.log')
    $env:PATH = $path
    Run (Join-Path $Root 'build\recipe\shader_recipe.exe') @((Join-Path $Root 'port\switch\shaders\recipe.txt'), (Join-Path $Bdvd 'PS3_GAME\USRDIR'), (Join-Path $Work 'glsl_pack.bin')) (Join-Path $Work 'shader_recipe.log')
    Step 'Putting the SD card folder together in dist\switch\sd'
    Copy-Item (Join-Path $Root 'port\switch\shaders\*.bin') $sd
    Copy-Item (Join-Path $Work 'glsl_pack.bin') $sd
    foreach ($f in 'libsre_image.bin', 'libspurs_jq_image.bin') { Copy-Item (Join-Path $Root "firmware_lift\$f") (Join-Path $sd 'firmware') }
    Run $Python @((Join-Path $Root 'scripts\link_tree.py'), (Join-Path $Fw 'dev_flash'), (Join-Path $sd 'dev_flash'))
    Run $Python @((Join-Path $Root 'scripts\link_tree.py'), $Bdvd, (Join-Path $sd 'game\dev_bdvd'), 'cache')
    if ($Keys) {
        Step 'Packing the Switch NSP'
        Bash ('bash port/switch/nsp.sh "' + (PosixPath $Keys) + '"') (Join-Path $Work 'nsp.log')
    }
}

Step 'Done'
if ($Pc) { Write-Host "    PC:     $Dist\pc\Invizimals.exe (keep the folder together)" }
if ($Switch) { Write-Host "    Switch: copy what is in $Dist\switch\sd to the root of the SD card$(if ($Keys) { ", install $Dist\switch\invizimals.nsp" })" }
