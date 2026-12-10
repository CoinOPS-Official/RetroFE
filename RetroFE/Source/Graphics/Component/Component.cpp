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
#include "Component.h"
#include "../Animate/Tween.h"
#include "../../Graphics/ViewInfo.h"
#include "../../Utility/Log.h"
#include "../../SDL.h"
#include "../PageBuilder.h"

#include <cmath>

bool Component::getContentDimensions(const ViewInfo& style, float& width, float& height) {
    ViewInfo view = style;
    view.ImageWidth = baseViewInfo.ImageWidth;
    view.ImageHeight = baseViewInfo.ImageHeight;
    width = view.ScaledWidth();
    height = view.ScaledHeight();
    return std::isfinite(width) && std::isfinite(height) && width > 0 && height > 0;
}

bool Component::coversFullLayout(const ViewInfo& v, int layoutW, int layoutH) {
    if (layoutW <= 0 || layoutH <= 0) return false;
    if (v.Alpha < 1.0f || v.Additive) return false;
    if (std::fabs(v.Angle) > 0.001f) return false;
    if (v.ContainerWidth > 0.0f || v.ContainerHeight > 0.0f) return false;
    const float x = v.XRelativeToOrigin();
    const float y = v.YRelativeToOrigin();
    const float w = v.ScaledWidth();
    const float h = v.ScaledHeight();
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(w) && std::isfinite(h) &&
        x <= 0.0f && y <= 0.0f &&
        (x + w) >= static_cast<float>(layoutW) &&
        (y + h) >= static_cast<float>(layoutH);
}

void Component::hashCommonViewInfo(uint64_t& h, const ViewInfo& v) {
    const uint8_t alpha8 = quantizeAlpha8(v.Alpha);
    const uint8_t bgAlpha8 = quantizeAlpha8(v.BackgroundAlpha);
    hashMixU64(h, alpha8);
    hashMixU64(h, bgAlpha8);
    if (bgAlpha8 > 0) {
        hashMixFloatQ(h, v.BackgroundRed, 255.0f);
        hashMixFloatQ(h, v.BackgroundGreen, 255.0f);
        hashMixFloatQ(h, v.BackgroundBlue, 255.0f);
    }
    hashMixFloatQ(h, v.XRelativeToOrigin());
    hashMixFloatQ(h, v.YRelativeToOrigin());
    hashMixFloatQ(h, v.ScaledWidth());
    hashMixFloatQ(h, v.ScaledHeight());
    hashMixFloatQ(h, v.Angle, 64.0f);
    hashMixU64(h, v.Additive ? 1ULL : 0ULL);
    hashMixU64(h, static_cast<uint64_t>(v.Layer));
    hashMixFloatQ(h, v.ImageWidth);
    hashMixFloatQ(h, v.ImageHeight);
    const uint32_t rgba = (static_cast<uint32_t>(v.textColor.r) << 24) |
        (static_cast<uint32_t>(v.textColor.g) << 16) |
        (static_cast<uint32_t>(v.textColor.b) << 8) |
        static_cast<uint32_t>(v.textColor.a);
    hashMixU64(h, rgba);
    hashMixU64(h, v.hasReflection ? 1ULL : 0ULL);
    if (v.hasReflection) {
        hashMixU64(h, v.reflectionMask);
        hashMixU64(h, v.ReflectionDistance);
        hashMixFloatQ(h, v.ReflectionScale, 256.0f);
        hashMixFloatQ(h, v.ReflectionAlpha, 255.0f);
    }
    if (v.ContainerWidth > 0.0f && v.ContainerHeight > 0.0f) {
        hashMixU64(h, 1ULL);
        hashMixFloatQ(h, v.ContainerX);
        hashMixFloatQ(h, v.ContainerY);
        hashMixFloatQ(h, v.ContainerWidth);
        hashMixFloatQ(h, v.ContainerHeight);
    } else {
        hashMixU64(h, 0ULL);
    }
}

std::map<int, SDL_Texture*> Component::sharedBackgroundTextures_;

Component::Component(Page &p)
: page(p)
{
    tweens_                   = nullptr;
    menuScrollReload_         = false;
    animationDoneRemove_      = false;
    id_                       = -1;
    backgroundTexture_ = nullptr;
    animationRequestedType_ = "";
    animationType_ = "";
    animationRequested_ = false;
    newItemSelected = false;
    newScrollItemSelected = false;
    menuIndex_ = -1;

    currentTweenIndex_ = 0;
    currentTweenComplete_ = true;
    elapsedTweenTime_ = 0;


}

