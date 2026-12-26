#pragma once
#ifndef NOVELTEA_CORE_MOTION_LOOP_HPP
#define NOVELTEA_CORE_MOTION_LOOP_HPP

namespace noveltea::core {

enum class MotionTrackLoop {
    Once,
    Loop,
    PingPong
};

enum class ModelClock {
    Gameplay,
    Ambient
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MOTION_LOOP_HPP
