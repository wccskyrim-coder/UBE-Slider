[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$BuiltBodyDirectory,

    [string]$BuildDirectory = (Join-Path $PSScriptRoot "build\RelWithDebInfo"),

    [string]$GtBodySlideRoot = "F:\MO2\mods\GT Softbody\CalienteTools\BodySlide",

    [string]$ConversionReferenceRoot = "F:\MO2\mods\Conversion references with feet reference fix\CalienteTools\Bodyslide",

    [string]$UbeBodySlideRoot = "F:\MO2\mods\UBE 2.0 U. 0.7\CalienteTools\Bodyslide",

    [string]$LogDirectory = (Join-Path ([System.IO.Path]::GetTempPath()) "UBE-Slider\SoftbodyAudit")
)

$ErrorActionPreference = "Stop"

$cli = Join-Path $BuildDirectory "ubeconv-cli.exe"
$body0 = Join-Path $BuiltBodyDirectory "femalebody_tangent_0.nif"
$body1 = Join-Path $BuiltBodyDirectory "femalebody_tangent_1.nif"
$bodyTri = Join-Path $BuiltBodyDirectory "femalebody_tangent.tri"

$requiredPaths = @(
    @{ Path = $cli; Label = "ubeconv-cli.exe" },
    @{ Path = $GtBodySlideRoot; Label = "GT Softbody BodySlide root" },
    @{ Path = $ConversionReferenceRoot; Label = "3BA-to-UBE conversion reference root" },
    @{ Path = $UbeBodySlideRoot; Label = "UBE BodySlide root" },
    @{ Path = $body0; Label = "built weight-0 body NIF" },
    @{ Path = $body1; Label = "built weight-1 body NIF" },
    @{ Path = $bodyTri; Label = "built body TRI" }
)

foreach ($item in $requiredPaths) {
    if (-not (Test-Path -LiteralPath $item.Path)) {
        throw "Missing $($item.Label): $($item.Path)"
    }
}

$roots = @(
    $GtBodySlideRoot,
    $ConversionReferenceRoot,
    $UbeBodySlideRoot
)

$cliArgs = @("softbody-audit")
foreach ($root in $roots) {
    $cliArgs += @("--root", $root)
}
$cliArgs += @(
    "--built0", $body0,
    "--built1", $body1,
    "--builtTri", $bodyTri
)

if (-not (Test-Path -LiteralPath $LogDirectory)) {
    New-Item -ItemType Directory -Path $LogDirectory -Force | Out-Null
}

$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$suffix = [Guid]::NewGuid().ToString("N").Substring(0, 8)
$logPath = Join-Path $LogDirectory "softbody-audit-$stamp-$suffix.log"

Write-Host "GT Softbody UBE-Necoco asset audit"
Write-Host "CLI:       $cli"
Write-Host "Built body directory: $BuiltBodyDirectory"
Write-Host "Log:       $logPath"
Write-Host ""
Write-Host "This audit reads the supplied assets and built outputs. It does not convert or overwrite NIF/TRI files."
Write-Host ""

$output = & $cli @cliArgs 2>&1
$exitCode = $LASTEXITCODE
$outputText = ($output | ForEach-Object { [string]$_ }) -join [Environment]::NewLine
[System.IO.File]::WriteAllText(
    $logPath,
    $outputText + [Environment]::NewLine,
    [System.Text.UTF8Encoding]::new($false)
)

foreach ($line in $output) {
    Write-Host ([string]$line)
}

Write-Host ""
Write-Host "Audit log: $logPath"
Write-Host "CLI exit code: $exitCode"

if ($exitCode -ne 0) {
    Write-Error "GT Softbody asset audit failed with exit code $exitCode. Review the log before proceeding."
    exit $exitCode
}

Write-Host "GT Softbody asset audit passed."
exit 0
