<#
    Matriz de formatos num PENDRIVE DE TESTE: formata o pendrive em varios
    sistemas de arquivos e tabelas de particoes, PELO PROPRIO WINDOWS, e
    confere o DiskEditor sobre cada um. Exige ADMINISTRADOR.

    !!! APAGA O PENDRIVE INTEIRO, varias vezes. !!!

    Para cada formato:
      1. diskpart: clean, convert mbr|gpt, cria a particao, formata, letra;
      2. grava arquivos pelo Windows (texto, nome longo, apagado, fragmentado);
      3. desmonta o volume (mountvol /p) para liberar a escrita crua;
      4. disco-cli: particoes, volume, ls, cat, buscar;
      5. recusas: setor 0, setor de boot do volume;
      6. ciclo editar -> desfazer perto do fim da particao, conferido pelo
         SHA-256 SO DA REGIAO editada (modo rapido; o teste-alvo-fisico.ps1
         faz o do disco inteiro).
    Formatos que o programa NAO monta (exFAT, FAT16) passam pelos passos de
    leitura: o esperado e reconhecer e explicar, sem quebrar.

    Travas: o disco precisa ser USB, ter entre 1 e 64 GiB e nao ser o disco
    do sistema; o nome do modelo tem de conter -Modelo.

    uso (PowerShell como administrador):
        .\scripts\teste-formatos.ps1 -Disco 1 -Modelo Kingston
    Saida: teste-formatos.log na raiz do projeto.
#>
param(
    [Parameter(Mandatory = $true)][int]$Disco,
    [Parameter(Mandatory = $true)][string]$Modelo,
    # Roda so os formatos cujo nome contem um destes textos ("FAT32", "NTFS").
    [string[]]$Somente = @()
)

$ErrorActionPreference = 'Stop'
$raiz = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cli = Join-Path $raiz 'build\disco-cli.exe'
$log = Join-Path $raiz 'teste-formatos.log'
$trabalho = Join-Path $env:TEMP ('diskeditor-formatos-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $trabalho | Out-Null
'' | Set-Content -Encoding utf8 $log
$env:DISKEDITOR_DIARIO = Join-Path $raiz 'teste-formatos.diario.log'

function Registrar([string]$texto) {
    Write-Host $texto
    Add-Content -Encoding utf8 -Path $log -Value $texto
}
$script:falhas = 0
$script:resumo = @()
function Conferir([string]$formato, [string]$descricao, [bool]$ok) {
    $marca = if ($ok) { 'OK    ' } else { 'FALHOU' }
    Registrar "$marca [$formato] $descricao"
    if (-not $ok) { $script:falhas++ }
    $script:resumo += [pscustomobject]@{ Formato = $formato; Ok = $ok; Item = $descricao }
}
# Nome que NAO colide com alias do PowerShell (`cli` e Clear-Item).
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
    $script:ultimaSaida = ($saida | ForEach-Object { [string]$_ }) -join "`n"
    return $codigo
}
function ShaDaRegiao([string]$alvo, [int64]$lba, [int]$setores) {
    $ErrorActionPreference = 'Continue'
    $saida = & $cli hash $alvo "--lba=$lba" -n $setores 2>&1
    $linha = $saida | Where-Object { "$_" -match 'SHA-256 \.+ ([0-9A-F]{64})' } | Select-Object -First 1
    if ("$linha" -match '([0-9A-F]{64})') { return $Matches[1] }
    return ''
}

# Tabela de particoes vazia no estilo pedido. Depois do Clear-Disk, um disco
# FIXO volta a RAW e pede Initialize-Disk; uma midia REMOVIVEL continua
# inicializada ("The disk has already been initialized") e muda de estilo
# com Set-Disk -PartitionStyle.
function PrepararTabela([string]$estilo) {
    $d = Get-Disk -Number $Disco
    if ($d.PartitionStyle -eq 'RAW') {
        Initialize-Disk -Number $Disco -PartitionStyle $estilo -ErrorAction Stop
    } elseif ($d.PartitionStyle -ne $estilo) {
        Set-Disk -Number $Disco -PartitionStyle $estilo -ErrorAction Stop
    }
}

