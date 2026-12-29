param(
    [string]$Version = "1.1.0",
    [switch]$SkipBuild,
    [switch]$RequireInstaller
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
    $setupPath = Join-Path $distDir "AgentPulse-Setup-v$Version-windows-x64.exe"
    $shaPath = Join-Path $distDir "SHA256SUMS.txt"

    if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
    if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
    if (Test-Path $setupPath) { Remove-Item $setupPath -Force }
    New-Item -ItemType Directory -Path $stageDir -Force | Out-Null

    Copy-Item $exePath -Destination (Join-Path $stageDir "AgentPulse.exe")
    Copy-Item (Join-Path $root "README.md") -Destination (Join-Path $stageDir "README.md")
    if (Test-Path (Join-Path $root "README.zh-CN.md")) {
        Copy-Item (Join-Path $root "README.zh-CN.md") -Destination (Join-Path $stageDir "README.zh-CN.md")
    }
    Copy-Item (Join-Path $root "LICENSE") -Destination (Join-Path $stageDir "LICENSE")
    Copy-Item (Join-Path $root "CHANGELOG.md") -Destination (Join-Path $stageDir "CHANGELOG.md")

    Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal
    Remove-Item $stageDir -Recurse -Force

    # Optional / required Inno Setup 6 Windows Installer (.exe)
    $iscc = @(
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe"
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1

    if (-not $iscc) {
        $cmdIscc = Get-Command iscc -ErrorAction SilentlyContinue
        if ($cmdIscc) { $iscc = $cmdIscc.Source }
    }

    $hasSetup = $false
    $issPath = Join-Path $root "installer\AgentPulse.iss"
    if ($iscc -and (Test-Path $issPath)) {
        Write-Host "[Package] Building Windows Installer via Inno Setup..."
        & $iscc "/DAppVersion=$Version" $issPath
        if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed with exit code $LASTEXITCODE" }
        $hasSetup = Test-Path $setupPath
    } elseif ($RequireInstaller) {
        throw "Inno Setup (ISCC.exe) not found, cannot build installer."
    } else {
        Write-Host "[Package] Inno Setup (ISCC.exe) not installed locally; skipping Setup.exe (GitHub Actions builds it automatically)."
    }

    $hashes = @()
    if ($hasSetup) {
        $setupHash = (Get-FileHash $setupPath -Algorithm SHA256).Hash.ToLower()
        $hashes += "$setupHash  AgentPulse-Setup-v$Version-windows-x64.exe"
    }
    $zipHash = (Get-FileHash $zipPath -Algorithm SHA256).Hash.ToLower()
    $exeHash = (Get-FileHash $exePath -Algorithm SHA256).Hash.ToLower()
    $hashes += "$zipHash  AgentPulse-v$Version-windows-x64.zip"
    $hashes += "$exeHash  AgentPulse.exe"
    $hashes | Set-Content -Path $shaPath -Encoding UTF8

    Write-Host "[Package] Ready:"
    if ($hasSetup) {
        Write-Host "  SETUP: $setupPath ($([math]::Round((Get-Item $setupPath).Length / 1KB, 1)) KB)"
    }
    Write-Host "  ZIP  : $zipPath ($([math]::Round((Get-Item $zipPath).Length / 1KB, 1)) KB)"
    Write-Host "  SHA  : $shaPath"
} finally {
    Pop-Location
}
