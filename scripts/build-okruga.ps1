param(
    [string]$QtRoot,
    [string]$VcpkgRoot,
    [string]$JdkRoot = $env:OLAUNCHER_BUILD_JDK,
    [string]$PackUrl = $env:OLAUNCHER_PACK_URL,
    [string]$GitHubRepository = 'zxeinc/OLauncher',
    [string]$PackBranch = 'main',
    [string]$MicrosoftClientId = $env:OLAUNCHER_MSA_CLIENT_ID,
    [string]$ElyClientId = $env:OLAUNCHER_ELY_CLIENT_ID,
    [switch]$Installer,
    [int]$Jobs = 6
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $PackUrl -and $GitHubRepository) {
    if ($GitHubRepository -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$' -or $PackBranch -notmatch '^[A-Za-z0-9_.-]+$') {
        throw 'Use owner/repository and a branch name without slashes for the Okruga pack.'
    }
    $PackUrl = "https://raw.githubusercontent.com/$GitHubRepository/$PackBranch/pack/okruga.json"
}
if (-not $QtRoot) { $QtRoot = Join-Path $repo '.build-tools/qt/6.10.2/msvc2022_64' }
if (-not $VcpkgRoot) { $VcpkgRoot = Join-Path $repo '.build-tools/vcpkg' }
$toolchain = Join-Path $VcpkgRoot 'scripts/buildsystems/vcpkg.cmake'
if (-not (Test-Path -LiteralPath $toolchain)) { throw "vcpkg toolchain not found: $toolchain" }
if (-not (Test-Path -LiteralPath (Join-Path $QtRoot 'bin/windeployqt.exe'))) { throw "Qt SDK not found: $QtRoot" }
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio 2022 C++ Build Tools are required.' }
    Import-Module (Join-Path $vs 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
}

$build = Join-Path $repo 'build'
$install = Join-Path $repo 'install'
$env:PATH = "$(Join-Path $QtRoot 'bin');$env:PATH"
if (-not $JdkRoot) {
    $JdkRoot = (Get-ChildItem (Join-Path $env:ProgramFiles 'Eclipse Adoptium') -Directory -Filter 'jdk-17*' -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending | Select-Object -First 1).FullName
}
$configure = @(
    '-S', $repo, '-B', $build, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_PREFIX_PATH=$QtRoot",
    "-DCMAKE_TOOLCHAIN_FILE=$toolchain", '-DVCPKG_TARGET_TRIPLET=x64-windows', '-DLauncher_BUILD_PLATFORM=windows-x64',
    "-DOkruga_PACK_URL=$PackUrl", "-DLauncher_MSA_CLIENT_ID=$MicrosoftClientId", "-DLauncher_ELY_CLIENT_ID=$ElyClientId"
)
if ($JdkRoot) {
    $env:JAVA_HOME = $JdkRoot
    $configure += @(
        "-DJava_JAVA_EXECUTABLE=$(Join-Path $JdkRoot 'bin/java.exe')",
        "-DJava_JAVAC_EXECUTABLE=$(Join-Path $JdkRoot 'bin/javac.exe')",
        "-DJava_JAR_EXECUTABLE=$(Join-Path $JdkRoot 'bin/jar.exe')"
    )
}
cmake @configure
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build --parallel $Jobs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
ctest --test-dir $build --output-on-failure
if ($LASTEXITCODE) { exit $LASTEXITCODE }

if ($Installer) {
    cmake --install $build --prefix $install
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $nsis = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
    if (-not $nsis) { $nsis = Join-Path ${env:ProgramFiles(x86)} 'NSIS/makensis.exe' }
    Push-Location $install
    try {
        & $nsis -NOCD (Join-Path $build 'program_info/win_install.nsi')
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    } finally {
        Pop-Location
    }
}
