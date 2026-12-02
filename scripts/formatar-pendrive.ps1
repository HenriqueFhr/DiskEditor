<#
    Formata um PENDRIVE DE TESTE num formato pre-definido, PELO WINDOWS, para
    demonstrar o DiskEditor sobre ele. Exige ADMINISTRADOR.

    !!! APAGA O PENDRIVE INTEIRO. !!!

    Formatos (-Formato):
        fat32-mbr   FAT32 numa particao MBR (o mais comum)
        fat32-gpt   FAT32 numa particao GPT
        ntfs-mbr    NTFS numa particao MBR
        ntfs-gpt    NTFS numa particao GPT
        exfat-mbr   exFAT (o programa reconhece e explica, nao monta)
        fat16-mbr   FAT16 numa particao de 1500 MiB (idem)

    Depois de formatar, grava pelo Windows os arquivos de demonstracao:
    LEIAME.TXT (texto), um nome longo, PASTA\ com blocos, e um SEGREDO.TXT
    gravado e APAGADO - o conteudo continua nos setores, e o `buscar` acha.

    Travas: o disco precisa ser USB, ter entre 1 e 64 GiB, nao ser o disco do
    sistema, e o modelo tem de conter -Modelo. Com -Virtual, aceita em vez
    disso um disco virtual (VHD anexado, barramento "File Backed Virtual") de
    64 MiB a 64 GiB - e o que o preparar-demonstracao.ps1 usa.

    uso:  .\scripts\formatar-pendrive.ps1 -Disco 1 -Modelo Kingston -Formato ntfs-gpt
          ... -SemArquivos     so formata, sem os arquivos de demonstracao
#>
param(
    [Parameter(Mandatory = $true)][int]$Disco,
    [Parameter(Mandatory = $true)][string]$Modelo,
    [Parameter(Mandatory = $true)]
    [ValidateSet('fat32-mbr', 'fat32-gpt', 'ntfs-mbr', 'ntfs-gpt', 'exfat-mbr', 'fat16-mbr')]
    [string]$Formato,
    [switch]$SemArquivos,
    [switch]$Virtual
)
$ErrorActionPreference = 'Stop'
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'execute como administrador' }

$sistema = (Get-Partition -DriveLetter ($env:SystemDrive.Substring(0, 1))).DiskNumber
$d = Get-Disk -Number $Disco
Write-Host "alvo: PhysicalDrive$Disco - $($d.FriendlyName), $($d.BusType), $([math]::Round($d.Size/1GB,2)) GiB"
if ($Disco -eq $sistema) { throw "PhysicalDrive$Disco e o disco do sistema. Recusado." }
if ($Virtual) {
    if ($d.BusType -ne 'File Backed Virtual') { throw "PhysicalDrive$Disco nao e um disco virtual ($($d.BusType)). Recusado." }
    if ($d.Size -lt 64MB -or $d.Size -gt 64GB) { throw 'tamanho fora de 64 MiB - 64 GiB. Recusado.' }
} else {
    if ($d.BusType -ne 'USB') { throw "PhysicalDrive$Disco nao e USB ($($d.BusType)). Recusado." }
    if ($d.Size -lt 1GB -or $d.Size -gt 64GB) { throw 'tamanho fora de 1-64 GiB. Recusado.' }
}
if ($d.FriendlyName -notlike "*$Modelo*") { throw "o modelo '$($d.FriendlyName)' nao contem '$Modelo'. Recusado." }

$sistemaDeArquivos, $tabela = $Formato.Split('-')
$fs = @{ fat32 = 'FAT32'; ntfs = 'NTFS'; exfat = 'exFAT'; fat16 = 'FAT' }[$sistemaDeArquivos]
$estilo = $tabela.ToUpper()

# Uma GUI ou CLI com o pendrive aberto para escrita segura a trava do volume.
Get-Process diskeditor, disco-cli -ErrorAction SilentlyContinue | ForEach-Object {
    throw "feche o $($_.ProcessName) (PID $($_.Id)) antes de formatar"
}

Write-Host "formatando em $fs sobre $estilo ..."
# Um VHD recem-criado ja chega RAW, e o Clear-Disk recusa disco nao inicializado.
if ((Get-Disk -Number $Disco).PartitionStyle -ne 'RAW') {
    Clear-Disk -Number $Disco -RemoveData -RemoveOEM -Confirm:$false
}
# Disco fixo volta a RAW e pede Initialize-Disk; midia removivel continua
# inicializada e troca de estilo com Set-Disk.
$atual = (Get-Disk -Number $Disco).PartitionStyle
if ($atual -eq 'RAW') {
    Initialize-Disk -Number $Disco -PartitionStyle $estilo
} elseif ($atual -ne $estilo) {
    Set-Disk -Number $Disco -PartitionStyle $estilo
}
$p = if ($sistemaDeArquivos -eq 'fat16') {
    New-Partition -DiskNumber $Disco -Size 1500MB -AssignDriveLetter
} else {
    New-Partition -DiskNumber $Disco -UseMaximumSize -AssignDriveLetter
}
# O volume de uma particao nova leva um instante para existir (no GPT, o
# `format` do diskpart falhava se fosse imediato).
for ($i = 0; $i -lt 30 -and -not (Get-Volume -Partition $p -ErrorAction SilentlyContinue); $i++) {
    Start-Sleep -Milliseconds 500
}
Format-Volume -Partition $p -FileSystem $fs -NewFileSystemLabel 'DISKEDITOR' -Confirm:$false | Out-Null
Start-Sleep -Seconds 1
$p = Get-Partition -DiskNumber $Disco -PartitionNumber $p.PartitionNumber
$letra = $p.DriveLetter

