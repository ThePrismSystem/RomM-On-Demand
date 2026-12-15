param(
    [Parameter(Mandatory = $true)][ValidateSet('x86', 'amd64', 'arm64')][string]$Architecture,
    [Parameter(Mandatory = $true)][ValidateSet('amd64', 'arm64')][string]$HostArchitecture
)
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$range = if ($HostArchitecture -eq 'arm64') { '[18.0,19.0)' } else { '[17.0,18.0)' }
$install = & $vswhere -latest -products '*' -version $range -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $install) {
    throw "Visual Studio $range was not found."
}
$before = @{}
Get-ChildItem Env: | ForEach-Object { $before[$_.Name] = $_.Value }
& "$install\Common7\Tools\Launch-VsDevShell.ps1" -Arch $Architecture -HostArch $HostArchitecture -SkipAutomaticLocation
$compiler = Get-Command cl.exe -CommandType Application | Select-Object -First 1
if (-not $compiler) { throw "Visual Studio did not configure the $Architecture C++ compiler." }
Write-Host "Visual Studio installation: $install"
Write-Host "MSVC executable: $($compiler.Source)"

Get-ChildItem Env: | Where-Object {
    $_.Name -ne 'Path' -and $before[$_.Name] -cne $_.Value
} | ForEach-Object {
    "$($_.Name)=$($_.Value)" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
}
$previousPath = $before['Path'] -split ';'
$env:Path -split ';' | Where-Object { $_ -and $_ -notin $previousPath } |
    Out-File -FilePath $env:GITHUB_PATH -Encoding utf8 -Append