Component::~Component() = default;

void Component::freeGraphicsMemory() {
    animationRequestedType_ = "";
    animationType_ = "";
    animationRequested_ = false;
    newItemSelected = false;
    newScrollItemSelected = false;
    menuIndex_ = -1;

    // Clear the locally owned animation data to release contiguous vector memory
    currentAnimation_ = nullptr;

    currentTweenIndex_ = 0;
    currentTweenComplete_ = true;
    elapsedTweenTime_ = 0;

    backgroundTexture_ = nullptr;
}

void Component::clearSharedTextures() {
    for (auto const& [monitor, texture] : sharedBackgroundTextures_) {
        if (texture) {
            SDL_DestroyTexture(texture);
        }
    }
    sharedBackgroundTextures_.clear();
    LOG_DEBUG("Component", "Shared textures cleared.");
}

// used to draw lines in the layout using <container>
void Component::allocateGraphicsMemory() {
    int monitor = baseViewInfo.Monitor;

    // --- SHARED TEXTURE LOGIC ---
    if (sharedBackgroundTextures_.find(monitor) == sharedBackgroundTextures_.end()) {

        // RGBA32 preserves the byte-order-independent surface layout.

        SDL_Surface* surface = SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_RGBA32);
        SDL_FillSurfaceRect(surface, NULL, SDL_MapSurfaceRGBA(surface, 255, 255, 255, 255));
        sharedBackgroundTextures_[monitor] = SDL_CreateTextureFromSurface(SDL::getRenderer(monitor), surface);
        SDL_SetTextureBlendMode(sharedBackgroundTextures_[monitor], SDL_BLENDMODE_BLEND);
        SDL_DestroySurface(surface);
    }

    // Point this component's local pointer to the shared master texture
    backgroundTexture_ = sharedBackgroundTextures_[monitor];
}


void Component::deInitializeFonts()
{
}


void Component::initializeFonts()
{
}

const std::string& Component::getAnimationRequestedType() const {
    return animationRequestedType_;
}

void Component::triggerEvent(const std::string_view& event, int menuIndex)
{
    const int resolvedIndex = (menuIndex > 0 ? menuIndex : 0);
    if (animationRequested_ &&
        (!tweens_ || !tweens_->hasNonEmptyAnimation(event, resolvedIndex))) {
        return;
    }
    animationRequestedType_ = event;
    animationRequested_     = true;
    menuIndex_              = resolvedIndex;
}

void Component::setPlaylist(const std::string_view& name)
{
    this->playlistName = name;
}

void Component::setNewItemSelected()
{
    newItemSelected = true;
}

void Component::setNewScrollItemSelected()
{
    newScrollItemSelected = true;
}

void Component::setId( int id )
{
    id_ = id;
}

bool Component::isIdle() const {
    return (currentTweenComplete_ || isIdleAnimationType_);
}

bool Component::isAttractIdle() const {
    return (currentTweenComplete_ || isAttractIdleAnimationType_);
}

bool Component::isMenuScrolling() const
{
    return (!currentTweenComplete_ && (animationType_ == "menuScroll" || animationType_ == "playlistScroll"));
}

double Component::completedScrollOvershoot() const {
    return animationType_ == "menuScroll" && currentTweenComplete_ && !animationRequested_
        ? std::max(0.0, elapsedTweenTime_) : -1.0;
}

bool Component::isPlaylistScrolling() const
{
    return (!currentTweenComplete_ && animationType_ == "playlistScroll");
}

void Component::setTweens(const std::shared_ptr<AnimationEvents>& set) {
    if (tweens_ != set) {
        tweens_ = set;
    }
}

std::string_view Component::filePath()
{
    return "";
}

