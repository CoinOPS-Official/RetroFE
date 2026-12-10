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

#include <vector>

#include "../../SDL.h"
#include "../Page.h"
#include "../ViewInfo.h"
#include "../Animate/Tween.h"
#include "../Animate/AnimationEvents.h"
#include "../../Collection/Item.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <map>
#include <string_view>

class IVideo;

class Component {
public:
	explicit Component(Page& p);
	virtual ~Component();
	virtual void freeGraphicsMemory();
	virtual void allocateGraphicsMemory();
	virtual void deInitializeFonts();
	virtual void initializeFonts();
	virtual void pumpGraphicsPreparation() {}
	virtual bool isGraphicsReadyForFirstRender() const { return true; }
	const std::string& getAnimationRequestedType() const;
	void triggerEvent(const std::string_view& event, int menuIndex = -1);
	void setPlaylist(const std::string_view& name);
	void setNewItemSelected();
	void setNewScrollItemSelected();
	bool isIdle() const;
	bool isAttractIdle() const;
	bool isMenuScrolling() const;
	// Negative means this component has no completed scroll animation.
	double completedScrollOvershoot() const;
	bool isPlaylistScrolling() const;
	void setTweens(const std::shared_ptr<AnimationEvents>& set) const;
	bool newItemSelected;
	bool newScrollItemSelected;
	void setId(int id);

	virtual std::string_view filePath();
	virtual bool update(float dt);
	virtual void prepareVideoFrame() {}
	virtual void draw();
	// Effective unrotated content rectangle under a menu slot's styling.
	virtual bool getContentDimensions(const ViewInfo& style, float& width, float& height);
	void setTweens(const std::shared_ptr<AnimationEvents>& set);
	virtual bool isPlaying();
	virtual bool isJukeboxPlaying();
	virtual void skipForward() {};
	virtual void skipBackward() {};
	virtual void skipForwardp() {};
	virtual void skipBackwardp() {};
	virtual void pause() {};
	virtual void resume() {};
	virtual void restart() {};
	virtual unsigned long long getCurrent() { return 0; };
	virtual unsigned long long getDuration() { return 0; };
	virtual bool isPaused() { return false; };
	ViewInfo baseViewInfo;
	std::string collectionName;
	void setMenuScrollReload(bool menuScrollReload);
	bool getMenuScrollReload() const;
	void setAnimationDoneRemove(bool value);
	bool getAnimationDoneRemove() const;
	void setPauseOnScroll(bool value);
	bool getPauseOnScroll() const;
	virtual void setText(const std::string&, int = -1) {};
	virtual void setImage(const std::string&, int = -1) {};
	virtual void setHighPriority(bool /*isHigh*/) {};
	int getId() const;
	std::string playlistName;

	static void clearSharedTextures();
	virtual bool recycleAsVideo(const std::string& /*path*/, const std::string& /*name*/) { return false; }
	virtual std::shared_ptr<IVideo> extractVideo() { return nullptr; }
	virtual bool recycleAsImage(const std::string& /*newFilePath*/, const std::string & /*newAltPath*/ = "") { return false; }
	virtual bool recycleAsText(const std::string& /*newText*/) { return false; }

	// Occlusion and dirty-tracking queries for GPU overdraw & secondary-screen skipping.
	static bool coversFullLayout(const ViewInfo& view, int layoutW, int layoutH);
	virtual bool isOpaqueFullLayoutCover(int layoutW, int layoutH) const {
		(void)layoutW;
		(void)layoutH;
		return false;
	}
	virtual bool isSolidBlackFullLayoutCover(int layoutW, int layoutH) const {
		(void)layoutW;
		(void)layoutH;
		return false;
	}
	virtual bool appendRenderState(uint64_t& hash) const {
		(void)hash;
		return false;
	}

	static inline void hashMixU64(uint64_t& h, uint64_t v) noexcept {
		h ^= v;
		h *= 1099511628211ULL;
	}
	static inline void hashMixBytes(uint64_t& h, const void* data, size_t len) noexcept {
		const auto* bytes = static_cast<const unsigned char*>(data);
		for (size_t i = 0; i < len; ++i) {
			h ^= bytes[i];
			h *= 1099511628211ULL;
		}
	}
	static inline void hashMixString(uint64_t& h, std::string_view s) noexcept {
		hashMixU64(h, static_cast<uint64_t>(s.size()));
		hashMixBytes(h, s.data(), s.size());
	}
	static inline void hashMixFloatQ(uint64_t& h, float v, float scale = 16.0f) noexcept {
		if (!std::isfinite(v)) {
			hashMixU64(h, 0x9e3779b97f4a7c15ULL);
			return;
		}
		const auto q = static_cast<int64_t>(std::llround(static_cast<double>(v) * static_cast<double>(scale)));
		hashMixU64(h, static_cast<uint64_t>(q));
	}
	static inline uint8_t quantizeAlpha8(float a) noexcept {
		if (!std::isfinite(a)) return 0;
		return static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
	}
	static void hashCommonViewInfo(uint64_t& h, const ViewInfo& v);

protected:
	Page& page;

private:

	bool animate();

    std::shared_ptr<AnimationEvents> tweens_;
	Animation* currentAnimation_ = nullptr;
	Animation  dynamicAnimation_;
	Animation* cachedIdleAnimation_ = nullptr;
	int lastMenuIndexForCache_ = -2; // Use -2 so index 0 or -1 triggers an initial fetch
	std::shared_ptr<AnimationEvents> lastTweensForCache_ = nullptr;
	SDL_Texture *backgroundTexture_;
    static std::map<int, SDL_Texture*> sharedBackgroundTextures_;
    bool         pauseOnScroll_;
    ViewInfo     storeViewInfo_;
    unsigned int currentTweenIndex_;
    bool         currentTweenComplete_;
    double       elapsedTweenTime_;
    std::string  animationRequestedType_;
    std::string  animationType_;
    bool         animationRequested_;
	bool isIdleAnimationType_ = true;
	bool isAttractIdleAnimationType_ = true;
    bool         menuScrollReload_;
    bool         animationDoneRemove_;
    int          menuIndex_;
    int          id_;

};
