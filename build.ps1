# 一键构建并运行单元测试
#   ./build.ps1                    # Debug 构建 + 全部测试
#   ./build.ps1 -Config Release    # Release 构建
#   ./build.ps1 -Filter Vector     # 只运行名字包含 Vector 的测试
#   ./build.ps1 -Config Release -Bench          # Release 构建后运行微基准（step-18）
#   ./build.ps1 -Config Release -Bench HashMap  # 只运行名字包含 HashMap 的基准
param(
  [string]$Config = "Debug",
  [string]$Filter = "",
  [string]$ToolsDir = "$env:USERPROFILE\tools",
  [switch]$Bench
)
$ErrorActionPreference = "Stop"
$env:PATH = "$ToolsDir\mingw64\bin;$ToolsDir\cmake\bin;$env:PATH"
$root = $PSScriptRoot
$build = Join-Path $root "build\$Config"

cmake -S $root -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config" -DCMAKE_CXX_COMPILER=g++
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Bench) {
  $benchExe = Join-Path $build "wtf_benchmarks.exe"
  if ($Filter) { & $benchExe $Filter } else { & $benchExe }
  exit $LASTEXITCODE
}

$exe = Join-Path $build "wtf_unittests.exe"
if ($Filter) { & $exe "--filter=$Filter" } else { & $exe }
exit $LASTEXITCODE
