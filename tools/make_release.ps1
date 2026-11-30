# Makes a release: dist\NieR-Gestalt-Recompiled-<version>.zip (portable) and
# dist\NieR-Gestalt-Recompiled-<version>-setup.exe (installer, tools\installer.iss; needs Inno Setup 6.4
# or later in tools\InnoSetup, or -Iscc <path to ISCC.exe>).
#   make_release.ps1 -Version 0.7.0
# Neither holds the game or its code: nier.exe is the runtime only, and the game's code is built into
# nier_game.dll on the player's machine by nier_gamefiles.exe (tools\gamefiles.cpp "build").
# The program is built from the COMMITTED source: changes in the working copy under recomp\runtime
# are set aside (git stash) for the build and put back afterwards, and the release's own files
# (this script's inputs under tools\ and recomp\config) must have no uncommitted changes.
#   -Test   packs the working copy as it is, for trying the installer; the result is named "-TEST"
#           and is not for distribution.
# Never packed: game files, NVIDIA's DLLs (get_dlss fetches them), saves, settings, caches.
param([Parameter(Mandatory)][string]$Version, [switch]$Test, [string]$Iscc = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw 'the version is three numbers, like 0.7.0' }
# The game knows its own version from the VERSION file (compile_ppc.ps1) and compares it with the
# latest release's: a release must be the version the game says it is.
$declared = (Get-Content (Join-Path $root 'VERSION') -TotalCount 1).Trim()
if (-not $Test -and $declared -ne $Version) { throw "VERSION says $declared, not ${Version}: change the file (and commit it) first" }
if (Get-Process nier -ErrorAction SilentlyContinue) { throw 'the game is running' }
if (-not $Iscc) { $Iscc = "$root\tools\InnoSetup\ISCC.exe" }
if (-not (Test-Path $Iscc)) { throw "Inno Setup's ISCC.exe was not found at $Iscc" }
$inputs = 'tools/gamefiles.cpp', 'tools/installer.iss', 'tools/release_readme.txt', 'tools/make_release.ps1', 'tools/gen_gamelink.py', 'tools/compile_ppc.ps1', 'tools/get_dlss.ps1', 'tools/get_dlss.cmd', 'tools/deck_install.py', 'tools/deck-install.sh', 'tools/deck-launch.sh', 'recomp/config', 'LICENSE', 'VERSION'
if (-not $Test -and (git status --porcelain -- $inputs)) { throw "uncommitted changes in the release's own files: commit them first, or use -Test" }
$hash = (git rev-parse --short HEAD).Trim()
$name = "NieR-Gestalt-Recompiled-$Version"
if ($Test) { $name += '-TEST'; $hash += ' plus uncommitted changes, test build' }
$stashed = $false
if (-not $Test -and (git status --porcelain -- recomp/runtime)) { git stash push -m 'working copy while building the release' -- recomp/runtime | Out-Null; $stashed = $true }
try {
    . tools\devshell.ps1 2>$null | Out-Null
    & tools\compile_ppc.ps1 | Select-Object -Last 1
    if ($LASTEXITCODE -ne 0) { throw 'the build failed' }
    clang-cl /nologo /O2 /MT /EHsc /std:c++20 /D_CRT_SECURE_NO_WARNINGS tools\gamefiles.cpp /Fe:tools\build\nier_gamefiles.exe /Fo:tools\build\gamefiles.obj /link bcrypt.lib winhttp.lib
    if ($LASTEXITCODE -ne 0) { throw 'building nier_gamefiles.exe failed' }
    $text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes("$root\recomp\build\nier.exe"))
    if (-not $Test) {
        # tools\release_forbidden.txt (not part of the repository): one pattern a line that the released
        # executable must not contain, for code that is only ever in a working copy.
        $forbidden = "$root\tools\release_forbidden.txt"
        if (Test-Path $forbidden) {
            foreach ($pattern in (Get-Content $forbidden | Where-Object { $_.Trim() -and $_ -notmatch '^#' })) {
                if ($text -match $pattern) { throw "the executable contains something it must not ($pattern)" }
            }
        }
    }
    # nier.exe must be the runtime alone: with the game's code linked in it would be many times larger.
    if ((Get-Item "$root\recomp\build\nier.exe").Length -gt 8MB) { throw 'nier.exe is too large to be the runtime alone' }
    if ($text -notmatch 'sl\.interposer') { throw 'the executable was built without the Streamline SDK (no DLSS support): run tools\get_streamline.ps1 and build again' }

    $stage = "$root\dist\$name"
    if (Test-Path $stage) { Remove-Item $stage -Recurse -Force -Confirm:$false }
    New-Item -ItemType Directory -Force "$stage\recomp\build", "$stage\recomp\config", "$stage\recomp\gamebuild\include", "$stage\licences", "$stage\Nier" | Out-Null
    Copy-Item recomp\build\nier.exe, recomp\build\nier.pdb, recomp\build\SDL3.dll, recomp\build\amd_fidelityfx_loader_dx12.dll, recomp\build\amd_fidelityfx_upscaler_dx12.dll, tools\get_dlss.ps1, tools\get_dlss.cmd "$stage\recomp\build\"
    Copy-Item recomp\build\fsr1 "$stage\recomp\build\fsr1" -Recurse
    Copy-Item recomp\build\glyphs "$stage\recomp\build\glyphs" -Recurse
    Copy-Item recomp\config\pipeline_list.txt, recomp\config\nier.base.toml, recomp\config\nier_functions.manual.toml, recomp\config\nier_hooks.toml "$stage\recomp\config\"
    # What nier_gamefiles.exe needs to build the game's code on the player's machine: the tools that read
    # default.xex and recompile it, the headers the recompiled code includes, and its half of the link
    # to nier.exe. The compiler itself is downloaded there.
    Copy-Item tools\build\xenonscan\jumptables.exe, tools\build\XenonRecomp\XenonRecomp.exe, recomp\gamedll\gamelink_dll.cpp "$stage\recomp\gamebuild\"
    Copy-Item tools\XenonRecomp\XenonUtils\ppc_context.h "$stage\recomp\gamebuild\include\"
    Copy-Item tools\XenonRecomp\thirdparty\simde "$stage\recomp\gamebuild\include\simde" -Recurse
    Get-ChildItem "$stage\recomp\gamebuild\include\simde" -Recurse -Force | Where-Object { $_.Name -match '^\.git' -or ($_.PSIsContainer -and $_.Name -in 'test', 'docker', '.github') } | Remove-Item -Recurse -Force -Confirm:$false
    Set-Content "$stage\build_game.cmd" -Encoding ascii -Value @(
        '@echo off',
        'rem Builds the game''s own code (recomp\build\nier_game.dll) from your copy of the game in the Nier',
        'rem folder. Setup does this for you; run this after putting the game there by hand, or to build again.',
        'rem It downloads a compiler (llvm-mingw, 191 MB) and deletes it again afterwards.',
        '"%~dp0nier_gamefiles.exe" build "%~dp0."',
        'echo.',
        'pause')
    Copy-Item tools\XenonRecomp\thirdparty\simde\COPYING "$stage\licences\SIMDe.txt"
    # For the Steam Deck (and other Linux with Proton): the script that does there what Setup does on
    # Windows, the launch script, and Microsoft's HLSL compiler, which Proton lacks. Scripts go out with
    # LF line ends whatever this checkout has. The compiler DLL is the copy the Windows SDK provides for
    # shipping with applications (Redist\D3D\x64); it is kept in a folder of its own so that on Windows
    # the game goes on using the system's, and deck_install.py puts it beside nier.exe. Never committed.
    foreach ($script in 'deck_install.py', 'deck-install.sh', 'deck-launch.sh') {
        [IO.File]::WriteAllText("$stage\$script", ((Get-Content "tools\$script" -Raw) -replace "`r`n", "`n"), (New-Object Text.UTF8Encoding $false))
    }
    $redist = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Redist\D3D\x64\d3dcompiler_47.dll'
    if (-not (Test-Path $redist)) { throw "the Windows SDK's redistributable d3dcompiler_47.dll was not found at $redist" }
    if ((Get-AuthenticodeSignature $redist).Status -ne 'Valid') { throw 'd3dcompiler_47.dll is not signed by Microsoft as expected' }
    New-Item -ItemType Directory -Force "$stage\recomp\build\proton" | Out-Null
    Copy-Item $redist "$stage\recomp\build\proton\"
    Copy-Item tools\build\nier_gamefiles.exe "$stage\"
    Copy-Item LICENSE "$stage\LICENSE.txt"
    Set-Content "$stage\VERSION" -Encoding ascii -Value $Version   # for deck_install.py --update: which version an install is
    Copy-Item tools\SDL3\LICENSE.txt "$stage\licences\SDL3.txt"
    Copy-Item tools\FidelityFX\fsr1\license.txt "$stage\licences\AMD-FidelityFX.txt"
    Copy-Item tools\XenonRecomp\LICENSE.md "$stage\licences\XenonRecomp.txt"
    Set-Content "$stage\licences\THIRD-PARTY.txt" -Encoding ascii -Value @(
        'Third-party parts of this package',
        '',
        'XenonRecomp (hedge-dev), the recompiler the port is built with, and the headers',
        '  it supplies to the recompiled code: MIT licence, XenonRecomp.txt.',
        '  https://github.com/hedge-dev/XenonRecomp',
        'SIMDe (recomp\gamebuild\include\simde), headers the recompiled code is built with: MIT',
        '  licence, SIMDe.txt.  https://github.com/simd-everywhere/simde',
        'SDL3 (SDL3.dll), for controllers: zlib licence, SDL3.txt.  https://libsdl.org/',
        'AMD FidelityFX Super Resolution 1 (recomp\build\fsr1) and the FidelityFX SDK',
        '  (amd_fidelityfx_loader_dx12.dll, amd_fidelityfx_upscaler_dx12.dll): MIT',
        '  licence, AMD-FidelityFX.txt.  https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK',
        '',
        'Microsoft Direct3D shader compiler (recomp\build\proton\d3dcompiler_47.dll), used',
        '  under Proton only: redistributed unchanged from the Windows SDK under the SDK''s',
        '  licence terms for its redistributable files. (c) Microsoft Corporation.',
        '',
        'Not in this package: the compiler that builds the game''s code on your machine,',
        'llvm-mingw (LLVM, Apache 2.0 with LLVM exception; mingw-w64). It is downloaded',
        'from https://github.com/mstorsjo/llvm-mingw and deleted again after the build.',
        'Not in this package: NVIDIA Streamline and DLSS. get_dlss fetches them from',
        'NVIDIA under NVIDIA''s own licences, which it keeps beside them.',
        'Not in this package: the game. NieR is the property of Square Enix.')
    Set-Content "$stage\Nier\PUT YOUR GAME HERE.txt" -Encoding ascii -Value @(
        'Your own copy of NieR (Xbox 360) goes in this folder, so that default.xex and the',
        'media folder are here. Setup does this for you; see README.txt for doing it by hand.')
    ((Get-Content tools\release_readme.txt -Raw) -replace '@VERSION@', $Version -replace '@COMMIT@', $hash) | Set-Content "$stage\README.txt" -Encoding ascii

    # Nothing of the game's or NVIDIA's may be in the package.
    $bad = Get-ChildItem $stage -Recurse -File | Where-Object { $_.Name -match '(?i)^(nvngx|sl\.)|\.xex$|\.cpk$|\.sfd$|^settings\.ini$|\.DAT$|^nier_game\.dll$|^ppc_recomp|^ppc_func|switch_tables|^nier\.toml$' }
    if ($bad) { throw "the package holds files it must not: $($bad.Name -join ', ')" }

    $zip = "$root\dist\$name.zip"
    if (Test-Path $zip) { Remove-Item $zip -Force -Confirm:$false }
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    # Entry names with forward slashes: CreateFromDirectory in Windows PowerShell writes backslashes, and such a
    # zip unpacks on Linux (the Steam Deck) as loose files with no folders.
    $archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in Get-ChildItem $stage -Recurse -File) {
            $entry = "$name/" + $file.FullName.Substring($stage.Length + 1).Replace([char]92, [char]47)
            [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    } finally { $archive.Dispose() }
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try { if ($archive.Entries | Where-Object { $_.FullName.Contains([char]92) }) { throw 'the zip has backslashes in its entry names' } } finally { $archive.Dispose() }
    $out = "$root\dist"
    $icon = "$root\tools\icon\nier.ico"   # also in nier.exe, when it is there (compile_ppc.ps1)
    $iconArg = if (Test-Path $icon) { "/DIcon=$icon" } else { "/DNoIcon" }
    & $Iscc /Q "/DVersion=$Version" "/DStage=$stage" "/DOut=$out" $iconArg "/F$name-setup" tools\installer.iss
    if ($LASTEXITCODE -ne 0) { throw 'compiling the installer failed' }
    foreach ($f in $zip, "$out\$name-setup.exe") { "made $f ($([int]((Get-Item $f).Length / 1MB)) MB), sha256 $((Get-FileHash $f -Algorithm SHA256).Hash.ToLower())" }
}
finally {
    if ($stashed) {
        git checkout -- recomp/runtime
        git stash pop | Out-Null
        ninja -C recomp\build | Select-Object -Last 1
    }
}
