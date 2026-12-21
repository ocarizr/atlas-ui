[CmdletBinding()]
param([switch]$ExportForGitHub)

$ErrorActionPreference = 'Stop'
if ($ExportForGitHub -and (-not $env:GITHUB_PATH -or -not $env:GITHUB_ENV)) {
    throw 'GitHub environment files are required.'
}
$task_inherited_path = $env:Path
$task_vs_where = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path -LiteralPath $task_vs_where)) { throw 'Visual Studio Installer is required.' }
$task_vs_root = & $task_vs_where -latest -version '[17.0,18.0)' -products '*' `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $task_vs_root) { throw 'Visual Studio 2022 C++ tools were not found.' }

$task_dev_command = Join-Path $task_vs_root 'Common7/tools/VsDevCmd.bat'
$task_version_file = Join-Path $task_vs_root 'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt'
$task_msvc = (Get-Content -LiteralPath $task_version_file -Raw).Trim()
if ($task_msvc -notmatch '^14\.\d+\.\d+$') { throw 'Invalid default VS 2022 toolset version.' }
$task_system_paths = @(
    (Join-Path $env:SystemRoot 'System32'),
    $env:SystemRoot,
    (Join-Path $env:SystemRoot 'System32/Wbem'),
    (Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0')
)
# VsDevCmd expands PATH in cmd.exe. Keep the inherited application paths outside that batch call.
try {
    $env:Path = $task_system_paths -join ';'
    $task_environment = & $env:ComSpec /d /c "call `"$task_dev_command`" -no_logo -arch=x64 -host_arch=x64 -vcvars_ver=$task_msvc >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'Developer environment initialization failed.' }
} finally {
    $env:Path = $task_inherited_path
}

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

$task_msvc_root = Join-Path $task_vs_root "VC/Tools/MSVC/$task_msvc"
$task_msvc_bin = Join-Path $task_msvc_root 'bin/Hostx64/x64'
$task_tool_directories = @(
    $task_msvc_bin,
    (Join-Path $task_vs_root 'VC/tools/Llvm/x64/bin'),
    (Join-Path $task_vs_root 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin'),
    (Join-Path $task_vs_root 'Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja')
)
$task_seen_paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$task_dev_paths = @($env:Path -split ';' | Where-Object { $_ -notin $task_system_paths })
$task_path_entries = @(
    ($task_tool_directories + $task_dev_paths + ($task_inherited_path -split ';')) |
        Where-Object { $_ -and $task_seen_paths.Add($_.TrimEnd('\', '/')) }
)
$env:Path = $task_path_entries -join ';'
$task_sdk = ([string]$env:WindowsSDKVersion).TrimEnd('\', '/')
if ($env:VCToolsVersion -ne $task_msvc) {
    throw "Unexpected VCToolsVersion '$env:VCToolsVersion'. Expected MSVC $task_msvc."
}
if ($task_sdk -notmatch '^10\.\d+\.\d+\.\d+$') {
    throw "Unexpected WindowsSDKVersion '$env:WindowsSDKVersion'. Expected an x64 Windows SDK version."
}

function Assert-AtlasToolPath([string]$Name, [string]$Actual, [string]$Expected) {
    $task_path = $Actual.Trim().Trim('"')
    if (-not $task_path -or
        [IO.Path]::GetFullPath($task_path).TrimEnd('\', '/') -ine [IO.Path]::GetFullPath($Expected)) {
        throw "Unexpected $Name '$Actual'. Expected '$Expected'."
    }
}

# SDK and ATL entries can precede the STL. Check the first MSVC entry in each search list.
$task_stl_include = $env:INCLUDE -split ';' |
    Where-Object { $_.Trim().Trim('"') -match '[/\\]MSVC[/\\][\d.]+[/\\]include[/\\]?$' } |
    Select-Object -First 1
$task_stl_lib = $env:LIB -split ';' |
    Where-Object { $_.Trim().Trim('"') -match '[/\\]MSVC[/\\][\d.]+[/\\]lib[/\\]x64[/\\]?$' } |
    Select-Object -First 1
Assert-AtlasToolPath 'VCToolsInstallDir' $env:VCToolsInstallDir $task_msvc_root
Assert-AtlasToolPath 'MSVC include directory' $task_stl_include (Join-Path $task_msvc_root 'include')
Assert-AtlasToolPath 'MSVC library directory' $task_stl_lib (Join-Path $task_msvc_root 'lib/x64')
$task_cl = Get-Command cl.exe -CommandType Application | Select-Object -First 1
$task_link = Get-Command link.exe -CommandType Application | Select-Object -First 1
Assert-AtlasToolPath 'cl.exe' $task_cl.Source (Join-Path $task_msvc_bin 'cl.exe')
Assert-AtlasToolPath 'link.exe' $task_link.Source (Join-Path $task_msvc_bin 'link.exe')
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
    # The runner already carries its original PATH. Export additions and explicit priorities only.
    $task_inherited_paths = $task_inherited_path -split ';' | ForEach-Object { $_.TrimEnd('\', '/') }
    $task_github_path = @($task_path_entries | Where-Object {
        $_ -in $task_tool_directories -or $_.TrimEnd('\', '/') -notin $task_inherited_paths
    })
    # The runner prepends each line, so emit higher-priority directories last.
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
