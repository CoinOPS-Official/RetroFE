#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef RETROFE_HAVE_D3D12
#include "../Video/D3D12VideoInterop.h"
#include <d3d12.h>
#include <wrl/client.h>
#endif
#ifdef RETROFE_HAVE_FFMPEG
#include "../Video/FFmpegDmaBuf.h"
#include "../Video/FFmpegVideo.h"
#endif
#include "../SDL.h"
#include "../Database/Configuration.h"
#include "../Control/UserInput.h"
#include "../Sound/AudioBus.h"
#include "../Sound/MusicPlayer.h"
#include "../Sound/Sound.h"
#include "../Graphics/Font.h"
#include "../Graphics/TextEngineAtlas.h"
#include "../Graphics/GeometryBatch.h"
#include "../Graphics/Component/Text.h"
#include "../Graphics/Component/ReloadableText.h"
#include "../Graphics/Component/ReloadableScrollingText.h"
#include "../Graphics/Component/ScrollingList.h"
#include "../Graphics/FontCache.h"
#include "../Video/GStreamerVideo.h"
#include "../Video/GStreamerCpuFrame.h"
#include "../Video/EGLVideoInterop.h"
#include "GStreamerEGLPitchChecks.h"
#include "../Video/GlibLoop.h"
#include "../Video/VideoPool.h"
#include "../Video/VideoFactory.h"
#ifdef _WIN32
#include "../Video/D3D11VideoInterop.h"
#include <d3d11.h>
#endif
#include "../Graphics/Component/VideoComponent.h"
#include "../Graphics/Component/Image.h"
#include "../Graphics/Animate/AnimationEvents.h"
#include "../Graphics/Page.h"
#include "../Graphics/PageBuilder.h"
#include <SDL3/SDL_main.h>
#include <SDL3_image/SDL_image.h>
#include <array>
#include <set>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>

std::vector<std::string> settingsFromCLI;

namespace {
void require(bool value, const char* message) {
    if (!value) {
        std::cerr << message << ": " << SDL_GetError() << '\n';
        SDL_Log("REQUIRE FAILED: %s: %s", message, SDL_GetError());
        FILE* f = fopen("test_failure.txt", "w");
        if (f) {
            fprintf(f, "%s: %s\n", message, SDL_GetError());
            fclose(f);
        }
        std::exit(EXIT_FAILURE);
    }
}

void scrollTweenResetChecks() {
    AnimationEvents events;
    Animation* scroll = events.getAnimation("menuScroll");
    TweenSet first;
    first.push(Tween(TWEEN_PROPERTY_X, LINEAR, 0.0f, 100.0f, 0.2f));
    scroll->Push(first);
    scroll->Push(first);

    TweenSet& replacement = scroll->resetSingleSet();
    require(scroll->size() == 1 && replacement.size() == 0,
        "Scroll reset removes all previous tween sets and targets");
    replacement.push(Tween(TWEEN_PROPERTY_Y, LINEAR, 10.0f, 20.0f, 0.4f));
    require(scroll->tweenSet(0)->size() == 1 &&
        scroll->tweenSet(0)->getTween(0)->property == TWEEN_PROPERTY_Y,
        "Next scroll uses only its new tween targets");

    scroll->resetSingleSet();
    scroll->Clear();
    require(scroll->size() == 0, "A scroll with no changed properties has no animation");
}

SDL_Color pixel(SDL_Renderer* renderer, int x, int y) {
    SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
    require(surface != nullptr, "Read rendered pixels");
    SDL_Color result{};
    require(SDL_ReadSurfacePixel(surface, x, y, &result.r, &result.g, &result.b, &result.a), "Read pixel");
    SDL_DestroySurface(surface);
    return result;
}

void batchChecks(SDL_Renderer* renderer, SDL_Texture* texture) {
    auto* alternate = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 4, 4);
    require(alternate != nullptr, "Create alternate atlas");
    Uint32 pixels[16];
    std::fill_n(pixels, 16, 0xffffffffu);
    require(SDL_UpdateTexture(alternate, nullptr, pixels, 16), "Upload alternate atlas");
    require(SDL_SetTextureBlendMode(alternate, SDL_BLENDMODE_BLEND), "Set alternate blend mode");

    auto capture = [&]() {
        auto* image = SDL_RenderReadPixels(renderer, nullptr);
        require(image != nullptr, "Capture geometry result");
        auto* rgba = SDL_ConvertSurface(image, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(image);
        require(rgba != nullptr, "Normalize geometry capture");
        return rgba;
    };
    for (bool offscreen : {false, true}) {
        SDL_Surface* reference = nullptr;
        for (bool batched : {false, true}) {
            require(SDL_RenderClear(renderer), "Clear batch comparison");
            GeometryBatch batch;
            // Exceed capacity, alternate A/B/A, overlap translucent quads, and
            // change tint while a run is pending. Mirror/output rotation are
            // also exercised by the caller's later renderChecks invocation.
            for (int i = 0; i < 320; ++i) {
                auto* atlas = (i == 280 || i == 285) ? alternate : texture;
                require(SDL_SetTextureColorMod(atlas, Uint8(30 + i % 220), 80, 140), "Set run tint");
                SDL_Rect src{0, 0, 4, 4};
                SDL_FRect dst{float(4 + i % 25), float(4 + i % 21), 12, 10};
                if (offscreen) {
                    require(SDL_SetTextureAlphaMod(atlas, 110), "Set offscreen alpha");
                    if (batched) require(batch.appendTexture(renderer, atlas, src, dst), "Append atlas quad");
                    else {
                        SDL_FRect source{0, 0, 4, 4};
                        require(SDL_RenderTexture(renderer, atlas, &source, &dst), "Draw immediate atlas quad");
                    }
                } else {
                    ViewInfo view;
                    view.Angle = (i % 3 == 0) ? 27.0f : 0.0f;
                    view.ContainerX = view.ContainerY = 8;
                    view.ContainerWidth = view.ContainerHeight = 40;
                    view.hasReflection = i % 4 == 0;
                    view.reflectionMask = 15;
                    view.ReflectionScale = 0.6f;
                    view.ReflectionAlpha = 0.4f;
                    if (batched) require(SDL::appendCopyF(batch, atlas, 0.4f, &src, &dst, view, 64, 64), "Append transformed quad");
                    else require(SDL::renderCopyF(atlas, 0.4f, &src, &dst, view, 64, 64), "Draw immediate transformed quad");
                }
            }
            require(batch.flush(), "Flush geometry batch");
            auto* actual = capture();
            if (!batched) reference = actual;
            else {
                require(reference->w == actual->w && reference->h == actual->h, "Batch dimensions match");
                for (int y = 0; y < actual->h; ++y) {
                    require(std::memcmp(static_cast<Uint8*>(reference->pixels) + y * reference->pitch,
                        static_cast<Uint8*>(actual->pixels) + y * actual->pitch, actual->w * 4) == 0,
                        "Ordered batching preserves every pixel");
                }
                SDL_DestroySurface(reference);
                SDL_DestroySurface(actual);
            }
        }
    }
    SDL_DestroyTexture(alternate);
}

void renderChecks(Configuration& config, bool checkPixels) {
    require(SDL::initialize(config), "Initialize RetroFE SDL3 backend");
    auto* renderer = SDL::getRenderer(0);
    require(renderer != nullptr, "Create renderer");
    require(SDL_SetRenderTarget(renderer, nullptr), "Set target");
    require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer), "Clear target");

    SDL_Surface* surface = SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_RGBA32);
    require(surface != nullptr, "Create image surface");
    require(SDL_FillSurfaceRect(surface, nullptr, SDL_MapSurfaceRGBA(surface, 255, 255, 255, 255)), "Fill image");
    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_DestroySurface(surface);
    require(texture != nullptr, "Create texture");
    require(SDL_SetTextureColorMod(texture, 200, 100, 50), "Set texture tint");
    require(SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND), "Set alpha blend");
    // Borderless output can be larger than the requested 64x64 layout.
    auto layoutPixel = [&](int x, int y) {
        int outputW = 0, outputH = 0;
        require(SDL_GetCurrentRenderOutputSize(renderer, &outputW, &outputH),
            "Query current render output size");
        return pixel(renderer, x * outputW / 64, y * outputH / 64);
    };
    ViewInfo view;
    SDL_FRect dest{8, 8, 16, 16};
    require(SDL::renderCopyF(texture, 0.5f, nullptr, &dest, view, 64, 64), "Draw tinted alpha geometry");
    if (checkPixels) {
        const auto color = layoutPixel(16, 16);
        require(color.r >= 95 && color.r <= 105 && color.g >= 45 && color.g <= 55 && color.b >= 20 && color.b <= 30,
            "SDL3 float vertex colors preserve tint and alpha");
        require(layoutPixel(2, 2).r == 0, "Geometry stays inside destination");
    }
    require(SDL_RenderClear(renderer), "Clear for reflection");
    view.hasReflection = true;
    view.reflectionMask = 2;
    view.ReflectionScale = 1.0f;
    view.ReflectionAlpha = 0.5f;
    require(SDL::renderCopyF(texture, 1.0f, nullptr, &dest, view, 64, 64), "Draw reflection");
    if (checkPixels) {
        require(layoutPixel(16, 16).r >= 195, "Primary image remains opaque");
        const auto reflected = layoutPixel(16, 32);
        require(reflected.r >= 95 && reflected.r <= 105, "Reflection has independent alpha");
    }
    require(SDL_RenderClear(renderer), "Clear for clipping");
    view.hasReflection = false;
    view.ContainerX = 16;
    view.ContainerY = 8;
    view.ContainerWidth = 8;
    view.ContainerHeight = 16;
    require(SDL::renderCopyF(texture, 1.0f, nullptr, &dest, view, 64, 64), "Draw clipped geometry");
    if (checkPixels) {
        require(layoutPixel(12, 16).r == 0, "Container clips left side");
        require(layoutPixel(20, 16).r >= 195, "Container preserves visible side");
    }
    require(SDL_RenderClear(renderer), "Clear for glyph gradient");
    require(SDL_SetTextureColorMod(texture, 255, 255, 255), "Use white glyph atlas");
    ViewInfo gradientView;
    gradientView.ContainerX = 8;
    gradientView.ContainerY = 16;
    gradientView.ContainerWidth = 40;
    gradientView.ContainerHeight = 8;
    GeometryBatch gradientBatch;
    const SDL_Rect glyphSrc{0, 0, 4, 4};
    const SDL_FColor top{1, 1, 1, 1};
    const SDL_FColor bottom{0, 0, 0, 1};
    const SDL_FRect firstGlyph{8, 8, 16, 16};
    const SDL_FRect secondGlyph{28, 8, 16, 16};
    require(SDL::appendCopyFGradient(gradientBatch, texture, 1.0f, &glyphSrc,
        &firstGlyph, gradientView, 64, 64, top, bottom), "Append clipped glyph gradient");
    require(SDL::appendCopyFGradient(gradientBatch, texture, 1.0f, &glyphSrc,
        &secondGlyph, gradientView, 64, 64, top, bottom), "Restart gradient for next glyph");
    require(gradientBatch.flush(), "Draw glyph gradients");
    if (checkPixels) {
        const auto upper = layoutPixel(16, 17).r;
        const auto lower = layoutPixel(16, 22).r;
        require(upper > lower && upper < 200 && layoutPixel(16, 12).r == 0,
            "Clipping retains each glyph's original gradient position");
        const auto nextUpper = layoutPixel(36, 17).r;
        require(std::abs(int(upper) - int(nextUpper)) <= 8,
            "Gradient restarts at each glyph");
    }
    // Verify coalesced renderer flush contract
    require(SDL::beginVideoFrame(renderer), "beginVideoFrame resets flush state");
    require(SDL::flushVideoRenderer(renderer), "First video flush succeeds");
    require(SDL::flushVideoRenderer(renderer), "Subsequent video flush in same update phase coalesces");
    require(SDL::beginVideoFrame(renderer), "beginVideoFrame resets flush token for next frame");
    require(SDL::flushVideoRenderer(renderer), "Subsequent frame video flush succeeds");

    batchChecks(renderer, texture);
    SDL_DestroyTexture(texture);
    require(SDL_SetRenderTarget(renderer, nullptr), "Restore backbuffer");
    require(SDL_RenderPresent(renderer), "Present frame");
}

void inputChecks(Configuration& config) {
    for (const auto* key : {"up", "down", "left", "right", "select", "back", "quit"})
        config.setProperty(std::string("controls.") + key, std::string("joy0button0"));
    config.setProperty("controls.layoutCycle.art", std::string("joy0button1"));
    config.setProperty("controls.layoutCycle.help", std::string("joy0button2"));
    UserInput input(config);
    require(input.initialize(), "Initialize input bindings");
    require(input.layoutCycleNames() == std::vector<std::string>{"art", "help"}, "Load named layout bindings");
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.nbuttons = 3;
    desc.name = "RetroFE SDL3 test joystick";
    const auto id = SDL_AttachVirtualJoystick(&desc);
    require(id != 0, "Attach virtual joystick");
    auto* joystick = SDL_OpenJoystick(id);
    require(joystick != nullptr, "Open virtual joystick");
    SDL_Event event;
    // Assign this virtual device first; physical controllers on the test host
    // must not change the configured slot under test.
    event = {};
    event.type = SDL_EVENT_JOYSTICK_ADDED;
    event.jdevice.which = id;
    input.update(event);
    while (SDL_PollEvent(&event)) {}
    require(SDL_SetJoystickVirtualButton(joystick, 0, true), "Press virtual button");
    SDL_UpdateJoysticks();
    while (SDL_PollEvent(&event)) {
        const auto original = event;
        if (event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && event.jbutton.which == id)
            input.update(event);
        if (event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN)
            require(event.jbutton.which == original.jbutton.which, "Input mapping preserves event instance ID");
    }
    input.updateKeystate();
    require(input.keystate(UserInput::KeyCodeSelect), "Configured joy0 maps to SDL3 instance ID");
    for (const auto type : {SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_MOUSE_MOTION,
        SDL_EVENT_AUDIO_DEVICE_ADDED, SDL_EVENT_USER}) {
        SDL_Event unrelated{};
        unrelated.type = type;
        const auto original = unrelated;
        require(!input.update(unrelated), "Unrelated events are not reported as binding input");
        require(std::memcmp(&unrelated, &original, sizeof(unrelated)) == 0,
            "Input filtering preserves the caller event");
    }
    input.updateKeystate();
    require(input.keystate(UserInput::KeyCodeSelect), "Unrelated events preserve held input");
    auto setCycleButton = [&](int button, bool pressed) {
        require(SDL_SetJoystickVirtualButton(joystick, button, pressed), "Set layout cycle button");
        SDL_UpdateJoysticks();
        while (SDL_PollEvent(&event)) input.update(event);
        input.updateKeystate();
    };
    setCycleButton(1, true);
    require(input.layoutCyclePressed(0) && !input.layoutCyclePressed(1), "First cycle receives a press");
    input.updateKeystate();
    require(!input.layoutCyclePressed(0), "Holding a button does not repeat the cycle");
    setCycleButton(2, true);
    require(!input.layoutCyclePressed(0) && input.layoutCyclePressed(1), "Named cycle bindings are independent");
    SDL_CloseJoystick(joystick);
    require(SDL_DetachVirtualJoystick(id), "Detach virtual joystick");
    while (SDL_PollEvent(&event)) input.update(event);
    input.updateKeystate();
    require(!input.keystate(UserInput::KeyCodeSelect), "Disconnect clears held input");
    config.setProperty("SDLGameController", true);
    {
        UserInput gamepadInput(config);
        require(gamepadInput.initialize(), "Initialize gamepad bindings");
        SDL_VirtualJoystickDesc padDesc{};
        SDL_INIT_INTERFACE(&padDesc);
        padDesc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        padDesc.nbuttons = 1;
        padDesc.button_mask = 1u << SDL_GAMEPAD_BUTTON_SOUTH;
        padDesc.name = "RetroFE SDL3 test gamepad";
        const auto padId = SDL_AttachVirtualJoystick(&padDesc);
        require(padId != 0 && SDL_IsGamepad(padId), "Attach mapped virtual gamepad");
        auto* padJoystick = SDL_OpenJoystick(padId);
        require(padJoystick != nullptr, "Open virtual gamepad joystick");
        event = {};
        event.type = SDL_EVENT_GAMEPAD_ADDED;
        event.gdevice.which = padId;
        gamepadInput.update(event);
        while (SDL_PollEvent(&event)) {}
        require(SDL_SetJoystickVirtualButton(padJoystick, 0, true), "Press virtual gamepad button");
        SDL_UpdateJoysticks();
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.which == padId)
                gamepadInput.update(event);
        }
        gamepadInput.updateKeystate();
        require(gamepadInput.keystate(UserInput::KeyCodeSelect), "Gamepad button dispatch survives event filtering");
        SDL_CloseJoystick(padJoystick);
        require(SDL_DetachVirtualJoystick(padId), "Detach virtual gamepad");
        while (SDL_PollEvent(&event)) gamepadInput.update(event);
        gamepadInput.updateKeystate();
        require(!gamepadInput.keystate(UserInput::KeyCodeSelect), "Gamepad removal still clears held input");
    }
    config.setProperty("SDLGameController", false);
}

