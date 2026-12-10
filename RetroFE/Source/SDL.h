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


#include <SDL3/SDL.h>
#include <string>
#include "Graphics/ViewInfo.h"
#include <vector>
#include <array>


class Configuration;
class GeometryBatch;


class SDL
{
public:
    static bool initialize( Configuration &config );
    static bool deInitialize(bool fullShutdown = false );
    static SDL_Renderer *getRenderer( int index );
    static std::string getRendererBackend(int index);
    // Reset the per-frame renderer flush token before preparing video frames.
    static bool startVideoFrame(SDL_Renderer* renderer);
    // Submit all queued native video transfers before recording any frame draws.
    static bool submitVideoFrame(SDL_Renderer* renderer);
    // Convenience entry point for callers that have already prepared video frames.
    static bool beginVideoFrame(SDL_Renderer* renderer);
    // Coalesced renderer flush for interop video updates (flushes at most once per update phase).
    static bool flushVideoRenderer(SDL_Renderer* renderer);
    static void invalidateVideoRendererFlush(SDL_Renderer* renderer);
    static SDL_Window *getWindow( int index );
    static void drawFitBars(int monitor, int layoutWidth, int layoutHeight);
    static bool renderCopy( SDL_Texture *texture, float alpha, SDL_Rect const *src, SDL_Rect const *dest, ViewInfo &viewInfo, int layoutWidth, int layoutHeight );
    static bool renderCopyF(SDL_Texture* texture, float alpha, const SDL_Rect* src, const SDL_FRect* dest, ViewInfo& viewInfo, int layoutWidth, int layoutHeight);
    static bool appendCopyF(GeometryBatch& batch, SDL_Texture* texture, float alpha, const SDL_Rect* src, const SDL_FRect* dest, ViewInfo& viewInfo, int layoutWidth, int layoutHeight);
    static bool appendCopyFGradient(GeometryBatch& batch, SDL_Texture* texture, float alpha,
        const SDL_Rect* src, const SDL_FRect* dest, ViewInfo& viewInfo,
        int layoutWidth, int layoutHeight, SDL_FColor top, SDL_FColor bottom);
    static int getScreenCount( ) 
	{
        return screenCount_;
    }
	static int getWindowWidth( int index )
    {
        return (index >= 0 && index < screenCount_ ? windowWidth_[index] : windowWidth_[0]);
    }
    static int getWindowHeight( int index )
    {
        return (index >= 0 && index < screenCount_ ? windowHeight_[index] : windowHeight_[0]);
    }
    static bool isFullscreen( int index )
    {
        return (index >= 0 && index < screenCount_ ? fullscreen_[index] : fullscreen_[0]);
    }
    static int getNumScreens( )
    {
        return numScreens_;
    }
    static int getNumDisplays( )
    {
        return numDisplays_;
    }
    static void setRotation(int index, int rotation)
    {
        rotation_[index] = rotation;
    }
    static int getDisplayWidth(int index) {
        return (index >= 0 && index < screenCount_ ? displayWidth_[index] : displayWidth_[0]);
    }
    static int getDisplayHeight(int index) {
        return (index >= 0 && index < screenCount_ ? displayHeight_[index] : displayHeight_[0]);
    }
    static int getDisplayRefresh(int index) {
        return (index >= 0 && index < screenCount_ ? displayRefresh_[index] : displayRefresh_[0]);
    }
    static bool isMirrorEnabled(int index) {
        if (mirror_.empty()) return false;
        return (index >= 0 && index < static_cast<int>(mirror_.size()) ? mirror_[index] : mirror_[0]);
    }
    static int getRotation(int index) {
        if (rotation_.empty()) return 0;
        return (index >= 0 && index < static_cast<int>(rotation_.size()) ? (rotation_[index] & 3) : (rotation_[0] & 3));
    }
private:
    static bool renderCopyFImpl(GeometryBatch* batch, SDL_Texture* texture, float alpha,
        const SDL_Rect* src, const SDL_FRect* dest, ViewInfo& viewInfo,
        int layoutWidth, int layoutHeight, const SDL_FColor* top = nullptr,
        const SDL_FColor* bottom = nullptr);
    
    enum class LayoutScaleMode {
        Stretch,
        Fit,
        Fill
    };

    static std::vector<SDL_Window *>   window_;
    static std::vector<SDL_Renderer *> renderer_;
    static std::vector<int>            displayWidth_;
    static std::vector<int>            displayHeight_;
    static std::vector<int>            windowWidth_;
    static std::vector<int>            windowHeight_;
    static std::vector<int>            displayRefresh_;
    static std::vector<bool>           fullscreen_;
    static std::vector<int>            rotation_;
    static std::vector<bool>           mirror_;
    static int                         numScreens_;
    static int                         numDisplays_;
	static int                         screenCount_;    
    static LayoutScaleMode             layoutScaleMode_;
    static std::vector<LayoutScaleMode> layoutScaleModes_;
};
