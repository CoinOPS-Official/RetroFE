# Playlist reset video regression

The `retrofe_sdl3_smoke_tests` executable accepts a focused mode:

```text
retrofe_sdl3_smoke_tests . --software --playlist-handoff /absolute/path/to/fixtures
```

Set `RETROFE_TEST_VIDEO_BACKEND=gstreamer` and configure the same GStreamer
plugin paths used by the other smoke tests. Run from a scratch directory: the
test writes `sdl3-software-runtime.log` there. The first argument is unused in
this mode. SDL uses a dummy display/audio device with software video upload.

Provide six distinct paths named `clip0.mp4` through `clip5.mp4`. They may be
copies of a synthetic animated clip, for example:

```text
ffmpeg -f lavfi -i testsrc2=size=64x64:rate=30:duration=8 -c:v libx264 -pix_fmt yuv420p clip0.mp4
```

Use continuously changing images; static images cannot pass this check.
Fixtures and generated logs belong outside the source tree.

Run once with `RETROFE_VIDEO_DISABLE_PLAYLIST_HANDOFF` unset and again with it
set to `1`. The test exercises the real three-slot `ScrollingList`, including
selected active-pipeline adoption, generation resets, neighbour startup permit
contention, initially hidden selected videos, same-URI handoffs, and bursts of
eight rapid resets. Thirteen settled observations each require PLAYING intent
and at least three different rendered selected-slot frames without scrolling.
Slow startups have a ten-second limit; passing observations run at least 1.8 s.

This is a synthetic regression, not a reproduction of every layout or media
file on Steam Deck/gamescope. Passing it does not establish that the reported
FW27 Arcades/Wheeler freeze is fixed.

For a failing real layout, enable DEBUG logging for `VideoComponent`,
`GStreamerVideo`, `VideoPool`, and `ScrollingList` (for example
`log=INFO,DEBUG:GStreamerVideo,DEBUG:VideoComponent,DEBUG:VideoPool,DEBUG:ScrollingList`).
Capture startup, one playlist switch, several seconds without scrolling, then
one recovery scroll. Preserve the full log and exact build identity.

`Playback intent` messages identify a requested play/pause transition and alpha.
`URI request` records the backend instance pointer, request number, scheduler
flags and lifecycle. `URI pump skipped` explains an early pump exit. Instance
pointers are process-local correlation tokens; they are not persistent IDs.
Lifecycle values are Idle=0, Starting=1, Ready=2, Draining=3, Stopping=4,
Failed=5. Intent values are None=0, Playing=1, Paused=2. `actual` uses GStreamer's
GstState values. Correlate the target path with existing URI-start, permit and
first-frame messages.

Alpha visibility is polled each update, rather than triggering playback only
on a fade edge. Visible/on-screen videos normally request resume repeatedly;
fast scrolling, completed loop limits and the main-screen game-launch lock can
still request pause. An absent URI-start message must be investigated before
assuming that the layout failed to issue PLAYING.
