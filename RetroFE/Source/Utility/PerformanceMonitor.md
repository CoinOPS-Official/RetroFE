# FPS overlay telemetry

The existing showFps setting and input binding enable the two-line overlay.

- FPS is the existing rolling one-second presentation rate.
- CPU system is total non-idle CPU activity; CPU app is RetroFE CPU time. Both use 0–100% of all logical processors, including decoder workers (not just the UI thread).
- GPU app is the busiest engine used by RetroFE. Engines can overlap, so these percentages are not added. This is activity, not a measure of remaining rendering capacity. Other programs and compositor work are excluded.
- GPU system is used for the optional proprietary NVIDIA NVML fallback and includes other applications on the selected device. Only devices identified in RetroFE’s DRM descriptors are queried.
- RAM is the application resident working set in MiB. The resolution is the physical renderer output.
- N/A means no supported/readable counter, or the first interval has not completed. Zero means a valid idle measurement.

A worker samples once per second only while enabled. OS/GPU queries never run on the renderer thread. Re-enabling clears the baseline; shutdown interrupts its timed wait and joins it. No polling commands, elevated privileges or required GPU vendor SDKs are used.

Windows uses GetSystemTimes/GetProcessTimes and dynamically loaded English PDH GPU Engine counters (WDDM driver support required). Linux uses /proc/stat, getrusage, and /proc/self/fdinfo DRM engine nanosecond counters, including V3D, i915/xe and amdgpu where exported by the installed driver. Duplicated DRM descriptors are counted once; clients are aggregated per device and engine. Counter resets/new clients wait for a fresh interval. NVIDIA NVML is optional and dynamically loaded. Drivers without these interfaces display N/A.

Detailed FramePerf timing logs remain at DEBUG level. The overlay no longer displays busy/present/draw timings, late-frame microseconds or timing percentiles. Text scales down to fit narrow outputs.

The opt-in retrofe_performance_monitor_smoke executable exercises live GPU activity, CPU counter bounds, enable/disable/reset and thread teardown. It opens a small SDL window for four seconds. Test software-only graphics separately by setting SDL_RENDER_DRIVER=software; GPU N/A is expected in that case.