void textSelectionReloadChecks(FontManager& font) {
    Configuration config;
    Page page(config, 64, 64);
    Item item;
    item.name = "text-selection-regression";
    item.title = item.fullTitle = "FIRST TITLE";
    auto* collection = new CollectionInfo(config, "text-selection-regression", "", "", "", "");
    item.collectionInfo = collection;
    collection->items.push_back(&item);
    collection->playlists.emplace("all", &collection->items);
    auto* menu = new ScrollingList(config, page, false, false, false, false,
        nullptr, "", "null", "null", false);
    page.pushMenu(menu);
    require(page.pushCollection(collection), "Bind selected item for text reload checks");
    auto capture = [&](Component& component) {
        auto* renderer = SDL::getRenderer(0);
        require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer),
            "Clear text reload comparison");
        component.draw();
        auto* pixels = SDL_RenderReadPixels(renderer, nullptr);
        require(pixels != nullptr, "Read text reload comparison");
        auto* rgba = SDL_ConvertSurface(pixels, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(pixels);
        require(rgba != nullptr, "Normalize text reload comparison");
        std::vector<Uint8> result;
        for (int y = 0; y < rgba->h; ++y) {
            auto* row = static_cast<Uint8*>(rgba->pixels) + y * rgba->pitch;
            result.insert(result.end(), row, row + rgba->w * 4);
        }
        SDL_DestroySurface(rgba);
        return result;
    };
    auto prepare = [](Component& component) {
        component.baseViewInfo.X = component.baseViewInfo.Y = 0;
        component.baseViewInfo.XOrigin = component.baseViewInfo.YOrigin = 0;
        component.baseViewInfo.Width = component.baseViewInfo.MaxWidth = 64;
        component.baseViewInfo.Height = component.baseViewInfo.MaxHeight = 64;
        component.baseViewInfo.FontSize = 24;
        component.baseViewInfo.Alpha = 1;
    };
    for (const bool reloadDuringScroll : {true, false}) {
        item.title = "FIRST TITLE";
        ReloadableText label("title", page, config, false, &font, "", "", "", "", "", "", "");
        prepare(label);
        label.setMenuScrollReload(reloadDuringScroll);
        const auto initial = capture(label);
        item.title = "SECOND TITLE";
        label.setNewScrollItemSelected();
        label.update(0);
        const auto afterScroll = capture(label);
        require(reloadDuringScroll ? afterScroll != initial : afterScroll == initial,
            "Ordinary text honors menuScrollReload during selection changes");
        item.title = "THIRD TITLE";
        label.update(0);
        require(capture(label) == afterScroll, "Consumed text event does not reload again on the next frame");
        label.setNewScrollItemSelected();
        label.update(0);
        require(reloadDuringScroll ? capture(label) != afterScroll : capture(label) == afterScroll,
            "A subsequent scroll selection still refreshes eligible text");
        label.setNewItemSelected();
        label.update(0);
        const auto settled = capture(label);
        if (!reloadDuringScroll) require(settled != initial, "Settle-only text refreshes on final selection");
        item.title = "FOURTH TITLE";
        label.update(0);
        require(capture(label) == settled, "Settled text consumes earlier scroll notifications");
    }
    item.title = "ABCDEFGHIJKLMNOPQRSTUVWXYZ ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    {
        ReloadableScrollingText marquee(config, false, false, false, "title", "", "", "", "", "", "left",
            page, 0, &font, "horizontal", 40, 0, 0, 0, "");
        prepare(marquee);
        marquee.setMenuScrollReload(true);
        marquee.setNewScrollItemSelected();
        marquee.update(0);
        const auto initial = capture(marquee);
        marquee.update(0.25f);
        require(capture(marquee) != initial, "Marquee advances after consuming a scroll selection");
        marquee.setNewScrollItemSelected();
        marquee.update(0);
        require(capture(marquee) == initial, "A new scroll selection still restarts the marquee");
        marquee.setMenuScrollReload(false);
        item.title = "DIFFERENT MARQUEE CONTENT";
        marquee.setNewScrollItemSelected();
        marquee.update(0);
        require(capture(marquee) == initial, "Settle-only marquee ignores intermediate selections");
        marquee.setNewItemSelected();
        marquee.update(0);
        require(capture(marquee) != initial, "Settle-only marquee refreshes after selection settles");
    }
    page.deInitialize();
}

