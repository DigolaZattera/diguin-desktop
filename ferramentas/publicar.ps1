# publicar.cmd 2.1.1 "O que mudou" "Outra coisa que mudou"
param([string]$Versao, [Parameter(ValueFromRemainingArguments)][string[]]$Novidades)
$ErrorActionPreference = 'Stop'
$raiz = Split-Path $PSScriptRoot
Set-Location $raiz
$utf8 = New-Object Text.UTF8Encoding $false
function Invoke-Git { & git @args; if ($LASTEXITCODE) { throw "git $($args[0]) falhou" } }
try {
    if ($Versao -notmatch '^(\d{1,5})\.(\d{1,5})\.(\d{1,5})$') { throw 'Diga a versao, por exemplo:  publicar.cmd 2.1.1 "Corrige o Dock"' }
    $n = $Matches[1], $Matches[2], $Matches[3]
    if (-not $Novidades) { throw 'Escreva entre aspas o que mudou: e o que as pessoas vao ler ao atualizar.' }
    if ((git branch --show-current) -ne 'main') { throw 'Volte para o ramo main antes de publicar.' }
    Invoke-Git fetch --quiet --tags origin
    $ultima = git tag --list 'v*' | ForEach-Object { [version]$_.TrimStart('v') } | Sort-Object | Select-Object -Last 1
    if ($ultima -and [version]$Versao -le $ultima) { throw "A ultima versao publicada e a $ultima. Use um numero maior." }

    $arq = Join-Path $raiz 'src\version.h'; $t = [IO.File]::ReadAllText($arq)
    $t = $t -replace 'DIGUIN_MAJOR \d+', "DIGUIN_MAJOR $($n[0])" -replace 'DIGUIN_MINOR \d+', "DIGUIN_MINOR $($n[1])" -replace 'DIGUIN_PATCH \d+', "DIGUIN_PATCH $($n[2])"
    [IO.File]::WriteAllText($arq, $t, $utf8)
    $arq = Join-Path $raiz 'NOVIDADES.md'; $t = [IO.File]::ReadAllText($arq) -replace "`r", ''
    if ($t -notmatch "(?m)^## $([regex]::Escape($Versao))$") {
        $nova = "## $Versao`n`n" + (($Novidades | ForEach-Object { "- $_" }) -join "`n") + "`n`n"
        $i = $t.IndexOf('## '); if ($i -lt 0) { $t += "`n"; $i = $t.Length }
        [IO.File]::WriteAllText($arq, $t.Insert($i, $nova), $utf8)
    }
    Write-Host 'Compilando para conferir...'
    & (Join-Path $raiz 'build.cmd') release
    if ($LASTEXITCODE) { throw 'Nao compilou. Nada foi publicado.' }
    & (Join-Path $PSScriptRoot 'preparar.ps1') -Etiqueta "v$Versao" | Out-Null

    Invoke-Git add -A
    git diff --cached --quiet
    if ($LASTEXITCODE) { Invoke-Git commit --quiet -m "Versao $Versao" }
    Invoke-Git tag "v$Versao"
    Invoke-Git push --quiet --atomic origin main "v$Versao"
    Write-Host "Enviado. Em alguns minutos a versao $Versao aparece para todo mundo:"
    Write-Host 'https://github.com/DigolaZattera/diguin-desktop/actions'
} catch { Write-Host "ERRO: $($_.Exception.Message)" -ForegroundColor Red; exit 1 }
