# Gera dist\atualizacao.txt (lido pelo atualizador) e dist\novidades.md (texto da Release).
param([Parameter(Mandatory)][string]$Etiqueta)
$ErrorActionPreference = 'Stop'
$raiz = Split-Path $PSScriptRoot
$exe = Join-Path $raiz 'dist\Diguin.exe'
$versao = $Etiqueta.TrimStart('v')
if ($versao -notmatch '^\d{1,5}\.\d{1,5}\.\d{1,5}$') { throw "Etiqueta invalida: $Etiqueta" }
$doExe = (Get-Item $exe).VersionInfo.ProductVersion.Trim()
if ($doExe -ne $versao) { throw "A etiqueta diz $versao, mas o programa diz $doExe. Use o publicar.cmd." }

# a secao "## 2.1.1" do NOVIDADES.md
$linhas = [IO.File]::ReadAllLines((Join-Path $raiz 'NOVIDADES.md'), [Text.Encoding]::UTF8)
$notas = @(); $dentro = $false
foreach ($l in $linhas) {
    if ($l -match '^## ') { $dentro = $l.Substring(3).Trim() -eq $versao; continue }
    if ($dentro -and $l.Trim()) { $notas += $l.Trim() }
}
if (-not $notas.Count) { throw "O NOVIDADES.md nao tem a secao '## $versao'." }
$simples = $notas | ForEach-Object { $_ -replace '^- ', '' }
$hash = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLower()
$txt = "versao=$versao`ntamanho=$((Get-Item $exe).Length)`nsha256=$hash`nnovidades=$($simples -join "`n")`n"
$utf8 = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText((Join-Path $raiz 'dist\atualizacao.txt'), $txt, $utf8)
[IO.File]::WriteAllText((Join-Path $raiz 'dist\novidades.md'), (($notas -join "`n") + "`n"), $utf8)
$txt