void mediaChecks(const std::string& assets) {
    require(AudioBus::instance().mixer() != nullptr, "Open SDL3 audio mixer");
    // A live stream track must recover after a temporary underrun without
    // restarting playback. Generate through a device-free mixer to inspect it.
    const SDL_AudioSpec streamSpec{ SDL_AUDIO_F32, 2, 48000 };
    MIX_Mixer* offlineMixer = MIX_CreateMixer(&streamSpec);
    require(offlineMixer != nullptr, "Create offline stream mixer");
    SDL_AudioStream* stream = SDL_CreateAudioStream(&streamSpec, &streamSpec);
    require(stream != nullptr, "Create offline audio stream");
    MIX_Track* streamTrack = MIX_CreateTrack(offlineMixer);
    require(streamTrack != nullptr && MIX_SetTrackAudioStream(streamTrack, stream),
            "Attach stream track");
    const SDL_PropertiesID streamOptions = SDL_CreateProperties();
    require(streamOptions != 0 &&
            SDL_SetBooleanProperty(streamOptions, MIX_PROP_PLAY_HALT_WHEN_EXHAUSTED_BOOLEAN, false) &&
            MIX_PlayTrack(streamTrack, streamOptions), "Start continuous stream track");
    SDL_DestroyProperties(streamOptions);
    std::array<float, 256> tone;
    tone.fill(0.25f);
    std::array<float, 256> mixed{};
    const int toneBytes = static_cast<int>(tone.size() * sizeof(float));
    require(SDL_PutAudioStreamData(stream, tone.data(), toneBytes), "Queue initial stream audio");
    require(MIX_Generate(offlineMixer, mixed.data(), toneBytes) > 0 &&
            std::any_of(mixed.begin(), mixed.end(), [](float sample) { return sample > 0.1f; }),
            "Mix initial stream audio");
    require(MIX_Generate(offlineMixer, mixed.data(), toneBytes) >= 0,
            "Generate stream underrun silence");
    require(SDL_PutAudioStreamData(stream, tone.data(), toneBytes), "Queue resumed stream audio");
    require(MIX_Generate(offlineMixer, mixed.data(), toneBytes) > 0 &&
            std::any_of(mixed.begin(), mixed.end(), [](float sample) { return sample > 0.1f; }),
            "Resume stream audio after underrun");
    MIX_DestroyTrack(streamTrack);
    SDL_DestroyAudioStream(stream);
    MIX_DestroyMixer(offlineMixer);

    auto& audioBus = AudioBus::instance();
    auto source = audioBus.createSource("stream lifecycle test", 4);
    require(source != nullptr, "Create streaming audio source");
    std::array<float, 128> pcm{};
    audioBus.triggerFadeIn(source);
    audioBus.push(source, pcm.data(), static_cast<int>(pcm.size() * sizeof(float)));
    audioBus.clear(source);
    source.reset();
    Sound sound(assets + "/layouts/Arcades/sounds/select.wav", "");
    require(sound.allocate(), "Decode packaged WAV sound");
    sound.play();
    require(sound.isPlaying(), "Play sound through SDL3 track");
    sound.play();
    require(sound.isPlaying(), "Play overlapping sound voices");
    sound.free();
    require(!sound.isPlaying(), "Release sound tracks");
    Configuration musicConfig;
    const char* testMusicFolder = std::getenv("RETROFE_TEST_MUSIC_FOLDER");
    musicConfig.setProperty("musicPlayer.folder", testMusicFolder
        ? testMusicFolder : assets + "/layouts/Arcades/sounds");
    musicConfig.setProperty("musicPlayer.fadeMs", 200);
    if (VideoFactory::backend() == "ffmpeg")
        require(!GlibLoop::instance().isRunning(), "FFmpeg backend starts without GLib loop");
    auto* music = MusicPlayer::getInstance();
    require(music->initialize(musicConfig) && music->getTrackCount() > 0,
            "Initialize GStreamer music player with WAV files");
    require(music->playMusic(0), "Play audio through GStreamer music pipeline");
    require(music->isFading() && music->getVolume() == 0,
            "Initial playback begins with silent fade-in");
    bool advanced = false;
    bool fadedIn = false;
    for (int i = 0; i < 150; ++i) {
        music->pump();
        advanced = advanced || music->getCurrent() > 0.02;
        fadedIn = fadedIn || (advanced && !music->isFading() && music->getVolume() > 0);
        if (advanced && fadedIn) break;
        SDL_Delay(10);
    }
    require(advanced, "GStreamer music playback advances");
    require(fadedIn, "Initial playback fades in after decoded audio arrives");
    if (VideoFactory::backend() == "ffmpeg")
        require(!GlibLoop::instance().isRunning(), "Music playback needs no GLib loop");
    require(music->pauseMusic(0) && music->isPaused(), "Pause GStreamer music");
    require(music->resumeMusic(0) && music->isPlaying(), "Resume GStreamer music");
    require(music->nextTrack(0), "Advance GStreamer music playlist");
    require(music->stopMusic(0), "Stop GStreamer music");
    const auto streamPlaylist = std::filesystem::temp_directory_path() /
        ("retrofe-stream-test-" + std::to_string(SDL_GetTicks()) + ".m3u");
    const char* testMusicUrl = std::getenv("RETROFE_TEST_MUSIC_URL");
    {
        std::ofstream out(streamPlaylist, std::ios::binary);
        out << "#EXTM3U\n#EXTINF:-1,Test Radio\n"
            << (testMusicUrl ? testMusicUrl : "https://example.invalid/live.mp3") << '\n';
    }
    const auto streamPlaylistUtf8 = streamPlaylist.u8string();
    require(music->loadM3UPlaylist(std::string(streamPlaylistUtf8.begin(), streamPlaylistUtf8.end())) &&
            music->getTrackCount() == 1 &&
            music->getTrackMetadata(0).title == "Test Radio",
            "Accept URL and station title in M3U playlist");
    require(music->loadM3UPlaylist(
                "https://example.invalid/one.mp3, https://example.invalid/two.mp3") &&
            music->getTrackCount() == 2 &&
            music->getTrackMetadata(0).title == "https://example.invalid/one.mp3" &&
            music->getTrackMetadata(1).title == "https://example.invalid/two.mp3",
            "Keep comma-separated stations in skip order");
    require(music->loadM3UPlaylist(std::string(streamPlaylistUtf8.begin(), streamPlaylistUtf8.end())),
            "Restore local stream playlist");
    if (testMusicUrl) {
        require(music->playMusic(0, 0), "Start HTTP music stream");
        bool streamed = false;
        for (int i = 0; i < 300; ++i) {
            music->pump();
            if (music->getCurrent() > 0.1) { streamed = true; break; }
            SDL_Delay(10);
        }
        require(streamed, "HTTP music stream advances");
        require(music->stopMusic(0), "Stop HTTP music stream");
    }
    if (const char* retryBase = std::getenv("RETROFE_TEST_MUSIC_RETRY_BASE_URL")) {
        const auto pumpFor = [&](Uint64 duration, const auto& done) {
            const auto deadline = SDL_GetTicks() + duration;
            do {
                music->pump();
                if (done()) return true;
                SDL_Delay(10);
            } while (SDL_GetTicks() < deadline);
            return false;
        };
        const auto select = [&](const char* path) {
            require(music->loadM3UPlaylist(std::string(retryBase) + path), "Load retry fixture station");
            require(music->playMusic(0, 0), "Start retry fixture station");
        };
        const auto originalMusicVolume = music->getLogicalVolume();
        music->setLogicalVolume(45);
        select("/recover");
        require(pumpFor(22000, [&] { return music->getCurrent() > .1 && !music->isFading(); }),
                "Internet stream recovers after two failed attempts");
        require(music->getLogicalVolume() == 45, "Stream retries retain the selected music volume");
        require(music->stopMusic(0), "Stop recovered internet stream");
        music->setLogicalVolume(originalMusicVolume);

        select("/stop");
        require(pumpFor(3000, [&] { return music->getPlaybackState() == MusicPlayer::PlaybackState::NONE; }),
                "Failed stream enters retry wait");
        require(music->stopMusic(0), "Explicit stop cancels pending stream retry");
        pumpFor(6000, [] { return false; });
        require(!music->isPlaying(), "Cancelled stream stays stopped beyond retry deadline");

        select("/pause");
        require(pumpFor(3000, [&] { return music->getPlaybackState() == MusicPlayer::PlaybackState::NONE; }),
                "Second failed stream enters retry wait");
        require(music->pauseMusic(0) && music->isPaused(), "Pause cancels retry without losing resume intent");
        pumpFor(6000, [] { return false; });
        require(music->isPaused(), "Pending stream stays paused beyond retry deadline");
        require(music->resumeMusic(0), "Resume explicitly restarts paused stream");
        require(pumpFor(3000, [&] { return music->getCurrent() > .1; }), "Resumed stream decodes audio");
        music->stopMusic(0);

        select("/exhaust");
        pumpFor(39000, [] { return false; });
        require(music->getPlaybackState() == MusicPlayer::PlaybackState::NONE && !music->isPlaying(),
                "Permanently failing station stops after bounded retries");
        // The fixture verifies exactly four HTTP requests (initial plus three retries).
        select("/next");
        require(pumpFor(3000, [&] { return music->getPlaybackState() == MusicPlayer::PlaybackState::NONE; }),
                "Track-change fixture enters retry wait");
        require(music->loadMusicFolder(testMusicFolder ? testMusicFolder : assets + "/layouts/Arcades/sounds"),
                "Replacing playlist cancels internet retry");
        require(music->playMusic(0, 0), "Play local file after failed stream");
        pumpFor(6000, [] { return false; });
        music->stopMusic(0);
    }
    if (const char* stationPlaylist = std::getenv("RETROFE_TEST_MUSIC_PLAYLIST_URL")) {
        require(music->loadM3UPlaylist(stationPlaylist) && music->getTrackCount() > 0,
                "Resolve remote station playlist");
        require(music->playMusic(0), "Start resolved radio station");
        require(music->getCurrentTitle().empty() &&
                music->getFormattedTrackInfo().empty(),
                "Hide station label until live song title arrives");
        require(music->isFading() && music->getVolume() == 0,
                "Radio starts silent before buffering completes");
        bool receivedPcm = false;
        bool radioFadedIn = false;
        for (int i = 0; i < 1000; ++i) {
            music->pump();
            receivedPcm = receivedPcm || music->getCurrent() > 0.15;
            radioFadedIn = radioFadedIn ||
                (receivedPcm && !music->isFading() && music->getVolume() > 0);
            if (receivedPcm && radioFadedIn) break;
            SDL_Delay(10);
        }
        require(receivedPcm, "Receive decoded radio PCM");
        require(radioFadedIn, "Radio fades in after decoded PCM arrives");
        const bool checkLiveMetadata = std::getenv("RETROFE_TEST_MUSIC_METADATA") != nullptr;
        if (checkLiveMetadata) {
            bool receivedSongTitle = false;
            for (int i = 0; i < 1000; ++i) {
                music->pump();
                receivedSongTitle = !music->getCurrentTitle().empty() &&
                    music->getCurrentTitle() != music->getCurrentTrackName();
                if (receivedSongTitle) break;
                SDL_Delay(10);
            }
            require(receivedSongTitle, "Receive first station's live song title");
        }
        if (music->getTrackCount() > 1) {
            require(music->nextTrack(), "Request next radio station");
            receivedPcm = false;
            bool secondFadedIn = false;
            for (int i = 0; i < 1000; ++i) {
                music->pump();
                receivedPcm = receivedPcm ||
                    (music->getCurrentTrackIndex() == 1 && music->getCurrent() > 0.15);
                secondFadedIn = secondFadedIn ||
                    (receivedPcm && !music->isFading() && music->getVolume() > 0);
                if (receivedPcm && secondFadedIn) break;
                SDL_Delay(10);
            }
            require(receivedPcm, "Receive decoded PCM from second radio station");
            require(secondFadedIn, "Second radio station fades in");
            if (checkLiveMetadata) {
                bool receivedStationName = false;
                bool receivedSongTitle = false;
                for (int i = 0; i < 1000; ++i) {
                    music->pump();
                    receivedStationName = music->getCurrentTrackName().rfind("http", 0) != 0;
                    receivedSongTitle = !music->getCurrentTitle().empty() &&
                        music->getCurrentTitle() != music->getCurrentTrackName();
                    if (receivedStationName && receivedSongTitle) break;
                    SDL_Delay(10);
                }
                require(receivedStationName, "Receive second station's ICY name");
                require(receivedSongTitle, "Receive second station's live song title");
            }
        }
        require(music->stopMusic(0), "Stop radio station");
    }
    std::error_code removeError;
    std::filesystem::remove(streamPlaylist, removeError);
    music->shutdown();
    require(TTF_Init(), "Initialize SDL3_ttf");
    {
        FontManager font(assets + "/retrofe/OpenSans.ttf", 24, {255,255,255,255}, true, 1, 0);
        require(font.initialize(), "Open gradient and outline font faces");
        textSelectionReloadChecks(font);
        require(font.getWidth("RetroFE") > 0, "Measure text using SDL_ttf shaping");
        const std::string accented = "caf\xc3\xa9";
        const int coldWidth = font.getWidth(accented);
        auto* mip = const_cast<FontManager::MipLevel*>(font.getMipLevelForSize(24));
        require(mip->outlineFont && TTF_GetFontOutline(mip->font) == 0 &&
            TTF_GetFontOutline(mip->outlineFont) == mip->outlinePx,
            "Outline uses a separate font face");
        const Uint32 fillGeneration = TTF_GetFontGeneration(mip->font);
        auto* shaped = font.getTextEngineAtlas(mip);
        require(shaped != nullptr, "Create shaped text atlas");
        require(shaped->prewarmAscii() && shaped->prewarmAscii(),
            "Prewarm and reuse printable ASCII glyphs without drawing");
        float shapedWidth = 0.0f;
        require(shaped->measure("", 1.0f, shapedWidth) && shapedWidth == 0.0f,
            "Empty outlined text has zero width");
        {
            float natural = 0.f, spaced = 0.f, restored = 0.f;
            require(shaped->measure("A V", 1.f, natural) &&
                shaped->measure("A V", 1.f, spaced, false, 1.8f) &&
                std::abs(spaced - natural - 3.6f) < 0.01f,
                "Tracking counts spaces and adds no trailing gap");
            require(shaped->measure("A V", 1.f, spaced, false, -0.75f) &&
                std::abs(spaced - natural + 1.5f) < 0.01f &&
                shaped->measure("A V", 1.f, restored) && restored == natural,
                "Negative and zero tracking do not contaminate shared text cache");
            require(shaped->measure("AV", 0.5f, natural) &&
                shaped->measure("AV", 0.5f, spaced, false, 2.f) &&
                std::abs(spaced - natural - 2.f) < 0.01f,
                "Tracking is in layout pixels independent of glyph raster scale");
            require(shaped->measure("e\xcc\x81X", 1.f, natural) &&
                shaped->measure("e\xcc\x81X", 1.f, spaced, false, 2.f) &&
                std::abs(spaced - natural - 2.f) < 0.01f,
                "Tracking preserves combining glyph clusters");
            require(shaped->measure("AV\nAV", 1.f, natural) &&
                shaped->measure("AV\nAV", 1.f, spaced, false, 2.f) &&
                std::abs(spaced - natural - 2.f) < 0.01f,
                "Tracking restarts on each text line");
            require(shaped->measure("", 1.f, spaced, false, 2.f) && spaced == 0.f &&
                shaped->measure("A", 1.f, spaced, false, 2.f) &&
                shaped->measure("A", 1.f, natural) && spaced == natural,
                "Empty and single-cluster text have no tracking gap");
            for (float spacing : {2.f, -0.5f}) {
                std::vector<std::string> lines;
                require(shaped->wrapLines("one two three four five six", 1.f, 90.f, lines, spacing),
                    "Wrap text using tracked widths");
                std::string joined;
                for (const auto& line : lines) {
                    require(shaped->measure(line, 1.f, spaced, false, spacing) && spaced <= 90.01f,
                        "Tracked wrapped rows fit their viewport");
                    for (char c : line) if (c != ' ') joined += c;
                }
                require(joined == "onetwothreefourfivesix", "Tracked wrapping retains every word");
            }
            auto bounds = [&](float spacing, bool centered, float clipWidth) {
                auto* renderer = SDL::getRenderer(0);
                require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer),
                    "Clear tracking pixel comparison");
                Configuration textConfig;
                // Dummy fullscreen can be larger than the requested window.
                // Use one layout unit per output pixel for these assertions.
                Page textPage(textConfig, SDL::getWindowWidth(0), SDL::getWindowHeight(0));
                Text text("HH", textPage, &font, 0);
                text.baseViewInfo.FontSize = 24;
                text.baseViewInfo.LetterSpacing = spacing;
                text.baseViewInfo.X = centered ? 32.f : 1.f;
                text.baseViewInfo.XOrigin = centered ? 0.5f : 0.f;
                text.baseViewInfo.MaxWidth = clipWidth;
                text.draw();
                SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
                require(surface != nullptr, "Read tracked glyph pixels");
                int left = surface->w, right = -1;
                for (int y = 0; y < surface->h; ++y) for (int x = 0; x < surface->w; ++x) {
                    Uint8 r, g, b, a;
                    require(SDL_ReadSurfacePixel(surface, x, y, &r, &g, &b, &a), "Read tracked text pixel");
                    if (r > 20 || g > 20 || b > 20) { left = std::min(left, x); right = std::max(right, x); }
                }
                SDL_DestroySurface(surface);
                return std::pair{left, right};
            };
            const auto normal = bounds(0.f, false, 64.f);
            const auto tracked = bounds(4.f, false, 64.f);
            if (normal.second < 0 || tracked.first != normal.first || tracked.second != normal.second + 4)
                std::cerr << "Text tracking bounds: natural=" << normal.first << ',' << normal.second
                    << " tracked=" << tracked.first << ',' << tracked.second << '\n';
            require(normal.second >= 0 && tracked.first == normal.first && tracked.second == normal.second + 4,
                "Text drawing matches measured tracking and leaves first glyph in place");
            const auto centerNormal = bounds(0.f, true, 64.f);
            const auto centerTracked = bounds(4.f, true, 64.f);
            require(centerTracked.first == centerNormal.first - 2 && centerTracked.second == centerNormal.second + 2,
                "Text centers using its tracked width");
            require(bounds(4.f, false, 22.f).second <= 22,
                "Tracked text honors the width clip");
        }
        require(shaped->measure("office caf\xc3\xa9", 1.0f, shapedWidth) && shapedWidth > 0,
            "Shape Unicode text with the SDL3_ttf text engine");
        std::vector<std::string> wrappedLines;
        require(shaped->wrapLines("one two three four five six", 1.0f, 90.0f, wrappedLines) &&
            wrappedLines.size() > 1, "SDL3_ttf wraps scrolling text into rows");
        std::string joinedWords;
        for (const auto& line : wrappedLines)
            for (char ch : line) if (ch != ' ') joinedWords += ch;
        require(joinedWords == "onetwothreefourfivesix", "Wrapped rows retain all text");
        wrappedLines.clear();
        const std::string japanese = "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe6\x96\x87\xe7\xab\xa0\xe3\x82\x92\xe6\x8a\x98\xe3\x82\x8a\xe8\xbf\x94\xe3\x81\x99";
        require(shaped->wrapLines(japanese, 1.0f, 50.0f, wrappedLines) &&
            wrappedLines.size() > 1, "SDL3_ttf wraps CJK text without ASCII spaces");
        std::string joinedJapanese;
        for (const auto& line : wrappedLines) joinedJapanese += line;
        require(joinedJapanese == japanese, "CJK wrapping retains every UTF-8 byte");
        require(shaped->draw("office caf\xc3\xa9", 1, 1, 1.0f, {255, 255, 255, 255}),
            "Draw shaped gradient and outlined glyphs through paged atlas");
        require(shaped->draw("office caf\xc3\xa9", 1, 1, 1.0f, {120, 190, 255, 255}),
            "Reuse shaped glyphs and atlas pages when color changes");
        TTF_Font* underlinedFont = TTF_CopyFont(mip->font);
        require(underlinedFont != nullptr, "Copy font for underline drawing");
        TTF_SetFontStyle(underlinedFont, TTF_STYLE_UNDERLINE);
        TTF_Text* underlinedText = TTF_CreateText(nullptr, underlinedFont, "test", 4);
        require(underlinedText && TTF_UpdateText(underlinedText), "Shape underlined text");
        SDL_Rect underline{};
        for (int i = 0; i < underlinedText->internal->num_ops; ++i) {
            if (underlinedText->internal->ops[i].cmd == TTF_DRAW_COMMAND_FILL)
                underline = underlinedText->internal->ops[i].fill.rect;
        }
        require(underline.w > 0 && underline.h > 0, "Underline produces a fill operation");
        SDL_Renderer* renderer = SDL::getRenderer(0);
        require(renderer && SDL_SetRenderTarget(renderer, nullptr),
            "Select text test render target");
        TTF_Font* gapOutline = TTF_CopyFont(mip->font);
        require(gapOutline && TTF_SetFontOutline(gapOutline, 6),
            "Prepare outlined font for letter offset check");
        {
            TextEngineAtlas gapAtlas(renderer, mip->font, gapOutline, 6,
                {0, 0, 0, 255}, false);
            float normalWidth = 0.f, adjustedWidth = 0.f, fullSizeWidth = 0.f;
            require(gapAtlas.measure("YU", 0.5f, normalWidth) &&
                gapAtlas.measure("YU", 0.5f, adjustedWidth, true) &&
                adjustedWidth >= normalWidth,
                "Minimum ink gap does not tighten downscaled outlined letters");
            require(gapAtlas.measure("YU", 1.f, fullSizeWidth, true) &&
                gapAtlas.measure("YU", 1.f, normalWidth) &&
                fullSizeWidth == normalWidth,
                "Letter offset leaves full-size shaping unchanged");
            require(gapAtlas.draw("YU", 10, 10, 0.5f,
                {255, 255, 255, 255}, true),
                "Draw downscaled text with letter offset");
        }
        TTF_CloseFont(gapOutline);
        FontManager arcadeFont(assets + "/layouts/Arcades/fonts/font.ttf", 65,
            {255, 255, 255, 255}, true, 2, 0);
        require(arcadeFont.initialize(), "Open active Arcades hiscore font");
        auto* arcadeAtlas = arcadeFont.getTextEngineAtlas(
            arcadeFont.getMipLevelForSize(65));
        float arcadeNatural = 0.f, arcadeGuarded = 0.f;
        require(arcadeAtlas && arcadeAtlas->measure("YURI", 0.75f, arcadeNatural) &&
            arcadeAtlas->measure("YURI", 0.75f, arcadeGuarded, true) &&
            arcadeGuarded == arcadeNatural,
            "Arcades outline overlap does not widen separated letter fills");
        FontManager robotoFont(assets + "/layouts/Arcades/fonts/RobotoCondensed-Bold.ttf", 65,
            {255, 255, 255, 255}, true, 2, 0);
        require(robotoFont.initialize(), "Open comparison Roboto Condensed font");
        auto* robotoAtlas = robotoFont.getTextEngineAtlas(robotoFont.getMipLevelForSize(65));
        float robotoNatural = 0.f, robotoGuarded = 0.f;
        require(robotoAtlas && robotoAtlas->measure("UR", 0.75f, robotoNatural) &&
            robotoAtlas->measure("UR", 0.75f, robotoGuarded, true) &&
            robotoGuarded == robotoNatural,
            "A pair with sufficient fill clearance keeps SDL_ttf spacing");
        require(robotoAtlas->measure("YU", 0.75f, robotoNatural) &&
            robotoAtlas->measure("YU", 0.75f, robotoGuarded, true) &&
            robotoGuarded > robotoNatural,
            "Only a pair with touching fill pixels gains spacing");
        auto rightEdge = [&](TextEngineAtlas* atlas, const char* text, bool guard) {
            require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0) && SDL_RenderClear(renderer) &&
                atlas->draw(text, 1, 1, 0.5f, {255, 255, 255, 255}, guard),
                "Draw active hiscore font for spacing comparison");
            SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
            require(surface != nullptr, "Read active hiscore font pixels");
            int right = -1;
            for (int y = 0; y < surface->h; ++y) {
                for (int x = 0; x < surface->w; ++x) {
                    Uint8 r = 0, g = 0, b = 0, a = 0;
                    require(SDL_ReadSurfacePixel(surface, x, y, &r, &g, &b, &a),
                        "Read active hiscore glyph pixel");
                    if (r > 20 || g > 20 || b > 20) right = std::max(right, x);
                }
            }
            SDL_DestroySurface(surface);
            return right;
        };
        require(rightEdge(arcadeAtlas, "YU", true) == rightEdge(arcadeAtlas, "YU", false),
            "Outline-only contact leaves Arcades YU at its shaped position");
        require(rightEdge(robotoAtlas, "YU", true) > rightEdge(robotoAtlas, "YU", false),
            "Touching Roboto fill pixels move the U away from the Y");
        require(SDL_RenderClear(renderer), "Clear for underline drawing");
        {
            TextEngineAtlas underlined(renderer, underlinedFont, nullptr, 0,
                {0, 0, 0, 0}, false);
            require(underlined.draw("test", 10, 10, 1.0f, {255, 0, 0, 255}),
                "Draw SDL3_ttf underline fill operation");
        }
        const auto underlinePixel = pixel(renderer,
            10 + underline.x + underline.w / 2,
            10 + underline.y + underline.h / 2);
        require(underlinePixel.r > 100, "Underline fill operation reaches renderer");
        TTF_DestroyText(underlinedText);
        TTF_CloseFont(underlinedFont);
        require(TTF_GetFontGeneration(mip->font) == fillGeneration,
            "Shaped outline glyphs do not invalidate the fill font");
        require(font.prepareSize(36), "Prepare a second shaped font size");
        const auto* shapedMip = font.getMipLevelForSize(36);
        require(shapedMip && shapedMip->fontSize == 36 &&
            font.getTextEngineAtlas(shapedMip)->draw("caf\xc3\xa9", 1, 1, 1.0f,
                {180, 220, 255, 255}),
            "The text engine uses an atlas for each prepared size");
        require(TTF_GetFontGeneration(mip->font) == fillGeneration,
            "Drawing outlined glyphs does not invalidate fill text");
        require(coldWidth == font.getWidth(accented), "Width is independent of atlas population");
        const auto generation = font.getResourceGeneration();
        font.deInitialize();
        require(font.getResourceGeneration() != generation, "Font teardown invalidates cached resources");
        require(font.getWidth(accented) == 0, "Deinitialized font has no stale metrics");
        require(font.initialize(), "Rebuild font resources");
        require(font.getWidth(accented) == coldWidth, "Font reload retains measurement");
        require(font.getWidth(std::string("A\0B", 3)) == font.getWidth("A"), "Embedded NUL terminates measurement");
        require(font.getWidth("A\xc3") > 0, "Truncated UTF-8 is handled safely");

        Configuration pageConfig;
        Page page(pageConfig, 64, 64);
        Text label(accented, page, &font, 0);
        label.baseViewInfo.FontSize = 24;
        label.draw();
        require(font.getMipLevelForSize(24)->textEngineAtlas != nullptr,
            "Text renders accented Latin outside the ASCII preload");
        require(font.initialize(), "Reload font used by existing text");
        label.draw();
        require(font.getMipLevelForSize(24)->textEngineAtlas != nullptr,
            "Text rebuilds glyph cache after resource reload");
        FontManager larger(assets + "/retrofe/OpenSans.ttf", 48, {255,255,255,255}, true, 1, 0);
        require(larger.initialize(), "Prepare second font at layout load time");
        label.baseViewInfo.font = &larger;
        label.baseViewInfo.FontSize = 48; // The scale remains 1.0 across this switch.
        label.draw();
        require(larger.getMipLevelForSize(48)->textEngineAtlas != nullptr,
            "Text rebuilds glyph cache when font changes at the same scale");
        label.baseViewInfo.font = &font;
        {
            FontManager mipped(assets + "/retrofe/OpenSans.ttf", 96, {255,255,255,255}, true, 4, 0);
            require(mipped.initialize(), "Prebuild reference size font");
            require(mipped.getMipLevelForSize(96) != nullptr, "Reference size prepared");
            require(mipped.getMipLevelForSize(24)->fontSize == 96, "Unprepared query returns reference ceiling");
            for (int size : {12, 18, 24, 36, 48, 72}) {
                require(mipped.prepareSize(float(size)), "Prepare font size");
            }
            for (int size : {12, 18, 24, 36, 48, 72, 96}) {
                const auto* level = mipped.getMipLevelForSize(float(size));
                require(level && level->fontSize == size && level->font && level->outlineFont,
                    "Each mip owns its fill and outline font faces");
                require(level->outlinePx == std::max(1, int(std::lround(4.0 * size / 96))),
                    "Outline thickness follows raster size");
            }
            require(mipped.getMipLevelForSize(24.1f)->fontSize == 36, "Fractional requests select the ceiling mip");
            require(mipped.getMipLevelForSize(1)->fontSize == 12, "Small sizes use the minimum prepared mip");
            require(mipped.getMipLevelForSize(120)->fontSize == 96, "Selection does not open unprepared fonts");
            require(mipped.prepareSize(26) && mipped.prepareSize(34), "Prepare sizes found in active layouts");
            require(mipped.getMipLevelForSize(26)->fontSize == 26 && mipped.getMipLevelForSize(34)->fontSize == 34,
                "Exact layout sizes override ladder choices");
            label.baseViewInfo.font = &mipped;
            label.baseViewInfo.FontSize = 26;
            label.draw();
            label.baseViewInfo.FontSize = 34;
            label.draw();
            require(mipped.getMipLevelForSize(26)->textEngineAtlas != nullptr &&
                mipped.getMipLevelForSize(34)->textEngineAtlas != nullptr,
                "Text changes mip at constant scale and uses each mip's Unicode atlas");
            label.baseViewInfo.font = &font;
            require(mipped.prepareSize(120), "Prepare an explicit size above loadFontSize");
            require(mipped.getMaxFontSize() == 96, "Reference size remains stable");
            require(mipped.prepareHeight(65), "Prepare hiscore line height");
            const auto* level = mipped.getMipLevelForHeight(65);
            require(level && level->height >= 65, "Height selector avoids upscaling");
            float shapedAA = 0.0f;
            require(mipped.getTextEngineAtlas(level)->measure("AA", 1.0f, shapedAA) &&
                mipped.getWidth("AA", *level) == static_cast<int>(std::lround(shapedAA)),
                "Measurement uses selected font and outline");
            const int heightSize = level->fontSize;
            mipped.deInitialize();
            require(mipped.initialize(), "Rebuild all prepared sizes after renderer reload");
            require(mipped.getMipLevelForSize(26)->fontSize == 26 && mipped.getMipLevelForSize(120)->fontSize == 120 &&
                mipped.getMipLevelForHeight(65)->fontSize == heightSize, "Exact sizes survive resource reload");
        }
        {
            FontCache cache;
            require(cache.initialize(), "Initialize layout font cache");
            const auto path = assets + "/retrofe/OpenSans.ttf";
            require(cache.loadFont(path, 48, {255,255,255,255}, false, 0, 0) &&
                cache.loadFont(path, 24, {255,255,255,255}, false, 0, 0), "Load larger layout before smaller layout");
            require(cache.getFont(path, 24, false, 0, 0)->getMaxFontSize() == 24,
                "Layout default size is independent of previously loaded larger fonts");

            Configuration pbConfig;
            PageBuilder builder("Arcades", "layout", pbConfig, &cache);
            const std::string fontAttr = std::filesystem::absolute(path).generic_string();

            // Verify hiscore content-dependent shrinking step heights
            rapidxml::xml_document<> hiscoreDoc;
            std::string hiscoreStr = "<reloadableHiscores font=\"" + fontAttr +
                "\" loadFontSize=\"96\" fontSize=\"60\"/>";
            std::vector<char> hiscoreBuf(hiscoreStr.begin(), hiscoreStr.end());
            hiscoreBuf.push_back('\0');
            hiscoreDoc.parse<0>(hiscoreBuf.data());
            auto* hiscoreNode = hiscoreDoc.first_node("reloadableHiscores");
            require(hiscoreNode != nullptr, "Parse hiscore test XML");
            auto* hiscoreFont = builder.addFont(hiscoreNode, nullptr, 0);
            require(hiscoreFont != nullptr, "Prepare hiscore font through PageBuilder");
            require(hiscoreFont->getMipLevelForHeight(60) != nullptr &&
                hiscoreFont->getMipLevelForHeight(60)->height >= 60, "Exact hiscore line height prepared");
            // Check that 0.75 (45), 0.50 (30), and 0.35 (21) step heights were prepared:
            require(hiscoreFont->getMipLevelForHeight(45) != nullptr &&
                hiscoreFont->getMipLevelForHeight(30) != nullptr &&
                hiscoreFont->getMipLevelForHeight(21) != nullptr,
                "Hiscore shrinking step heights pre-prepared");

            // Verify fontSize tween preparation
            rapidxml::xml_document<> tweenDoc;
            std::string tweenStr = "<reloadableText font=\"" + fontAttr +
                "\" loadFontSize=\"96\" fontSize=\"28\">"
                "  <onEnter>"
                "    <set duration=\"0.5\">"
                "      <animate type=\"fontSize\" from=\"28\" to=\"56\"/>"
                "    </set>"
                "  </onEnter>"
                "</reloadableText>";
            std::vector<char> tweenBuf(tweenStr.begin(), tweenStr.end());
            tweenBuf.push_back('\0');
            tweenDoc.parse<0>(tweenBuf.data());
            auto* tweenNode = tweenDoc.first_node("reloadableText");
            require(tweenNode != nullptr, "Parse tween test XML");
            auto* tweenFont = builder.addFont(tweenNode, nullptr, 0);
            require(tweenFont != nullptr, "Prepare tween font through PageBuilder");
            require(tweenFont->getMipLevelForSize(28)->fontSize == 28, "Tween start fontSize prepared");
            require(tweenFont->getMipLevelForSize(56)->fontSize == 56, "Tween target fontSize prepared");

            // Verify fallback font loading and symbol rendering
            const auto fallbackPath = assets + "/retrofe/Symbola.ttf";
            if (std::filesystem::exists(fallbackPath)) {
                FontManager fallbackMgr(path, 24, {255, 255, 255, 255}, false, 1, 0, fallbackPath);
                require(fallbackMgr.initialize(), "Initialize FontManager with fallback font");
                require(fallbackMgr.getFallbackFontPath() == fallbackPath, "Fallback font path preserved");

                auto* fbMip = const_cast<FontManager::MipLevel*>(fallbackMgr.getMipLevelForSize(24));
                require(fbMip && fbMip->fallbackFont, "Fallback font is attached to the mip");
                TTF_Font* plainPrimary = TTF_OpenFont(path.c_str(), 24);
                require(plainPrimary != nullptr, "Open primary font without fallback for coverage check");
                Uint32 fallbackOnlySymbol = 0;
                for (Uint32 candidate = 0x2190; candidate <= 0x2BFF; ++candidate) {
                    if (!TTF_FontHasGlyph(plainPrimary, candidate) &&
                        TTF_FontHasGlyph(fbMip->fallbackFont, candidate)) {
                        fallbackOnlySymbol = candidate;
                        break;
                    }
                }
                TTF_CloseFont(plainPrimary);
                require(fallbackOnlySymbol != 0, "Symbola provides a glyph missing from OpenSans");
                char symbolUtf8[5]{};
                SDL_UCS4ToUTF8(fallbackOnlySymbol, symbolUtf8);
                const std::string textWithoutSymbol = "AB";
                const std::string textWithSymbol = std::string("A") + symbolUtf8 + "B";
                const int w1 = fallbackMgr.getWidth(textWithoutSymbol);
                const int w2 = fallbackMgr.getWidth(textWithSymbol);
                require(w2 > w1, "Width of text with symbol reflects fallback glyph advance");

                TTF_Text* fallbackProbe = TTF_CreateText(nullptr, fbMip->font,
                    textWithSymbol.c_str(), textWithSymbol.size());
                require(fallbackProbe && TTF_UpdateText(fallbackProbe),
                    "Shape fallback-only symbol through SDL_ttf");
                bool usedFallback = false;
                for (int i = 0; i < fallbackProbe->internal->num_ops; ++i) {
                    const auto& op = fallbackProbe->internal->ops[i];
                    if (op.cmd == TTF_DRAW_COMMAND_COPY &&
                        op.copy.glyph_font == fbMip->fallbackFont) usedFallback = true;
                }
                TTF_DestroyText(fallbackProbe);
                require(usedFallback, "SDL_ttf selects the fallback face for missing symbols");

                if (auto* fbEngine = fallbackMgr.getTextEngineAtlas(fbMip)) {
                    float fbShapedWidth = 0.0f;
                    require(fbEngine->measure(textWithSymbol, 1.0f, fbShapedWidth), "Measure text with symbol via TextEngineAtlas");
                    require(fbShapedWidth > 0.0f, "Shaped symbol has positive width");
                    require(fbEngine->draw(textWithSymbol, 0, 0, 1.0f, {255, 255, 255, 255}), "Draw text with symbol via TextEngineAtlas");
                }

                // Verify fallback font loading through PageBuilder XML
                const std::string fbAttr = std::filesystem::absolute(fallbackPath).generic_string();
                rapidxml::xml_document<> fbDoc;
                std::string fbStr = "<reloadableHiscores font=\"" + fontAttr +
                    "\" fallbackFont=\"" + fbAttr +
                    "\" loadFontSize=\"96\" fontSize=\"32\"/>";
                std::vector<char> fbBuf(fbStr.begin(), fbStr.end());
                fbBuf.push_back('\0');
                fbDoc.parse<0>(fbBuf.data());
                auto* fbNode = fbDoc.first_node("reloadableHiscores");
                require(fbNode != nullptr, "Parse hiscore with fallback font XML");
                auto* fbFont = builder.addFont(fbNode, nullptr, 0);
                require(fbFont != nullptr, "Prepare hiscore font with fallback through PageBuilder");
                require(fbFont->getFallbackFontPath() == fbAttr, "PageBuilder applied fallback font from XML");

                // Verify cache isolation between font with fallback and font without fallback
                auto* noFbFont = cache.getFont(fontAttr, 96, false, 0, 0, "");
                auto* withFbFont = cache.getFont(fontAttr, 96, false, 0, 0, fbAttr);
                require(noFbFont != nullptr, "Font without fallback exists in cache");
                require(withFbFont != nullptr, "Font with fallback exists in cache");
                require(noFbFont != withFbFont, "FontCache isolates font instances by fallback font key");

                rapidxml::xml_document<> noFallbackDoc;
                std::string noFallbackStr = "<text font=\"" + fontAttr +
                    "\" fallbackFont=\"none\" loadFontSize=\"96\" fontSize=\"24\"/>";
                std::vector<char> noFallbackBuf(noFallbackStr.begin(), noFallbackStr.end());
                noFallbackBuf.push_back('\0');
                noFallbackDoc.parse<0>(noFallbackBuf.data());
                auto* disabledFont = builder.addFont(noFallbackDoc.first_node("text"), nullptr, 0);
                require(disabledFont && disabledFont->getFallbackFontPath().empty(),
                    "Component can disable automatic symbol fallback");
            }
        }
    }
    TTF_Quit();
}

