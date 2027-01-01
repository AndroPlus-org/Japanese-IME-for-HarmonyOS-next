# Fetch the llama.cpp DLLs (MIT) used by shunti_llm.exe into models\llama. Version and contents are pinned.
#   powershell -ExecutionPolicy Bypass -File tools\fetch_llama.ps1
# To move to a newer version: change $Build and $Sha256, and update the headers in desktop\third_party\llama to the same version.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Build = 'b13876'
$Sha256 = '227f3851200b9dd7a9e9e1be385020ffbcb04a3307a6787c0f1ff24924fa4a86'
$root = Split-Path $PSScriptRoot -Parent
$to = Join-Path $root 'models\llama'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "shunti-llama-$Build"
if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
New-Item -ItemType Directory -Force -Path $tmp, $to | Out-Null
$zip = Join-Path $tmp 'llama.zip'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Invoke-WebRequest -UseBasicParsing "https://github.com/ggml-org/llama.cpp/releases/download/$Build/llama-$Build-bin-win-vulkan-x64.zip" -OutFile $zip
$got = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
if ($got -ne $Sha256) { throw "llama.cpp $Build : unexpected SHA-256 $got" }
Expand-Archive $zip (Join-Path $tmp 'x')
Get-ChildItem $to -File | Remove-Item -Force
foreach ($f in 'llama.dll', 'ggml.dll', 'ggml-base.dll', 'ggml-vulkan.dll', 'ggml-cpu-x64.dll', 'ggml-cpu-haswell.dll', 'ggml-cpu-alderlake.dll', 'ggml-cpu-zen4.dll', 'libomp.dll', 'LICENSE-LLVM-OpenMP') {
    $p = Get-ChildItem (Join-Path $tmp 'x') -Recurse -Filter $f | Select-Object -First 1
    if (-not $p) { throw "$f is not in the archive" }
    Copy-Item $p.FullName $to
}
Copy-Item (Join-Path $root 'desktop\third_party\llama\LICENSE') $to
Get-ChildItem $to | Select-Object Name, Length | Format-Table | Out-String
Remove-Item $tmp -Recurse -Force
