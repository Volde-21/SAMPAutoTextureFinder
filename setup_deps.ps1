# SA-MP Auto Texture Finder - setup dependensi third_party
# Menjalankan: powershell -ExecutionPolicy Bypass -File .\setup_deps.ps1
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$tp   = Join-Path $root 'third_party'
New-Item -ItemType Directory -Force -Path $tp | Out-Null

if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    throw 'Git tidak ditemukan. Install Git for Windows terlebih dahulu.'
}

function Invoke-Git {
    param([string[]]$GitArgs)
    & git @GitArgs
    if ($LASTEXITCODE -ne 0) { throw "git $($GitArgs -join ' ') gagal (exit $LASTEXITCODE)" }
}

# 1. Dear ImGui (dikunci ke v1.91.8 agar API cocok dengan kode plugin)
$imgui = Join-Path $tp 'imgui'
if (-not (Test-Path (Join-Path $imgui 'imgui.cpp'))) {
    Invoke-Git @('clone', '--depth', '1', '--branch', 'v1.91.8', 'https://github.com/ocornut/imgui.git', $imgui)
}

# 2. Kiero (+ submodule MinHook). Gagal ambil submodule tidak fatal: langkah 3 punya fallback.
$kiero = Join-Path $tp 'kiero'
if (-not (Test-Path (Join-Path $kiero 'kiero.cpp'))) {
    Invoke-Git @('clone', '--depth', '1', 'https://github.com/Rebzzel/kiero.git', $kiero)
    try {
        Invoke-Git @('-C', $kiero, 'submodule', 'update', '--init', '--depth', '1')
    } catch {
        Write-Host "Submodule MinHook gagal diambil, memakai clone manual: $_" -ForegroundColor Yellow
    }
}

# 3. Pastikan MinHook ada (kalau submodule gagal, clone manual)
$minhook = Join-Path $kiero 'minhook'
if (-not (Test-Path (Join-Path $minhook 'src\hook.c'))) {
    if (Test-Path $minhook) { Remove-Item -Recurse -Force $minhook }
    Invoke-Git @('clone', '--depth', '1', 'https://github.com/TsudaKageyu/minhook.git', $minhook)
}

# 4. Aktifkan D3D9 + MinHook di kiero.h
$kieroHeader = Join-Path $kiero 'kiero.h'
$content = Get-Content -Path $kieroHeader -Raw
$content = $content -replace '(#define\s+KIERO_INCLUDE_D3D9\s+)0', '${1}1'
$content = $content -replace '(#define\s+KIERO_USE_MINHOOK\s+)0', '${1}1'
Set-Content -Path $kieroHeader -Value $content -Encoding ascii -NoNewline

if ($content -notmatch '#define\s+KIERO_INCLUDE_D3D9\s+1' -or $content -notmatch '#define\s+KIERO_USE_MINHOOK\s+1') {
    throw 'Gagal mengaktifkan KIERO_INCLUDE_D3D9 / KIERO_USE_MINHOOK di kiero.h'
}

Write-Host 'Dependensi siap:' -ForegroundColor Green
Write-Host "  ImGui   : $imgui"
Write-Host "  Kiero   : $kiero (D3D9 + MinHook aktif)"
Write-Host "  MinHook : $minhook"