void cpuVideoCapsChecks() {
    gst_init(nullptr, nullptr);
    auto* mixed = gst_caps_from_string(EGLVideoInterop::caps());
    require(mixed != nullptr, "Parse EGL native and CPU caps alternatives");
    for (const char* format : {"I420", "NV12"}) {
        const std::string text = std::string("video/x-raw,format=") + format;
        auto* cpu = gst_caps_from_string(text.c_str());
        require(cpu && gst_caps_can_intersect(mixed, cpu), "EGL caps retain native software-decoder output");
        gst_caps_unref(cpu);
    }
    auto* native = gst_caps_from_string("video/x-raw(memory:DMABuf),format=DMA_DRM");
    require(native && gst_caps_can_intersect(mixed, native), "EGL caps retain DMA-BUF hardware output");
    gst_caps_unref(native);
    gst_caps_unref(mixed);

    GstVideoInfo info;
    gst_video_info_init(&info);
    require(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_I420, 128, 72), "Prepare I420 frame description");
    require(GStreamerCpuFrame::format(info) == SDL_PIXELFORMAT_IYUV, "I420 samples use planar SDL upload");
    info.colorimetry.matrix = GST_VIDEO_COLOR_MATRIX_BT709;
    info.colorimetry.range = GST_VIDEO_COLOR_RANGE_0_255;
    require(GStreamerCpuFrame::colorspace(info) == SDL_COLORSPACE_BT709_FULL, "Preserve full-range BT709 CPU samples");
    require(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_NV12, 128, 72), "Prepare NV12 frame description");
    require(GStreamerCpuFrame::format(info) == SDL_PIXELFORMAT_NV12, "NV12 samples use interleaved SDL upload");
    require(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_RGBA, 128, 72), "Prepare perspective frame description");
    require(GStreamerCpuFrame::format(info) == SDL_PIXELFORMAT_ABGR8888 &&
        GStreamerCpuFrame::colorspace(info) == SDL_COLORSPACE_SRGB, "Perspective samples retain RGBA upload and RGB colorspace");
    auto* buffer = gst_buffer_new_allocate(nullptr, 256, nullptr);
    require(GStreamerCpuFrame::isSystemMemory(buffer), "Recognize CPU buffers before native interop import");
    gst_buffer_unref(buffer);
}

void pooledPerspectiveChecks() {
    const char* file = std::getenv("RETROFE_TEST_MEDIA_B");
    if (!file || VideoFactory::backend() != "gstreamer") return;
    constexpr int listId = 9387;
    const int corners[]{32, 18, 96, 18, 32, 54, 96, 54};
    auto* renderer = SDL::getRenderer(0);
    auto video = VideoFactory::createVideo(0, 0, false, listId, nullptr);
    auto* identity = video.get();
    require(identity != nullptr, "Create pooled perspective regression player");
    for (const bool perspective : {false, true, false, true, false}) {
        if (!video) {
            video = VideoFactory::createVideo(0, 0, false, listId, perspective ? corners : nullptr);
            require(video && video.get() == identity, "Reuse the same drained player across perspective modes");
        }
        require(video->open(file) && !video->getTexture(), "Mode retarget hides the old presentation");
        const auto deadline = SDL_GetTicks() + 5000;
        while (!video->getTexture() && !video->hasError() && SDL_GetTicks() < deadline) {
            SDL_PumpEvents();
            video->updateFrame();
            require(SDL::beginVideoFrame(renderer), "Submit perspective preroll transfers");
            SDL_Delay(5);
        }
        require(video->getTexture() && !video->hasError(), "Retargeted perspective mode prerolls");
        require(SDL_SetRenderDrawColor(renderer, 255, 0, 255, 255) && SDL_RenderClear(renderer), "Clear perspective comparison");
        const SDL_FRect destination{0, 0, 64, 64};
        require(SDL_RenderTexture(renderer, video->getTexture(), nullptr, &destination), "Draw pooled perspective frame");
        const auto outside = pixel(renderer, 1, 1);
        const auto inside = pixel(renderer, 32, 32);
        require(inside.b > inside.r + 80 && inside.b > inside.g + 80, "Perspective mode preserves decoded blue pixels");
        require(perspective ? outside.r > 240 && outside.b > 240 : outside.b > outside.r + 80,
            "Changing a warm player mode updates the filter and restores unwarped coverage");
        require(SDL_RenderPresent(renderer), "Present perspective comparison");
        auto draining = video;
        VideoPool::releaseVideo(std::move(video), 0, listId);
        const auto drainDeadline = SDL_GetTicks() + 5000;
        while (!draining->isReadyForReuse() && SDL_GetTicks() < drainDeadline) { SDL_PumpEvents(); SDL_Delay(5); }
        require(draining->isReadyForReuse(), "Perspective player drains for pool reuse");
        draining.reset();
    }
    VideoPool::cleanup(0, listId);
    GStreamerVideo::waitForControlTasks();
#ifdef _WIN32
    if (Configuration::HardwareVideoAccel && SDL::getRendererBackend(0) == "direct3d11") {
        for (const char* codec : {"h264", "h265"}) {
            auto* d12 = gst_element_factory_find((std::string("d3d12") + codec + "dec").c_str());
            auto* d11 = gst_element_factory_find((std::string("d3d11") + codec + "dec").c_str());
            if (d12 && d11) require(gst_plugin_feature_get_rank(GST_PLUGIN_FEATURE(d12)) >
                gst_plugin_feature_get_rank(GST_PLUGIN_FEATURE(d11)), "Prefer D3D12 H264/HEVC over D3D11 decoders");
            if (d12) gst_object_unref(d12);
            if (d11) gst_object_unref(d11);
        }
    }
#endif
}

