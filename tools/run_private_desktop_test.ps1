param(
    [Parameter(Mandatory=$true)][string]$Dll,
    [Parameter(Mandatory=$true)][string]$ExpectedHash,
    [Parameter(Mandatory=$true)][string]$TestScript,
    [Parameter(Mandatory=$true)][string]$BackupName,
    [string]$GameDirectory = 'D:\Games\coldwar',
    [string]$DesktopHelper = 'E:\Projects\CSRM\Multiplayer\tests\window_input.py',
    [ValidateSet('mp','zm')][string]$Mode,
    [string]$Demo,
    [ValidateSet('replay','transport','finish','camera','shortcuts','timeline','visuals','hud','killfeed','oneshot','roster','all')][string]$Suite = 'replay'
)

$ErrorActionPreference = 'Stop'
$GameDirectory = (Resolve-Path -LiteralPath $GameDirectory).ProviderPath
$installed = Join-Path $GameDirectory 'powrprof.dll'
$logPath = Join-Path $GameDirectory 'log.txt'
$env:CWHOOK_OFFSCREEN_GAME_DIR = $GameDirectory
$backup = Join-Path 'D:\Games\coldwar_work' $BackupName
$lock = 'E:\LOCK.md'
if ($Mode) {
    if ($Suite -eq 'roster' -and ($Demo -or $Mode -ne 'mp')) { throw 'Roster requires a new local MP lobby' }
    if ($Suite -eq 'oneshot' -and $Demo) { throw 'One-shot recording requires a new local match' }
    if ($Suite -eq 'finish' -and !$Demo) { throw 'Finish requires a recording' }
    if ($Suite -eq 'killfeed' -and (!$Demo -or $Mode -ne 'mp')) { throw 'Killfeed requires an MP demo with eliminations' }
    $env:CWHOOK_OFFSCREEN_DELTAS = '1'
    $env:CWHOOK_OFFSCREEN_MATCH = $Mode
    $env:CWHOOK_OFFSCREEN_DEMO = $Demo
    $env:CWHOOK_OFFSCREEN_NATIVE_PLAY = if ($Demo) { '1' } else { '0' }
    $env:CWHOOK_OFFSCREEN_SUITE = $Suite
}
if (Get-Process BlackOpsColdWar -ErrorAction SilentlyContinue) { throw 'Cold War already running' }
if ((Test-Path $backup) -or (Test-Path "$backup.log.txt")) { throw "Backup exists: $backup" }
if ((Get-FileHash $Dll).Hash -ne $ExpectedHash) { throw 'Test DLL hash mismatch' }
$python = 'C:\Users\user\AppData\Local\Programs\Python\Python311\python.exe'
$desktop = (Resolve-Path -LiteralPath $DesktopHelper).ProviderPath
$savedHash = (Get-FileHash $installed).Hash
$claimed = $false
$result = 1
try {
    $stream = [System.IO.File]::Open($lock, 'Open', 'ReadWrite', 'None')
    try {
        $reader = [System.IO.StreamReader]::new($stream, [System.Text.Encoding]::UTF8, $true, 1024, $true)
        if (-not [string]::IsNullOrWhiteSpace($reader.ReadToEnd())) { throw 'Cold War lock is owned' }
        $stream.SetLength(0)
        $writer = [System.IO.StreamWriter]::new($stream, [System.Text.UTF8Encoding]::new($false), 1024, $true)
        $writer.Write('COLDWAR')
        $writer.Flush()
        $stream.Flush($true)
        $claimed = $true
    } finally { $stream.Dispose() }
    Copy-Item $installed $backup -ErrorAction Stop
    if ((Get-FileHash $backup).Hash -ne $savedHash) { throw 'Backup verification failed' }
    if (Test-Path $logPath) {
        Copy-Item $logPath "$backup.log.txt" -ErrorAction Stop
    }
    Copy-Item $Dll $installed -Force -ErrorAction Stop
    if ((Get-FileHash $installed).Hash -ne $ExpectedHash) { throw 'Test install verification failed' }
    & $python $desktop $TestScript
    $result = $LASTEXITCODE
    "private_desktop_test_exit=$result"
} finally {
    if ($claimed) {
        Get-Process BlackOpsColdWar -ErrorAction SilentlyContinue | Wait-Process -Timeout 12 -ErrorAction SilentlyContinue
        if (Get-Process BlackOpsColdWar -ErrorAction SilentlyContinue) {
            throw 'Cold War remains running: DLL and lock retained for recovery'
        }
        if ((Get-FileHash $installed).Hash -eq $ExpectedHash -and (Test-Path $backup)) {
            if ((Get-FileHash $backup).Hash -ne $savedHash) { throw 'Backup changed; lock retained' }
            Copy-Item $backup $installed -Force -ErrorAction Stop
        }
        if ((Get-FileHash $installed).Hash -ne $savedHash) {
            throw 'Installed DLL does not match preserved original; lock retained'
        }
        $stream = [System.IO.File]::Open($lock, 'Open', 'ReadWrite', 'None')
        try {
            $reader = [System.IO.StreamReader]::new($stream, [System.Text.Encoding]::UTF8, $true, 1024, $true)
            if ($reader.ReadToEnd().Trim() -ne 'COLDWAR') { throw 'Lock owner changed' }
            $stream.SetLength(0)
            $stream.Flush($true)
        } finally { $stream.Dispose() }
        "installed_restored_sha256=$((Get-FileHash $installed).Hash)"
        'lock_released'
    }
}
exit $result
