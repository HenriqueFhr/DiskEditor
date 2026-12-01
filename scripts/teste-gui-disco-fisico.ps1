<#
    A GUI escrevendo num DISCO FISICO, sem cliques: roda tests/gui/
    teste_gui_disco_fisico.cpp, que usa a MESMA classe Sessao da interface e
    o MESMO codigo dos botoes ("abrir" com escrita, "montar", "gravar no
    disco", "desfazer a ultima" + "restaurar"). O Windows (UIPI) nao deixa
    um processo comum clicar numa janela elevada, e a GUI precisa estar
    elevada para abrir o disco - por isso o caminho por tras dos botoes e
    testado diretamente. Depois, a CLI confere de fora: SHA-256 da regiao e o
    registro de desfazer (o mesmo arquivo para GUI e CLI).

    Exige ADMINISTRADOR. Grava 1 byte numa area LIVRE e desfaz.

    uso:  .\scripts\teste-gui-disco-fisico.ps1 -Disco 1 -Modelo Kingston
          [-Lba N] (padrao: 200 setores antes do fim)  [-Particao 1]
#>
param(
    [Parameter(Mandatory = $true)][int]$Disco,
    [Parameter(Mandatory = $true)][string]$Modelo,
    [int64]$Lba = -1,
    [int]$Particao = 1
)
$ErrorActionPreference = 'Stop'
$raiz = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'execute como administrador' }
$sistema = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).DiskNumber
$d = Get-Disk -Number $Disco
if ($Disco -eq $sistema) { throw "PhysicalDrive$Disco e o disco do sistema. Recusado." }
if ($d.FriendlyName -notlike "*$Modelo*") { throw "o modelo '$($d.FriendlyName)' nao contem '$Modelo'. Recusado." }
if ($Lba -lt 0) { $Lba = [int64]($d.Size / 512) - 200 }

$env:DISKEDITOR_DIARIO = '0'
$alvo = "\\.\PhysicalDrive$Disco"
$cli = Join-Path $raiz 'build\disco-cli.exe'
Write-Host "alvo: $alvo ($($d.FriendlyName)), LBA $Lba, particao $Particao"
$antes = (& $cli hash $alvo "--lba=$($Lba - 8)" -n 16 | Select-String 'SHA-256 \.+ ([0-9A-F]{64})').Matches[0].Groups[1].Value
& (Join-Path $raiz 'build\teste_gui_disco_fisico.exe') $alvo $Lba $Particao
$falhas = $LASTEXITCODE
$depois = (& $cli hash $alvo "--lba=$($Lba - 8)" -n 16 | Select-String 'SHA-256 \.+ ([0-9A-F]{64})').Matches[0].Groups[1].Value
Write-Host "`nSHA-256 da regiao antes ... $antes"
Write-Host "SHA-256 da regiao depois .. $depois"
if ($antes -ne $depois) { Write-Host 'FALHOU o disco nao voltou ao que era'; $falhas++ } else { Write-Host 'OK     o disco voltou, bit a bit, ao que era' }
& $cli registro $alvo | Select-String '^\s+\d+\s+20' | ForEach-Object { $_.Line }
Write-Host "`n== resultado: $falhas falha(s)"
exit $falhas