void videoLifecycleChecks(const std::string& assets) {
    gst_init(nullptr, nullptr);
    for (const char* name : {"playbin", "appsink", "appsrc", "audioconvert",
            "audioresample", "videoconvert", "perspective", "goom",
            "wavescope", "synaescope", "spectrascope"}) {
        auto* factory = gst_element_factory_find(name);
        require(factory != nullptr, name);
        gst_object_unref(factory);
    }
    GlibLoop::instance().start();
    {
        auto video = VideoFactory::createVideo(0, 0, false, -1, nullptr);
        require(video->open(assets + "/layouts/Arcades/video/splash.mp4"), "Open packaged video");
        const Uint64 deadline = SDL_GetTicks() + 10000;
        while (!video->getTexture() && !video->hasError() && SDL_GetTicks() < deadline) {
            SDL_PumpEvents();
            video->updateFrame();
            require(SDL::beginVideoFrame(SDL::getRenderer(0)), "Submit preroll transfers");
            SDL_Delay(10);
        }
        require(video->getTexture() != nullptr, "Decode video into an SDL3 texture");
        if (Configuration::HardwareVideoAccel) require(video->usingGpuTexture(), "Hardware test must use native GPU texture interop");
        std::cout << "Video path: " << (video->usingGpuTexture() ? "native GPU texture" : "CPU upload") << '\n';
        video->resume();
        const Uint64 playbackDeadline = SDL_GetTicks() + 2000;
        unsigned presented = 0;
        while (SDL_GetTicks() < playbackDeadline) {
            video->updateFrame();
            auto* renderer = SDL::getRenderer(0);

            require(SDL::beginVideoFrame(renderer), "Submit native video transfers");
            require(SDL_SetRenderTarget(renderer, nullptr), "Set video backbuffer");
            const auto dim = video->getDimensions();
            SDL_FRect source{0, 0, float(dim.w), float(dim.h)};
            require(SDL_RenderTexture(renderer, video->getTexture(), &source, nullptr), "Render decoded video texture");
            SDL_SetRenderDrawColor(renderer, 255, 0, 0, 255);
            SDL_FRect overlay{4, 4, 8, 8};
            require(SDL_RenderFillRect(renderer, &overlay), "Draw overlay above video");
            if (presented == 0) {
                const auto overlayPixel = pixel(renderer, 6, 6);
                const auto overlayMessage = std::string("Video preserves overlay rendering (RGB=") +
                    std::to_string(overlayPixel.r) + "," + std::to_string(overlayPixel.g) + "," +
                    std::to_string(overlayPixel.b) + ")";
                require(overlayPixel.r == 255, overlayMessage.c_str());
            }
            require(SDL_RenderPresent(renderer), "Present decoded video");
            ++presented;
            SDL_Delay(10);
        }
        require(presented > 10, "Repeated video frames render successfully");
        if (Configuration::HardwareVideoAccel) require(video->gpuFrameCount() > 10, "Decode and copy multiple distinct GPU frames");
        video->pause();
        video->resume();
        require(video->unload(), "Unload video for instance reuse");
        const Uint64 unloadDeadline = SDL_GetTicks() + 8000;
        while (!video->isReadyForReuse() && SDL_GetTicks() < unloadDeadline) SDL_Delay(10);
        require(video->isReadyForReuse(), "Video instance drains for reuse");
        require(video->open(assets + "/layouts/Arcades/video/splash.mp4"), "Reopen video on retained instance");
        const Uint64 reopenDeadline = SDL_GetTicks() + 10000;
        while (!video->getTexture() && !video->hasError() && SDL_GetTicks() < reopenDeadline) {
            SDL_PumpEvents();
            video->updateFrame();
            require(SDL::beginVideoFrame(SDL::getRenderer(0)), "Submit preroll transfers");
            SDL_Delay(10);
        }
        require(video->getTexture() != nullptr, "Decode after instance reuse");
        if (Configuration::HardwareVideoAccel) require(video->usingGpuTexture(), "GPU interop survives instance reuse");
        video->stop();
        if (dynamic_cast<GStreamerVideo*>(video.get())) {
            require(!video->isReadyForReuse(), "NULL teardown remains pending until main-thread completion");
            GStreamerVideo::waitForControlTasks();
            require(video->isReadyForReuse(), "NULL teardown completes on control worker");
        }
    }
    // Start more instances than the per-monitor transition budget allows.
    // Alternate playback intent so queued starts and active playback coexist.
    if (VideoFactory::backend() == "gstreamer") {
        std::vector<std::shared_ptr<IVideo>> videos;
        const std::string file = assets + "/layouts/Arcades/video/splash.mp4";
        for (int i = 0; i < 6; ++i) {
            auto video = VideoFactory::createVideo(0, 0, false, -1, nullptr);
            require(video && video->open(file), "Open mixed-state concurrent video");
            videos.push_back(std::move(video));
        }
        const Uint64 deadline = SDL_GetTicks() + 10000;
        while (SDL_GetTicks() < deadline) {
            SDL_PumpEvents();
            bool allReady = true;
            for (size_t i = 0; i < videos.size(); ++i) {
                auto& video = videos[i];
                require(!video->hasError(), "Mixed-state decoder remains healthy");
                video->updateFrame();
                if (i % 2 == 0 && video->isPipelineReady()) video->resume();
                allReady &= video->getTexture() != nullptr;
            }
            require(SDL::beginVideoFrame(SDL::getRenderer(0)), "Submit mixed-state video transfers");
            if (allReady) break;
            SDL_Delay(5);
        }
        for (size_t i = 0; i < videos.size(); ++i) {
            require(videos[i]->getTexture() != nullptr, "Every mixed-state instance prerolls");
            require(i % 2 == 0 ? videos[i]->isPlaying() : !videos[i]->isPlaying(),
                "Mixed-state playback intent is preserved");
            videos[i]->stop();
        }
        GStreamerVideo::waitForControlTasks();
    }
    GStreamerVideo::waitForControlTasks();
    GlibLoop::instance().stop();
}
}

#ifdef RETROFE_HAVE_FFMPEG
#ifdef RETROFE_HAVE_EGL_DMABUF
void dmaBufGpuImportChecks() {
    if (!std::getenv("RETROFE_TEST_DMABUF_IMPORT")) return;
    auto make=[] { return std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); }); };
    AVBufferRef* rawDevice=nullptr;
    require(av_hwdevice_ctx_create(&rawDevice,AV_HWDEVICE_TYPE_VAAPI,"/dev/dri/renderD128",nullptr,0)>=0,
        "Create VAAPI import test device");
    auto unref=[](AVBufferRef* p) { av_buffer_unref(&p); };
    std::unique_ptr<AVBufferRef,decltype(unref)> device(rawDevice,unref);
    std::unique_ptr<AVBufferRef,decltype(unref)> frames(av_hwframe_ctx_alloc(device.get()),unref);
    require(frames!=nullptr,"Allocate VAAPI frames context");
    auto* hw=reinterpret_cast<AVHWFramesContext*>(frames->data);
    hw->format=AV_PIX_FMT_VAAPI; hw->sw_format=AV_PIX_FMT_NV12;
    hw->width=hw->height=64;
    require(av_hwframe_ctx_init(frames.get())>=0,"Initialize VAAPI frames context");
    auto source=make(),software=make(),mapped=make();
    require(av_hwframe_get_buffer(frames.get(),source.get(),0)>=0,"Allocate VAAPI surface");
    software->format=AV_PIX_FMT_NV12; software->width=software->height=64;
    require(av_frame_get_buffer(software.get(),32)>=0,"Allocate split-colour upload fixture");
    for(int y=0;y<64;++y) for(int x=0;x<64;++x)
        software->data[0][y*software->linesize[0]+x]=x<32?81:41;
    for(int y=0;y<32;++y) for(int x=0;x<64;x+=2) {
        software->data[1][y*software->linesize[1]+x]=x<32?90:240;
        software->data[1][y*software->linesize[1]+x+1]=x<32?240:110;
    }
    require(av_hwframe_transfer_data(source.get(),software.get(),0)>=0,"Upload VAAPI fixture");
    source->colorspace=AVCOL_SPC_SMPTE170M; source->color_range=AVCOL_RANGE_MPEG;
    mapped->format=AV_PIX_FMT_DRM_PRIME;
    require(av_hwframe_map(mapped.get(),source.get(),AV_HWFRAME_MAP_READ|AV_HWFRAME_MAP_DIRECT)>=0,
        "Export actual VAAPI surface as DMA-BUF");
    auto explicitFrame=ffmpegDmaBufFrame(source,mapped);
    auto* renderer=SDL::getRenderer(0);
    EGLVideoInterop interop(renderer);
    require(interop.available(),interop.reason());
    for(const auto* frame : {&explicitFrame}) {
        require(SDL::beginVideoFrame(renderer),"Begin DMA-BUF import test frame");
        auto* texture=interop.copy(*frame);
        require(texture!=nullptr,interop.reason());
        require(SDL_RenderClear(renderer) && SDL_RenderTexture(renderer,texture,nullptr,nullptr),
            "Draw imported VAAPI surface");
        int w=0,h=0;
        require(SDL_GetRenderOutputSize(renderer,&w,&h),"Read import test output dimensions");
        const auto red=pixel(renderer,w/4,h/2), blue=pixel(renderer,w*3/4,h/2);
        std::cerr << "modifier=" << frame->planes[0].modifier << " red=" << int(red.r) << "," << int(red.g) << "," << int(red.b) << " blue=" << int(blue.r) << "," << int(blue.g) << "," << int(blue.b) << "\n";
        require(red.r>red.g+100 && red.r>red.b+100 && blue.b>blue.r+100 && blue.b>blue.g+100,
            "Exported VAAPI imports preserve split-colour pixels");
        require(SDL_RenderPresent(renderer),"Present imported VAAPI surface");
    }
    std::cout << "VAAPI DMA-BUF pixel checks passed: explicit=0x" << std::hex
        << explicitFrame.planes[0].modifier << std::dec << "\n";
}
#endif

void dmaBufMetadataChecks() {
    // Exercise the exact attribute and capability policy used by both backends.
    std::vector<int> attrs{1,2};
    appendDmaBufModifierAttributes(attrs, 3, 4, kDmaBufImplicitModifier);
    require(attrs==std::vector<int>({1,2}), "Implicit import omits both modifier attributes");
    appendDmaBufModifierAttributes(attrs, 3, 4, 0);
    require(attrs==std::vector<int>({1,2,3,0,4,0}), "Explicit LINEAR retains both attributes");
    attrs.clear();
    appendDmaBufModifierAttributes(attrs, 3, 4, 0x0700000000000004ULL);
    require(attrs==std::vector<int>({3,4,4,0x07000000}), "Tiled modifier preserves both 32-bit halves");
    int queries=0;
    auto advertised=[&] { ++queries; return true; };
    require(supportsDmaBufImport(kDmaBufImplicitModifier,2,false,advertised) && queries==0,
        "Implicit import requires no modifier extension or enumeration");
    require(!supportsDmaBufImport(kDmaBufImplicitModifier,4,false,advertised),
        "Fourth plane still requires modifier extension");
    require(!supportsDmaBufImport(0,2,false,advertised) && queries==0,
        "Explicit imports cannot bypass missing modifier support");
    require(supportsDmaBufImport(0,2,true,advertised) && queries==1,
        "Explicit LINEAR still uses driver enumeration");
    require(!supportsDmaBufImport(0x0100000000000002ULL,2,true,[] { return false; }),
        "Unadvertised explicit tiling is rejected without an implicit retry");
    auto make = [] { return std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); }); };
    auto source=make(), mapped=make();
    source->hw_frames_ctx=av_buffer_allocz(sizeof(AVHWFramesContext));
    require(source->hw_frames_ctx != nullptr, "Allocate DMA-BUF test context");
    auto* hw=reinterpret_cast<AVHWFramesContext*>(source->hw_frames_ctx->data);
    hw->width=1920; hw->height=1088; hw->sw_format=AV_PIX_FMT_NV12;
    source->width=1920; source->height=1080; source->colorspace=AVCOL_SPC_BT709;
    source->chroma_location=AVCHROMA_LOC_LEFT;
    AVDRMFrameDescriptor descriptor{};
    mapped->data[0]=reinterpret_cast<uint8_t*>(&descriptor);
    descriptor.nb_objects=2; descriptor.nb_layers=2;
    descriptor.objects[0]={10,4194304,0}; descriptor.objects[1]={11,2097152,0};
    descriptor.layers[0].format=0x20203852; descriptor.layers[1].format=0x38385247;
    descriptor.layers[0].nb_planes=descriptor.layers[1].nb_planes=1;
    descriptor.layers[0].planes[0]={0,128,2048}; descriptor.layers[1].planes[0]={1,256,2048};
    auto imported=ffmpegDmaBufFrame(source,mapped);
    require(imported.planeCount==2 && imported.planes[1].fd==11 && imported.planes[1].offset==256 &&
        imported.height==1088 && imported.crop.h==1080 && imported.chromaX==0 && imported.chromaY==1,
        "DMA-BUF adapter preserves multi-FD planes, padding, crop and chroma");
    require(imported.owner.get()==mapped.get(), "DMA-BUF adapter retains mapped-frame ownership");
    descriptor.objects[0].format_modifier=descriptor.objects[1].format_modifier=kDmaBufImplicitModifier;
    auto implicit=ffmpegDmaBufFrame(source,mapped);
    require(implicit.planes[0].modifier==kDmaBufImplicitModifier &&
        implicit.planes[1].modifier==kDmaBufImplicitModifier && implicit.planes[1].fd==11,
        "Implicit layout preserves sentinel and separate FDs rather than guessing LINEAR");
    descriptor.objects[1].format_modifier=0;
    bool mixedRejected=false;
    try { ffmpegDmaBufFrame(source,mapped); } catch (const std::exception&) { mixedRejected=true; }
    require(mixedRejected, "Mixed implicit and explicit planes are rejected");
    descriptor.objects[0].format_modifier=descriptor.objects[1].format_modifier=0;
    const auto savedObject=descriptor.objects[0];
    const auto savedPlane=descriptor.layers[0].planes[0];
    for(int bad=0;bad<4;++bad) {
        descriptor.objects[0]=savedObject; descriptor.layers[0].planes[0]=savedPlane;
        if(bad==0) descriptor.objects[0].fd=-1;
        if(bad==1) descriptor.layers[0].planes[0].offset=descriptor.objects[0].size;
        if(bad==2) descriptor.layers[0].planes[0].pitch=0;
        if(bad==3) descriptor.layers[0].planes[0].offset=-1;
        bool invalidRejected=false;
        try { ffmpegDmaBufFrame(source,mapped); }
        catch (const std::exception& e) { invalidRejected=std::string(e.what()).find("fd=")!=std::string::npos; }
        require(invalidRejected, "Bad plane metadata stays rejected with detailed diagnostics");
    }
    descriptor.objects[0]=savedObject; descriptor.layers[0].planes[0]=savedPlane;
    descriptor.layers[1].planes[0].object_index=2;
    bool rejected=false;
    try { ffmpegDmaBufFrame(source,mapped); } catch (const std::exception&) { rejected=true; }
    require(rejected, "Invalid DMA-BUF object index is rejected");
    descriptor.layers[1].planes[0].object_index=1;
    hw->sw_format=AV_PIX_FMT_P010LE;
    descriptor.layers[0].format=0x20363152; descriptor.layers[1].format=0x32335247;
    require(ffmpegDmaBufFrame(source,mapped).fourcc==0x30313050, "P010 separate layers preserve storage format");
    source->format=AV_PIX_FMT_DRM_PRIME;
    source->data[0]=reinterpret_cast<uint8_t*>(&descriptor);
    hw->sw_format=AV_PIX_FMT_NONE; // Pi-specific enums need not exist in stock headers
    descriptor.nb_layers=1;
    descriptor.layers[0].format=0x3231564e;
    descriptor.layers[0].nb_planes=2;
    descriptor.layers[0].planes[0]={0,0,1088};
    descriptor.layers[0].planes[1]={1,0,544};
    descriptor.objects[0].format_modifier=descriptor.objects[1].format_modifier=0x0700000000000004ULL;
    auto native=ffmpegDmaBufFrame(source,source);
    require(native.fourcc==0x3231564e && native.planes[0].pitch==1088 && native.planes[1].pitch==544 &&
        native.planes[1].fd==11 && native.planes[0].modifier==0x0700000000000004ULL &&
        native.owner.get()==source.get(), "Native SAND frames preserve pitches, modifiers, separate FDs and surface ownership");
    descriptor.layers[0].format=0x30333050;
    require(ffmpegDmaBufFrame(source,source).fourcc==0x30333050, "Native ten-bit SAND preserves P030 storage");
    descriptor.layers[0].format=0;
    rejected=false;
    try { ffmpegDmaBufFrame(source,source); } catch (const std::exception&) { rejected=true; }
    require(rejected, "Unknown native DRM formats are rejected");
    descriptor.layers[0].format=0x3231564e;
    source->color_trc=AVCOL_TRC_SMPTE2084;
    rejected=false;
    try { ffmpegDmaBufFrame(source,mapped); } catch (const std::exception&) { rejected=true; }
    require(rejected, "HDR cannot silently use SDR EGL conversion");
#ifdef RETROFE_HAVE_EGL_DMABUF
    dmaBufGpuImportChecks();
#endif
}
#endif

#ifdef _WIN32
void d3d11RendererChecks() {
    auto* renderer=SDL::getRenderer(0);
    if (std::string(SDL_GetRendererName(renderer)) != "direct3d11") return;
    auto* window=SDL_CreateWindow("D3D11 interop second renderer",64,64,SDL_WINDOW_HIDDEN);
    require(window != nullptr, "Create second D3D11 test window");
    auto* second=SDL_CreateRenderer(window,"direct3d11");
    require(second != nullptr, "Create second D3D11 renderer");
    {
        D3D11VideoInterop firstInterop(renderer), secondInterop(second);
        require(firstInterop.available() && secondInterop.available(), "Each renderer owns its own D3D11 context");
        auto* source=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_NV12,SDL_TEXTUREACCESS_STATIC,64,64);
        require(source != nullptr, "Create split-color NV12 source");
        std::vector<Uint8> y(64*64), uv(64*32);
        for (int row=0;row<64;++row) for (int x=0;x<64;++x) y[row*64+x]=x<32?81:41;
        for (int row=0;row<32;++row) for (int x=0;x<64;x+=2) {
            uv[row*64+x]=x<32?90:240;
            uv[row*64+x+1]=x<32?240:110;
        }
        require(SDL_UpdateNVTexture(source,nullptr,y.data(),64,uv.data(),64), "Upload split-color source");
        auto* native=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(source),
            SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
        require(native != nullptr, "Get native D3D11 source");
        D3D11_TEXTURE2D_DESC desc{}; native->GetDesc(&desc);
        require(!secondInterop.copyNative(native,0,desc,SDL_COLORSPACE_BT601_LIMITED), "Reject a foreign renderer's native frame");
        auto* cropped=firstInterop.copyNative(native,0,desc,SDL_COLORSPACE_BT601_LIMITED,32,0,32,64);
        require(cropped && cropped->w==32 && cropped->h==64, "D3D11 presentation uses visible crop dimensions");
        require(SDL_RenderClear(renderer) && SDL_RenderTexture(renderer,cropped,nullptr,nullptr), "Render cropped native frame");
        const auto blue=pixel(renderer,16,16);
        require(blue.b>blue.r+80 && blue.b>blue.g+80, "D3D11 crop copies source offset instead of top-left pixels");
        require(SDL_RenderPresent(renderer), "Present cropped native frame");
        require(!firstInterop.copyNative(native,0,desc,SDL_COLORSPACE_BT601_LIMITED,1,0,32,64), "Reject an unaligned NV12 crop");
        SDL_DestroyTexture(source);
    }
    SDL_DestroyRenderer(second);
    SDL_DestroyWindow(window);
}
#endif

