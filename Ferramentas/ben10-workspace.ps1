[CmdletBinding()]
param(
    [ValidateSet('Check', 'Configure', 'Build', 'InspectElf', 'ImportGhidra', 'InspectFunction', 'TestRust', 'InspectFrame', 'AnalyzePacing', 'AnalyzeBink')]
    [string]$Action = 'Check',
    [ValidatePattern('^(?:0[xX])?[0-9a-fA-F]{1,8}$')]
    [string]$Address,
    [string[]]$Capture,
    [string]$Trace,
    [uint32]$MinimumDraws = 920,
    [string]$RuntimeOutputDirectory,
    [string]$BinkElf,
    [switch]$FmodBlocks,
    [bool]$UseViewport = $false,
    [bool]$UsePsoCache = $false
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$local = Join-Path $root 'Ben10_Workspace'
$tools = Join-Path $local 'tools'
$elf = Join-Path $root 'EBOOT.elf'
$launcher = Join-Path $root 'Ben 10 UA/Ben 10 UA.exe'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$clang = Join-Path $tools 'llvm/bin/clang-cl.exe'
$linker = Join-Path $tools 'llvm/bin/lld-link.exe'
$ghidra = Join-Path $tools 'ghidra_12.2_PUBLIC/support/analyzeHeadless.bat'
$jdk = Join-Path $tools 'jdk-25.0.5.1+2'
$java = Join-Path $jdk 'bin/java.exe'
$presentMon = Join-Path $tools 'PresentMon-2.6.0-x64.exe'
$rustTools = Join-Path $tools 'rust'
$cargo = Join-Path $rustTools 'cargo/bin/cargo.exe'
$python = (Get-Command python.exe -CommandType Application -ErrorAction SilentlyContinue |
    Select-Object -First 1).Source

if (Test-Path -LiteralPath $vswhere) {
    $visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
if ($visualStudio) {
    $vsToolRoot = Join-Path $visualStudio 'Common7/IDE/CommonExtensions/Microsoft/CMake'
    $cmake = Join-Path $vsToolRoot 'CMake/bin/cmake.exe'
    $ninja = Join-Path $vsToolRoot 'Ninja/ninja.exe'
}

function Require-File($Path, $Name) {
    if (!$Path -or !(Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Name not found at '$Path'. See LEIA-ME.md."
    }
}

function Invoke-Checked($Executable, $Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$(Split-Path -Leaf $Executable) exited with code $LASTEXITCODE."
    }
}

if ($Action -eq 'Check') {
    $files = [ordered]@{
        'Python' = $python
        'CMake' = $cmake
        'Ninja' = $ninja
        'Clang' = $clang
        'LLD' = $linker
        'Java' = $java
        'Ghidra Headless' = $ghidra
        'PresentMon' = $presentMon
        'Launcher' = $launcher
        'Runtime' = (Join-Path $root 'Ben 10 UA/runtime/Ben10Candidate.exe')
        'PPU ELF' = $elf
        'Lifted PPU' = (Join-Path $root 'Ben10_Port/recompiled/ppu_recomp.h')
    }
    $missing = @()
    foreach ($file in $files.GetEnumerator()) {
        if ($file.Value -and (Test-Path -LiteralPath $file.Value -PathType Leaf)) {
            "[OK] $($file.Key) - $($file.Value)"
        } else {
            "[MISSING] $($file.Key)"
            $missing += $file.Key
        }
    }
    foreach ($tool in @($python, $cmake, $ninja, $clang)) {
        if ($tool -and (Test-Path -LiteralPath $tool)) {
            Invoke-Checked $tool @('--version') | Select-Object -First 1
        }
    }
    if ($missing) {
        throw "Missing workspace components: $($missing -join ', ')."
    }
    return
}

if ($Action -in 'TestRust', 'InspectFrame', 'AnalyzePacing', 'AnalyzeBink') {
    Require-File $cargo 'Cargo'
    $manifest = Join-Path $root 'Ben10_Port/rust/Cargo.toml'
    $devShell = Join-Path $visualStudio 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll'
    Require-File $devShell 'Visual Studio Developer Shell'
    Import-Module $devShell
    Enter-VsDevShell -VsInstallPath $visualStudio -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
    $originalCargo = $env:CARGO_HOME
    $originalRustup = $env:RUSTUP_HOME
    try {
        $env:CARGO_HOME = Join-Path $rustTools 'cargo'
        $env:RUSTUP_HOME = Join-Path $rustTools 'toolchains'
        if ($Action -eq 'TestRust') {
            Invoke-Checked $cargo @('test', '--locked', '--offline', '--manifest-path', $manifest)
        } elseif ($Action -eq 'AnalyzePacing') {
            if (!$Trace) { throw 'Provide a -Trace present.csv file.' }
            $tracePath = (Resolve-Path -LiteralPath $Trace).ProviderPath
            Invoke-Checked $cargo @('run', '--locked', '--offline', '--quiet', '--manifest-path',
                $manifest, '--', 'pacing', $tracePath, "$MinimumDraws")
        } elseif ($Action -eq 'AnalyzeBink') {
            if (!$Trace) { throw 'Provide a -Trace stderr.log file.' }
            $tracePath = (Resolve-Path -LiteralPath $Trace).ProviderPath
            Invoke-Checked $cargo @('run', '--locked', '--offline', '--quiet', '--manifest-path',
                $manifest, '--', 'bink', $tracePath)
        } else {
            if (!$Capture) { throw 'Provide at least one -Capture directory.' }
            $resolvedCaptures = @($Capture | ForEach-Object { (Resolve-Path -LiteralPath $_).ProviderPath })
            Invoke-Checked $cargo (@('run', '--locked', '--offline', '--quiet', '--manifest-path', $manifest, '--') + $resolvedCaptures)
        }
    } finally {
        $env:CARGO_HOME = $originalCargo
        $env:RUSTUP_HOME = $originalRustup
    }
    return
}

if ($Action -in 'Configure', 'Build') {
    Require-File $python 'Python'
    Require-File $cmake 'CMake'
    Require-File $ninja 'Ninja'
    Require-File $clang 'Clang'
    Require-File $linker 'LLD'
    Require-File $elf 'PPU ELF'
    Require-File (Join-Path $root 'Ben10_Port/recompiled/ppu_recomp.h') 'Lifted PPU header'
    $devShell = Join-Path $visualStudio 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll'
    Require-File $devShell 'Visual Studio Developer Shell'
    Import-Module $devShell
    Enter-VsDevShell -VsInstallPath $visualStudio -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
    $build = Join-Path $local 'build'
    $runtimeOutput = if ($RuntimeOutputDirectory) {
        $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($RuntimeOutputDirectory)
    } else {
        $build
    }
    $cmakeArgs = @(
        '-S', (Join-Path $root 'Ben10_Port'), '-B', $build, '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_MAKE_PROGRAM=$ninja",
        "-DCMAKE_C_COMPILER=$clang", "-DCMAKE_CXX_COMPILER=$clang",
        "-DCMAKE_LINKER=$linker", "-DPython3_EXECUTABLE=$python",
        "-DBEN10_RUNTIME_OUTPUT_DIRECTORY=$runtimeOutput",
        "-DBEN10_BINK_ELF=$(if ($BinkElf) { (Resolve-Path -LiteralPath $BinkElf).Path })",
        "-DBEN10_FMOD_BLOCKS=$(if ($FmodBlocks) {'ON'} else {'OFF'})",
        "-DUSE_VIEWPORT=$(if ($UseViewport) {'ON'} else {'OFF'})",
        "-DUSE_PSO_CACHE=$(if ($UsePsoCache) {'ON'} else {'OFF'})",
        '-DCMAKE_CXX_FLAGS_RELEASE=/Od /DNDEBUG',
        '-DPS3RECOMP_BUILD_TESTS=OFF', '-DPS3RECOMP_FFMPEG_RUNTIME=OFF', '-DPS3RECOMP_RSX_VULKAN=OFF'
    )
    Invoke-Checked $cmake $cmakeArgs
    if ($Action -eq 'Build') {
        Invoke-Checked $cmake @('--build', $build, '--target', 'MyGameRecomp', '--parallel', '2')
        "Candidate: $(Join-Path $runtimeOutput 'Ben10Candidate.exe')"
    }
    return
}

Require-File $elf 'PPU ELF'
if ($Action -eq 'InspectElf') {
    Require-File $python 'Python'
    Invoke-Checked $python @((Join-Path $PSScriptRoot 'ben10_elf_port_prep.py'), $elf,
        '--out', (Join-Path $local 'elf'))
    return
}

Require-File $java 'Java 25'
Require-File $ghidra 'Ghidra Headless'
$analysis = Join-Path $local 'ghidra'
$null = New-Item -ItemType Directory -Path $analysis -Force
$hash = (Get-FileHash -LiteralPath $elf -Algorithm SHA256).Hash.Substring(0, 16).ToLowerInvariant()
$projectName = "Ben10-PPU-$hash"
$projectFile = Join-Path $analysis "$projectName.gpr"
$log = Join-Path $analysis "$projectName.log"
$imported = (Test-Path -LiteralPath $projectFile) -and
    (Test-Path -LiteralPath $log) -and
    (Select-String -LiteralPath $log -Pattern 'IMPORT SUCCEEDED' -Quiet)
if ($Action -eq 'ImportGhidra' -and $imported) {
    "Existing Ghidra project: $projectFile"
    return
}
if ($Action -eq 'ImportGhidra' -and (Test-Path -LiteralPath $projectFile)) {
    throw "Incomplete Ghidra project: $projectFile. Check $log and move the project aside before retrying."
}
if ($Action -eq 'InspectFunction' -and (!$imported -or !$Address)) {
    throw 'Run ImportGhidra first and provide -Address as a hexadecimal guest address.'
}

$originalJava = $env:JAVA_HOME
try {
    $env:JAVA_HOME = $jdk
    if ($Action -eq 'InspectFunction') {
        $name = 'function-{0}-{1}' -f ($Address -replace '^0x', ''), (Get-Date -Format 'yyyyMMdd-HHmmss-fff')
        $output = Join-Path $analysis "$name.txt"
        $report = Join-Path $analysis "$name.log"
        $scripts = Join-Path $PSScriptRoot 'ghidra'
        Invoke-Checked $ghidra @($analysis, $projectName, '-process', 'EBOOT.elf',
            '-noanalysis', '-readOnly', '-max-cpu', '2', '-scriptPath', $scripts,
            '-postScript', 'DescribeFunction.java', $Address, $output, '-log', $report)
        if (!(Test-Path -LiteralPath $output -PathType Leaf)) {
            throw "Ghidra did not export the requested function. See $report."
        }
        Get-Content -LiteralPath $output
        return
    }
    Invoke-Checked $ghidra @($analysis, $projectName, '-import', $elf,
        '-processor', 'PowerPC:BE:64:A2ALT-32addr', '-noanalysis', '-max-cpu', '2', '-log', $log)
    Require-File $projectFile 'Ghidra project'
    if (!(Select-String -LiteralPath $log -Pattern 'IMPORT SUCCEEDED' -Quiet)) {
        throw "Ghidra did not confirm the import. See $log."
    }
    "Ghidra project: $projectFile"
} finally {
    $env:JAVA_HOME = $originalJava
}
