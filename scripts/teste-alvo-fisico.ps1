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
    [switch]$Manter,
    # SHA-256 so da regiao editada (16 setores), em vez do disco inteiro.
    [switch]$Rapido,
    # Nome do log (na raiz do projeto); permite rodar VHD e pendrive em
    # sequencia sem um sobrescrever o outro.
    [string]$NomeDoLog = 'teste-alvo-fisico'
)

$ErrorActionPreference = 'Stop'
$raiz = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cli = Join-Path $raiz 'build\disco-cli.exe'
$log = Join-Path $raiz "$NomeDoLog.log"
$trabalho = Join-Path $env:TEMP ('diskeditor-fisico-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $trabalho | Out-Null
'' | Set-Content -Encoding utf8 $log
# O diario de operacoes desta execucao fica ao lado do log, e nao no diario
# geral do usuario: e parte da evidencia do teste.
$env:DISKEDITOR_DIARIO = Join-Path $raiz "$NomeDoLog.diario.log"
Remove-Item $env:DISKEDITOR_DIARIO -ErrorAction SilentlyContinue

function Registrar([string]$texto) {
    Write-Host $texto
    Add-Content -Encoding utf8 -Path $log -Value $texto
}

# Executa o disco-cli, registra a saida e devolve o codigo de saida.
function ExecutarCli([string[]]$argumentos) {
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

# Com -Rapido, os SHA-256 sao so da REGIAO em volta da edicao (16 setores),
# e nao do disco inteiro: numa USB 2.0, cada passada pelo pendrive inteiro
# leva minutos. A prova fica menor, mas o desfazer ja confere byte a byte.
$script:regiao = $null   # @(lba, setores) quando -Rapido

# SHA-256 do alvo (ou da regiao) calculado pelo PROPRIO programa (`hash`).
function HashPeloCli([string]$alvo) {
    $extra = @()
    if ($script:regiao) { $extra = @("--lba=$($script:regiao[0])", '-n', "$($script:regiao[1])") }
    Registrar ''
    Registrar ("> disco-cli hash $alvo " + ($extra -join ' '))
    $ErrorActionPreference = 'Continue'
    $saida = & $cli hash $alvo @extra 2>&1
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
    if ($script:regiao) {
        [void]$fluxo.Seek([int64]$script:regiao[0] * 512, [System.IO.SeekOrigin]::Begin)
        $tamanho = [int64]$script:regiao[1] * 512
    }
    try {
        while ($lidos -lt $tamanho) {
            # Os dois lados em 64 bits: com ($buffer.Length) inteiro, o
            # PowerShell escolhia Min(int, int) e falhava ao converter o resto
            # de um disco acima de 2 GiB (achado no pendrive de 3,84 GiB).
            $pedir = [int][Math]::Min([int64]$buffer.Length, [int64]($tamanho - $lidos))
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

# Arquivos gravados PELO WINDOWS, para o leitor do projeto conferir: texto,
# nome longo, um apagado e um fragmentado de proposito.
function GravarArquivosDeTeste([string]$letra) {
    $v = "${letra}:\"
    Set-Content -Encoding ascii -Path "$v\LEIAME.TXT" -Value 'Gravado pelo Windows para o DiskEditor ler.'
    Set-Content -Encoding ascii -Path "$v\Um nome de arquivo bem comprido para o VFAT.txt" -Value 'nome longo'
    Set-Content -Encoding ascii -Path "$v\SEGREDO.TXT" -Value 'este arquivo sera apagado'
    New-Item -ItemType Directory -Path "$v\PASTA" -Force | Out-Null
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
}

# Setores reservados do volume FAT (BPB_RsvdSecCnt, offset 14 do setor de
# boot): a FAT1 comeca logo depois. Lido do dispositivo cru.
function SetoresReservados([int]$numero, [int64]$lbaDoBoot) {
    $fluxo = New-Object System.IO.FileStream("\\.\PhysicalDrive$numero", [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
    try {
        $setor = New-Object byte[] 512
        [void]$fluxo.Seek($lbaDoBoot * 512, [System.IO.SeekOrigin]::Begin)
        [void]$fluxo.Read($setor, 0, 512)
        return [int]([BitConverter]::ToUInt16($setor, 14))
    } finally {
        $fluxo.Dispose()
    }
}

$sistema = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).DiskNumber
Registrar "disco do sistema: PhysicalDrive$sistema"

# ------------------------------------------------------------- 1. o disco alvo
$criouVhd = $false
$letrasParaDevolver = @()
if ($Disco -lt 0) {
    if (Test-Path $Vhd) {
        Registrar "VHD ja existe, sera recriado: $Vhd"
        try { Dismount-DiskImage -ImagePath $Vhd -ErrorAction SilentlyContinue | Out-Null } catch {}
        Remove-Item $Vhd -Force
    }
    # O diskpart so cria e anexa o VHD. Particionar e formatar vai pelos
    # cmdlets, ESPERANDO o volume existir antes de formatar: um `format` logo
    # depois do `create partition` falhava com "There is no volume selected"
    # quando o volume demorava a chegar (achado no pendrive, 01/12/2026).
    $roteiro = Join-Path $trabalho 'criar.txt'
    @(
        "create vdisk file=`"$Vhd`" maximum=$TamanhoMB type=fixed",
        "select vdisk file=`"$Vhd`"",
        'attach vdisk'
    ) | Set-Content -Encoding ascii $roteiro
    Registrar "`n== 1. criando o VHD ($TamanhoMB MiB) com diskpart"
    diskpart /s $roteiro | ForEach-Object { Registrar $_ }
    $criouVhd = $true
    Start-Sleep -Seconds 2
    $Disco = (Get-DiskImage -ImagePath $Vhd | Get-Disk).Number
    if ($Disco -eq $sistema) { throw "o VHD apareceu como o disco do sistema?! Recusado." }
    Initialize-Disk -Number $Disco -PartitionStyle MBR
    $novo = New-Partition -DiskNumber $Disco -UseMaximumSize -AssignDriveLetter
    for ($i = 0; $i -lt 30 -and -not (Get-Volume -Partition $novo -ErrorAction SilentlyContinue); $i++) {
        Start-Sleep -Milliseconds 500
    }
    Format-Volume -Partition $novo -FileSystem FAT32 -NewFileSystemLabel 'DISKEDTEST' -Confirm:$false |
        Out-Null
    Start-Sleep -Seconds 1
    $letra = (Get-Partition -DiskNumber $Disco | Where-Object DriveLetter).DriveLetter
    Registrar "VHD anexado como PhysicalDrive$Disco, formatado em FAT32 pelo Windows, volume ${letra}:"

    GravarArquivosDeTeste $letra
    Registrar 'arquivos gravados; tirando a letra e pondo o disco offline'
    Remove-PartitionAccessPath -DiskNumber $Disco -PartitionNumber 1 -AccessPath "${letra}:\"
} else {
    Registrar "`n== 1. usando o disco existente PhysicalDrive$Disco (pendrive)"
    if ($Disco -eq $sistema) { throw "PhysicalDrive$Disco e o disco do sistema. Recusado." }
    Get-Disk -Number $Disco | Format-List Number, FriendlyName, BusType, Size, PartitionStyle |
        Out-String | ForEach-Object { Registrar $_ }
    # Pendrive VAZIO recebe os mesmos arquivos de teste do VHD; com dados, nada
    # e gravado nele pelo Windows (e as leituras de \PASTA etc. so informam).
    $letraDoPendrive = (Get-Partition -DiskNumber $Disco | Where-Object DriveLetter |
        Select-Object -First 1).DriveLetter
    if ($letraDoPendrive) {
        $vol = Get-Volume -DriveLetter $letraDoPendrive
        if (($vol.Size - $vol.SizeRemaining) -lt 1MB) {
            Registrar "pendrive vazio: gravando os arquivos de teste em ${letraDoPendrive}:"
            GravarArquivosDeTeste $letraDoPendrive
        } else {
            Registrar 'pendrive com dados: os arquivos de teste NAO foram gravados'
        }
    }
    # Os volumes do pendrive ficam MONTADOS, com a letra: ao abrir o disco para
    # escrita, o proprio disco-cli trava e desmonta os volumes dele
    # (FSCTL_LOCK_VOLUME + FSCTL_DISMOUNT_VOLUME) e solta ao terminar. A
    # versao anterior usava `mountvol X: /p`, que poe o volume OFFLINE - e o
    # Windows responde ERROR_NOT_READY a escrita crua num volume offline.
    Registrar 'volumes do pendrive continuam montados (o disco-cli trava ao escrever)'
}
if ($criouVhd) {
    # O VHD aceita offline, e nele isso basta.
    try {
        Set-Disk -Number $Disco -IsOffline $true -ErrorAction Stop
        Registrar 'disco posto offline'
    } catch {
        Registrar "Set-Disk -IsOffline nao aplicado: $($_.Exception.Message)"
    }
}
try { Set-Disk -Number $Disco -IsReadOnly $false -ErrorAction Stop } catch {
    Registrar "Set-Disk -IsReadOnly nao aplicado: $($_.Exception.Message)"
}
$alvo = "\\.\PhysicalDrive$Disco"
# O registro de desfazer de disco fisico fica em %ProgramData%\DiskEditor (pasta
# que so administradores gravam; ate 01/12/2026 era %LOCALAPPDATA%) e leva o
# NUMERO do disco, que muda entre conexoes. Um registro velho de outra
# execucao seria recusado pelo desfazer (o conteudo nao confere), mas comecar
# limpo deixa o teste deterministico.
$registro = Join-Path $env:ProgramData "DiskEditor\PhysicalDrive$Disco.desfazer.txt"
if (Test-Path $registro) { Remove-Item $registro -Force }

# Com ou sem tabela de particoes. Muitos pendrives vem formatados como
# "superfloppy": o volume FAT32 ocupa o disco inteiro a partir do LBA 0, sem
# MBR. Ai nao ha particao 1 para --particao, e o volume e o proprio alvo.
$primeira = Get-Partition -DiskNumber $Disco | Sort-Object PartitionNumber | Select-Object -First 1
$inicio = [int64]($primeira.Offset / 512)
$semTabela = ($inicio -eq 0)
$part = @()
if (-not $semTabela) { $part = @('--particao=1') }
Registrar ("layout: " + $(if ($semTabela) { 'SEM tabela de particoes (superfloppy), volume no LBA 0' } `
                         else { "tabela de particoes, volume no LBA $inicio" }))

try {
    # --------------------------------------------------------------- 2-3. leitura
    Registrar "`n== 2. leitura do alvo $alvo"
    [void](ExecutarCli @('discos'))
    [void](ExecutarCli @('particoes', $alvo, '--detalhe'))
    [void](ExecutarCli (@('volume', $alvo) + $part))
    [void](ExecutarCli (@('ls', $alvo) + $part))
    [void](ExecutarCli (@('ls', $alvo) + $part + @('\PASTA')))
    [void](ExecutarCli (@('cat', $alvo) + $part + @('\LEIAME.TXT')))
    [void](ExecutarCli (@('clusters', $alvo) + $part + @('\PASTA\FRAGMENT.BIN')))
    [void](ExecutarCli (@('livres', $alvo) + $part))
    [void](ExecutarCli (@('buscar', $alvo, '--texto=sera apagado') + $part))

    # ------------------------------------------------------------- 4. recusas
    Registrar "`n== 3. recusas"
    $setores = [int64]((Get-Disk -Number $Disco).Size / 512)
    $lbaLivre = $setores - 200   # perto do fim do volume: area de dados livre
    $c = ExecutarCli @('editar', $alvo, "$lbaLivre", '0', 'DE', 'AD', '--sim')
    Conferir 'sem --escrita a edicao e recusada (codigo 2)' ($c -eq 2)
    $c = ExecutarCli @('editar', $alvo, '0', '446', '00', '--escrita', '--sim')
    Conferir 'o setor 0 (tabela de particoes ou boot do volume) e recusado (codigo 3)' ($c -eq 3)
    $c = ExecutarCli (@('editar', $alvo, "$inicio", '3', '00', '--escrita', '--sim') + $part)
    Conferir 'o setor de boot da FAT32 e recusado (codigo 3)' ($c -eq 3)
    # A FAT1 logo depois dos setores reservados. Num superfloppy, ate 01/12/2026
    # ela ficava gravavel (sem particao a indicar, o volume nao era montado
    # para proteger as suas estruturas).
    $fat1 = $inicio + (SetoresReservados $Disco $inicio)
    Registrar "FAT1 no LBA $fat1"
    $c = ExecutarCli (@('editar', $alvo, "$fat1", '0', '00', '--escrita', '--sim') + $part)
    Conferir 'a FAT1 e recusada (codigo 3)' ($c -eq 3)
    $c = ExecutarCli @('editar', "\\.\PhysicalDrive$sistema", '2048', '0', '00', '--escrita', '--sim')
    Conferir 'o disco do sistema e recusado' ($c -ne 0)

    # ---------------------------------------------------- 5. editar -> desfazer
    Registrar "`n== 4. ciclo editar -> desfazer no LBA $lbaLivre"
    if ($Rapido) {
        $script:regiao = @(($lbaLivre - 8), 16)
        Registrar "modo rapido: SHA-256 dos setores $($lbaLivre - 8) a $($lbaLivre + 7), e nao do disco inteiro"
    }
    $h0 = HashDoDisco $Disco
    Registrar "SHA-256 original ... $h0"
    $p0 = HashPeloCli $alvo
    Conferir 'o SHA-256 do comando hash confere com o do PowerShell' ($p0 -eq $h0)
    $c = ExecutarCli (@('editar', $alvo, "$lbaLivre", '0', 'DE', 'AD', 'BE', 'EF', '--escrita', '--sim') + $part)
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
    [void](ExecutarCli @('hex', $alvo, "$lbaLivre", '-n', '1'))
    [void](ExecutarCli @('registro', $alvo))
    # --sim: desde 01/12/2026 o desfazer pede confirmacao, como o editar.
    $c = ExecutarCli @('desfazer', $alvo, '--escrita', '--sim')
    Conferir 'o desfazer termina com codigo 0' ($c -eq 0)
    $h2 = HashDoDisco $Disco
    Registrar "SHA-256 desfeito ... $h2"
    Conferir 'o SHA-256 depois de desfazer e IDENTICO ao original' ($h2 -eq $h0)
    $p2 = HashPeloCli $alvo
    Conferir 'e o comando hash diz o mesmo' ($p2 -eq $h2)
} finally {
    try { Set-Disk -Number $Disco -IsOffline $false -ErrorAction Stop } catch {}
    # Pendrive: as letras voltam (o volume e montado de novo pelo Windows).
    foreach ($l in $letrasParaDevolver) {
        if ($l.Volume) {
            mountvol $l.Letra $l.Volume | Out-Null
            Registrar "letra devolvida: $($l.Letra) -> $($l.Volume)"
        }
    }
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
    [void](ExecutarCli @('particoes', $real, '--detalhe'))
    [void](ExecutarCli @('hex', $real, '1', '-n', '1'))
    [void](ExecutarCli @('volume', $real, '--particao=1'))
    $c = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).PartitionNumber
    [void](ExecutarCli @('volume', $real, "--particao=$c"))
    [void](ExecutarCli @('ls', $real, "--particao=$c"))
}

Registrar "`n== resultado: $script:falhas falha(s). Log em $log"
exit $script:falhas
