#pragma once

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
