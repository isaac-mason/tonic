$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$arch = if ($env:RUNNER_ARCH -eq 'ARM64') { "arm64" } else { "x64" }
$component = if ($arch -eq "arm64") { "ARM64" } else { "x86.x64" }
$vs = & $vswhere -latest -products * -requires "Microsoft.VisualStudio.Component.VC.Tools.$component" -property installationPath
if (!$vs) { throw "Visual Studio C++ tools not found" }
cmd /c "call `"$vs\Common7\Tools\VsDevCmd.bat`" -no_logo -arch=$arch -host_arch=$arch >nul && set" |
  Where-Object { $_ -match '^(PATH|INCLUDE|LIB|LIBPATH|WindowsSdkDir|WindowsSDKVersion|VCToolsInstallDir)=' } |
  Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