bool Component::update(float dt) {
    elapsedTweenTime_ += dt;

    // 1. Check for newly requested animations (e.g., from triggerEvent)
    if (animationRequested_ && !animationRequestedType_.empty() && tweens_) {
        Animation* newTweens = tweens_->getAnimation(animationRequestedType_, menuIndex_);

        if (newTweens && newTweens->size() > 0) {
            animationType_ = animationRequestedType_;
            isIdleAnimationType_ = (animationType_ == "idle" || animationType_ == "menuIdle" || animationType_ == "attract");
            isAttractIdleAnimationType_ = (animationType_ == "idle" || animationType_ == "menuIdle");
            currentAnimation_ = newTweens;

            currentTweenIndex_ = 0;
            // Scroll may be primed at an item boundary with leftover frame time.
            // Other events retain their existing start-on-next-update behavior.
            elapsedTweenTime_ = animationType_ == "menuScroll" ? dt : 0;
            storeViewInfo_ = baseViewInfo;
            currentTweenComplete_ = false;
        }
        animationRequested_ = false;
    }

    // 2. Handle transitions to Idle state if nothing is running
    if (tweens_ && currentTweenComplete_) {
        if (page.isMenuScrolling()) {
            return currentTweenComplete_;
        }

        // --- CACHE RESOLUTION START ---
        // Only query the maps if our tween set or menu index changed
        if (tweens_ != lastTweensForCache_ || menuIndex_ != lastMenuIndexForCache_) {
            cachedIdleAnimation_ = tweens_->getAnimation("idle", menuIndex_);

            if (!cachedIdleAnimation_ || cachedIdleAnimation_->size() == 0) {
                cachedIdleAnimation_ = tweens_->getAnimation("menuIdle", menuIndex_);
            }

            lastTweensForCache_ = tweens_;
            lastMenuIndexForCache_ = menuIndex_;
        }
        // --- CACHE RESOLUTION END ---

        // Use the cached pointer instantly (O(1) memory read, zero tree traversal)
        if (cachedIdleAnimation_ && cachedIdleAnimation_->size() > 0) {
            animationType_ = "idle";
            isIdleAnimationType_ = true;
            isAttractIdleAnimationType_ = true;
            currentAnimation_ = cachedIdleAnimation_;
            currentTweenIndex_ = 0;
            elapsedTweenTime_ = 0;
            storeViewInfo_ = baseViewInfo;
            currentTweenComplete_ = false;
        }
    }

    // 3. Process the animation frame
    if (!currentTweenComplete_) {
        currentTweenComplete_ = animate();
        if (currentTweenComplete_) {
            currentAnimation_ = nullptr; // Free memory once finished
            currentTweenIndex_ = 0;
        }
    }

    return currentTweenComplete_;
}

// used to draw lines in the layout using <container>
void Component::draw()
{
    if (backgroundTexture_ && baseViewInfo.Alpha > 0.0f && baseViewInfo.BackgroundAlpha > 0.0f) {
        SDL_FRect rect = { 0,0,0,0 };
        rect.h = baseViewInfo.ScaledHeight();
        rect.w = baseViewInfo.ScaledWidth();
        rect.x = baseViewInfo.XRelativeToOrigin();
        rect.y = baseViewInfo.YRelativeToOrigin();


        SDL_SetTextureColorMod(backgroundTexture_,
            static_cast<Uint8>(baseViewInfo.BackgroundRed * 255.0f),
            static_cast<Uint8>(baseViewInfo.BackgroundGreen * 255.0f),
            static_cast<Uint8>(baseViewInfo.BackgroundBlue * 255.0f));

        SDL::renderCopyF(backgroundTexture_, baseViewInfo.BackgroundAlpha, nullptr, &rect, baseViewInfo, page.getLayoutWidthByMonitor(baseViewInfo.Monitor), page.getLayoutHeightByMonitor(baseViewInfo.Monitor));
    }
}

