#pragma once

#include "InputHandler.h"

class JoyAxisHandler : public InputHandler
{
public:
    JoyAxisHandler(int joyid, Uint8 axis, Sint16 min, Sint16 max);
    bool update(SDL_Event &e);
    bool pressed();
    void reset();
	void updateKeystate() {};

private:
    int joyid_;
    Uint8 axis_;
    Sint16 min_;
    Sint16 max_;
        
    // One bit per controller slot. With an unnumbered binding (joyid -1) every
    // controller feeds this handler; keeping the state per slot stops an idle
    // second pad's "centred" reports from cancelling a direction held on another.
    Uint32 pressedSlots_{ 0 };
};

