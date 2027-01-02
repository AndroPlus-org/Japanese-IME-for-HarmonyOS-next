# Make the distributable zip from desktop\build\dist (run build.bat first).
#   powershell -ExecutionPolicy Bypass -File package.ps1 -Version 0.1.0 [-Out <folder>]
param([Parameter(Mandatory = $true)][string]$Version, [string]$Out)
$ErrorActionPreference = 'Stop'
$dist = Join-Path $PSScriptRoot '..\build\dist'
if (-not $Out) { $Out = Join-Path $PSScriptRoot '..\build' }
$name = "shunti-IME-windows-$Version"
$stage = Join-Path $env:TEMP $name
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage | Out-Null
$files = 'install.bat', 'uninstall.bat', 'install.ps1', 'README.txt', 'LICENSE.txt', 'shunti_settings.exe', 'shunti_hand.exe', 'shunti_clip.exe', 'shunti_kana_fix.exe',
         'shunti_ime_x64.dll', 'shunti_ime_x86.dll', 'shunti_ime_arm64.dll', 'kkc_lex.bin', 'kkc_model.bin', 'kkc_variants.tsv', 'kkc_register.bin', 'kkc_synonyms.tsv', 'kkc_proof.tsv', 'kkc_homophones.tsv', 'kkc_model_light.bin', 'kkc_model_s2.bin', 'kkc_model_m5.bin',
         'kkc_model_pure.bin', 'kkc_lex_clean.bin', 'kkc_variants_clean.tsv',
         'shunti_host.exe', 'shunti_voice.exe', 'shunti_host_arm64.exe', 'shunti_voice_arm64.exe', 'voice_e3.bin', 'voice_xs3l0.bin', 'voice_hear_ops.tsv', 'voice_variants.tsv'   # 0.8.4: 常駐のプロセスと声の入力 (ES4 int8 + XS4L BD)
foreach ($f in $files) { Copy-Item (Join-Path $dist $f) (Join-Path $stage $f) }
# 候補の意味の表
Copy-Item (Join-Path $dist 'kkc_meanings.tsv') $stage
# 英語の予測の語の一覧
Copy-Item (Join-Path $dist 'english_words.tsv') $stage
# 近くの駅・市区町村の表
Copy-Item (Join-Path $dist 'near_places.tsv') $stage
# 分野別の追加辞書の表
Copy-Item (Join-Path $dist 'field_words.tsv') $stage
# 同じ読みの語を選び直す表
Copy-Item (Join-Path $dist 'kkc_context.bin') $stage
# 大きな AI のプロセスと、その計算の部品 (llama.cpp の DLL)
Copy-Item (Join-Path $dist 'shunti_llm.exe') $stage
Copy-Item (Join-Path $dist 'llm') $stage -Recurse
foreach ($f in 'llama.dll', 'ggml.dll', 'ggml-base.dll', 'ggml-vulkan.dll', 'ggml-cpu-x64.dll', 'LICENSE') { if (-not (Test-Path (Join-Path $stage "llm\$f"))) { throw "llm\$f がありません (tools\fetch_llama.ps1 を先に)" } }
# キー配列の表 (install.ps1 が layout_*.bnz・.txt を全部写す)
Get-ChildItem -LiteralPath $dist -Filter 'layout_*' -File | Where-Object { $_.Extension -in '.bnz', '.txt', '.tsv' } | Copy-Item -Destination $stage
$zip = Join-Path $Out "$name.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal
Remove-Item $stage -Recurse -Force
Get-Item $zip | Select-Object FullName, Length
