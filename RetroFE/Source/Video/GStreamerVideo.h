/* This file is part of RetroFE.
 *
 * RetroFE is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * RetroFE is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with RetroFE.  If not, see <http://www.gnu.org/licenses/>.
 */
#pragma once

#include "../Database/Configuration.h"
#include "../SDL.h"
#include "../Utility/Utils.h"
#include "../Utility/Log.h"
#include "../Sound/AudioBus.h" 
#include "IVideo.h"
#include "D3D11VideoInterop.h"
#ifdef _WIN32
#include "WindowsVideoInterop.h"
using NativeVideoInterop = WindowsVideoInterop;
#elif defined(RETROFE_HAVE_EGL_DMABUF)
#include "EGLVideoInterop.h"
using NativeVideoInterop = EGLVideoInterop;
#elif defined(RETROFE_HAVE_GST_GL)
#include "GLVideoInterop.h"
using NativeVideoInterop = GLVideoInterop;
#else
using NativeVideoInterop = D3D11VideoInterop;
#endif
#include <atomic>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <deque>
#include <unordered_map>
#include <functional>

extern "C" {
#if (__APPLE__)
#if __has_include(<gstreamer-1.0/gst/gst.h>)
#include <gstreamer-1.0/gst/gst.h>
#include <gstreamer-1.0/gst/video/video.h>
#include <gstreamer-1.0/gst/app/gstappsink.h>
#elif __has_include(<GStreamer/gst/gst.h>)
#include <GStreamer/gst/gst.h>
#include <GStreamer/gst/video/video.h>
#include <GStreamer/gst/app/gstappsink.h>
#else
#error "Cannot find Gstreamer headers"
#endif
#else
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/pbutils/pbutils.h>
#include <gst/video/video.h>
#endif
}

// Unified State Machine Enum
enum class PipelineLifecycle {
    Idle,      // Pipeline is quiescent and safe for reuse
    Starting,  // URI set, waiting for initial preroll
    Ready,     // Preroll complete, active playback pipeline
    Draining,  // Asynchronously settling the retained pipeline to PAUSED/READY
    Stopping,  // NULL teardown is running on the control pool
    Failed     // Hard failure
};

enum class PlaybackState {
    None,
    Playing,
    Paused
};

// Strict Epoch-Tagged Frame Consumer
struct TaggedSample {
    GstSample* sample = nullptr;
    uint64_t epoch = 0;
};

