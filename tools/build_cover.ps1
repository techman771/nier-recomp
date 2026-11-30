# Builds recomp\build\nier_game_cover.dll: the game's code with function coverage (debugging; NOTES.md,
# "Function coverage"). Every recompiled function reports its name while NIER_COVER=<first frame>,
# <last frame> has coverage on. Run the game with NIER_GAME_DLL=nier_game_cover.dll to use it.
# Needs llvm-mingw in tools\llvm-mingw and the recompiled sources in recomp\out (compile_ppc.ps1 first).
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$mingw = Get-ChildItem (Join-Path $PSScriptRoot 'llvm-mingw') -Directory | Where-Object { Test-Path (Join-Path $_.FullName 'bin\clang++.exe') } | Select-Object -First 1
if (-not $mingw) { throw 'llvm-mingw was not found in tools\llvm-mingw' }
$gxx = ($mingw.FullName -replace '\\', '/') + '/bin/clang++.exe'
$build = Join-Path $root 'recomp\build_cover'
New-Item -ItemType Directory -Force $build | Out-Null
$x = '../../tools/XenonRecomp'
$ninja = @(
    "rule gamecxx",
    "  command = `"$gxx`" -c -std=c++20 -O3 -march=haswell -mtune=generic -msse4.1 -ffp-contract=on -fno-strict-aliasing -fno-exceptions -fno-rtti -ffunction-sections -fms-volatile -w -I$x/thirdparty/simde -I$x/XenonUtils -I../out -include ../runtime/cover_prologue.h `$in -o `$out",
    "  description = `$in",
    "",
    "rule plain",
    "  command = `"$gxx`" -c -std=c++20 -O2 -w `$in -o `$out",
    "  description = `$in",
    "",
    "rule gamedll",
    "  command = `"$gxx`" -shared -static -Wl,--gc-sections -o `$out @`$out.rsp",
    "  rspfile = `$out.rsp",
    "  rspfile_content = `$in",
    "  description = linking `$out",
    "")
$objects = @()
foreach ($s in (Get-ChildItem (Join-Path $root 'recomp\out') -Filter *.cpp | Select-Object -ExpandProperty Name)) { $ninja += "build game/$s.o: gamecxx ../out/$s | ../runtime/cover_prologue.h"; $objects += "game/$s.o" }
$ninja += "build game/gamelink_dll.cpp.o: gamecxx ../gamedll/gamelink_dll.cpp"; $objects += "game/gamelink_dll.cpp.o"
$ninja += "build game/cover_dll.cpp.o: plain ../../tools/cover_dll.cpp"; $objects += "game/cover_dll.cpp.o"
$ninja += "build nier_game_cover.dll: gamedll $($objects -join ' ')"
Set-Content -Encoding ascii (Join-Path $build 'build.ninja') $ninja
Get-ChildItem $build -Filter *.obj -ErrorAction SilentlyContinue | Remove-Item -Force -Confirm:$false   # objects of the build before the game's code became a DLL
ninja -C $build | Select-Object -Last 1
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item (Join-Path $build 'nier_game_cover.dll') (Join-Path $root 'recomp\build') -Force
"made recomp\build\nier_game_cover.dll"