#ifdef RETROFE_HAVE_D3D12
void deferredNativeChecks() {
    auto* renderer=SDL::getRenderer(0);
    auto* device=static_cast<ID3D12Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
        SDL_PROP_RENDERER_D3D12_DEVICE_POINTER,nullptr));
    if(!device) return;
    D3D12VideoInterop interop(renderer);
    require(interop.available(), "Create deferred native test interop");
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    D3D12_HEAP_PROPERTIES heap{}; heap.Type=D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width=64; desc.Height=64; desc.DepthOrArraySize=1; desc.MipLevels=1;
    desc.Format=DXGI_FORMAT_NV12; desc.SampleDesc.Count=1;
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    require(SUCCEEDED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
        D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&resource))), "Create native test surface");
    require(SUCCEEDED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))), "Create delayed producer fence");
    auto owner=std::make_shared<int>(0);
    for(uint64_t value=1;value<=2;++value) {
        interop.invalidateFrame();
        require(!interop.currentTexture(), "Invalidation hides previous presentation");
        require(!interop.copyNative(resource.Get(),fence.Get(),value,0,1,64,64,
            SDL_COLORSPACE_BT709_LIMITED,owner) && interop.deferred(), "Pending first frame is not drawable");
        require(SDL::beginVideoFrame(renderer) && !interop.currentTexture(), "Unsignaled frame stays hidden after beginFrame");
        require(SUCCEEDED(fence->Signal(value)), "Release delayed producer");
        require(SDL::beginVideoFrame(renderer) && interop.currentTexture(), "Submission exposes frame without another decoder update");
        interop.discardFrames();
    }
    // Replacing unsubmitted work must release its owner immediately and never
    // let an older delayed producer overwrite a newer ready presentation.
    auto first=std::make_shared<int>(1);
    std::weak_ptr<int> firstWeak=first;
    interop.copyNative(resource.Get(),fence.Get(),100,0,1,64,64,
        SDL_COLORSPACE_BT709_LIMITED,first);
    first.reset();
    require(!firstWeak.expired(), "Pending native frame retains owner");
    auto newest=std::make_shared<int>(2);
    std::weak_ptr<int> newestWeak=newest;
    interop.copyNative(resource.Get(),fence.Get(),101,0,1,64,64,
        SDL_COLORSPACE_BT709_LIMITED,newest);
    newest.reset();
    require(firstWeak.expired(), "Newest pending update releases superseded owner");
    require(SDL::beginVideoFrame(renderer) && !interop.currentTexture(), "Delayed newest frame remains hidden");
    require(SUCCEEDED(fence->Signal(101)), "Release newest producer");
    require(SDL::beginVideoFrame(renderer) && interop.currentTexture(), "Newest ready frame is submitted");
    const Uint64 discardStart=SDL_GetTicksNS();
    interop.discardFrames();
    require(SDL_GetTicksNS()-discardStart < 100000000ULL, "Discard polls without waiting for GPU completion");
    require(!interop.currentTexture(), "Discard hides submitted presentation");
    const Uint64 deadline=SDL_GetTicks()+2000;
    while (!newestWeak.expired() && SDL_GetTicks()<deadline) {
        require(SDL::beginVideoFrame(renderer), "Retire submitted native owner");
        SDL_Delay(1);
    }
    require(newestWeak.expired(), "Completed copy releases native owner");
    auto pendingOwner=std::make_shared<int>(3);
    std::weak_ptr<int> pendingWeak=pendingOwner;
    interop.copyNative(resource.Get(),fence.Get(),1000,0,1,64,64,
        SDL_COLORSPACE_BT709_LIMITED,pendingOwner);
    pendingOwner.reset();
    interop.invalidateFrame();
    require(pendingWeak.expired(), "Invalidation releases unsubmitted native owner");
    require(SDL::beginVideoFrame(renderer) && !interop.currentTexture(), "Invalidated pending copy is never submitted");
    // Switching configurations reuses warm native resources rather than
    // destroying SDL textures (which would implicitly wait for the queue).
    std::set<SDL_Texture*> fullSize, croppedSize;
    for (int i=0;i<18;++i) {
        const bool crop=i%2;
        interop.invalidateFrame();
        interop.copyNative(resource.Get(),fence.Get(),101,0,1,64,64,
            SDL_COLORSPACE_BT709_LIMITED,owner,0,0,crop?32:0,crop?32:0);
        require(SDL::beginVideoFrame(renderer), "Submit alternating-size native frame");
        auto* texture=interop.currentTexture();
        require(texture != nullptr, "Alternating native configuration has a presentation");
        (crop?croppedSize:fullSize).insert(texture);
        require(texture->w==(crop?32:64) && texture->h==(crop?32:64), "Cached native ring has correct dimensions");
        require(SDL_RenderClear(renderer) && SDL_RenderPresent(renderer), "Keep UI rendering during retarget");
    }
    require(fullSize.size()<=3 && croppedSize.size()<=3, "D3D12 configuration cache bounds wrapper allocations");
}
#endif

void ffmpegRetirementChecks() {
#ifdef RETROFE_HAVE_FFMPEG
    if (VideoFactory::backend() != "ffmpeg") return;
    FFmpegVideo::waitForRetirements();
    // A launch barrier drains retired primary decoders without disposing the
    // still-owned marquee decoder. It must remain usable afterwards.
    auto secondary = VideoFactory::createVideo(1, 1, false, -1, nullptr);
    require(secondary != nullptr, "Secondary video survives primary release barrier");
    for (int round = 0; round < 3; ++round) {
        size_t accepted = 0;
        for (int i = 0; i < 20; ++i) {
            auto video = VideoFactory::createVideo(0, 1, false, -1, nullptr);
            if (!video) break;
            ++accepted;
            if (const char* file = std::getenv("RETROFE_TEST_MEDIA_A"))
                require(video->open(file), "Queue media before retiring worker");
            video.reset();
            require(FFmpegVideo::pendingRetirements(0) == accepted,
                "Retirement retains objects until main-thread collection");
        }
        require(accepted > 0 && accepted <= 5, "Retirement burst is bounded without frame collection");
        require(!FFmpegVideo::canCreate(0), "Full retirement budget defers new allocation");
        FFmpegVideo::waitForRetirements();
        require(FFmpegVideo::pendingRetirements() == 0 && FFmpegVideo::canCreate(0),
            "Shutdown drain returns capacity for subsequent session");
    }
    require(secondary->initialize(), "Secondary decoder remains usable after release barriers");
    require(FFmpegVideo::pendingRetirements(1) == 0,
        "Release barrier does not retire an active secondary decoder");
    secondary.reset();
    FFmpegVideo::waitForRetirements();
    auto video = VideoFactory::createVideo(0, 1, false, -1, nullptr);
    require(video != nullptr, "Create after retirement drain");
    std::thread release([video = std::move(video)]() mutable { video.reset(); });
    release.join();
    FFmpegVideo::waitForRetirements();
    require(FFmpegVideo::pendingRetirements() == 0, "Off-main release is disposed and drained on main");
#endif
}

void ffmpegContractChecks() {
    const char* first = std::getenv("RETROFE_TEST_MEDIA_A");
    const char* second = std::getenv("RETROFE_TEST_MEDIA_B");
    if (VideoFactory::backend() != "ffmpeg" || !first || !second) return;
    auto video = VideoFactory::createVideo(0, 2, false, -1, nullptr);
    auto tick = [&] {
        video->updateFrame();
        auto* renderer = SDL::getRenderer(0);
        require(SDL::beginVideoFrame(renderer), "Submit contract-test video");
        SDL_SetRenderTarget(renderer, nullptr);
        SDL_RenderClear(renderer);
        if (auto* texture = video->getTexture()) require(SDL_RenderTexture(renderer, texture, nullptr, nullptr), "Render contract-test video");
        require(SDL_RenderPresent(renderer), "Present contract-test video");
        SDL_Delay(5);
    };
    auto waitFrame = [&] {
        const auto deadline = SDL_GetTicks() + 5000;
        while (!video->getTexture() && !video->hasError() && SDL_GetTicks() < deadline) tick();
        require(video->getTexture() && !video->hasError(), "New media prerolls");
    };
    require(video->open(first), "Open contract fixture");
    waitFrame();
    auto* retained = video->getTexture();
    video->resume();
    for (int i = 0; i < 30; ++i) tick();
    video->pause();
    const auto pausedAt = video->getCurrent();
    SDL_Delay(50);
    require(video->getCurrent() == pausedAt, "Pause freezes presentation clock");
    video->skipForwardp();
    require(!video->getTexture(), "Seek invalidates old pixels");
    waitFrame();
    require(video->getCurrent() >= pausedAt, "Percentage seek advances position");
    video->rewindAndPause();
    waitFrame();
    require(video->isPaused() && video->getCurrent() == 0, "Rewind remains paused at zero");
    require(video->unload(), "Unload retains resources");
    const auto drain = SDL_GetTicks() + 5000;
    while (!video->isReadyForReuse() && SDL_GetTicks() < drain) SDL_Delay(2);
    require(video->isReadyForReuse(), "Unload completes");
    video->open(first);
    waitFrame();
    if (Configuration::HardwareVideoAccel)
        require(video->usingGpuTexture(), "Same-format reopen retains native GPU presentation");
    else
        require(video->getTexture() == retained, "Same-format reopen reuses CPU texture allocation");
    video->prepareForRetarget();
    video->open(second);
    require(!video->getTexture(), "Retarget suppresses stale video");
    waitFrame();
    auto dim = video->getDimensions();
    require(dim.w == 128 && dim.h == 72, "Retarget accepts different dimensions");
    auto* renderer = SDL::getRenderer(0);
    SDL_RenderTexture(renderer, video->getTexture(), nullptr, nullptr);
    const auto blue = pixel(renderer, 32, 32);
    require(blue.b > blue.r + 80 && blue.b > blue.g + 80, "Decoded blue fixture has correct pixel colors");
    SDL_RenderPresent(renderer);
    if (const char* compatible = std::getenv("RETROFE_TEST_MEDIA_C")) {
        for (int cycle = 0; cycle < 12; ++cycle) {
            video->prepareForRetarget();
            video->open(cycle % 2 ? second : compatible);
            require(!video->getTexture(), "Compatible retarget hides old pixels");
            waitFrame();
            SDL_RenderTexture(renderer, video->getTexture(), nullptr, nullptr);
            const auto color = pixel(renderer, 32, 32);
            require(cycle % 2 ? color.b > color.r + 80 : color.r > color.b + 80,
                "Reused decoder presents the new file's color");
            SDL_RenderPresent(renderer);
        }
    }
    video->resume();
    const auto loopDeadline = SDL_GetTicks() + 7000;
    while (!video->hasFinishedLoops() && !video->hasError() && SDL_GetTicks() < loopDeadline) {
        tick();
        require(video->getTexture() != nullptr, "Automatic loop never blanks the presentation");
    }
    require(video->hasFinishedLoops() && video->isPaused(), "Finite loop count finishes and pauses");
    if (const char* fallback = std::getenv("RETROFE_TEST_MEDIA_FALLBACK"); fallback && Configuration::HardwareVideoAccel) {
        require(video->open(fallback), "Open unsupported native-presentation fixture");
        waitFrame();
        require(!video->usingGpuTexture(), "Unsupported native format presents through software fallback");
        require(video->open(first) && !video->getTexture(), "Open supported hardware stream after fallback");
        waitFrame();
        require(video->usingGpuTexture(), "Stream-local fallback does not demote later hardware streams");
    }
    const int corners[]{32, 18, 96, 18, 32, 54, 96, 54};
    video->setPerspectiveCorners(corners);
    video->open(second);
    waitFrame();
    SDL_SetRenderDrawColor(renderer, 255, 0, 255, 255);
    SDL_RenderClear(renderer);
    const SDL_FRect fixtureRect{0, 0, 64, 64};
    SDL_RenderTexture(renderer, video->getTexture(), nullptr, &fixtureRect);
    const auto outside = pixel(renderer, 1, 1);
    const auto inside = pixel(renderer, 32, 32);
    require(outside.r == 255 && outside.b == 255 && inside.b > inside.r + 80,
        "Perspective preserves transparent exterior and transformed video");
    SDL_RenderPresent(renderer);
    video->setPerspectiveCorners(nullptr);
    require(video->open(second) && !video->getTexture(), "Reopen the same clip without perspective");
    waitFrame();
    if (Configuration::HardwareVideoAccel)
        require(video->usingGpuTexture(), "Same-URI reopen restores hardware presentation after perspective fallback");
    video->open(std::string(second) + ".missing");
    const auto errorDeadline = SDL_GetTicks() + 3000;
    while (!video->hasError() && SDL_GetTicks() < errorDeadline) SDL_Delay(5);
    require(video->hasError() && !video->getTexture(), "Missing media reports failure without stale pixels");
    video->open(first);
    waitFrame();
    video->stop();
}

void concurrentVideoChecks(const std::string& file) {
    GlibLoop::instance().start();
    std::vector<std::shared_ptr<IVideo>> videos;
    for (int i = 0; i < 7; ++i) videos.push_back(VideoFactory::createVideo(0, 0, false, -1, nullptr));
    auto* renderer = SDL::getRenderer(0);
    for (int cycle = 0; cycle < 3; ++cycle) {
        std::vector<uint64_t> before;
        for (auto& video : videos) {
            require(video->open(file), "Open concurrent video");
            before.push_back(video->gpuFrameCount());
            require(video->getTexture() == nullptr, "Reopen invalidates old presentation");
            video->resume();
        }
        const auto deadline = SDL_GetTicks() + 4000;
        while (SDL_GetTicks() < deadline) {
            SDL_PumpEvents();
            for (auto& video : videos) {
                require(!video->hasError(), "Concurrent decoder remains healthy");
                video->updateFrame();
                if (video->getTexture()) video->resume();
            }
            require(SDL::beginVideoFrame(renderer), "Submit concurrent transfers");
            SDL_SetRenderTarget(renderer, nullptr);
            SDL_RenderClear(renderer);
            for (size_t i = 0; i < videos.size(); ++i) if (auto* texture = videos[i]->getTexture()) {
                SDL_FRect rect{float(i % 4) * 16, float(i / 4) * 32, 16, 32};
                require(SDL_RenderTexture(renderer, texture, nullptr, &rect), "Draw concurrent video");
            }
            // Deliberately no readback or CPU fence wait in this loop.
            require(SDL_RenderPresent(renderer), "Present concurrent videos");
            SDL_Delay(2);
        }
        for (size_t i = 0; i < videos.size(); ++i) {
            require(videos[i]->usingGpuTexture(), "All concurrent videos retain GPU interop");
            require(videos[i]->gpuFrameCount() > before[i] + 10, "Every concurrent decoder advances");
            require(videos[i]->unload(), "Unload concurrent video");
        }
        const auto drainDeadline = SDL_GetTicks() + 10000;
        for (auto& video : videos) {
            while (!video->isReadyForReuse() && SDL_GetTicks() < drainDeadline) SDL_Delay(2);
            require(video->isReadyForReuse(), "Concurrent instance becomes reusable");
        }
    }
    for (auto& video : videos) video->stop();
    videos.clear();
    GStreamerVideo::waitForControlTasks();
    GlibLoop::instance().stop();
}

void scrollingVideoStartupChecks(Configuration& config, const std::string& file) {
    Page page(config, 64, 64);
    GlibLoop::instance().start();
    {
        VideoComponent foreground(page, file, 0, 0, false, 9002);
        foreground.baseViewInfo.Width = foreground.baseViewInfo.Height = 32;
        foreground.baseViewInfo.X = foreground.baseViewInfo.Y = 0;
        foreground.baseViewInfo.Alpha = 1;
        VideoComponent video(page, file, 0, 0, false, 9001);
        video.baseViewInfo.Width = video.baseViewInfo.Height = 32;
        video.baseViewInfo.X = video.baseViewInfo.Y = 0;
        video.baseViewInfo.Alpha = 0;
        video.allocateGraphicsMemory();
        video.update(0);
        require(!video.isPaused() && !video.isPlaying(), "Transparent list video does not start preroll");
        video.baseViewInfo.Alpha = 1;
        video.baseViewInfo.X = 200;
        video.update(0);
        require(!video.isPaused() && !video.isPlaying(), "Offscreen list video does not start preroll");
        video.baseViewInfo.X = 0;
        const auto deadline = SDL_GetTicks() + 10000;
        while (!video.isPlaying() && SDL_GetTicks() < deadline) {
            video.update(0.001f);
            require(SDL::startVideoFrame(SDL::getRenderer(0)), "Start revealed startup frame");
            video.prepareVideoFrame();
            require(SDL::submitVideoFrame(SDL::getRenderer(0)), "Submit revealed startup frame");
            SDL_Delay(1);
        }
        require(video.isPlaying(), "List video starts when revealed");
        auto* renderer = SDL::getRenderer(0);
        require(SDL::startVideoFrame(renderer), "Start revealed video frame");
        video.prepareVideoFrame();
        require(SDL::submitVideoFrame(renderer), "Submit revealed video frame");
        SDL_SetRenderDrawColor(renderer, 255, 0, 255, 255);
        SDL_RenderClear(renderer);
        video.draw();
        const auto before = pixel(renderer, 16, 16);
        require(!(before.r == 255 && before.g == 0 && before.b == 255), "Video covers loading placeholder");
        video.preserveInstanceOnNextRecycle();
        require(video.recycleAsVideo(file, ""), "Same-file recycle retains playback");
        video.update(0.001f);
        require(video.isPlaying(), "Same-file recycle does not unload the active video");
        require(SDL::startVideoFrame(renderer), "Start retained video frame");
        video.prepareVideoFrame();
        require(SDL::submitVideoFrame(renderer), "Submit retained video frame");
        SDL_RenderClear(renderer);
        video.draw();
        const auto retained = pixel(renderer, 16, 16);
        require(!(retained.r == 255 && retained.g == 0 && retained.b == 255),
            "Same-file recycle retains a visible frame");
        require(video.recycleAsVideo(file + ".next", ""), "Recycle video for another game");
        SDL_RenderClear(renderer);
        video.draw();
        const auto after = pixel(renderer, 16, 16);
        require(after.r == 255 && after.g == 0 && after.b == 255,
            "Replacement never displays the previous game's frame");
        require(video.recycleAsVideo(file + ".next-again", ""), "Rapid recycle before a new frame");
        SDL_RenderClear(renderer);
        video.draw();
        const auto again = pixel(renderer, 16, 16);
        require(after.r == again.r && after.g == again.g && after.b == again.b,
            "Repeated fast recycling never displays stale frames");
    }
    VideoPool::cleanup(0, 9001);
    VideoPool::cleanup(0, 9002);
    GStreamerVideo::waitForControlTasks();
    GlibLoop::instance().stop();
}