if (-not $SemArquivos) {
    $v = "${letra}:\"
    Set-Content -Encoding ascii -Path "$v\LEIAME.TXT" -Value 'Gravado pelo Windows para o DiskEditor ler.'
    Set-Content -Encoding ascii -Path "$v\Um nome de arquivo bem comprido para o VFAT.txt" -Value 'nome longo'
    # SEGREDO.TXT tem 8 KiB (grande demais para ficar residente no registro
    # da MFT) e e gravado direto no disco: assim o conteudo chega a um cluster
    # antes de o arquivo ser apagado, e o `buscar` o acha sempre, no FAT e no
    # NTFS. Pequeno e so em cache, o NTFS as vezes nem gravava o registro.
    $segredo = [Text.Encoding]::ASCII.GetBytes(('ARQUIVO CONFIDENCIAL - este arquivo sera apagado. ' * 170).Substring(0, 8192))
    $arq = New-Object IO.FileStream ("$v\SEGREDO.TXT", [IO.FileMode]::Create, [IO.FileAccess]::Write,
        [IO.FileShare]::None, 4096, [IO.FileOptions]::WriteThrough)
    $arq.Write($segredo, 0, $segredo.Length)
    $arq.Flush($true)
    $arq.Close()
    Write-VolumeCache -DriveLetter $letra
    New-Item -ItemType Directory -Path "$v\PASTA" -Force | Out-Null
    for ($i = 0; $i -lt 8; $i++) { [IO.File]::WriteAllBytes("$v\PASTA\BLOCO$i.BIN", (New-Object byte[] (64KB))) }
    for ($i = 0; $i -lt 8; $i += 2) { Remove-Item "$v\PASTA\BLOCO$i.BIN" }
    # O alocador do Windows segue em frente em vez de reaproveitar os buracos
    # dos blocos apagados, entao a fragmentacao e forcada: FRAGMENT.BIN e
    # INTERCAL.TMP crescem alternados, 40 KiB por vez, com escrita direta
    # (cada pedaco e alocado na hora, depois do pedaco do outro arquivo).
    # Apagar o INTERCAL.TMP no fim deixa os buracos entre os trechos.
    $pedaco = New-Object byte[] (40KB)
    $aleatorio = New-Object Random 42
    for ($i = 0; $i -lt 5; $i++) {
        foreach ($nome in 'FRAGMENT.BIN', 'INTERCAL.TMP') {
            $aleatorio.NextBytes($pedaco)
            $arq = New-Object IO.FileStream ("$v\PASTA\$nome", [IO.FileMode]::Append, [IO.FileAccess]::Write,
                [IO.FileShare]::None, 4096, [IO.FileOptions]::WriteThrough)
            $arq.Write($pedaco, 0, $pedaco.Length)
            $arq.Flush($true)
            $arq.Close()
        }
    }
    Remove-Item "$v\PASTA\INTERCAL.TMP"
    Remove-Item "$v\SEGREDO.TXT"
    Write-VolumeCache -DriveLetter $letra
}

Write-Host ""
Write-Host "PRONTO: PhysicalDrive$Disco em $fs sobre $estilo, particao $($p.PartitionNumber), volume ${letra}:"
if (-not $SemArquivos) {
    Write-Host "arquivos: LEIAME.TXT, nome longo, PASTA\ (blocos e FRAGMENT.BIN fragmentado), SEGREDO.TXT apagado"
}
Write-Host ""
Write-Host "para ver no DiskEditor (como administrador):"
Write-Host "  disco-cli particoes \\.\PhysicalDrive$Disco"
Write-Host "  disco-cli ls \\.\PhysicalDrive$Disco --particao=$($p.PartitionNumber) --apagados"
Write-Host "  disco-cli buscar \\.\PhysicalDrive$Disco --texto=CONFIDENCIAL --particao=$($p.PartitionNumber) --max=1"
Write-Host "  disco-cli clusters \\.\PhysicalDrive$Disco \PASTA\FRAGMENT.BIN --particao=$($p.PartitionNumber)"
