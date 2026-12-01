<#
    Teste do DiskEditor em ALVO FISICO: um disco virtual VHD (ou, com -Disco,
    um pendrive) e a leitura do disco real do PC. Exige janela de ADMINISTRADOR.

    O que faz, nesta ordem:
      1. cria um VHD fixo, particiona e formata em FAT32 PELO PROPRIO WINDOWS
         (um produtor independente das fabricas do projeto) e grava arquivos
         nele: texto, nome longo, arquivo apagado, arquivo fragmentado;
      2. tira a letra e poe o disco OFFLINE: sem volume montado, o Windows
         permite a escrita direta em setores;
      3. le o VHD com o disco-cli (discos, particoes, volume, ls, livres);
      4. confere as recusas: sem --escrita, na tabela de particoes, no setor
         de boot da FAT32 e no disco do sistema;
      5. ciclo editar -> desfazer com SHA-256 do disco inteiro antes, depois
         de editar e depois de desfazer (o primeiro e o ultimo devem ser iguais).
         O SHA-256 e calculado duas vezes, pelo PowerShell e pelo comando
         `hash` do proprio programa, e os dois tem de conferir. Confere tambem
         que o registro de desfazer foi para %ProgramData%\DiskEditor com dono
         Administradores (pendencia P1);
      6. leitura do disco do sistema (PhysicalDrive0): GPT, EFI, C: - so leitura;
      7. desanexa o VHD (com -Manter, deixa o arquivo para repetir).

    uso (PowerShell como administrador):
        cd C:\Users\henri\Documents\diskeditor
        powershell -ExecutionPolicy Bypass -File .\scripts\teste-alvo-fisico.ps1
        ... -Disco 2        # pendrive ja formatado em FAT32 como PhysicalDrive2:
                            # pula a criacao do VHD; o pendrive e posto offline,
                            # editado e restaurado (SHA-256 conferido)
        ... -SemDiscoReal   # pula o passo 6

    Toda a saida vai para teste-alvo-fisico.log na raiz do projeto, e o diario
    de operacoes do programa desta execucao para teste-alvo-fisico.diario.log.
#>
param(
    [string]$Vhd = (Join-Path $env:USERPROFILE 'Documents\diskeditor-teste.vhd'),
    [int]$TamanhoMB = 256,
    [int]$Disco = -1,
    [switch]$SemDiscoReal,
    [switch]$Manter
)