void imageAsyncIOChecks(Configuration& config) {
    Page page(config, 64, 64);
    const auto directory = std::filesystem::temp_directory_path() /
        ("retrofe-image-tests-" + std::to_string(SDL_GetPerformanceCounter()));
    require(std::filesystem::create_directory(directory), "Create temporary image fixtures");
    const auto redPath = (directory / "red.png").string();
    const auto greenPath = (directory / "green.png").string();
    const auto corruptPath = (directory / "corrupt.png").string();
    const auto missingPath = (directory / "missing.png").string();
    auto saveImage = [&](const std::string& path, Uint8 red, Uint8 green) {
        auto* surface = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_RGBA32);
        require(surface != nullptr, "Create async image fixture");
        require(SDL_FillSurfaceRect(surface, nullptr, SDL_MapSurfaceRGBA(surface, red, green, 0, 255)), "Fill async image fixture");
        require(IMG_SavePNG(surface, path.c_str()), "Save async image fixture");
        SDL_DestroySurface(surface);
    };
    saveImage(redPath, 255, 0);
    saveImage(greenPath, 0, 255);
    {
        const auto layoutPath = directory / "layouts" / "cycle";
        std::filesystem::create_directories(layoutPath);
        const auto xml = layoutPath / "layout.xml";
        std::ofstream(xml) << R"(<layout width="64" height="64">
          <cycle name="art" states="red,green,hidden"/>
          <image src="../../red.png" x="0" y="0" width="64" height="64" alpha="1">
            <onCycle name="art" state="red"><set duration="0"><animate type="alpha" to="1"/></set></onCycle>
            <onCycle name="art" state="green,hidden"><set duration="0"><animate type="alpha" to="0"/></set></onCycle>
          </image>
          <image src="../../green.png" x="0" y="0" width="64" height="64" alpha="0">
            <onCycle name="art" state="green"><set duration="0"><animate type="alpha" to="1"/></set></onCycle>
            <onCycle name="art" state="red,hidden"><set duration="0"><animate type="alpha" to="0"/></set></onCycle>
          </image>
        </layout>)";
        const auto savedPath = Configuration::absolutePath;
        Configuration::absolutePath = directory.string();
        FontCache cache;
        PageBuilder builder("cycle", "layout", config, &cache);
        std::unique_ptr<Page> cyclePage(builder.buildPage());
        require(cyclePage != nullptr, "Build a layout with a named cycle");
        cyclePage->allocateGraphicsMemory();
        for (int i = 0; i < 3; ++i) {
            Image::waitForAsyncLoads();
            cyclePage->pumpGraphicsPreparation();
        }
        auto* renderer = SDL::getRenderer(0);
        auto assertColor = [&](int red, int green) {
            cyclePage->update(0.05f);
            require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer),
                "Clear cycle capture");
            cyclePage->draw(0);
            const auto color = pixel(renderer, 32, 32);
            require(std::abs(color.r - red) < 10 && std::abs(color.g - green) < 10,
                "Cycle state controls ordinary layout image alpha");
        };
        require(!cyclePage->advanceLayoutCycle("unknown"), "Unknown layout cycle is ignored");
        assertColor(255, 0);
        require(cyclePage->advanceLayoutCycle("art"), "Advance to green");
        assertColor(0, 255);
        require(cyclePage->advanceLayoutCycle("art"), "Advance to hidden");
        assertColor(0, 0);
        require(cyclePage->advanceLayoutCycle("art"), "Wrap to red");
        assertColor(255, 0);
        cyclePage.reset();
        Configuration::absolutePath = savedPath;
        std::filesystem::remove(xml);
        std::filesystem::remove(layoutPath);
        std::filesystem::remove(layoutPath.parent_path());
    }
    {
        const auto layoutPath = directory / "layouts" / "cycle_dynamic";
        std::filesystem::create_directories(layoutPath);
        const auto xml = layoutPath / "layout.xml";
        std::ofstream(xml) << R"(<layout width="64" height="64">
          <cycle name="scores" states="off,global,local" idleDelay="1.0" idleHold="2.0" idleRest="3.0" resetOnScroll="true" pauseDuringGame="true"/>
          <cycle name="mainovl" states="off,shown" idleDelay="10.0" resetOnGameEnter="true"/>
          <image src="../../red.png" x="0" y="0" width="64" height="64" alpha="0">
            <onCycle name="scores" state="global"><set duration="0"><animate type="alpha" to="1"/></set></onCycle>
            <onCycle name="scores" state="off,local"><set duration="0"><animate type="alpha" to="0"/></set></onCycle>
          </image>
          <image src="../../green.png" x="0" y="0" width="64" height="64" alpha="0">
            <onCycle name="scores" state="local"><set duration="0"><animate type="alpha" to="1"/></set></onCycle>
            <onCycle name="scores" state="off,global"><set duration="0"><animate type="alpha" to="0"/></set></onCycle>
          </image>
          <image src="../../green.png" x="0" y="0" width="16" height="16" alpha="0">
            <onCycle name="mainovl" state="shown"><set duration="0"><animate type="alpha" to="1"/></set></onCycle>
            <onCycle name="mainovl" state="off"><set duration="0"><animate type="alpha" to="0"/></set></onCycle>
          </image>
        </layout>)";
        const auto savedPath = Configuration::absolutePath;
        Configuration::absolutePath = directory.string();
        FontCache cache;
        PageBuilder builder("cycle_dynamic", "layout", config, &cache);
        std::unique_ptr<Page> dynPage(builder.buildPage());
        require(dynPage != nullptr, "Build layout with dynamic cycles");
        dynPage->allocateGraphicsMemory();
        for (int i = 0; i < 3; ++i) {
            Image::waitForAsyncLoads();
            dynPage->pumpGraphicsPreparation();
        }
        auto* renderer = SDL::getRenderer(0);
        auto assertDynamicColors = [&](int red, int green, int cornerRed, int cornerGreen, const char* msg) {
            dynPage->update(0.01f);
            require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer),
                "Clear dynamic cycle capture");
            dynPage->draw(0);
            int outputW = 0, outputH = 0;
            require(SDL_GetCurrentRenderOutputSize(renderer, &outputW, &outputH), "Query dynamic cycle output size");
            const auto center = pixel(renderer, 48 * outputW / 64, 48 * outputH / 64);
            const auto corner = pixel(renderer, 8 * outputW / 64, 8 * outputH / 64);
            const std::string err = std::string(msg) + " center=(" + std::to_string(int(center.r)) + "," +
                std::to_string(int(center.g)) + ") corner=(" + std::to_string(int(corner.r)) + "," +
                std::to_string(int(corner.g)) + ")";
            require(std::abs(center.r - red) < 10 && std::abs(center.g - green) < 10 &&
                    std::abs(corner.r - cornerRed) < 10 && std::abs(corner.g - cornerGreen) < 10, err.c_str());
        };
        // 1. Before 1.0 s idleDelay: remains off
        dynPage->update(0.5f);
        assertDynamicColors(0, 0, 0, 0, "Dynamic cycle stays off before idleDelay");
        // 2. After 1.0 s: transitions to global
        dynPage->update(0.6f);
        assertDynamicColors(255, 0, 255, 0, "Dynamic cycle transitions to global after idleDelay");
        // 3. After 2.0 s idleHold: transitions to local
        dynPage->update(2.1f);
        assertDynamicColors(0, 255, 0, 255, "Dynamic cycle transitions to local after idleHold");
        // 4. Pause during game: stays pinned on local
        dynPage->setIsLaunched(true);
        dynPage->update(5.0f);
        assertDynamicColors(0, 255, 0, 255, "Dynamic cycle pauses while game is launched");
        // 5. Resume after game exit: after idleHold wraps to off and waits idleRest (3.0s, not 1.0s)
        dynPage->setIsLaunched(false);
        dynPage->update(2.1f);
        assertDynamicColors(0, 0, 0, 0, "Dynamic cycle wraps to off after idleHold");
        dynPage->update(1.5f);
        assertDynamicColors(0, 0, 0, 0, "Dynamic cycle still off before 3.0s idleRest elapses");
        dynPage->update(1.7f);
        assertDynamicColors(255, 0, 255, 0, "Dynamic cycle returns to global after idleRest");
        // 6. Manual override holds state without auto-advancing
        require(dynPage->advanceLayoutCycle("scores"), "Manual advance to local");
        dynPage->update(10.0f);
        assertDynamicColors(0, 255, 0, 255, "Manual override holds local against idle timer");
        // 7. Manual toggle stays pinned across scrolls; manual off holds until scroll re-arms dynamic; auto-shown resets on scroll
        dynPage->highlightExit();
        assertDynamicColors(0, 255, 0, 255, "Manually toggled local stays pinned on scroll");
        require(dynPage->advanceLayoutCycle("scores"), "Manual advance back to off");
        dynPage->update(5.0f);
        assertDynamicColors(0, 0, 0, 0, "Manual off holds against idle timer on same game");
        dynPage->highlightExit();
        dynPage->update(1.1f);
        assertDynamicColors(255, 0, 255, 0, "Scroll after manual off re-arms dynamic cycle to global");
        dynPage->highlightExit();
        assertDynamicColors(0, 0, 0, 0, "Auto-shown global resets to off on scroll");
        dynPage->update(1.1f);
        assertDynamicColors(255, 0, 255, 0, "Dynamic cycle resumes auto-advance after scroll reset");
        // 8. resetOnGameEnter resets main screen overlay on enterGame
        require(dynPage->advanceLayoutCycle("mainovl"), "Manual advance mainovl to shown");
        assertDynamicColors(255, 0, 0, 255, "mainovl shown before enterGame");
        dynPage->enterGame();
        assertDynamicColors(255, 0, 255, 0, "enterGame resets resetOnGameEnter cycle to off without touching scores");
        dynPage.reset();
        Configuration::absolutePath = savedPath;
        std::filesystem::remove(xml);
        std::filesystem::remove(layoutPath);
        std::filesystem::remove(layoutPath.parent_path());
    }
    require(SDL_SaveFile(corruptPath.c_str(), "not an image", 12), "Save corrupt fixture");
    auto settle = [&](Image& image) {
        // Each pass must cover I/O and decoding; another pass allows alt-file submission.
        for (int pass = 0; pass < 3 && !image.isGraphicsReadyForFirstRender(); ++pass) {
            Image::waitForAsyncLoads();
            image.pumpGraphicsPreparation();
        }
        require(image.isGraphicsReadyForFirstRender(), "Async image reached a terminal state");
    };
    auto checkColor = [&](Image& image, bool red) {
        require(image.hasLoadedImage(), "Image successfully decoded and uploaded");
        require(image.baseViewInfo.ImageWidth == 8 && image.baseViewInfo.ImageHeight == 8, "Image dimensions match fixture");
        image.baseViewInfo.X = image.baseViewInfo.Y = 0;
        image.baseViewInfo.Width = image.baseViewInfo.Height = 64;
        image.baseViewInfo.Alpha = 1;
        auto* renderer = SDL::getRenderer(0);
        require(SDL_SetRenderTarget(renderer, nullptr), "Select image-test target");
        require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer), "Clear image-test target");
        image.draw();
        int outputW = 0, outputH = 0;
        require(SDL_GetCurrentRenderOutputSize(renderer, &outputW, &outputH),
            "Query image-test output size");
        const auto color = pixel(renderer, outputW / 2, outputH / 2);
        require(red ? color.r > 245 && color.g < 10 : color.g > 245 && color.r < 10,
            "Async image renders expected fixture pixels");
        require(SDL_SetRenderTarget(renderer, nullptr), "Restore image-test target");
    };
    {
        Image image(redPath, "", page);
        Image shared(redPath, "", page);
        image.allocateGraphicsMemory();
        shared.allocateGraphicsMemory();
        settle(image);
        settle(shared);
        checkColor(image, true);
        checkColor(shared, true);
        require(image.recycleAsImage(greenPath), "Recycle image");
        settle(image);
        checkColor(image, false);
        Image cached(greenPath, "", page);
        cached.allocateGraphicsMemory();
        require(cached.hasLoadedImage(), "Cached image is immediately available");

        for (const auto& badPath : {missingPath, corruptPath}) {
            Image fallback(badPath, redPath, page, 0, false, false);
            fallback.allocateGraphicsMemory();
            settle(fallback);
            checkColor(fallback, true);
            Image failed(badPath, "", page);
            failed.allocateGraphicsMemory();
            settle(failed);
            require(!failed.hasLoadedImage(), "Failed image is not reported as successfully loaded");
        }

        // Drop/recycle consumers before completion; obsolete work must not replace new artwork.
        Image recycled(redPath, "", page, 0, false, false);
        recycled.allocateGraphicsMemory();
        for (int i = 0; i < 30; ++i) {
            Image abandoned(i % 2 ? redPath : greenPath, "", page, 0, false, false);
            abandoned.allocateGraphicsMemory();
            recycled.recycleAsImage(i % 2 ? redPath : greenPath);
        }
        recycled.recycleAsImage(greenPath);
        settle(recycled);
        checkColor(recycled, false);

        // Shutdown with live requests, then restart without waiting on broken promises.
        Image pending(corruptPath, "", page, 0, false, false);
        pending.allocateGraphicsMemory();
        Image::shutdownAsyncIO();
        settle(pending);
        Image restarted(redPath, "", page, 0, false, false);
        restarted.allocateGraphicsMemory();
        settle(restarted);
        checkColor(restarted, true);
    }
    Image::shutdownAsyncIO();
    Image::cleanupTextureCache();
    for (const auto& path : {redPath, greenPath, corruptPath}) std::filesystem::remove(path);
    std::filesystem::remove(directory);
}

