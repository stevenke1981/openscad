[CmdletBinding()]
param([switch]$Hardware, [switch]$AllowWrite, [switch]$Mcp)
$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot 'windows/openscad-rescue.exe'
if (!(Test-Path -LiteralPath $exe)) {
    $exe = Join-Path $PSScriptRoot '../../build/agent/openscad-rescue.exe'
}
$python = $env:RESCUE_PYTHON
if (!$python) {
    foreach ($rel in '../../py/Scripts/python.exe','../../build/esp32-rescue/py/Scripts/python.exe') {
        $candidate = Join-Path $PSScriptRoot $rel
        if (Test-Path -LiteralPath $candidate) {
            $python = (Resolve-Path -LiteralPath $candidate).Path
            break
        }
    }
}
if (!$python) { $python = (Get-Command python -CommandType Application | Select-Object -First 1).Source }
$run = [Diagnostics.ProcessStartInfo]::new((Resolve-Path -LiteralPath $exe).Path)
$run.UseShellExecute = $false
$run.WorkingDirectory = (Get-Location).Path
$run.Environment['RESCUE_PYTHON'] = $python
if (!(Test-Path -LiteralPath (Join-Path $PSScriptRoot 'windows/openscad-rescue.exe'))) {
    $sdk = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../build/live/msys/ucrt64')).Path
    $cache = Join-Path $PSScriptRoot '../../build/agent/CMakeCache.txt'
    $compiler = (Select-String '^CMAKE_CXX_COMPILER:FILEPATH=' -LiteralPath $cache).Line.Split('=')[1]
    $run.Environment['PATH'] = "$(Split-Path $compiler);$sdk/bin;$env:PATH"
    $run.Environment['QT_PLUGIN_PATH'] = "$sdk/share/qt6/plugins"
}
$run.ArgumentList.Add('--gui')
if ($Hardware) { $run.ArgumentList.Add('--hardware') }
if ($AllowWrite) { $run.ArgumentList.Add('--allow-write') }
if ($Mcp) { $run.ArgumentList.Add('--mcp') }
$proc = [Diagnostics.Process]::Start($run)
$proc.WaitForExit()
exit $proc.ExitCode
