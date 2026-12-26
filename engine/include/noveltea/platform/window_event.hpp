#pragma once
#ifndef NOVELTEA_PLATFORM_WINDOW_EVENT_HPP
#define NOVELTEA_PLATFORM_WINDOW_EVENT_HPP

namespace noveltea {

struct WindowEvent {
    int width = 0;
    int height = 0;
    bool close_requested = false;
};

} // namespace noveltea

#endif // NOVELTEA_PLATFORM_WINDOW_EVENT_HPP
