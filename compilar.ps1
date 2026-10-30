<#
    Compila o DiskEditor com o toolchain portatil instalado em
    C:\Users\henri\devtools (GCC 14 + Ninja). Nada e instalado no sistema.

    uso:
        .\compilar.ps1                      # compila tudo em build\
        .\compilar.ps1 -Alvo disco          # so a biblioteca
        .\compilar.ps1 -Alvo teste_bytes    # um teste so
        .\compilar.ps1 -Pasta build-ntfs    # pasta de build separada
        .\compilar.ps1 -Testar              # compila e roda os testes
        .\compilar.ps1 -Limpar              # reconfigura do zero
#>
param(
    [string]$Alvo = '',
    [string]$Pasta = 'build',
    [switch]$Testar,
    [switch]$Limpar
)

# 'Continue', nao 'Stop': no PowerShell 5.1 qualquer escrita de um executavel
# nativo em stderr vira um ErrorRecord terminante. O CMake escreve
# "-- GLOB mismatch!" em stderr durante a reconfiguracao, o que abortava o
# script no meio do build. O codigo de saida e conferido explicitamente.
$ErrorActionPreference = 'Continue'
$raiz = 'C:\Users\henri\devtools'
$env:PATH = "$raiz\mingw64\bin;$raiz\ninja;$env:PATH"

$projeto = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = if ([System.IO.Path]::IsPathRooted($Pasta)) { $Pasta } else { Join-Path $projeto $Pasta }

if ($Limpar -and (Test-Path $build)) { Remove-Item $build -Recurse -Force }

if (-not (Test-Path (Join-Path $build 'build.ninja'))) {
    & cmake -S $projeto -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo `
        -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if ($Alvo) { & cmake --build $build --target $Alvo } else { & cmake --build $build }
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Testar) {
    & ctest --test-dir $build --output-on-failure
    exit $LASTEXITCODE
}
exit 0