bool Component::animate() {
    if (!currentAnimation_ || currentAnimation_->size() == 0 || currentTweenIndex_ >= currentAnimation_->size()) {
        return true;
    }

    bool currentDone = true;
    double maxDurationInSet = 0.0;

    TweenSet* tweens = currentAnimation_->tweenSet(currentTweenIndex_);
    if (!tweens) return true;

    for (unsigned int i = 0; i < tweens->size(); i++) {
        const Tween* tween = tweens->getTween(i);
        if (!tween) continue;

        if (!tween->matchesPlaylist(playlistName)) {
            continue;
        }

        // <-- MODIFIED: Total lifecycle duration of this tween is delay + duration
        maxDurationInSet = std::max(maxDurationInSet, (double)(tween->delay + tween->duration));

        double elapsedTime = elapsedTweenTime_;

        // <-- MODIFIED: Check if the set delay window has elapsed
        if (elapsedTime < tween->delay) {
            elapsedTime = 0.0;     // Lock progress calculation to start position
            currentDone = false;   // Mark set as not finished
        }
        else {
            elapsedTime -= tween->delay; // Subtract delay to track active execution timeline
            if (elapsedTime < tween->duration) {
                currentDone = false;
            }
            else {
                elapsedTime = tween->duration;
            }
        }

        // Apply animation logic based on whether a start value is defined in the XML
        switch (tween->property) {
            case TWEEN_PROPERTY_X:
            baseViewInfo.X = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.X);
            break;
            case TWEEN_PROPERTY_Y:
            baseViewInfo.Y = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.Y);
            break;
            case TWEEN_PROPERTY_HEIGHT:
            baseViewInfo.Height = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.Height);
            break;
            case TWEEN_PROPERTY_WIDTH:
            baseViewInfo.Width = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.Width);
            break;
            case TWEEN_PROPERTY_ANGLE:
            baseViewInfo.Angle = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.Angle);
            break;
            case TWEEN_PROPERTY_ALPHA:
            baseViewInfo.Alpha = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.Alpha);
            break;
            case TWEEN_PROPERTY_X_ORIGIN:
            baseViewInfo.XOrigin = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.XOrigin);
            break;
            case TWEEN_PROPERTY_Y_ORIGIN:
            baseViewInfo.YOrigin = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.YOrigin);
            break;
            case TWEEN_PROPERTY_X_OFFSET:
            baseViewInfo.XOffset = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.XOffset);
            break;
            case TWEEN_PROPERTY_Y_OFFSET:
            baseViewInfo.YOffset = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.YOffset);
            break;
            case TWEEN_PROPERTY_FONT_SIZE:
            baseViewInfo.FontSize = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.FontSize);
            break;
            case TWEEN_PROPERTY_BACKGROUND_ALPHA:
            baseViewInfo.BackgroundAlpha = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.BackgroundAlpha);
            break;
            case TWEEN_PROPERTY_LETTER_SPACING:
            baseViewInfo.LetterSpacing = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.LetterSpacing);
            break;
            case TWEEN_PROPERTY_MAX_WIDTH:
            baseViewInfo.MaxWidth = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.MaxWidth);
            break;
            case TWEEN_PROPERTY_MAX_HEIGHT:
            baseViewInfo.MaxHeight = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.MaxHeight);
            break;
            case TWEEN_PROPERTY_LAYER:
            baseViewInfo.Layer = static_cast<unsigned int>(tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, static_cast<float>(storeViewInfo_.Layer)));
            break;
            case TWEEN_PROPERTY_CONTAINER_X:
            baseViewInfo.ContainerX = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.ContainerX);
            break;
            case TWEEN_PROPERTY_CONTAINER_Y:
            baseViewInfo.ContainerY = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.ContainerY);
            break;
            case TWEEN_PROPERTY_CONTAINER_WIDTH:
            baseViewInfo.ContainerWidth = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.ContainerWidth);
            break;
            case TWEEN_PROPERTY_CONTAINER_HEIGHT:
            baseViewInfo.ContainerHeight = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.ContainerHeight);
            break;
            case TWEEN_PROPERTY_VOLUME:
            baseViewInfo.Volume = tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, storeViewInfo_.Volume);
            break;
            case TWEEN_PROPERTY_MONITOR:
            baseViewInfo.Monitor = static_cast<unsigned int>(tween->startDefined ? tween->animate(elapsedTime) : tween->animate(elapsedTime, static_cast<float>(storeViewInfo_.Monitor)));
            break;
            case TWEEN_PROPERTY_RESTART:
            baseViewInfo.Restart = (tween->duration != 0.0f) && (elapsedTime == 0.0);
            break;
            case TWEEN_PROPERTY_NOP:
            default:
            break;
        }
    }


    if (currentDone) {
        currentTweenIndex_++;

        // Carry remainder forward instead of discarding it
        if (maxDurationInSet > 0.0) {
            elapsedTweenTime_ -= maxDurationInSet;
            if (elapsedTweenTime_ < 0.0) elapsedTweenTime_ = 0.0;
        }
        else {
            // No applicable tweens => treat as empty set
            elapsedTweenTime_ = 0.0;
        }

        storeViewInfo_ = baseViewInfo;
    }

    return (!currentAnimation_ || currentTweenIndex_ >= currentAnimation_->size());
}

bool Component::isPlaying()
{
    return false;
}



bool Component::isJukeboxPlaying()
{
    return false;
}


void Component::setMenuScrollReload(bool menuScrollReload)
{
    menuScrollReload_ = menuScrollReload;
}


bool Component::getMenuScrollReload() const
{
    return menuScrollReload_;
}

void Component::setAnimationDoneRemove(bool value)
{
    animationDoneRemove_ = value;
}

bool Component::getAnimationDoneRemove() const
{
    return animationDoneRemove_;
}

int Component::getId( ) const
{
    return id_;
}

void Component::setPauseOnScroll(bool value)
{   
    pauseOnScroll_ = value;
}

bool Component::getPauseOnScroll() const 
{
    return pauseOnScroll_;
}
