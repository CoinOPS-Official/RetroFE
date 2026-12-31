#include "JoyAxisHandler.h"

JoyAxisHandler::JoyAxisHandler(int joyid, Uint8 axis, Sint16 min, Sint16 max)
: joyid_(joyid)
, axis_(axis)
, min_(min)
, max_(max)
{
}

void JoyAxisHandler::reset()
{
    pressedSlots_ = 0;
}

bool JoyAxisHandler::update(SDL_Event &e)
{
    if(e.type != SDL_EVENT_JOYSTICK_AXIS_MOTION || (joyid_ != -1 && e.jaxis.which != static_cast<SDL_JoystickID>(joyid_)) || e.jaxis.axis != axis_) return false;
    const Uint32 slot = static_cast<Uint32>(e.jaxis.which);
    const Uint32 bit = slot < 32 ? (1u << slot) : 1u;
    if (min_ <= e.jaxis.value && e.jaxis.value <= max_)
        pressedSlots_ |= bit;
    else
        pressedSlots_ &= ~bit;

    return true;
}

bool JoyAxisHandler::pressed()
{
    return pressedSlots_ != 0;
}
