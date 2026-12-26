# Create a fresh root sharing only the asset directories. For testing, let
# run_private_desktop_test.ps1 install and restore its DLL. For a playable
# copy, pass -TheaterDll to put the chosen build in the new root directly.
param(
    [Parameter(Mandatory=$true)][string]$Destination,
    [string]$Source = 'D:\Games\coldwar',
    [string]$TheaterDll
)

$ErrorActionPreference = 'Stop'
$Source = (Resolve-Path -LiteralPath $Source).ProviderPath
$Destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if ((Test-Path -LiteralPath $Destination) -or
    $Destination.StartsWith("$Source\", [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Choose a new directory outside the installed game.'
}
foreach ($file in 'BlackOpsColdWar.exe','powrprof.dll','Data','BlizzardBrowser') {
    if (!(Test-Path -LiteralPath (Join-Path $Source $file))) { throw "Missing $file in $Source" }
}
if ($TheaterDll) {
    $TheaterDll = (Resolve-Path -LiteralPath $TheaterDll).ProviderPath
    if (!(Test-Path -LiteralPath $TheaterDll -PathType Leaf)) { throw 'Expected a Theater DLL file.' }
}
# The app-local 14.24 mutex implementation is incompatible with the installed
# Discord game SDK at exit. Use the current system VC++ redistributable here.
foreach ($file in 'msvcp140.dll','vcruntime140.dll','vcruntime140_1.dll') {
    $version = (Get-Item -LiteralPath "$env:SystemRoot\System32\$file").VersionInfo
    if ($version.FileVersionRaw -lt [version]'14.40') {
        throw "Need the x64 Visual C++ 14.40 or newer redistributable ($file)."
    }
}
New-Item -Path $Destination -ItemType Directory | Out-Null
foreach ($dir in 'Data','BlizzardBrowser') {
    New-Item -Path "$Destination\$dir" -ItemType Junction -Target "$Source\$dir" | Out-Null
}
foreach ($dir in 'loaded','plugins','.battle.net','demos') {
    if (Test-Path -LiteralPath "$Source\$dir") {
        Copy-Item -LiteralPath "$Source\$dir" -Destination "$Destination\$dir" -Recurse -Force
    }
}
Get-ChildItem -LiteralPath $Source -File -Force | Where-Object {
    ($_.Extension -eq '.dll' -and $_.Name -notmatch '^(msvcp140|vcruntime140(_1)?)\.dll$') -or
    $_.Name -in @('BlackOpsColdWar.exe','.build.info','.patch.result','.product.db','Launcher.db','game.icn')
} | ForEach-Object {
    $copy = Join-Path $Destination $_.Name
    $inputFile = if ($TheaterDll -and $_.Name -eq 'powrprof.dll') { $TheaterDll } else { $_.FullName }
    Copy-Item -LiteralPath $inputFile -Destination $copy
    if ((Get-FileHash -LiteralPath $inputFile).Hash -ne (Get-FileHash -LiteralPath $copy).Hash) {
        throw "Copy failed: $($_.Name)"
    }
}
"GameDirectory=$Destination"
