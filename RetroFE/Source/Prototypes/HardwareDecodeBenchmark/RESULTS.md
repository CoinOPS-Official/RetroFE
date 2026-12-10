# Single-video Windows hardware decode startup

Measured October 5, 2026 on NVIDIA GeForce RTX 5070 Ti using FFmpeg 9.0.2 and GStreamer 1.28.7 (the locally patched Vulkan plugin/library pair). Input: `E:/AriseMicroVideosPi5-CRF28/videoFULL/btime.mp4`, HEVC 1920x1080, 8-bit YUV420.

Each case runs ten sequential trials in its own process. The table shows the first trial and median of the remaining nine. Each trial reopens the file and creates a decoder. There is no window, texture interop, color conversion, audio decode or presentation. Software fallback is rejected; FFmpeg hardware-frame context and GStreamer GPU-memory caps are checked.

| Backend / API | First trial (ms) | Subsequent median (ms) | Device handling |
|---|---:|---:|---|
| FFmpeg D3D11 | 258.8 | 179.3 | New device every trial |
| FFmpeg D3D12 | 310.2 | 219.5 | New device every trial |
| FFmpeg Vulkan | 298.2 | 159.9 | New device every trial |
| FFmpeg D3D11, retained device | 245.2 | 8.3 | Same device, new decoder |
| FFmpeg D3D12, retained device | 279.0 | 32.0 | Same device, new decoder |
| FFmpeg Vulkan, retained device | 289.8 | 10.0 | Same device, new decoder |
| GStreamer D3D11 | 413.2 | 180.4 | New pipeline; library caching left enabled |
| GStreamer D3D12 | 384.4 | 5.5 | New pipeline; library caching left enabled |
| GStreamer Vulkan | 303.3 | 87.6 | New pipeline; library caching left enabled |

FFmpeg fresh-device phase medians: D3D11 device creation 145.7 ms, feeding packets through first frame 32.8 ms; D3D12 177.0 / 42.3 ms; Vulkan 148.0 / 10.1 ms. File opening/probing is about 1 ms. Phase medians need not sum to total median.

Follow-up packet timing (four trials, retained device, `BENCH_TRACE=1`): both D3D11 and D3D12 fed three packets before the first output. Across three subsequent D3D12 trials, the first `avcodec_send_packet` took 28.8–30.7 ms, total packet submission 31.5–33.5 ms, and all `avcodec_receive_frame` calls together about 0.004 ms. D3D11 first packet submission was 9.0–9.8 ms in this diagnostic run. Thus most D3D12 delay occurs inside first-packet processing, not frame retrieval or additional packet buffering. FFmpeg 9.0.2 initializes its D3D12 decoder/heap/queue/list/fence and explicitly synchronizes with the GPU during hardware decoder initialization. Those individual internal operations were not separately profiled; their attribution within the first packet remains an inference. Retaining only the device does not remove this lazy per-decoder setup, so the earlier 31.2 ms figure is not pure GPU decode time. Source: https://github.com/FFmpeg/FFmpeg/blob/n9.0.2/libavcodec/d3d12va_decode.c

These timings measure opening/setup through CPU-observed availability of the first decoded GPU frame. They do not wait for a common explicit GPU completion fence, measure display scanout, validate pixels, or measure sustained throughput. Library/device caching differs between backends; the fresh-device FFmpeg results should not be interpreted as intrinsic hardware decode speed. The first trial is process-first, not a guaranteed cold driver/disk cache. GStreamer initialization and plugin scanning precede the stopwatch.

Raw results and logs are under `build/*.csv` and `build/*.log`. No RetroFE production code or deployed binaries were changed. Vulkan frame availability does not establish that the previous GStreamer Vulkan corruption issue is fixed.

Build with `cmake -S Prototypes/HardwareDecodeBenchmark -B Prototypes/HardwareDecodeBenchmark/build -A x64`, then `cmake --build Prototypes/HardwareDecodeBenchmark/build --config Release`. Run `run.ps1` for all cases. SDK locations are currently local machine paths in CMake/the runner. The runner accepts `-Video` and `-Trials`; it currently selects HEVC parsing. Append `reuse-device` to a direct FFmpeg invocation to retain the device across trials.