# ------------------------------------------------------------------ travas
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'execute como administrador' }
$sistema = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).DiskNumber
$d = Get-Disk -Number $Disco
Registrar "DiskEditor - matriz de formatos - $(Get-Date -Format 'dd/MM/yyyy HH:mm:ss')"
Registrar "commit: $(git -C $raiz log --oneline -1)"
Registrar "alvo: PhysicalDrive$Disco - $($d.FriendlyName), $($d.BusType), $([math]::Round($d.Size/1GB,2)) GiB"
if ($Disco -eq $sistema) { throw "PhysicalDrive$Disco e o disco do sistema. Recusado." }
if ($d.BusType -ne 'USB') { throw "PhysicalDrive$Disco nao e USB ($($d.BusType)). Recusado." }
if ($d.Size -lt 1GB -or $d.Size -gt 64GB) { throw "tamanho fora de 1-64 GiB. Recusado." }
if ($d.FriendlyName -notlike "*$Modelo*") { throw "o modelo '$($d.FriendlyName)' nao contem '$Modelo'. Recusado." }

# Outro teste rodando sobre o mesmo pendrive (teste-alvo-fisico.ps1) seria
# atropelado pelo diskpart: encerra.
Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" |
    Where-Object { $_.CommandLine -like '*teste-alvo-fisico.ps1*' -and $_.ProcessId -ne $PID } |
    ForEach-Object { Registrar "encerrando teste anterior (PID $($_.ProcessId))"; Stop-Process -Id $_.ProcessId -Force }
Start-Sleep -Seconds 2
# Um volume deixado desmontado por `mountvol /p` (teste anterior encerrado
# antes de devolver a letra) fica "nao montavel", e o diskpart clean falha
# com "device is not ready" (VDS: Cannot zero sectors, erro 15). Remonta.
Get-Partition -DiskNumber $Disco -ErrorAction SilentlyContinue | Where-Object { -not $_.DriveLetter } |
    ForEach-Object {
        $g = $_.AccessPaths | Where-Object { $_ -like '\\?\Volume*' } | Select-Object -First 1
        try {
            $_ | Add-PartitionAccessPath -AssignDriveLetter -ErrorAction Stop
            Registrar "volume remontado com letra ($g)"
        } catch {
            Registrar "nao foi possivel remontar ($g): $($_.Exception.Message)"
        }
    }
Start-Sleep -Seconds 2

$alvo = "\\.\PhysicalDrive$Disco"
$formatos = @(
    @{ Nome = 'FAT32 em MBR';  Tabela = 'mbr'; Fs = 'fat32'; Tamanho = '';     Monta = $true },
    @{ Nome = 'NTFS em MBR';   Tabela = 'mbr'; Fs = 'ntfs';  Tamanho = '';     Monta = $true },
    @{ Nome = 'NTFS em GPT';   Tabela = 'gpt'; Fs = 'ntfs';  Tamanho = '';     Monta = $true },
    @{ Nome = 'FAT32 em GPT';  Tabela = 'gpt'; Fs = 'fat32'; Tamanho = '';     Monta = $true },
    @{ Nome = 'exFAT em MBR';  Tabela = 'mbr'; Fs = 'exfat'; Tamanho = '';     Monta = $false; Diz = 'exFAT' },
    @{ Nome = 'FAT16 em MBR';  Tabela = 'mbr'; Fs = 'fat';   Tamanho = '1500'; Monta = $false; Diz = 'FAT16' }
)
$sistemaDoCmdlet = @{ fat32 = 'FAT32'; ntfs = 'NTFS'; exfat = 'exFAT'; fat = 'FAT' }

