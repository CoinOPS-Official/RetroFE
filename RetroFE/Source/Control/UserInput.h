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
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_gamepad.h>
#include <map>
#include <string>
#include <vector>
#include "ControllerSlots.h"

const int cMaxJoy = 4;

class Configuration;
class InputHandler;

class UserInput
{
public:
    enum KeyCode_E : unsigned int
    {
        KeyCodeNull,
        KeyCodeUp,
        KeyCodeDown,
        KeyCodeLeft,
        KeyCodeRight,
        KeyCodePlaylistUp,
        KeyCodePlaylistDown,
        KeyCodePlaylistLeft,
        KeyCodePlaylistRight,
        KeyCodeCollectionUp,
        KeyCodeCollectionDown,
        KeyCodeCollectionLeft,
        KeyCodeCollectionRight,
        KeyCodeSelect,
        KeyCodeBack,
        KeyCodePageDown,
        KeyCodePageUp,
        KeyCodeLetterDown,
        KeyCodeLetterUp,
        KeyCodeFavPlaylist,
        KeyCodeNextPlaylist,
        KeyCodePrevPlaylist,
        KeyCodeCyclePlaylist,
        KeyCodeNextCyclePlaylist,
        KeyCodePrevCyclePlaylist,
        KeyCodeRandom,
        KeyCodeMenu,
        KeyCodeAddPlaylist,
        KeyCodeRemovePlaylist,
        KeyCodeTogglePlaylist,
        KeyCodeAdminMode,
        KeyCodeHideItem,
        KeyCodeQuit,
        KeyCodeReboot,
        KeyCodeSaveFirstPlaylist,
        KeyCodeSkipForward,
        KeyCodeSkipBackward,
        KeyCodeSkipForwardp,
        KeyCodeSkipBackwardp,
        KeyCodePause,
        KeyCodeRestart,
        KeyCodeKisok,
        KeyCodeShowFps,
        KeyCodeSettingsCombo1,
        KeyCodeSettingsCombo2,
        KeyCodeQuitCombo1,
        KeyCodeQuitCombo2,
        KeyCodeGameInfoCombo1,
        KeyCodeGameInfoCombo2,
        KeyCodeCollectionInfoCombo1,
        KeyCodeCollectionInfoCombo2,
        KeyCodeBuildInfoCombo1,
        KeyCodeBuildInfoCombo2,
        KeyCodeCycleCollection,
        KeyCodePrevCycleCollection,
        KeyCodeToggleGameInfo,
        KeyCodeToggleCollectionInfo,
        KeyCodeToggleBuildInfo,
        KeyCodeSettings,
        KeyCodeQuickList,
        KeyCodeMusicPlayPause,
        KeyCodeMusicNext,
        KeyCodeMusicPrev,
        KeyCodeMusicVolumeUp,
        KeyCodeMusicVolumeDown,
        KeyCodeMusicToggleShuffle,
        KeyCodeMusicToggleLoop,
        // leave KeyCodeMax at the end
        KeyCodeMax,
    };

    explicit UserInput(Configuration& c);
    virtual ~UserInput();
    bool initialize();
    void resetStates();
    bool update(SDL_Event& e);
    bool keystate(KeyCode_E) const;
    bool lastKeyPressed(KeyCode_E code) const;
    bool newKeyPressed(KeyCode_E code) const;
    bool infoTogglePressed(KeyCode_E code) const;
    const std::vector<std::string>& layoutCycleNames() const { return layoutCycleNames_; }
    bool layoutCyclePressed(std::size_t index) const { return infoTogglePulse_[KeyCodeMax + index]; }
    void clearJoysticks();
    void reconfigure();
    void updateKeystate();

private:
    struct InfoToggleBinding {
        InputHandler* handler;
        KeyCode_E key;
        bool sharesQuitButton;
        bool held = false;
        bool pending = false;
    };
    std::map<InputHandler*, std::string> bindingTokens_;
    std::vector<InfoToggleBinding> infoToggleBindings_;
    std::vector<std::string> layoutCycleNames_;
    std::vector<Uint8> infoTogglePulse_;
    bool MapKey(const std::string& keyDescription, KeyCode_E key);
    bool MapKey(const std::string& keyDescription, KeyCode_E key, bool required);
    bool HandleInputMapping(const std::string& token, KeyCode_E key, const std::string& configKey);
    bool MapKeyCombo(const std::string& keyDescription, KeyCode_E key1, KeyCode_E key2, bool required);
    Configuration& config_;
    bool updated_{ false };
    SDL_JoystickID joysticks_[cMaxJoy];
    SDL_JoystickID gameControllers_[cMaxJoy];
    bool sdlGameController_{ false };
    ControllerSlots controllerSlots_;
    std::vector<std::pair<InputHandler *, KeyCode_E> > keyHandlers_;
    std::vector<Uint8> lastKeyState_;
    std::vector<Uint8> currentKeyState_;
    std::vector<Uint64> lastInputTime_;
    static const Uint32 DEBOUNCE_MS = 100; // 100ms lockout for bouncy hardware
};