class GStreamerVideo final : public IVideo,
    public std::enable_shared_from_this<GStreamerVideo> {

public:
    explicit GStreamerVideo(int monitor);
    GStreamerVideo(const GStreamerVideo&) = delete;
    GStreamerVideo& operator=(const GStreamerVideo&) = delete;
    ~GStreamerVideo() override;

    // --- Interface methods ---
    bool initialize() override;
    bool deInitialize() override;
    bool unload() override;
    // Quiesce the current URI for an in-place same-list retarget while
    // preserving the playbin/decoder graph for instant-uri reuse.
    bool prepareForRetarget() override;
    bool createPipelineIfNeeded();
    bool open(const std::string& file) override; // Renamed from play
    bool stop() override;
    bool isReadyForReuse() const override;
    SDL_Texture* getTexture() const override;
    bool usingGpuTexture() const override;
    uint64_t gpuFrameCount() const override { return gpuFrameCount_; }
    void switchWatchdog() override;
    void updateFrame() override; // Renamed from draw
    void setNumLoops(int n) override;
    bool isPlaying() override;
    void setVolume(float volume) override;
    VideoDim getDimensions() override;
    void skipForward() override;
    void skipBackward() override;
    void skipForwardp() override;
    void skipBackwardp() override;
    void pause() override;
    void resume() override;
    void restart() override;
    // Rewind a retained video as it leaves the visible area and leave the
    // pipeline paused at the start, ready for a later resume().
    void rewindAndPause() override;
    void loop() override;
    unsigned long long getCurrent() override;
    unsigned long long getDuration() override;
    bool isPaused() override;
    void setSoftOverlay(bool value) override;
    void setPerspectiveCorners(const int* corners) override;
    bool hasVideoStream() const override { return hasVideoStream_; }
    bool hasFinishedLoops() const override;

    // --- Mapped IVideo Interface ---
    bool hasError() const override {
        if (pendingCpuFallback_.load(std::memory_order_acquire)) return false;
        return lifecycle_.load(std::memory_order_acquire) == PipelineLifecycle::Failed;
    }

    IVideo::VideoState getTargetState() const override {
        PlaybackState s = playbackState_.load(std::memory_order_acquire);
        if (s == PlaybackState::Playing) return IVideo::VideoState::Playing;
        if (s == PlaybackState::Paused) return IVideo::VideoState::Paused;
        return IVideo::VideoState::None;
    }

    IVideo::VideoState getActualState() const override {
        GstState s = actualGstState_.load(std::memory_order_acquire);

        if (s == GST_STATE_PLAYING)
            return IVideo::VideoState::Playing;

        if (s == GST_STATE_PAUSED)
            return IVideo::VideoState::Paused;

        return IVideo::VideoState::None;
    }

    bool isPipelineReady() const override {
        return lifecycle_.load(std::memory_order_acquire) == PipelineLifecycle::Ready;
    }

    VideoSnapshot getSnapshot() const override;

    static void enablePlugin(const std::string& pluginName);
    static void disablePlugin(const std::string& pluginName);
    static void waitForControlTasks();
    static void dispose(GStreamerVideo* video);

private:
    bool openMedia(const std::string& file, bool cpuFallback);
    // --- Callback context to avoid UAF in GStreamer/GLib callbacks ---
    struct CallbackCtx {
        grefcount ref;
        std::atomic<std::weak_ptr<GStreamerVideo>> self;
        std::atomic<uint64_t> epoch{ 0 };
    };

    CallbackCtx* cbCtx_ = nullptr;
    static CallbackCtx* cbCtxRef(CallbackCtx* c);
    static void cbCtxUnref(gpointer data);

    // === Core Thread-Safe State & Epoch Validation ===
    std::atomic<PipelineLifecycle> lifecycle_{ PipelineLifecycle::Idle };
    std::atomic<PlaybackState> playbackState_{ PlaybackState::None };
    std::atomic<uint64_t> playbackEpoch_{ 0 };
    static std::atomic<uint64_t> nextUniquePlaybackEpoch_;

    // The "Contract": True from open() until the first ASYNC_DONE
    std::atomic<bool> awaitingInitialPreroll_{ false };
    // The "Truth": Updated via GST_MESSAGE_STATE_CHANGED
    std::atomic<GstState> actualGstState_{ GST_STATE_NULL };

    void completeInitialPreroll(uint64_t epoch);

    // === Coalesced URI retarget state ===
    // Only one URI transition may be in flight per retained playbin3.
    // New requests received while one is active replace desiredRetargetFile_
    // and are started only after the current transition reaches its first frame.
    void scheduleUriPump();
    void runUriPumpOnControl();
    void enqueueControl(std::function<void()> task);
    void drainControlQueue();
    bool beginStop(bool preservePendingOpen);
    void stopOnControl();
    void finishStopOnMain();
    bool publishLifecycleUnlessStopping(PipelineLifecycle state);
    std::mutex controlMutex_;
    std::deque<std::function<void()>> controlTasks_;
    bool controlQueueRunning_ = false;
    bool disposing_ = false; // Main thread only.
    std::string pendingOpenAfterStop_; // Main thread only.
    bool pendingOpenCpuFallback_ = false;
    bool acceptRetargetVideoSample(uint64_t epoch);
    bool acceptRetargetAudioOnly(uint64_t epoch);
    bool shouldDiscardRetargetAudio(uint64_t epoch) const;
    void resetRetargetState();

    mutable std::mutex retargetMutex_;
    std::string desiredRetargetFile_;
    std::string switchingRetargetFile_;
    uint64_t desiredRetargetRequestId_ = 0;
    uint64_t switchingRetargetRequestId_ = 0;
    uint64_t switchingRetargetEpoch_ = 0;
    bool retargetTaskQueued_ = false;
    bool retargetInFlight_ = false;

    // === Global per-monitor GStreamer transition scheduler ===
    //
    // This gates actual URI/preroll work, not VideoComponent ownership.
    // A permit is held while a URI switch is waiting for its first accepted
    // frame. If the instance is released during that work, the same permit is
    // retained as a drain permit until the retained pipeline really settles.
    enum class TransitionPermitKind {
        None,
        Startup,
        Drain
    };

    struct TransitionSchedulerState {
        size_t activeTransitions = 0;
        std::deque<std::weak_ptr<GStreamerVideo>> startupWaiters;
    };

    static constexpr size_t MAX_CONCURRENT_TRANSITIONS_PER_MONITOR = 2;
    static std::mutex transitionSchedulerMutex_;
    static std::unordered_map<int, TransitionSchedulerState> transitionSchedulers_;

    bool acquireStartupPermitOrQueue();
    void cancelStartupPermitWait();
    void occupyDrainPermit();
    void releaseTransitionPermit(const char* reason);

    // Guarded by transitionSchedulerMutex_, except startupPermitQueued_ which
    // is atomic so scheduleUriPump()/openMedia() can cheaply avoid requeueing.
    TransitionPermitKind transitionPermitKind_ = TransitionPermitKind::None;
    std::atomic<bool> startupPermitQueued_{ false };

    // === Tagged Sample Lock (Consumer/Producer Barrier) ===
    std::mutex sampleMutex_;
    TaggedSample stagedSample_;

    // === General Video Properties ===
    std::atomic<VideoDim> dimensions_{};
    std::atomic<int> playCount_{ 0 };
    std::atomic<int> numLoops_{ 0 };
    std::string currentFile_{};
    Uint64 startupOpenedNs_ = 0;
    std::atomic<Uint64> startupWorkerNs_{0};
    std::atomic<Uint64> startupSampleNs_{0};
    bool startupLogged_ = false;
    bool startupInstantSwitch_ = false;
    void logStartupTiming();
    float volume_{ 0.0f };

    int allocatedWidth_{ 0 };
    int allocatedHeight_{ 0 };
    SDL_PixelFormat allocatedFormat_{ SDL_PIXELFORMAT_UNKNOWN };
    SDL_Colorspace allocatedColorspace_{ SDL_COLORSPACE_UNKNOWN };
    bool isTextureReady_{ false };
    // Resource readiness and presentation validity are separate. A warm
    // retarget keeps its texture allocation but invalidates its contents
    // until a frame from the newly committed playback epoch is copied.
    std::atomic<bool> textureValid_{ false };
    std::atomic<uint64_t> presentationEpoch_{ 0 };
    int monitor_;
    bool softOverlay_{ false };
    std::unique_ptr<NativeVideoInterop> gpuInterop_;
    SDL_Texture* gpuTexture_ = nullptr; // owned by gpuInterop_
    bool loggedGpu_ = false;
    bool loggedUpload_ = false;
    uint64_t gpuFrameCount_ = 0;
    uint64_t watchEpoch_ = 0;
    uint64_t watchStartMs_ = 0;
    uint64_t watchWaitedMs_ = 0;
    std::atomic<uint64_t> emptyPrerollEpoch_{0};
    uint64_t watchRequestId_ = 0;
    int watchRetries_ = 0;
    std::atomic<bool> glPipelineActive_{false};
    std::atomic<bool> pendingCpuFallback_{false};
    bool disableInterop_ = false;
    int perspectiveCorners_[8]{ 0 };
    std::atomic<bool> hasPerspective_{ false };
    std::mutex perspectiveMutex_;
    bool pipelineHasPerspective_{ false }; // immutable until the retained pipeline is rebuilt

    // === GStreamer and SDL resource pointers ===
    GstElement* pipeline_{ nullptr };
    bool instantUriEnabled_{ false };
    GstElement* videoSink_{ nullptr };
    GstElement* perspective_{ nullptr };
    int lastPerspectiveW_{ -1 };
    int lastPerspectiveH_{ -1 };
    SDL_Texture* texture_{ nullptr };
    SDL_PixelFormat sdlFormat_{ SDL_PIXELFORMAT_UNKNOWN };
    SDL_Colorspace sdlColorspace_{ SDL_COLORSPACE_UNKNOWN };
    guint elementSetupHandlerId_{ 0 };
    guint busWatchId_{ 0 };
    guint padProbeId_{ 0 };
    GValueArray* gva_{ nullptr };

    static bool initialized_;
    static bool pluginsInitialized_;

    // Validation helper mapped to new state
    inline bool isCurrentEpoch(uint64_t e) const {
        if (e != playbackEpoch_.load(std::memory_order_acquire))
            return false;

        const PipelineLifecycle life =
            lifecycle_.load(std::memory_order_acquire);

        return life == PipelineLifecycle::Starting ||
            life == PipelineLifecycle::Ready;
    }

    static gboolean busCallback(GstBus* bus, GstMessage* msg, gpointer user_data);
    static void elementSetupCallback(GstElement* playbin, GstElement* element, gpointer data);
    static GstFlowReturn on_new_preroll(GstAppSink* sink, gpointer user_data);
    static GstFlowReturn on_new_sample(GstAppSink* sink, gpointer user_data);
    static GstFlowReturn on_audio_new_sample(GstAppSink* sink, gpointer user_data);
    static gboolean on_propose_allocation(GstAppSink* sink, GstQuery* query, gpointer user_data);
    static GstPadProbeReturn padProbeCallback(GstPad* pad, GstPadProbeInfo* info, gpointer user_data);
    static void initializePlugins();
    void applyPerspectiveForDimensions(int width, int height);

    void createSdlTexture();
    void destroyTextures();
    bool updateTextureFromFrameIYUV(SDL_Texture*, GstVideoFrame*) const;
    bool updateTextureFromFrameNV12(SDL_Texture*, GstVideoFrame*) const;
    bool updateTextureFromFrameRGBA(SDL_Texture*, GstVideoFrame*) const;
    std::string generateDotFileName(const std::string& prefix, const std::string& videoFilePath) const;

    std::atomic<bool> loopsFinished_{ false };
    std::atomic<bool> hasVideoStream_{ true };

    // Tracks semantic discontinuity for audio crossfading
    std::atomic<uint64_t> lastFadedEpoch_{ 0 };

    // Audio bus integration
    std::shared_ptr<AudioBus::Handle> audioHandle_;
    GstElement* audioSink_{ nullptr };
    float lastVolume_ = -1.0f;
};
