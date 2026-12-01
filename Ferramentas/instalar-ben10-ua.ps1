[CmdletBinding()]
param(
    [string]$RuntimePath,
    [string]$DiscRoot,
    [string]$FirmwareRoot,
    [string]$EbootPath,
    [string]$UltimateScriptsPath
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$root = Split-Path -Parent $PSScriptRoot
$previous = Join-Path $root 'Jogar'
$install = Join-Path $root 'Ben 10 UA'
$runtime = Join-Path $install 'runtime'
$launcher = Join-Path $install 'Ben 10 UA.exe'
$source = Join-Path $root 'Ben10_Port/launcher/Ben10Launcher.cs'
$csc = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'

if (!$RuntimePath) { $RuntimePath = Join-Path $root 'Ben10_Workspace/build/Ben10Candidate.exe' }
if (!$DiscRoot) { $DiscRoot = $env:PS3_VFS_ROOT }
if (!$DiscRoot) { $DiscRoot = $root }
if (!$FirmwareRoot) { $FirmwareRoot = Join-Path $previous 'firmware' }
if (!$EbootPath) { $EbootPath = Join-Path $root 'EBOOT.elf' }

function Require-File([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Arquivo ausente: $Path" }
}

function Local-Path([string]$Path) {
    $resolved = [IO.Path]::GetFullPath($Path)
    $prefix = [IO.Path]::GetFullPath($install) + [IO.Path]::DirectorySeparatorChar
    if (!$resolved.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Destino fora da pasta do jogo: $resolved"
    }
    return $resolved
}

function Copy-InitialDirectory([string]$Source, [string]$Destination) {
    $Destination = Local-Path $Destination
    if (Test-Path -LiteralPath $Destination -PathType Container) { return }
    $staging = Local-Path "$Destination.instalando"
    if ((Test-Path -LiteralPath $staging) -and
        ((Get-Item -LiteralPath $staging).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Destino redirecionado: $staging"
    }
    & robocopy.exe $Source $staging /E /COPY:DAT /DCOPY:DA /XJ /R:1 /W:1 /NFL /NDL /NJH /NJS /NP
    if ($LASTEXITCODE -ge 8) { throw "Falha ao copiar $Source (robocopy $LASTEXITCODE)." }
    [IO.Directory]::Move($staging, $Destination)
}

function Install-File([string]$Source, [string]$Destination) {
    $Destination = Local-Path $Destination
    $staging = Local-Path "$Destination.instalando"
    Copy-Item -LiteralPath $Source -Destination $staging -Force
    if ([IO.File]::Exists($Destination)) { [IO.File]::Replace($staging, $Destination, [NullString]::Value) }
    else { [IO.File]::Move($staging, $Destination) }
}

Require-File $RuntimePath
if ($UltimateScriptsPath) { Require-File $UltimateScriptsPath }
Require-File $csc
Require-File $source

$mutex = [Threading.Mutex]::new($false, 'Local\Ben10FullIntroPreview')
$locked = $false
try {
    try { $locked = $mutex.WaitOne(0) }
    catch [Threading.AbandonedMutexException] { $locked = $true }
    if (!$locked) { throw 'Feche o Ben 10 UA antes de instalar a atualização.' }

    foreach ($dir in @($install, $runtime)) {
        $item = New-Item -ItemType Directory -Path $dir -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Destino redirecionado: $dir" }
    }

    $disc = Join-Path $runtime 'PS3_GAME'
    if (!(Test-Path -LiteralPath $disc -PathType Container)) {
        $discSource = Join-Path $DiscRoot 'PS3_GAME'
        Require-File (Join-Path $discSource 'USRDIR/EBOOT.BIN')
        Require-File (Join-Path $discSource 'USRDIR/global/loading.ps3')
        Copy-InitialDirectory $discSource $disc
    }
    $firmware = Join-Path $runtime 'firmware'
    if (!(Test-Path -LiteralPath $firmware -PathType Container)) {
        Require-File (Join-Path $FirmwareRoot 'sys/external/flashMP3.pic')
        Copy-InitialDirectory $FirmwareRoot $firmware
    }
    $elf = Join-Path $runtime 'EBOOT.elf'
    if (!(Test-Path -LiteralPath $elf -PathType Leaf)) {
        Require-File $EbootPath
        Install-File $EbootPath $elf
    }

    foreach ($profile in @('dados', 'dados-cheats')) {
        $profileSource = Join-Path $previous $profile
        if (Test-Path -LiteralPath $profileSource -PathType Container) {
            Copy-InitialDirectory $profileSource (Join-Path $install $profile)
        }
    }
    $graphics = Join-Path $install 'graficos.ini'
    $previousGraphics = Join-Path $previous 'graficos.ini'
    if ((Test-Path -LiteralPath $previousGraphics -PathType Leaf) -and !(Test-Path -LiteralPath $graphics)) {
        Install-File $previousGraphics $graphics
    }

    $launcherBuild = Join-Path $runtime 'Ben 10 UA.launcher-build.exe'
    $compileArgs = @('/nologo', '/optimize+', '/target:winexe', '/platform:x64',
        '/codepage:65001', '/reference:System.Windows.Forms.dll', '/reference:System.Drawing.dll',
        "/out:$launcherBuild", $source)
    & $csc @compileArgs
    if ($LASTEXITCODE -ne 0) { throw "Falha ao compilar o lançador ($LASTEXITCODE)." }

    if ($UltimateScriptsPath) { Install-File $UltimateScriptsPath (Join-Path $runtime 'ultimate-globals.ds') }
    Install-File $RuntimePath (Join-Path $runtime 'Ben10Candidate.exe')
    if ([IO.File]::Exists($launcher)) { [IO.File]::Replace($launcherBuild, $launcher, [NullString]::Value) }
    else { [IO.File]::Move($launcherBuild, $launcher) }
    $check = Start-Process -FilePath $launcher -ArgumentList '--check' -WindowStyle Hidden -PassThru -Wait
    if ($check.ExitCode -ne 0) { throw "A verificação do lançador falhou ($($check.ExitCode))." }
    $launcher
}
finally {
    if ($locked) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
