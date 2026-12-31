# Use the public SDK from the official OpenMW 0.52 MSVC package.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Set-Location "$PSScriptRoot/.."
New-Item -ItemType Directory -Force target/plugin | Out-Null
$url = 'https://github.com/OpenMW/openmw-deps-build/releases/download/2026-11-05/vcpkg-x64-windows-2022-2026-11-05.7z'
$expected = '3764d7aa7b74365199fcc2c1716413d7bf88533cf9abc38a274873d85b6ccde01a82c15ee48fc46eb0138f7077e7a02bbe5d356301a10d4052b42f03b9d2c82a'
curl.exe -fsSL --retry 3 --proto '=https' -o target/sdk.7z $url
if ((Get-FileHash target/sdk.7z -Algorithm SHA512).Hash -ne $expected) {
    throw 'OpenMW SDK checksum mismatch'
}
7z x -y -bso0 -otarget/sdk target/sdk.7z
$sdk = "$PWD/target/sdk/installed/x64-windows".Replace('\','/')
$header = @(Get-ChildItem "$sdk/include" -Recurse -Filter MyGUI_PluginManager.h)
$lib = @(Get-ChildItem "$sdk/lib" -Filter MyGUIEngine.lib)
if ($header.Count -ne 1 -or $lib.Count -ne 1) { throw 'Expected the MyGUI 3.4.3 plugin SDK' }
rustc --version
cargo build --locked --release --bin omwse
python -B scripts/test_launcher.py target/release/omwse.exe
Copy-Item target/release/omwse.exe target/plugin/OMWSE.exe
rustc --edition 2024 --test native/bridge.rs -o target/test_bridge.exe
./target/test_bridge.exe
rustc --edition 2024 --crate-type staticlib -C panic=abort -O native/bridge.rs -o target/bridge.lib
$engine = @(Get-ChildItem "$sdk/bin" -Recurse -Filter 'MyGUIEngine*.dll')
$engine | ForEach-Object { Write-Host $_.FullName }
if ($engine.Count -ne 1) { throw 'Expected a unique shared MyGUI engine' }
$hash = (Get-FileHash $engine[0].FullName -Algorithm SHA256).Hash
if ($hash -ne '897acbf24b2763123f86fd67bca5d1fd2fcb5fc7bab8fc77ae9431f90c0376fe') {
    throw 'SDK library differs from the verified Windows release'
}
$mygui = 'dae9ac4be5a09e672bec509b1a8552b107c40214'
if (-not (Test-Path target/mygui/.git)) {
    git -c core.autocrlf=false clone --depth=1 --branch MyGUI3.4.3 https://github.com/MyGUI/mygui.git target/mygui
}
if ((git -C target/mygui rev-parse HEAD) -ne $mygui -or (git -C target/mygui status --porcelain)) {
    throw 'Expected a clean checkout of the pinned MyGUI revision'
}
python -B scripts/integrate_mygui.py target/mygui/MyGUIEngine/src/MyGUI_Gui.cpp target/embed/MyGUI_Gui.cpp
$exports = dumpbin /nologo /exports $engine[0].FullName
$init = @($exports | Select-String -SimpleMatch '?initialise@Gui@MyGUI@@')
if ($init.Count -notin 1,2) { throw 'Unexpected MyGUI public API' }
$noObsolete = if ($init.Count -eq 1) { 'ON' } else { 'OFF' }
Write-Host "Stock MyGUI: MYGUI_DONT_USE_OBSOLETE=$noObsolete"
$workspace = $PWD.Path.Replace('\','/')
cmake -S native -B target/embed -G Ninja -DCMAKE_BUILD_TYPE=Release `
    "-DMYGUI_ROOT=$workspace/target/mygui" "-DMYGUI_HEADERS=$($header[0].Directory.FullName.Replace('\','/'))" `
    "-DSDK=$sdk" "-DBRIDGE=$workspace/target/bridge.lib" "-DOUTPUT=$workspace/target/plugin" `
    "-DOMWSE_NO_OBSOLETE=$noObsolete"
cmake --build target/embed --parallel 4
foreach ($variant in @('production','trial')) {
    $binary = "target/plugin/$variant/MyGUIEngine.dll"
    dumpbin /nologo /dependents $binary
    $public = dumpbin /nologo /exports $binary
    foreach ($symbol in @('?initialise@Gui@MyGUI@@','?shutdown@Gui@MyGUI@@','?frameEvent@Gui@MyGUI@@')) {
        if (-not ($public | Select-String -SimpleMatch $symbol)) { throw "Missing $symbol" }
    }
}
"revision=$env:GITHUB_SHA", "MyGUIEngine.dll=$hash", "sdk=$url", "mygui=$mygui", "dynamic_plugins=disabled" | Set-Content target/plugin/versions.txt -Encoding ascii
Copy-Item LICENSE target/plugin/
Copy-Item target/mygui/COPYING.MIT target/plugin/MyGUI-LICENSE.txt
$base = (Resolve-Path target/plugin).Path
Get-ChildItem target/plugin -File -Recurse | Where-Object Name -ne 'SHA256SUMS' | ForEach-Object {
    $relative = [IO.Path]::GetRelativePath($base, $_.FullName).Replace('\','/')
    "$((Get-FileHash $_.FullName -Algorithm SHA256).Hash)  $relative"
} | Set-Content target/plugin/SHA256SUMS -Encoding ascii
