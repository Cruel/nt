#pragma once
#ifndef NOVELTEA_CORE_ACCESSIBILITY_SETTINGS_HPP
#define NOVELTEA_CORE_ACCESSIBILITY_SETTINGS_HPP

namespace noveltea::core::compiled {

struct AccessibilityScalePolicy {
    bool enabled;
    double minimum;
    double maximum;
};

struct AccessibilitySettings {
    AccessibilityScalePolicy ui_scale;
    AccessibilityScalePolicy text_scale;
};

} // namespace noveltea::core::compiled

#endif // NOVELTEA_CORE_ACCESSIBILITY_SETTINGS_HPP
