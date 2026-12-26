param(
    [Parameter(Mandatory=$true)][string]$Dll,
    [Parameter(Mandatory=$true)][string]$ExpectedHash,
    [Parameter(Mandatory=$true)][string]$TestScript,
    [Parameter(Mandatory=$true)][string]$BackupName
)

$ErrorActionPreference = 'Stop'
$installed = 'D:\Games\coldwar\powrprof.dll'
$backup = Join-Path 'D:\Games\coldwar_work' $BackupName
$logBackup = Join-Path 'D:\Games\coldwar_work' ($BackupName + '.log.txt')
$lock = 'E:\LOCK.md'
if (Get-Process BlackOpsColdWar -ErrorAction SilentlyContinue) { throw 'Cold War already running' }
if ((Test-Path $backup) -or (Test-Path $logBackup)) { throw 'Backup name already exists' }
if ((Get-FileHash $Dll).Hash -ne $ExpectedHash) { throw 'Test DLL hash mismatch' }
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
    if (Test-Path 'D:\Games\coldwar\log.txt') {
        Copy-Item 'D:\Games\coldwar\log.txt' $logBackup -ErrorAction Stop
    }
    Copy-Item $Dll $installed -Force -ErrorAction Stop
    if ((Get-FileHash $installed).Hash -ne $ExpectedHash) { throw 'Test install verification failed' }
    # The test script is responsible for launching the game on its chosen desktop.
    & 'C:\Users\user\AppData\Local\Programs\Python\Python311\python.exe' $TestScript
    $result = $LASTEXITCODE
    "foreground_test_exit=$result"
} finally {
    if ($claimed) {
        $exiting = Get-Process BlackOpsColdWar -ErrorAction SilentlyContinue
        if ($exiting) {
            # The launcher can report its own PID closed just before the
            # game process tree finishes releasing the test DLL.
            Wait-Process -Id $exiting.Id -Timeout 12 -ErrorAction SilentlyContinue
        }
        if (Get-Process BlackOpsColdWar -ErrorAction SilentlyContinue) {
            throw 'Cold War remains running: DLL and lock retained for recovery'
        }
        if ((Get-FileHash $installed).Hash -eq $ExpectedHash -and (Test-Path $backup)) {
            if ((Get-FileHash -LiteralPath $backup).Hash -ne $savedHash) {
                throw 'Preserved backup no longer matches the original DLL; lock retained'
            }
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
