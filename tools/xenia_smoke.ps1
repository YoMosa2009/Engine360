# Engine360 Xenia smoke test: runs a built default.xex headless in the Xenia Canary emulator for N frames.
#   powershell -NoProfile -File tools\xenia_smoke.ps1 -Game hello360 [-Frames 120] [-Capture] [-Xenia <xenia_canary.exe>]
# Uses build\<game>\xbox360\usb\<game> from tools/build.sh. Writes build\<game>\xenia\<timestamp>\ with xenia.log,
# e360_log.txt and (with -Capture) frame-12 PPM captures (e360_scene.ppm / e360_final.ppm). Emulator evidence only:
# real-console acceptance is a separate step.
param([Parameter(Mandatory=$true)][string]$Game,[int]$Frames=120,[int]$TimeoutSeconds=240,[switch]$Capture,
      [string]$Xenia='',[string]$Gpu='')
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
if(-not $Xenia){  # -Xenia, else $env:E360_XENIA, else E360_XENIA in tools\local.env, else toolchain\xenia\xenia_canary.exe
  $Xenia=$env:E360_XENIA
  $localEnv=Join-Path $PSScriptRoot 'local.env'
  if(-not $Xenia -and (Test-Path -LiteralPath $localEnv)){
    $line=Get-Content -LiteralPath $localEnv | Where-Object { $_ -match '^E360_XENIA=' } | Select-Object -First 1
    if($line){$Xenia=$line.Substring(11)}
  }
  if(-not $Xenia){$Xenia=Join-Path $root 'toolchain\xenia\xenia_canary.exe'}
}
$usb=Join-Path $root "build\$Game\xbox360\usb\$Game"
if(-not (Test-Path -LiteralPath (Join-Path $usb 'default.xex'))){throw "build first: tools/build.sh xbox360 <game folder> ($usb)"}
if(-not (Test-Path -LiteralPath $Xenia)){throw "Xenia Canary not found: $Xenia (set E360_XENIA or tools\local.env; docs/TOOLCHAIN.md)"}
$out=Join-Path $root ("build\$Game\xenia\"+(Get-Date -Format 'yyyyMMdd_HHmmss'))
New-Item -ItemType Directory -Path $out | Out-Null
Copy-Item -Recurse -Path (Join-Path $usb '*') -Destination $out
$launch="--smokeframes $Frames"
if($Capture){$launch+=' --gpucapture'}
Set-Content -LiteralPath (Join-Path $out 'launch_args.txt') -Value $launch -Encoding ascii
$storage=Join-Path $out 'emulator_storage'
New-Item -ItemType Directory -Path $storage | Out-Null
$a=@((Join-Path $out 'default.xex'),'--headless=true','--mute=true',"--storage_root=$storage","--cache_root=$storage/cache","--content_root=$storage/content","--log_file=$out/xenia.log")
if($Gpu){$a+="--gpu=$Gpu"}
if($Capture){$a+='--readback_resolve=full'}  # copy GPU resolves back to guest memory so captures can read them
$proc=Start-Process -FilePath $Xenia -ArgumentList $a -WorkingDirectory $out -WindowStyle Hidden -RedirectStandardOutput (Join-Path $out 'stdout.log') -RedirectStandardError (Join-Path $out 'stderr.log') -PassThru
$null=$proc.Handle
$deadline=(Get-Date).AddSeconds($TimeoutSeconds);$failed=$false;$completed=$false
while(-not $proc.WaitForExit(1000) -and (Get-Date) -lt $deadline){
  $log=Join-Path $out 'xenia.log'
  if(Test-Path -LiteralPath $log){
    $tail=Get-Content -LiteralPath $log -Tail 60
    if($tail -match 'FATAL:'){$failed=$true;break}
    if($tail -match 'Engine360: exit 0'){$completed=$true;Start-Sleep -Seconds 2;break}
  }
}
$timedOut=-not $proc.HasExited -and -not $failed -and -not $completed
if(-not $proc.HasExited){Stop-Process -Id $proc.Id;$proc.WaitForExit()}
$result=[ordered]@{game=$Game;frames=$Frames;completed=$completed;guest_failure=$failed;timed_out=$timedOut;evidence=$out}
$result|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $out 'result.json') -Encoding utf8
$result|ConvertTo-Json
if(Test-Path -LiteralPath (Join-Path $out 'e360_log.txt')){'--- e360_log.txt';Get-Content -LiteralPath (Join-Path $out 'e360_log.txt')}
if(-not $completed){exit 1}
