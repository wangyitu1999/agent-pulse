param(
    [string]$Version = "1.0.0",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root

try {
    if (-not $SkipBuild) {
        Write-Host "[Package] Building Release x64..."
        taskkill /F /IM AgentPulse.exe 2>$null | Out-Null
        Start-Sleep -Milliseconds 200
        cmd /c "`"$root\build.bat`""
        if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE" }
    }

    $exePath = Join-Path $root "bin\AgentPulse.exe"
    if (-not (Test-Path $exePath)) {
        throw "Missing executable: $exePath"
    }

    $distDir = Join-Path $root "dist"
    $stageDir = Join-Path $distDir "AgentPulse-v$Version-windows-x64"
    $zipPath = Join-Path $distDir "AgentPulse-v$Version-windows-x64.zip"
    $shaPath = Join-Path $distDir "SHA256SUMS.txt"

    if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
    if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
    New-Item -ItemType Directory -Path $stageDir -Force | Out-Null

    Copy-Item $exePath -Destination (Join-Path $stageDir "AgentPulse.exe")
    Copy-Item (Join-Path $root "README.md") -Destination (Join-Path $stageDir "README.md")
    if (Test-Path (Join-Path $root "README.zh-CN.md")) {
        Copy-Item (Join-Path $root "README.zh-CN.md") -Destination (Join-Path $stageDir "README.zh-CN.md")
    }
    Copy-Item (Join-Path $root "LICENSE") -Destination (Join-Path $stageDir "LICENSE")
    Copy-Item (Join-Path $root "CHANGELOG.md") -Destination (Join-Path $stageDir "CHANGELOG.md")

    Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal

    $zipHash = (Get-FileHash $zipPath -Algorithm SHA256).Hash.ToLower()
    $exeHash = (Get-FileHash $exePath -Algorithm SHA256).Hash.ToLower()
    @(
        "$zipHash  AgentPulse-v$Version-windows-x64.zip"
        "$exeHash  AgentPulse.exe"
    ) | Set-Content -Path $shaPath -Encoding UTF8

    Remove-Item $stageDir -Recurse -Force

    Write-Host "[Package] Ready:"
    Write-Host "  ZIP : $zipPath ($([math]::Round((Get-Item $zipPath).Length / 1KB, 1)) KB)"
    Write-Host "  SHA : $shaPath"
} finally {
    Pop-Location
}
