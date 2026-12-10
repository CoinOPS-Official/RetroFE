param([string]$Video = 'E:/AriseMicroVideosPi5-CRF28/videoFULL/btime.mp4', [int]$Trials = 10)
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
$patched = Join-Path $PSScriptRoot '../GStreamerVulkan/build/retrofe-final/bin/Release'
$plugins = Join-Path $build 'plugins'
New-Item -ItemType Directory -Force -Path $plugins | Out-Null
Copy-Item -LiteralPath (Join-Path $patched 'gst-plugins/gstvulkan.dll') -Destination $plugins -Force
Copy-Item -LiteralPath (Join-Path $patched 'gstvulkan-1.0-0.dll') -Destination (Join-Path $build 'Release') -Force
$env:PATH = "E:\ffmpeg-9.0.2-full_build-shared\bin;$patched;C:\gstreamer\1.0\msvc_x86_64\bin;" + $env:PATH
$env:GST_PLUGIN_PATH_1_0 = $plugins
$env:GST_PLUGIN_SYSTEM_PATH_1_0 = 'C:\gstreamer\1.0\msvc_x86_64\lib\gstreamer-1.0'
$env:GST_REGISTRY_1_0 = Join-Path $build 'gst-registry-patched.bin'
foreach ($backend in @('ffmpeg', 'gstreamer')) {
    foreach ($api in @('d3d11', 'd3d12', 'vulkan')) {
      foreach ($mode in $(if ($backend -eq 'ffmpeg') { @('fresh','shared') } else { @('fresh') })) {
        $suffix = if ($mode -eq 'shared') { '-shared' } else { '' }
        $csv = Join-Path $build "$backend-$api$suffix.csv"
        $arguments = @($backend,$api,"`"$Video`"",'h265',$Trials,"`"$csv`"")
        if ($mode -eq 'shared') { $arguments += 'reuse-device' }
        $process = Start-Process -FilePath (Join-Path $build 'Release/hardware_decode_benchmark.exe') -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $build "$backend-$api$suffix.log") -RedirectStandardError (Join-Path $build "$backend-$api$suffix-errors.log")
        if (!$process.WaitForExit(60000)) { $process.Kill(); throw "Timeout: $backend $api" }
        Get-Content (Join-Path $build "$backend-$api$suffix.log")
        Get-Content (Join-Path $build "$backend-$api$suffix-errors.log")
      }
    }
}
