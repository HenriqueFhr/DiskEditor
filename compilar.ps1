<#
    Compila o DiskEditor com GCC (MinGW-w64), CMake e Ninja.

    As ferramentas sao procuradas, nesta ordem:
      1. na pasta passada em -Ferramentas;
      2. na variavel de ambiente DISKEDITOR_FERRAMENTAS;
      3. em C:\Users\<usuario>\devtools (o toolchain portatil do autor);
      4. no PATH.
    Uma pasta de ferramentas e procurada em <pasta>\mingw64\bin e <pasta>\ninja.

    uso:
        .\compilar.ps1                      # compila tudo em build\
        .\compilar.ps1 -Testar              # compila e roda os testes
        .\compilar.ps1 -Alvo disco-cli      # so a linha de comando
        .\compilar.ps1 -Alvo diskeditor     # so a interface grafica
        .\compilar.ps1 -Limpar              # reconfigura do zero
        .\compilar.ps1 -Ferramentas D:\gcc  # toolchain em outra pasta
        .\compilar.ps1 -Publicar            # compila e atualiza os executaveis prontos em bin\
#>
param(
    [string]$Alvo = '',
    [string]$Pasta = 'build',
    [string]$Ferramentas = '',
    [switch]$Testar,
    [switch]$Limpar,
    [switch]$Publicar
)

# 'Continue', nao 'Stop': no PowerShell 5.1 qualquer escrita de um executavel
# nativo em stderr vira um ErrorRecord terminante. O CMake escreve
# "-- GLOB mismatch!" em stderr durante a reconfiguracao, o que abortava o
# script no meio do build. O codigo de saida e conferido explicitamente.
$ErrorActionPreference = 'Continue'

$candidatas = @($Ferramentas, $env:DISKEDITOR_FERRAMENTAS, (Join-Path $env:USERPROFILE 'devtools')) |
    Where-Object { $_ -and (Test-Path (Join-Path $_ 'mingw64\bin\g++.exe')) }
if ($candidatas) {
    $raiz = @($candidatas)[0]
    $env:PATH = "$raiz\mingw64\bin;$raiz\ninja;$env:PATH"
}
foreach ($ferramenta in 'g++', 'cmake', 'ninja') {
    if (-not (Get-Command $ferramenta -ErrorAction SilentlyContinue)) {
        Write-Host "nao encontrei '$ferramenta'. Instale GCC (MinGW-w64), CMake e Ninja e coloque-os no PATH," -ForegroundColor Red
        Write-Host "ou indique a pasta das ferramentas: .\compilar.ps1 -Ferramentas <pasta>" -ForegroundColor Red
        exit 1
    }
}

$projeto = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = if ([System.IO.Path]::IsPathRooted($Pasta)) { $Pasta } else { Join-Path $projeto $Pasta }

if ($Limpar -and (Test-Path $build)) { Remove-Item $build -Recurse -Force }

if (-not (Test-Path (Join-Path $build 'build.ninja'))) {
    & cmake -S $projeto -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo `
        -DCMAKE_CXX_COMPILER=g++
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if ($Alvo) { & cmake --build $build --target $Alvo } else { & cmake --build $build }
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Testar) {
    & ctest --test-dir $build --output-on-failure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

# Os executaveis que vao no repositorio, para rodar sem compilar: as mesmas
# compilacoes estaticas de build\, sem os simbolos de depuracao (de ~45 MB
# para ~3 MB cada).
if ($Publicar) {
    $bin = Join-Path $projeto 'bin'
    New-Item -ItemType Directory -Force $bin | Out-Null
    foreach ($exe in 'diskeditor.exe', 'disco-cli.exe') {
        $origem = Join-Path $build $exe
        if (-not (Test-Path $origem)) { Write-Host "falta $origem" -ForegroundColor Red; exit 1 }
        & strip -s -o (Join-Path $bin $exe) $origem
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    Write-Host "executaveis prontos atualizados em $bin"
}
exit 0
