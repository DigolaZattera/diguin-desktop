# Abre o Diguin em modo de teste, fotografa cada tela e confere o que aconteceu.
$raiz = Split-Path $PSScriptRoot
$exe = Join-Path $raiz 'build\dev\Diguin.exe'; $fora = Join-Path $raiz 'conferir'
New-Item -ItemType Directory -Force $fora | Out-Null
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
$v = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
"$($v.ProductName) $($v.DisplayVersion) build $($v.CurrentBuildNumber).$($v.UBR)"
"tela: $([Windows.Forms.Screen]::PrimaryScreen.Bounds)  sessao: $((Get-Process -Id $PID).SessionId)  explorer: $(@(Get-Process explorer -ErrorAction SilentlyContinue).Count)"
Start-Transcript (Join-Path $fora "resumo.txt") | Out-Null
$falhas = 0
$telas = [ordered]@{ 'inicio' = 'hover:300,40'; 'boas-vindas' = 'welcome'; 'sobre' = 'prefs:5'; 'aparencia' = 'prefs:1'; 'spotlight' = 'spotlight'; 'launchpad' = 'launchpad'; 'central' = 'cc'; 'abrir-janela' = 'win:open:Teste' }
foreach ($t in $telas.Keys) {
    $dados = Join-Path $env:TEMP "diguin-$t"; Remove-Item $dados -Recurse -Force -ErrorAction SilentlyContinue; New-Item -ItemType Directory $dados | Out-Null
    $np = $null
    if ($t -eq 'abrir-janela') { $np = Start-Process powershell -ArgumentList '-NoProfile -Command "$Host.UI.RawUI.WindowTitle=''Teste''; Start-Sleep 12"' -PassThru; Start-Sleep 2 }
    $p = Start-Process $exe -ArgumentList "--dev --data=$dados --cmd hover:off --cmd $($telas[$t]) --exit-after=5000" -PassThru
    $null = $p.Handle
    Start-Sleep -Milliseconds 3300
    $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object Drawing.Bitmap $b.Width, $b.Height; $g = [Drawing.Graphics]::FromImage($bmp)
    try { $g.CopyFromScreen(0, 0, 0, 0, $bmp.Size) } catch { "  sem foto: $($_.Exception.Message)" }
    $bmp.Save((Join-Path $fora "$t.png"))
    if (-not $p.WaitForExit(8000)) { $p.Kill(); "  ${t}: nao encerrou"; $falhas++ }
    elseif ($p.ExitCode -ne 0) { "  ${t}: saiu com $($p.ExitCode)"; $falhas++ }
    if ($np) { Stop-Process -Id $np.Id -Force -ErrorAction SilentlyContinue }
    "== $t"; Get-Content (Join-Path $dados 'diguin.log') -Encoding UTF8 -ErrorAction SilentlyContinue | ForEach-Object { "  $_" }
    Copy-Item (Join-Path $dados 'diguin.log') (Join-Path $fora "$t.log") -ErrorAction SilentlyContinue
}
Stop-Transcript | Out-Null
exit $falhas
