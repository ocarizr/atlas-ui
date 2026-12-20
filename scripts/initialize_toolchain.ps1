[CmdletBinding()]
param([switch]$ExportForGitHub)

$ErrorActionPreference = 'Stop'
if ($ExportForGitHub -and (-not $env:GITHUB_PATH -or -not $env:GITHUB_ENV)) {
    throw 'GitHub environment files are required.'
}
$task_vs_where = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path -LiteralPath $task_vs_where)) { throw 'Visual Studio Installer is required.' }
$task_vs_root = & $task_vs_where -latest -version '[17.0,18.0)' -products '*' `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $task_vs_root) { throw 'Visual Studio 2022 C++ tools were not found.' }

$task_dev_command = Join-Path $task_vs_root 'Common7/tools/VsDevCmd.bat'
$task_version_file = Join-Path $task_vs_root 'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt'
$task_msvc = (Get-Content -LiteralPath $task_version_file -Raw).Trim()
if ($task_msvc -notmatch '^14\.\d+\.\d+$') { throw 'Invalid default VS 2022 toolset version.' }
$task_environment = & $env:ComSpec /d /c "call `"$task_dev_command`" -no_logo -arch=x64 -host_arch=x64 -vcvars_ver=$task_msvc >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'Developer environment initialization failed.' }

$env:VCPKG_VISUAL_STUDIO_PATH = $task_vs_root
$task_export_names = @('INCLUDE', 'LIB', 'LIBPATH', 'VCToolsInstallDir', 'VCToolsVersion', 'WindowsSdkDir', 'WindowsSDKVersion')
foreach ($task_line in $task_environment) {
    if ($task_line -match '^([^=]+)=(.*)$') {
        $task_name, $task_value = $Matches[1], $Matches[2]
        if ($task_name -ieq 'PATH' -or $task_name -in $task_export_names) {
            Set-Item -LiteralPath "Env:$task_name" -Value $task_value
        }
    }
}

$task_tool_directories = @(
    (Join-Path $task_vs_root 'VC/tools/Llvm/x64/bin'),
    (Join-Path $task_vs_root 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin'),
    (Join-Path $task_vs_root 'Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja')
)
$env:Path = ($task_tool_directories -join ';') + ';' + $env:Path
$task_msvc_root = Join-Path $task_vs_root "VC/Tools/MSVC/$task_msvc"
$task_sdk = ([string]$env:WindowsSDKVersion).TrimEnd('\', '/')
$task_stl_lib = $env:LIB.Split(';') | Where-Object { $_ -match '[/\\]MSVC[/\\][\d.]+[/\\]lib[/\\]x64[/\\]?$' } | Select-Object -First 1
if ($env:VCToolsInstallDir.TrimEnd('\', '/') -ine $task_msvc_root -or
    $env:VCToolsVersion -ne $task_msvc -or $task_sdk -notmatch '^10\.\d+\.\d+\.\d+$' -or
    (Get-Command cl.exe -CommandType Application).Source -ine (Join-Path $task_msvc_root 'bin/Hostx64/x64/cl.exe') -or
    (Get-Command link.exe -CommandType Application).Source -ine (Join-Path $task_msvc_root 'bin/Hostx64/x64/link.exe') -or
    $env:INCLUDE.Split(';')[0].TrimEnd('\', '/') -ine (Join-Path $task_msvc_root 'include') -or
    -not $task_stl_lib -or $task_stl_lib.TrimEnd('\', '/') -ine (Join-Path $task_msvc_root 'lib/x64')) {
    throw "Developer environment does not match MSVC $task_msvc and an x64 Windows SDK. Use a fresh PowerShell session."
}
$env:ATLAS_MSVC_VERSION = $task_msvc
$env:ATLAS_WINDOWS_SDK_VERSION = $task_sdk
$task_llvm = & clang-cl --version | Select-Object -First 1
if ($LASTEXITCODE -ne 0 -or -not $task_llvm) { throw 'Unable to identify clang-cl.' }
$env:VCPKG_DEFAULT_BINARY_CACHE = Join-Path (Split-Path -Parent $PSScriptRoot) '.tools/vcpkg-cache'
New-Item -ItemType Directory -Force -Path $env:VCPKG_DEFAULT_BINARY_CACHE | Out-Null
if ($ExportForGitHub) {
    # Every archive required by another runner must be in the persisted tree.
    $env:VCPKG_BINARY_SOURCES = "clear;files,$env:VCPKG_DEFAULT_BINARY_CACHE,readwrite"
} elseif (-not $env:VCPKG_BINARY_SOURCES) {
    $task_existing_cache = Join-Path $env:LOCALAPPDATA 'vcpkg/archives'
    $env:VCPKG_BINARY_SOURCES = "clear;files,$task_existing_cache,read;files,$env:VCPKG_DEFAULT_BINARY_CACHE,readwrite"
}
if ($ExportForGitHub) {
    # The runner prepends each line, so emit higher-priority directories last.
    $task_github_path = @($env:Path.Split(';') | Where-Object { $_ } | Select-Object -Unique)
    [Array]::Reverse($task_github_path)
    $task_github_path | Out-File -FilePath $env:GITHUB_PATH -Encoding utf8 -Append
    foreach ($task_name in $task_export_names) {
        $task_value = [Environment]::GetEnvironmentVariable($task_name)
        if ($task_value) {
            "$task_name=$task_value" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
        }
    }
    "VCPKG_VISUAL_STUDIO_PATH=$task_vs_root" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
    "ATLAS_MSVC_VERSION=$task_msvc" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
    "ATLAS_WINDOWS_SDK_VERSION=$task_sdk" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
    "VCPKG_DEFAULT_BINARY_CACHE=$env:VCPKG_DEFAULT_BINARY_CACHE" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
    "VCPKG_BINARY_SOURCES=$env:VCPKG_BINARY_SOURCES" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
}
Write-Host "Initialized VS 2022 x64 with MSVC $task_msvc, Windows SDK $task_sdk and $task_llvm."
