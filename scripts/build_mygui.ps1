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
$sdk = "$PWD/target/sdk/installed/x64-windows"
$header = @(Get-ChildItem "$sdk/include" -Recurse -Filter MyGUI_PluginManager.h)
$lib = @(Get-ChildItem "$sdk/lib" -Filter MyGUIEngine.lib)
if ($header.Count -ne 1 -or $lib.Count -ne 1) { throw 'Expected the MyGUI 3.4.3 plugin SDK' }
rustc --version
rustc --edition 2024 --test native/bridge.rs -o target/test_bridge.exe
./target/test_bridge.exe
rustc --edition 2024 --crate-type staticlib -C panic=abort -O native/bridge.rs -o target/bridge.lib
foreach ($build in @('OMWSE', 'OMWSETrial')) {
    $defines = @()
    if ($build -eq 'OMWSETrial') { $defines += '/DOMWSE_TEST' }
    cl.exe /nologo /std:c++20 /EHsc /O2 /MD /LD /utf-8 /DNDEBUG /DNOMINMAX /DMYGUI_BUILD_DLL @defines "/I$($header[0].DirectoryName)" "/I$sdk/include" native/plugin.cpp /Fotarget/plugin.obj /link "/OUT:target/plugin/$build.dll" "/IMPLIB:target/$build.lib" $lib[0].FullName target/bridge.lib advapi32.lib bcrypt.lib ntdll.lib userenv.lib ws2_32.lib kernel32.lib synchronization.lib
}
$engine = @(Get-ChildItem "$sdk/bin" -Recurse -Filter 'MyGUIEngine*.dll')
$engine | ForEach-Object { Write-Host $_.FullName }
if ($engine.Count -ne 1) { throw 'Expected a unique shared MyGUI engine' }
$hash = (Get-FileHash $engine[0].FullName -Algorithm SHA256).Hash
dumpbin /dependents target/plugin/OMWSETrial.dll
dumpbin /exports target/plugin/OMWSETrial.dll
"revision=$env:GITHUB_SHA", "MyGUIEngine.dll=$hash", "sdk=$url" | Set-Content target/plugin/versions.txt -Encoding ascii
Copy-Item LICENSE target/plugin/
Get-ChildItem target/plugin -File | Get-FileHash -Algorithm SHA256 | ForEach-Object {
    "$($_.Hash)  $(Split-Path $_.Path -Leaf)"
} | Set-Content target/checksums -Encoding ascii
Move-Item -Force target/checksums target/plugin/SHA256SUMS