$ErrorActionPreference = 'Stop'
$raiz = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cli = Join-Path $raiz 'build\disco-cli.exe'
$log = Join-Path $raiz 'teste-alvo-fisico.log'
$trabalho = Join-Path $env:TEMP ('diskeditor-fisico-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $trabalho | Out-Null
'' | Set-Content -Encoding utf8 $log
# O diario de operacoes desta execucao fica ao lado do log, e nao no diario
# geral do usuario: e parte da evidencia do teste.
$env:DISKEDITOR_DIARIO = Join-Path $raiz 'teste-alvo-fisico.diario.log'
Remove-Item $env:DISKEDITOR_DIARIO -ErrorAction SilentlyContinue

function Registrar([string]$texto) {
    Write-Host $texto
    Add-Content -Encoding utf8 -Path $log -Value $texto
}

# Executa o disco-cli, registra a saida e devolve o codigo de saida.
function Cli([string[]]$argumentos) {
    Registrar ''
    Registrar ('> disco-cli ' + ($argumentos -join ' '))
    Push-Location $trabalho
    try {
        $ErrorActionPreference = 'Continue'
        $saida = & $cli @argumentos 2>&1
        $codigo = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    foreach ($linha in $saida) { Registrar ([string]$linha) }
    Registrar "  [codigo de saida: $codigo]"
    return $codigo
}

# SHA-256 do alvo inteiro calculado pelo PROPRIO programa (comando `hash`).
function HashPeloCli([string]$alvo) {
    Registrar ''
    Registrar "> disco-cli hash $alvo"
    $ErrorActionPreference = 'Continue'
    $saida = & $cli hash $alvo 2>&1
    foreach ($linha in $saida) { Registrar ([string]$linha) }
    $linha = $saida | Where-Object { "$_" -match 'SHA-256 \.+ ([0-9A-F]{64})' } | Select-Object -First 1
    if ("$linha" -match '([0-9A-F]{64})') { return $Matches[1] }
    return ''
}

# SHA-256 do disco inteiro, lido setor a setor pelo dispositivo cru.
function HashDoDisco([int]$numero) {
    $caminho = "\\.\PhysicalDrive$numero"
    $tamanho = (Get-Disk -Number $numero).Size
    $fluxo = New-Object System.IO.FileStream($caminho, [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $buffer = New-Object byte[] (1MB)
    $lidos = [int64]0
    try {
        while ($lidos -lt $tamanho) {
            $pedir = [int][Math]::Min($buffer.Length, $tamanho - $lidos)
            $n = $fluxo.Read($buffer, 0, $pedir)
            if ($n -le 0) { break }
            [void]$sha.TransformBlock($buffer, 0, $n, $null, 0)
            $lidos += $n
        }
        [void]$sha.TransformFinalBlock($buffer, 0, 0)
        return ([BitConverter]::ToString($sha.Hash) -replace '-', '')
    } finally {
        $fluxo.Dispose()
    }
}

function Conferir([string]$descricao, [bool]$ok) {
    $marca = if ($ok) { 'OK    ' } else { 'FALHOU' }
    Registrar "$marca $descricao"
    if (-not $ok) { $script:falhas++ }
}

$script:falhas = 0

# --------------------------------------------------------------- pre-requisitos
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'Rode este script numa janela de PowerShell COMO ADMINISTRADOR.' }
if (-not (Test-Path $cli)) { throw "Nao achei $cli. Compile antes: .\compilar.ps1" }

Registrar "DiskEditor - teste em alvo fisico - $(Get-Date -Format 'dd/MM/yyyy HH:mm:ss')"
Registrar "commit: $(git -C $raiz log --oneline -1)"

$sistema = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).DiskNumber
Registrar "disco do sistema: PhysicalDrive$sistema"

# ------------------------------------------------------------- 1. o disco alvo
$criouVhd = $false
if ($Disco -lt 0) {
    if (Test-Path $Vhd) {
        Registrar "VHD ja existe, sera recriado: $Vhd"
        try { Dismount-DiskImage -ImagePath $Vhd -ErrorAction SilentlyContinue | Out-Null } catch {}
        Remove-Item $Vhd -Force
    }
    $roteiro = Join-Path $trabalho 'criar.txt'
    @(
        "create vdisk file=`"$Vhd`" maximum=$TamanhoMB type=fixed",
        "select vdisk file=`"$Vhd`"",
        'attach vdisk',
        'convert mbr',
        'create partition primary',
        'format fs=fat32 quick label=DISKEDTEST',
        'assign'
    ) | Set-Content -Encoding ascii $roteiro
    Registrar "`n== 1. criando o VHD ($TamanhoMB MiB) com diskpart"
    diskpart /s $roteiro | ForEach-Object { Registrar $_ }
    $criouVhd = $true
    Start-Sleep -Seconds 2
    $Disco = (Get-DiskImage -ImagePath $Vhd | Get-Disk).Number
    $letra = (Get-Partition -DiskNumber $Disco | Where-Object DriveLetter).DriveLetter
    Registrar "VHD anexado como PhysicalDrive$Disco, volume ${letra}:"

    # Arquivos gravados pelo Windows, para o leitor do projeto conferir.
    $v = "${letra}:\"
    Set-Content -Encoding ascii -Path "$v\LEIAME.TXT" -Value 'Gravado pelo Windows para o DiskEditor ler.'
    Set-Content -Encoding ascii -Path "$v\Um nome de arquivo bem comprido para o VFAT.txt" -Value 'nome longo'
    Set-Content -Encoding ascii -Path "$v\SEGREDO.TXT" -Value 'este arquivo sera apagado'
    New-Item -ItemType Directory -Path "$v\PASTA" | Out-Null
    # Fragmentacao: blocos intercalados, apaga um sim um nao, grava um grande.
    for ($i = 0; $i -lt 8; $i++) {
        [IO.File]::WriteAllBytes("$v\PASTA\BLOCO$i.BIN", (New-Object byte[] (64KB)))
    }
    for ($i = 0; $i -lt 8; $i += 2) { Remove-Item "$v\PASTA\BLOCO$i.BIN" }
    $grande = New-Object byte[] (200KB)
    (New-Object Random 42).NextBytes($grande)
    [IO.File]::WriteAllBytes("$v\PASTA\FRAGMENT.BIN", $grande)
    Remove-Item "$v\SEGREDO.TXT"
    Write-VolumeCache -DriveLetter $letra

    Registrar 'arquivos gravados; tirando a letra e pondo o disco offline'
    Remove-PartitionAccessPath -DiskNumber $Disco -PartitionNumber 1 -AccessPath "${letra}:\"
} else {
    Registrar "`n== 1. usando o disco existente PhysicalDrive$Disco (pendrive)"
    if ($Disco -eq $sistema) { throw "PhysicalDrive$Disco e o disco do sistema. Recusado." }
    Get-Disk -Number $Disco | Format-List Number, FriendlyName, BusType, Size, PartitionStyle |
        Out-String | ForEach-Object { Registrar $_ }
    Get-Partition -DiskNumber $Disco | Where-Object DriveLetter | ForEach-Object {
        Remove-PartitionAccessPath -DiskNumber $Disco -PartitionNumber $_.PartitionNumber `
            -AccessPath "$($_.DriveLetter):\"
    }
}
Set-Disk -Number $Disco -IsOffline $true
Set-Disk -Number $Disco -IsReadOnly $false
$alvo = "\\.\PhysicalDrive$Disco"
# O registro de desfazer de disco fisico fica em %ProgramData%\DiskEditor (pasta
# que so administradores gravam; ate 01/12/2026 era %LOCALAPPDATA%) e leva o
# NUMERO do disco, que muda entre conexoes. Um registro velho de outra
# execucao seria recusado pelo desfazer (o conteudo nao confere), mas comecar
# limpo deixa o teste deterministico.
$registro = Join-Path $env:ProgramData "DiskEditor\PhysicalDrive$Disco.desfazer.txt"
if (Test-Path $registro) { Remove-Item $registro -Force }

try {
    # --------------------------------------------------------------- 2-3. leitura
    Registrar "`n== 2. leitura do alvo $alvo"
    [void](Cli @('discos'))
    [void](Cli @('particoes', $alvo, '--detalhe'))
    [void](Cli @('volume', $alvo, '--particao=1'))
    [void](Cli @('ls', $alvo, '--particao=1'))
    [void](Cli @('ls', $alvo, '--particao=1', '\PASTA'))
    [void](Cli @('cat', $alvo, '--particao=1', '\LEIAME.TXT'))
    [void](Cli @('clusters', $alvo, '--particao=1', '\PASTA\FRAGMENT.BIN'))
    [void](Cli @('livres', $alvo, '--particao=1'))

    # ------------------------------------------------------------- 4. recusas
    Registrar "`n== 3. recusas"
    $setores = [int64]((Get-Disk -Number $Disco).Size / 512)
    $lbaLivre = $setores - 200   # perto do fim do volume: area de dados livre
    $c = Cli @('editar', $alvo, "$lbaLivre", '0', 'DE', 'AD', '--sim')
    Conferir 'sem --escrita a edicao e recusada (codigo 2)' ($c -eq 2)
    $c = Cli @('editar', $alvo, '0', '446', '00', '--escrita', '--sim')
    Conferir 'a tabela de particoes (LBA 0) e recusada (codigo 3)' ($c -eq 3)
    $inicio = (Get-Partition -DiskNumber $Disco -PartitionNumber 1).Offset / 512
    $c = Cli @('editar', $alvo, "$inicio", '3', '00', '--escrita', '--sim', '--particao=1')
    Conferir 'o setor de boot da FAT32 e recusado (codigo 3)' ($c -eq 3)
    $c = Cli @('editar', "\\.\PhysicalDrive$sistema", '2048', '0', '00', '--escrita', '--sim')
    Conferir 'o disco do sistema e recusado' ($c -ne 0)

    # ---------------------------------------------------- 5. editar -> desfazer
    Registrar "`n== 4. ciclo editar -> desfazer no LBA $lbaLivre"
    $h0 = HashDoDisco $Disco
    Registrar "SHA-256 original ... $h0"
    $p0 = HashPeloCli $alvo
    Conferir 'o SHA-256 do comando hash confere com o do PowerShell' ($p0 -eq $h0)
    $c = Cli @('editar', $alvo, "$lbaLivre", '0', 'DE', 'AD', 'BE', 'EF', '--escrita', '--sim', '--particao=1')
    Conferir 'a edicao em area livre e aceita (codigo 0)' ($c -eq 0)
    Conferir 'o registro de desfazer foi gravado' (Test-Path $registro)
    $donoDaPasta = (Get-Acl (Split-Path $registro)).GetOwner(
        [System.Security.Principal.SecurityIdentifier]).Value
    $donoDoArquivo = (Get-Acl $registro).GetOwner(
        [System.Security.Principal.SecurityIdentifier]).Value
    Registrar "dono da pasta do registro .. $donoDaPasta; do arquivo .. $donoDoArquivo"
    Conferir 'a pasta e o registro tem dono Administradores (S-1-5-32-544)' (
        $donoDaPasta -eq 'S-1-5-32-544' -and $donoDoArquivo -eq 'S-1-5-32-544')
    $usuarios = (Get-Acl (Split-Path $registro)).Access | Where-Object {
        $_.IdentityReference.Translate([System.Security.Principal.SecurityIdentifier]).Value -eq 'S-1-5-32-545' }
    Conferir 'o grupo Usuarios nao tem acesso a pasta do registro' ($null -eq $usuarios)
    $h1 = HashDoDisco $Disco
    Registrar "SHA-256 editado .... $h1"
    Conferir 'o disco mudou' ($h1 -ne $h0)
    [void](Cli @('hex', $alvo, "$lbaLivre", '-n', '1'))
    [void](Cli @('registro', $alvo))
    # --sim: desde 01/12/2026 o desfazer pede confirmacao, como o editar.
    $c = Cli @('desfazer', $alvo, '--escrita', '--sim')
    Conferir 'o desfazer termina com codigo 0' ($c -eq 0)
    $h2 = HashDoDisco $Disco
    Registrar "SHA-256 desfeito ... $h2"
    Conferir 'o SHA-256 depois de desfazer e IDENTICO ao original' ($h2 -eq $h0)
    $p2 = HashPeloCli $alvo
    Conferir 'e o comando hash diz o mesmo' ($p2 -eq $h2)
} finally {
    Set-Disk -Number $Disco -IsOffline $false
    if ($criouVhd -and -not $Manter) {
        Dismount-DiskImage -ImagePath $Vhd | Out-Null
        Remove-Item $Vhd -Force
        Registrar "`nVHD desanexado e apagado"
    } elseif ($criouVhd) {
        Registrar "`nVHD mantido em $Vhd (anexado; desanexe com Dismount-DiskImage)"
    }
}

# ------------------------------------------------------------ 6. disco real
if (-not $SemDiscoReal) {
    Registrar "`n== 5. disco do sistema, SOMENTE LEITURA"
    $real = "\\.\PhysicalDrive$sistema"
    [void](Cli @('particoes', $real, '--detalhe'))
    [void](Cli @('hex', $real, '1', '-n', '1'))
    [void](Cli @('volume', $real, '--particao=1'))
    $c = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).PartitionNumber
    [void](Cli @('volume', $real, "--particao=$c"))
    [void](Cli @('ls', $real, "--particao=$c"))
}

Registrar "`n== resultado: $script:falhas falha(s). Log em $log"
exit $script:falhas