// Optional measurement mode: keep the renderer identical for CPU/GPU decode.
// Measure through SDL_RenderPresent and report observations without timing limits.
// Exercise the real generation-reset path, including active selected-pipeline
// adoption and competing neighbour startups. Use animated, distinct-path files:
// a PLAYING state alone does not prove that the selected preview is advancing.
void playlistHandoffChecks(Configuration& config, const std::string& directory) {
    gst_init(nullptr, nullptr);
    GlibLoop::instance().start();
    config.setProperty("collections.handoff.media.video", directory);
    CollectionInfo collection(config, "handoff", "", "", "", "");
    std::vector<Item> storage(6);
    std::vector<Item*> playlists[2];
    for (int i = 0; i < 6; ++i) {
        storage[i].name = storage[i].title = "clip" + std::to_string(i);
        storage[i].collectionInfo = &collection;
        playlists[i / 3].push_back(&storage[i]);
    }
    {
        Page page(config, 64, 64);
        ScrollingList list(config, page, false, false, false, false, nullptr, "", "null", "video", false);
        list.collectionName = "handoff";
        list.setSelectedIndex(1);
        auto* points = new std::vector<ViewInfo*>;
        auto events = std::make_shared<std::vector<std::shared_ptr<AnimationEvents>>>();
        for (int i = 0; i < 3; ++i) {
            auto* view = new ViewInfo;
            view->Width = view->Height = 64;
            view->X = view->Y = 0;
            view->Alpha = 1;
            points->push_back(view);
            events->push_back(std::make_shared<AnimationEvents>());
        }
        list.setPoints(points, events);
        list.setItems(&playlists[0]);
        list.allocateSpritePoints();
        auto* renderer = SDL::getRenderer(0);
        for (int trial = 0; trial < 13; ++trial) {
            if (trial) {
                // Coalesce new requests while previous startups/drains are
                // still pending, then settle without requiring a scroll.
                if (trial % 4 == 0) {
                    for (int reset = 0; reset < 8; ++reset) {
                        list.setItems(&playlists[reset % 2]);
                        list.reallocateSpritePoints(Page::VideoPoolPolicy::Reset);
                        for (auto* c : list.getComponents()) c->update(0.001f);
                        SDL_Delay(1);
                    }
                }
                // Adjacent trials intentionally reuse the same selected URI.
                list.setItems(&playlists[(trial / 2) % 2]);
                list.reallocateSpritePoints(Page::VideoPoolPolicy::Reset);
            }
            auto components = list.getComponents();
            auto* selected = dynamic_cast<VideoComponent*>(components[1]);
            require(selected != nullptr, "Playlist selected slot resolves a video");
            const bool delayedAlpha = trial % 3 == 1;
            selected->baseViewInfo.Alpha = delayedAlpha ? 0 : 1;
            std::set<uint64_t> frames;
            const auto start = SDL_GetTicksNS();
            while (SDL_GetTicksNS() - start < 10000000000ULL) {
                const auto elapsed = SDL_GetTicksNS() - start;
                SDL_PumpEvents();
                if (elapsed > 250000000ULL) selected->baseViewInfo.Alpha = 1;
                for (auto* c : components) c->update(0.005f);
                require(SDL::startVideoFrame(renderer), "Start playlist frame");
                for (auto* c : components) c->prepareVideoFrame();
                require(SDL::submitVideoFrame(renderer), "Submit playlist transfers");
                require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer), "Clear playlist frame");
                selected->draw();
                if (elapsed > 600000000ULL) {
                    auto* surface = SDL_RenderReadPixels(renderer, nullptr);
                    require(surface != nullptr, "Read selected playlist frames");
                    uint64_t hash = 1469598103934665603ULL;
                    for (int y = 0; y < surface->h; ++y) {
                        const auto* row = static_cast<const unsigned char*>(surface->pixels) + y * surface->pitch;
                        for (int x = 0; x < surface->w * SDL_BYTESPERPIXEL(surface->format); ++x)
                            hash = (hash ^ row[x]) * 1099511628211ULL;
                    }
                    SDL_DestroySurface(surface);
                    frames.insert(hash);
                }
                require(SDL_RenderPresent(renderer), "Present playlist frame");
                if (elapsed >= 1800000000ULL && selected->isPlaying() && frames.size() >= 3) break;
                SDL_Delay(5);
            }
            std::cout << "PLAYLIST_HANDOFF trial=" << trial << " delayed_alpha=" << delayedAlpha
                << " playing=" << selected->isPlaying() << " distinct_frames=" << frames.size() << std::endl;
            require(selected->isPlaying() && frames.size() >= 3, "Selected video advances after playlist reset without scrolling");
        }
    }
    GStreamerVideo::waitForControlTasks();
    GlibLoop::instance().stop();
}

void componentStartupBenchmark(Configuration& config, const std::string& file, const std::string& alternate) {
    gst_init(nullptr, nullptr);
    Page page(config, 64, 64);
    GlibLoop::instance().start();
    {
        VideoComponent component(page, file, 0, 0, false, 9010);
        component.baseViewInfo.Width = component.baseViewInfo.Height = 64;
        component.baseViewInfo.X = component.baseViewInfo.Y = 0;
        component.baseViewInfo.Alpha = 1;
        component.setHighPriority(true);
        component.allocateGraphicsMemory();
        auto backend = component.extractVideo();
        require(backend != nullptr, "Acquire component benchmark video");
        component.adoptVideo(backend);
        for (int trial = 0; trial < 6; ++trial) {
            const auto start = SDL_GetTicksNS();
            if (trial) {
                component.preserveInstanceOnNextRecycle();
                require(component.recycleAsVideo(trial % 2 ? alternate : file, ""), "Retarget warm component");
                require(backend->getTexture() == nullptr, "Retarget hides old texture immediately");
            }
            component.setHighPriority(true);
            bool drawable = false;
            auto* renderer = SDL::getRenderer(0);
            while (!drawable && SDL_GetTicksNS() - start < 15000000000ULL) {
                SDL_PumpEvents();
                component.update(0.001f);
                require(SDL::startVideoFrame(renderer), "Start component benchmark frame");
                component.prepareVideoFrame();
                require(SDL::submitVideoFrame(renderer), "Submit component benchmark transfers");
                require(!backend->hasError(), "Component benchmark decode succeeds");
                require(SDL_SetRenderTarget(renderer, nullptr) && SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255)
                    && SDL_RenderClear(renderer), "Clear component benchmark frame");
                component.draw();
                require(SDL_RenderPresent(renderer), "Present component benchmark frame");
                drawable = backend->getTexture() != nullptr;
                if (!drawable) SDL_Delay(1);
            }
            require(drawable, "Component first frame arrives");
            require(backend->usingGpuTexture() == Configuration::HardwareVideoAccel, "Component uses requested decode path");
            std::cout << "COMPONENT_STARTUP trial=" << trial << " ms="
                << double(SDL_GetTicksNS() - start) / 1e6 << '\n';
        }
    }
    VideoPool::cleanup(0, 9010);
    GStreamerVideo::waitForControlTasks();
    GlibLoop::instance().stop();
}

void startupBenchmark(const std::string& file, const std::string& alternate) {
    gst_init(nullptr, nullptr);
    GlibLoop::instance().start();
    for (int count : {1, 7}) {
        std::vector<std::shared_ptr<IVideo>> videos;
        for (int i = 0; i < count; ++i) videos.push_back(VideoFactory::createVideo(0, 0, false, -1, nullptr));
        for (int trial = 0; trial < 3; ++trial) {
            std::vector<Uint64> starts(count), ready(count);
            const auto batchStart = SDL_GetTicksNS();
            for (int i = 0; i < count; ++i) {
                starts[i] = SDL_GetTicksNS();
                require(videos[i]->open(trial % 2 ? alternate : file), "Open benchmark video");
            }
            int remaining = count;
            while (remaining && SDL_GetTicksNS() - batchStart < 15000000000ULL) {
                SDL_PumpEvents();
                SDL_Renderer* renderer = SDL::getRenderer(0);
                require(SDL::startVideoFrame(renderer), "Start benchmark video frame");
                for (int i = 0; i < count; ++i) {
                    if (ready[i]) continue;
                    videos[i]->updateFrame();
                    require(!videos[i]->hasError(), "Benchmark decode succeeds");
                }
                require(SDL::submitVideoFrame(renderer), "Submit benchmark transfers");
                require(SDL_SetRenderTarget(renderer, nullptr), "Select benchmark window");
                require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer),
                    "Clear benchmark frame");
                std::vector<bool> presented(count, false);
                for (int i = 0; i < count; ++i) {
                    auto* texture = videos[i]->getTexture();
                    if (!texture) continue;
                    require(videos[i]->usingGpuTexture() == Configuration::HardwareVideoAccel,
                        "Benchmark uses requested decode path");
                    SDL_FRect destination{float((i % 4) * 48), float((i / 4) * 48), 48.f, 48.f};
                    require(SDL_RenderTexture(renderer, texture, nullptr, &destination), "Render benchmark video");
                    presented[i] = !ready[i];
                }
                require(SDL_RenderPresent(renderer), "Present benchmark video frame");
                const Uint64 presentedAt = SDL_GetTicksNS();
                for (int i = 0; i < count; ++i) if (presented[i]) {
                    ready[i] = presentedAt;
                    --remaining;
                    std::cout << "STARTUP count=" << count << " trial=" << trial
                        << " video=" << i << " ms=" << double(ready[i] - starts[i]) / 1e6 << '\n';
                }
                if (remaining) SDL_Delay(1);
            }
            require(remaining == 0, "Benchmark first frames arrive");
            std::cout << "STARTUP_BATCH count=" << count << " trial=" << trial
                << " ms=" << double(SDL_GetTicksNS() - batchStart) / 1e6 << '\n';
            for (auto& video : videos) require(video->unload(), "Unload benchmark video for reuse");
            const auto drainStart = SDL_GetTicksNS();
            while (!std::all_of(videos.begin(), videos.end(), [](const auto& video) { return video->isReadyForReuse(); }) &&
                   SDL_GetTicksNS() - drainStart < 15000000000ULL) {
                SDL_PumpEvents();
                SDL_Delay(1);
            }
            require(std::all_of(videos.begin(), videos.end(), [](const auto& video) { return video->isReadyForReuse(); }),
                "All benchmark instances drain for reuse");
            std::cout << "STARTUP_DRAIN count=" << count << " trial=" << trial
                << " ms=" << double(SDL_GetTicksNS() - drainStart) / 1e6 << '\n';
        }
        for (auto& video : videos) video->stop();
    }
    GStreamerVideo::waitForControlTasks();
    GlibLoop::instance().stop();
}

// Measure direct-backbuffer rendering, including submission at Present.
void compositeBenchmark(Configuration& config) {
    constexpr int layoutW = 1920;
    constexpr int layoutH = 1080;
    constexpr int warmupFrames = 30;
    constexpr int measuredFrames = 240;
    config.setProperty("horizontal0", layoutW);
    config.setProperty("vertical0", layoutH);

    {
        require(SDL::initialize(config), "Initialize composite benchmark renderer");
        SDL_Renderer* renderer = SDL::getRenderer(0);
        require(renderer != nullptr, "Create composite benchmark renderer");
        Uint32 pixels[16];
        std::fill_n(pixels, 16, 0xffffffffu);
        SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
            SDL_TEXTUREACCESS_STATIC, 4, 4);
        require(texture && SDL_UpdateTexture(texture, nullptr, pixels, 16),
            "Create composite benchmark texture");
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
        std::vector<double> frameMs;
        frameMs.reserve(measuredFrames);
        const double tickToMs = 1000.0 / SDL_GetPerformanceFrequency();
        for (int frame = 0; frame < warmupFrames + measuredFrames; ++frame) {
            const Uint64 start = SDL_GetPerformanceCounter();
            require(SDL_SetRenderTarget(renderer, nullptr),
                "Select composite benchmark output");
            require(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) &&
                SDL_RenderClear(renderer), "Clear composite benchmark output");
            for (int i = 0; i < 120; ++i) {
                ViewInfo view;
                SDL_FRect destination{float((i % 15) * 128),
                    float((i / 15) * 135), 128.f, 135.f};
                require(SDL::renderCopyF(texture, 1.f, nullptr, &destination,
                    view, layoutW, layoutH), "Draw composite benchmark quad");
            }
            require(SDL_RenderPresent(renderer), "Present composite benchmark frame");
            if (frame >= warmupFrames)
                frameMs.push_back((SDL_GetPerformanceCounter() - start) * tickToMs);
        }
        std::sort(frameMs.begin(), frameMs.end());
        int outputW = 0, outputH = 0;
        require(SDL_GetRenderOutputSize(renderer, &outputW, &outputH),
            "Query composite benchmark output size");
        const std::string result = std::string("COMPOSITE mode=direct") +
            " backend=" + SDL_GetRendererName(renderer) +
            " output=" + std::to_string(outputW) + 'x' + std::to_string(outputH) +
            " median_ms=" + std::to_string(frameMs[frameMs.size() / 2]) +
            " p95_ms=" + std::to_string(frameMs[frameMs.size() * 95 / 100]);
        LOG_INFO("Benchmark", result);
        std::cout << result << '\n';
        SDL_DestroyTexture(texture);
        require(SDL::deInitialize(true), "Shutdown composite benchmark renderer");
    }
}

int main(int argc, char** argv) {
    cpuVideoCapsChecks();
    gstreamerEGLPitchChecks(require);
    scrollTweenResetChecks();
    const bool composite = argc > 2 && std::string(argv[2]) == "--composite-benchmark";
    const bool hardware = argc > 2 && (std::string(argv[2]) == "--hardware" || composite);
    const bool componentBenchmark = argc > 3 && std::string(argv[3]) == "--component-startup-benchmark";
    const bool benchmark = componentBenchmark || (argc > 3 && std::string(argv[3]) == "--startup-benchmark");
    const bool videoOnly = argc > 3 && std::string(argv[3]) == "--video-only";
    const bool playlistHandoff = argc > 3 && std::string(argv[3]) == "--playlist-handoff";
    if (!hardware && !benchmark) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
#ifdef _WIN32
    const char* hardwareRenderer = std::getenv("RETROFE_TEST_RENDERER");
    if (!hardwareRenderer) hardwareRenderer = "direct3d11";
#else
    const char* hardwareRenderer = std::getenv("RETROFE_TEST_RENDERER");
    if (!hardwareRenderer) hardwareRenderer = "opengl";
#endif
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    Configuration config;
    config.setProperty("log", std::string(benchmark || playlistHandoff ? "DEBUG,INFO,WARNING,ERROR" : "INFO,WARNING,ERROR"));
    require(Logger::initialize(hardware ? "sdl3-hardware-runtime.log" : "sdl3-software-runtime.log", &config), "Initialize runtime log");
    config.setProperty("SDLRenderDriver", std::string(hardware || benchmark ? hardwareRenderer : "software"));
    config.setProperty("HardwareVideoAccel", hardware);
    if (const auto* backend = std::getenv("RETROFE_TEST_VIDEO_BACKEND")) {
        config.setProperty("VideoBackend", std::string(backend));
        VideoFactory::setBackend(backend);
    }
    config.setProperty("screenOrder", std::string("0"));
    config.setProperty("horizontal0", 64);
    config.setProperty("vertical0", 64);
    config.setProperty("fullscreen0", false);
    config.setProperty("hideMouse", false);
    config.setProperty("vSync", false);
    config.setProperty("layoutScaleMode", std::string("stretch"));
    if (playlistHandoff) {
        require(argc > 4 && SDL::initialize(config), "Initialize playlist handoff renderer");
        playlistHandoffChecks(config, argv[4]);
        require(SDL::deInitialize(true), "Shutdown playlist handoff renderer");
        Logger::deInitialize();
        return EXIT_SUCCESS;
    }
    if (composite) {
        compositeBenchmark(config);
        Logger::deInitialize();
        return EXIT_SUCCESS;
    }
    if (benchmark) {
        require(SDL::initialize(config), "Initialize benchmark renderer");
        const std::string file = argc > 4 ? argv[4] : std::string(argv[1]) + "/layouts/Arcades/video/splash.mp4";
        if (componentBenchmark) {
            require(argc > 5 && file != argv[5], "Component benchmark needs distinct paths for retargeting");
            componentStartupBenchmark(config, file, argv[5]);
        } else startupBenchmark(file, argc > 5 ? argv[5] : file);
        require(SDL::deInitialize(true), "Shutdown benchmark renderer");
        Logger::deInitialize();
        return EXIT_SUCCESS;
    }
    // KMSDRM uses the physical fullscreen output even for a small test window.
    // Run video contracts independently of the window-sized tint assertions.
    if (videoOnly) {
        const char* driver = std::getenv("SDL_VIDEO_DRIVER");
        if (driver && std::string(driver) == "kmsdrm") {
            require(SDL_InitSubSystem(SDL_INIT_VIDEO), "Query KMSDRM test display");
            const auto* mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
            require(mode != nullptr, "Find KMSDRM desktop mode");
            config.setProperty("horizontal0", mode->w);
            config.setProperty("vertical0", mode->h);
            config.setProperty("fullscreen0", true);
            config.setProperty("hideMouse", true);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        require(argc > 1 && SDL::initialize(config), "Initialize video lifecycle renderer");
#ifdef RETROFE_HAVE_FFMPEG
        dmaBufMetadataChecks();
#endif
        videoLifecycleChecks(argv[1]);
        ffmpegContractChecks();
    ffmpegRetirementChecks();
        pooledPerspectiveChecks();
        const std::string file = std::string(argv[1]) + "/layouts/Arcades/video/splash.mp4";
        if (hardware) concurrentVideoChecks(file);
        scrollingVideoStartupChecks(config, file);
        Image::shutdownAsyncIO();
        require(SDL::deInitialize(true), "Shutdown video lifecycle renderer");
        Logger::deInitialize();
        std::cout << "Video lifecycle smoke tests passed\n";
        return EXIT_SUCCESS;
    }
    renderChecks(config, true);
    inputChecks(config);
    if (argc > 1) {
        mediaChecks(argv[1]);
        videoLifecycleChecks(argv[1]);
    }
    imageAsyncIOChecks(config);
    ffmpegContractChecks();
    ffmpegRetirementChecks();
    pooledPerspectiveChecks();
#ifdef _WIN32
    d3d11RendererChecks();
#endif
#ifdef RETROFE_HAVE_D3D12
    deferredNativeChecks();
#endif
#ifdef RETROFE_HAVE_FFMPEG
    dmaBufMetadataChecks();
#endif
    if (argc > 1 && hardware) concurrentVideoChecks(std::string(argv[1]) + "/layouts/Arcades/video/splash.mp4");
    if (argc > 1) scrollingVideoStartupChecks(config, std::string(argv[1]) + "/layouts/Arcades/video/splash.mp4");
    Image::shutdownAsyncIO();
    require(SDL::deInitialize(false), "Unload video while retaining audio/input");
    renderChecks(config, true);
    Image::shutdownAsyncIO();
    require(SDL::deInitialize(true), "Full SDL shutdown");
    config.setProperty("mirror0", true);
    config.setProperty("rotation0", 1);
    config.setProperty("layoutScaleMode", std::string("fit"));
    renderChecks(config, false);
    Image::shutdownAsyncIO();
    require(SDL::deInitialize(true), "Shutdown mirrored rotated output");
    std::cout << "SDL3 rendering and lifecycle smoke tests passed\n";
    Logger::deInitialize();
    return EXIT_SUCCESS;
}
