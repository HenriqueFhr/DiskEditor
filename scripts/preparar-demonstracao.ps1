<#
    Deixa TRES discos prontos para a demonstracao da GUI, ao mesmo tempo, para
    nao formatar nada durante a apresentacao. Exige ADMINISTRADOR.

        pendrive   FAT32 sobre MBR    (onde se mostra a escrita)
        VHD 1      NTFS  sobre MBR    (mesma tabela, outro sistema de arquivos)
        VHD 2      NTFS  sobre GPT    (mesmo sistema de arquivos, outra tabela)

    Os tres recebem os mesmos arquivos de demonstracao (formatar-pendrive.ps1):
    LEIAME.TXT, nome longo, PASTA\ com blocos apagados, FRAGMENT.BIN em 5
    fragmentos e SEGREDO.TXT gravado e apagado. Na GUI eles aparecem juntos
    na lista do painel Dispositivo.

    !!! APAGA O PENDRIVE. !!!  Os VHDs ficam em Documentos\diskeditor-demo-*.vhd.

    uso:  .\scripts\preparar-demonstracao.ps1 -Disco 1 -Modelo Kingston
          ... -SemPendrive   so cria os VHDs (o pendrive fica como esta)
          ... -Anexar        depois de reiniciar: so anexa de novo os VHDs que
                             ja existem, sem formatar (o Windows nao os
                             reanexa sozinho)
          ... -Remover       desanexa e apaga os VHDs
#>
param(
    [int]$Disco = -1,
    [string]$Modelo = '',
    [switch]$SemPendrive,
    [switch]$Anexar,
    [switch]$Remover,
    [int]$TamanhoMB = 512
)
$ErrorActionPreference = 'Stop'
$raiz = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'execute como administrador' }

$formatar = Join-Path $raiz 'scripts\formatar-pendrive.ps1'
$pasta = Join-Path $env:USERPROFILE 'Documents'
$vhds = [ordered]@{
    'ntfs-mbr' = Join-Path $pasta 'diskeditor-demo-ntfs-mbr.vhd'
    'ntfs-gpt' = Join-Path $pasta 'diskeditor-demo-ntfs-gpt.vhd'
}

function Get-DiscoDoVhd([string]$arquivo) {
    $img = Get-DiskImage -ImagePath $arquivo -ErrorAction SilentlyContinue
    if ($img -and $img.Attached) { return ($img | Get-Disk).Number }
    return $null
}

function Dismount-Vhd([string]$arquivo) {
    if (Test-Path $arquivo) {
        if (Get-DiscoDoVhd $arquivo) { Dismount-DiskImage -ImagePath $arquivo | Out-Null }
    }
}

# O registro de desfazer de um disco que acabou de ser formatado descreve um
# conteudo que nao existe mais. Ele e ARQUIVADO (renomeado, na mesma pasta
# protegida), nunca apagado, para a demonstracao comecar com o journal vazio.
function Save-RegistroAntigo([int]$numero) {
    $registro = Join-Path $env:ProgramData "DiskEditor\PhysicalDrive$numero.desfazer.txt"
    if (Test-Path $registro) {
        $antigo = $registro -replace '\.txt$', (".antigo-{0:yyyyMMdd-HHmmss}.txt" -f (Get-Date))
        Rename-Item $registro $antigo
        Write-Host "registro de desfazer antigo arquivado: $antigo"
    }
}

Get-Process diskeditor, disco-cli -ErrorAction SilentlyContinue | ForEach-Object {
    throw "feche o $($_.ProcessName) (PID $($_.Id)) antes de preparar"
}

if ($Remover) {
    foreach ($arquivo in $vhds.Values) {
        Dismount-Vhd $arquivo
        if (Test-Path $arquivo) { Remove-Item $arquivo; Write-Host "removido: $arquivo" }
    }
    return
}

if ($Anexar) {
    foreach ($f in $vhds.Keys) {
        $arquivo = $vhds[$f]
        if (-not (Test-Path $arquivo)) { Write-Host "nao existe (rode sem -Anexar): $arquivo"; continue }
        if (-not (Get-DiscoDoVhd $arquivo)) { Mount-DiskImage -ImagePath $arquivo | Out-Null }
    }
} else {
    if (-not $SemPendrive) {
        if ($Disco -lt 0 -or -not $Modelo) { throw 'informe -Disco e -Modelo do pendrive (ou use -SemPendrive)' }
        & $formatar -Disco $Disco -Modelo $Modelo -Formato fat32-mbr
        Save-RegistroAntigo $Disco
    }
    foreach ($f in $vhds.Keys) {
        $arquivo = $vhds[$f]
        Write-Host "`n== VHD $f ($TamanhoMB MiB): $arquivo"
        Dismount-Vhd $arquivo
        if (Test-Path $arquivo) { Remove-Item $arquivo }
        # O diskpart so cria o arquivo (VHD fixo); anexar e formatar vao por
        # cmdlets, que esperam o volume existir.
        $roteiro = Join-Path $env:TEMP 'diskeditor-demo-diskpart.txt'
        Set-Content -Encoding ascii -Path $roteiro -Value "create vdisk file=`"$arquivo`" maximum=$TamanhoMB type=fixed"
        diskpart /s $roteiro | Out-Null
        Remove-Item $roteiro
        if (-not (Test-Path $arquivo)) { throw "o diskpart nao criou $arquivo" }
        Mount-DiskImage -ImagePath $arquivo | Out-Null
        $n = $null
        for ($i = 0; $i -lt 20 -and -not $n; $i++) { Start-Sleep -Milliseconds 300; $n = Get-DiscoDoVhd $arquivo }
        if (-not $n) { throw "o VHD $arquivo nao apareceu como disco" }
        & $formatar -Disco $n -Modelo 'Virtual' -Formato $f -Virtual
        Save-RegistroAntigo $n
    }
}

Write-Host "`n================ PRONTO PARA A DEMONSTRACAO"
Get-Disk | Where-Object { $_.BusType -in 'USB', 'File Backed Virtual' } | Sort-Object Number | ForEach-Object {
    $p = Get-Partition -DiskNumber $_.Number -ErrorAction SilentlyContinue | Where-Object { $_.Type -notin 'Reserved' } | Select-Object -First 1
    $fs = if ($p) { (Get-Volume -Partition $p -ErrorAction SilentlyContinue).FileSystem } else { '?' }
    "  \\.\PhysicalDrive{0,-3} {1,-28} {2,-6} sobre {3,-4}  particao {4} no LBA {5}" -f $_.Number, $_.FriendlyName,
        $fs, $_.PartitionStyle, $p.PartitionNumber, ($p.Offset / 512)
}
Write-Host "`nAbra o DiskEditor COMO ADMINISTRADOR: os tres aparecem no painel Dispositivo."
Write-Host "Depois de reiniciar o PC, rode de novo com -Anexar (os VHDs nao voltam sozinhos)."
