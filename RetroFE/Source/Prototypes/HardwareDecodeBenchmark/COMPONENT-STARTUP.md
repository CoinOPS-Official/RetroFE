# Component first-frame tracing

Set `RETROFE_VIDEO_STARTUP_TRACE=1` before launching the rebuilt application and enable `INFO:VideoStartup` in the `log` setting. This is off by default. The component trace works with either backend; detailed worker phases currently instrument FFmpeg, including its Linux EGL path.

Each component reports binding/retargeting to the successful open request and to its first observed drawable texture. Binding begins after the component's media path is resolved, so this excludes input handling and media-path lookup. It also excludes monitor scanout and any visibility tween preventing an otherwise ready texture from being drawn. The FFmpeg record identifies the instance, request revision and filename; phases are request-to-worker, worker opening/reconfiguration, opening-to-first-prepared-frame-in-queue, and queued-frame-to-observed-texture. Worker publication and records are guarded by the existing request revision and mutex. Superseded requests cannot complete a record for a newer request.

The optional smoke mode exercises one visible selected component through six opens/retargets:

```
retrofe_sdl3_smoke_tests ASSET_ROOT --hardware --component-startup-benchmark FIRST_FILE SECOND_FILE
```

Choose `RETROFE_TEST_VIDEO_BACKEND=ffmpeg` and `RETROFE_TEST_RENDERER=direct3d11` or `direct3d12` on Windows; Linux can use `opengles2` under its configured display session. Supply two distinct filenames; identical file contents are useful for isolating exact-compatible decoder reuse. The benchmark asserts immediate hiding of the old texture after retargeting, successful decode, and the requested hardware/software texture path. It is a tight rendering loop, not a simulation of normal 60 Hz navigation.

## Desktop observations, October 5, 2026

RTX 5070 Ti, one HEVC 1920x1080 video copied to `a.mp4`/`b.mp4`, current FFmpeg 9.0.2, actual VideoComponent/VideoPool/FFmpegVideo and GPU interop:

| Path | First open through Present return | Median of next five retargets through Present return |
|---|---:|---:|
| D3D11 | 39.6 ms | 2.7 ms |
| D3D12 | 62.1 ms | 3.6 ms |

Warm FFmpeg worker wake-up is normally microseconds (occasional sub-millisecond scheduling variation), file opening/probing about 1 ms, and first-frame preparation around 0.3–0.9 ms after initial runs. D3D12 import/submission adds roughly 1–2 ms in later trials. The first warm D3D12 retarget still cost 8.4 ms in this run. These observations show that retaining the actual decoder removes most of the lazy decoder startup seen by the standalone retained-device benchmark. They do not establish timing for arbitrary codec-header changes, normal navigation, or the Pi.

Raw logs: `build/component-direct3d11.log`, `build/component-direct3d12.log`. Existing headless FFmpeg lifecycle/pixel contracts passed with tracing disabled: pause, seek, looping, texture-allocation reuse, different-size retargets, twelve alternating red/blue retargets, missing-file recovery, and rapid component recycling without stale pixels. Disabled tracing emitted no `VideoStartup` records. Log: `build/lifecycle-regression.log`.

Only diagnostics and the optional smoke benchmark were added. Playback scheduling, decoder compatibility, texture ownership and deployed release binaries are unchanged. The next meaningful measurement is real navigation in the active layout, particularly binding-to-open delay and rendering-pass cadence.