if ($Somente.Count -gt 0) {
    $formatos = $formatos | Where-Object { $n = $_.Nome; ($Somente | Where-Object { $n -like "*$_*" }) }
}
foreach ($f in $formatos) {
    $nome = $f.Nome
    Registrar "`n================ $nome ================"
    # ---------------------------------------------------------- 1. formatar
    # Pelos cmdlets de armazenamento, e nao por um roteiro de diskpart: no
    # GPT o volume novo leva um instante para "chegar", e o `format` do
    # diskpart, logo depois do `create partition`, falhava com "There is no
    # volume selected" (01/12/2026). Aqui o volume e ESPERADO antes de formatar,
    # e um volume nao formatado nunca recebe arquivos (o Windows abriria o
    # aviso "formate o disco" e o teste ficaria preso nele).
    $p = $null
    try {
        Clear-Disk -Number $Disco -RemoveData -RemoveOEM -Confirm:$false -ErrorAction Stop
        PrepararTabela $f.Tabela.ToUpper()
        $novo = if ($f.Tamanho) {
            New-Partition -DiskNumber $Disco -Size ([int64]$f.Tamanho * 1MB) -AssignDriveLetter -ErrorAction Stop
        } else {
            New-Partition -DiskNumber $Disco -UseMaximumSize -AssignDriveLetter -ErrorAction Stop
        }
        $vol = $null
        for ($i = 0; $i -lt 30 -and -not $vol; $i++) {
            Start-Sleep -Milliseconds 500
            $vol = Get-Volume -Partition (Get-Partition -DiskNumber $Disco -PartitionNumber $novo.PartitionNumber) -ErrorAction SilentlyContinue
        }
        if (-not $vol) { throw 'o volume da particao nova nao apareceu em 15 s' }
        Format-Volume -Partition (Get-Partition -DiskNumber $Disco -PartitionNumber $novo.PartitionNumber) `
            -FileSystem $sistemaDoCmdlet[$f.Fs] -NewFileSystemLabel 'DISKEDTEST' -Confirm:$false `
            -ErrorAction Stop | Out-Null
        Start-Sleep -Seconds 2
        $p = Get-Partition -DiskNumber $Disco -PartitionNumber $novo.PartitionNumber
        $fsReal = (Get-Volume -Partition $p).FileSystem
        Registrar "formatado pelo Windows: $($f.Tabela.ToUpper()), particao $($p.PartitionNumber), $fsReal"
        if (-not $fsReal) { throw 'o volume ficou sem sistema de arquivos (RAW)' }
    } catch {
        Registrar "formatacao falhou: $($_.Exception.Message)"
        $p = $null
    }
    if (-not $p -or -not $p.DriveLetter) { Conferir $nome 'formatado pelo Windows e com letra' $false; continue }
    $letra = $p.DriveLetter
    $numero = $p.PartitionNumber
    $inicio = [int64]($p.Offset / 512)
    $fim = $inicio + [int64]($p.Size / 512)
    Registrar "particao $numero, LBA $inicio a $($fim - 1), volume ${letra}:"

    # ------------------------------------------------- 2. arquivos do Windows
    $v = "${letra}:\"
    Set-Content -Encoding ascii -Path "$v\LEIAME.TXT" -Value 'Gravado pelo Windows para o DiskEditor ler.'
    Set-Content -Encoding ascii -Path "$v\Um nome de arquivo bem comprido para o VFAT.txt" -Value 'nome longo'
    Set-Content -Encoding ascii -Path "$v\SEGREDO.TXT" -Value 'este arquivo sera apagado'
    New-Item -ItemType Directory -Path "$v\PASTA" -Force | Out-Null
    for ($i = 0; $i -lt 6; $i++) { [IO.File]::WriteAllBytes("$v\PASTA\BLOCO$i.BIN", (New-Object byte[] (64KB))) }
    for ($i = 0; $i -lt 6; $i += 2) { Remove-Item "$v\PASTA\BLOCO$i.BIN" }
    Remove-Item "$v\SEGREDO.TXT"
    Write-VolumeCache -DriveLetter $letra

    # ------------------------------------------------------ 3. volume
    # O volume fica MONTADO: ao abrir o disco para escrita, o proprio
    # disco-cli trava e desmonta os volumes dele (FSCTL_LOCK_VOLUME e
    # FSCTL_DISMOUNT_VOLUME). O `mountvol /p` da versao anterior punha o
    # volume OFFLINE, e o Windows respondia ERROR_NOT_READY a escrita crua.
    $guid = $null
    Registrar "volume montado em ${letra}: (o disco-cli trava ao escrever)"

    try {
        # -------------------------------------------------------- 4. leitura
        $c = ExecutarCli @('particoes', $alvo)
        Conferir $nome "particoes le a tabela ($($f.Tabela.ToUpper()))" ($c -eq 0)
        $c = ExecutarCli @('volume', $alvo, "--particao=$numero")
        if ($f.Monta) {
            Conferir $nome 'volume monta e decodifica o setor de boot' ($c -eq 0)
            $c = ExecutarCli @('ls', $alvo, "--particao=$numero")
            Conferir $nome 'ls lista a raiz gravada pelo Windows' (
                $c -eq 0 -and $script:ultimaSaida -match 'LEIAME')
            $c = ExecutarCli @('cat', $alvo, "--particao=$numero", '\LEIAME.TXT')
            Conferir $nome 'cat le o conteudo do arquivo' (
                $c -eq 0 -and $script:ultimaSaida -match 'Gravado pelo Windows')
            $c = ExecutarCli @('ls', $alvo, "--particao=$numero", '\PASTA')
            Conferir $nome 'ls entra numa subpasta' ($c -eq 0 -and $script:ultimaSaida -match 'BLOCO1')
        } else {
            # Nao suportado: o certo e reconhecer e explicar, sem quebrar.
            Conferir $nome "volume recusa e diz que e $($f.Diz) (codigo 2, sem travar)" (
                $c -eq 2 -and $script:ultimaSaida -match 'nao pode ser montad' -and
                $script:ultimaSaida -match $f.Diz)
        }
        $c = ExecutarCli @('buscar', $alvo, '--texto=Gravado pelo Windows', "--particao=$numero",
                           '--max=1', '--sem-dono')
        Conferir $nome 'buscar acha o texto do arquivo nos setores' ($c -eq 0)

        # -------------------------------------------------------- 5. recusas
        $c = ExecutarCli @('editar', $alvo, '0', '446', '00', '--escrita', '--sim')
        Conferir $nome 'o setor 0 e recusado (codigo 3)' ($c -eq 3)
        if ($f.Monta) {
            $c = ExecutarCli @('editar', $alvo, "$inicio", '3', '00', '--escrita', '--sim',
                               "--particao=$numero")
            Conferir $nome 'o setor de boot do volume e recusado (codigo 3)' ($c -eq 3)

            # ------------------------------------- 6. editar -> desfazer
            $lba = $fim - 2048      # 1 MiB antes do fim da particao
            $h0 = ShaDaRegiao $alvo ($lba - 8) 16
            $c = ExecutarCli @('editar', $alvo, "$lba", '0', 'DE', 'AD', 'BE', 'EF', '--escrita',
                               '--sim', "--particao=$numero")
            Conferir $nome "editar perto do fim da particao (LBA $lba) e aceito" ($c -eq 0)
            $h1 = ShaDaRegiao $alvo ($lba - 8) 16
            Conferir $nome 'a regiao mudou' ($h1 -ne $h0 -and $h1 -ne '')
            $c = ExecutarCli @('desfazer', $alvo, '--escrita', '--sim')
            $h2 = ShaDaRegiao $alvo ($lba - 8) 16
            Conferir $nome 'desfazer devolve a regiao IDENTICA (SHA-256 dos 16 setores)' (
                $c -eq 0 -and $h2 -eq $h0 -and $h0 -ne '')
        }
    } finally {
        if ($guid) { mountvol "${letra}:\" $guid | Out-Null }
        $reg = Join-Path $env:ProgramData "DiskEditor\PhysicalDrive$Disco.desfazer.txt"
        if (Test-Path $reg) { Remove-Item $reg -Force }
    }
}

# --------------------------------------------- deixa o pendrive em FAT32/MBR
try {
    Clear-Disk -Number $Disco -RemoveData -RemoveOEM -Confirm:$false -ErrorAction Stop
    PrepararTabela 'MBR'
    $novo = New-Partition -DiskNumber $Disco -UseMaximumSize -AssignDriveLetter -ErrorAction Stop
    for ($i = 0; $i -lt 30 -and -not (Get-Volume -Partition $novo -ErrorAction SilentlyContinue); $i++) {
        Start-Sleep -Milliseconds 500
    }
    Format-Volume -Partition $novo -FileSystem FAT32 -NewFileSystemLabel 'DISKEDITOR' -Confirm:$false |
        Out-Null
    Registrar "`npendrive devolvido em FAT32 (MBR), rotulo DISKEDITOR"
} catch {
    Registrar "`nNAO foi possivel devolver o pendrive em FAT32: $($_.Exception.Message)"
}

Registrar "`n================ resumo ================"
foreach ($g in ($script:resumo | Group-Object Formato)) {
    $ok = ($g.Group | Where-Object Ok).Count
    Registrar ("{0,-14} {1}/{2} OK" -f $g.Name, $ok, $g.Count)
}
Registrar "`n== fim: $script:falhas falha(s). Log em $log"
