#pragma once

#include <QList>
#include <QtGlobal>

#include <algorithm>
#include <cmath>

namespace TimelineLook {

enum class Easing { Linear, In, Out, InOut };

struct Motion
{
    double x = 0, y = 0, scale = 1, rotation = 0, opacity = 1;

    bool operator==(const Motion& other) const
    {
        return x == other.x && y == other.y && scale == other.scale && rotation == other.rotation && opacity == other.opacity;
    }
};

struct Key
{
    // Keyframes follow the source frame, so either half of a split retains the same motion.
    int frame = 0;
    Motion motion;
    Easing easing = Easing::Linear;
    bool operator==(const Key& other) const { return frame == other.frame && motion == other.motion && easing == other.easing; }
};

struct Effects
{
    bool motionEnabled = true;
    bool colorEnabled = true;
    bool filtersEnabled = true;
    bool blurEnabled = true, sharpenEnabled = true, vignetteEnabled = true;
    int exposure = 0, contrast = 0, saturation = 0, temperature = 0, tint = 0;
    int blur = 0, sharpen = 0, vignette = 0;
    QList<Key> keys;

    bool hasColor() const { return colorEnabled && (exposure || contrast || saturation || temperature || tint); }
    bool hasFilters() const { return filtersEnabled && ((blurEnabled && blur) || (sharpenEnabled && sharpen) || (vignetteEnabled && vignette)); }
    bool animated() const { return motionEnabled && !keys.isEmpty(); }
    bool active() const { return animated() || hasColor() || hasFilters(); }
    bool operator==(const Effects& o) const
    {
        return motionEnabled == o.motionEnabled && colorEnabled == o.colorEnabled && filtersEnabled == o.filtersEnabled
            && exposure == o.exposure && contrast == o.contrast && saturation == o.saturation && temperature == o.temperature
            && tint == o.tint && blur == o.blur && sharpen == o.sharpen && vignette == o.vignette && keys == o.keys
            && blurEnabled == o.blurEnabled && sharpenEnabled == o.sharpenEnabled && vignetteEnabled == o.vignetteEnabled;
    }
};

inline Motion motionAt(const Effects& effects, int frame)
{
    if (!effects.animated())
        return {};
    const auto at = std::upper_bound(effects.keys.cbegin(), effects.keys.cend(), frame,
        [](int time, const Key& key) { return time < key.frame; });
    if (at == effects.keys.cbegin())
        return at->motion;
    if (at == effects.keys.cend())
        return effects.keys.last().motion;
    const auto& from = *(at - 1);
    const auto& to = *at;
    double t = (frame - from.frame) / double(to.frame - from.frame);
    switch (from.easing) {
    case Easing::In: t *= t; break;
    case Easing::Out: t = t * (2 - t); break;
    case Easing::InOut: t = t * t * (3 - 2 * t); break;
    case Easing::Linear: break;
    }
    const auto blend = [t](double a, double b) { return a + (b - a) * t; };
    return {blend(from.motion.x, to.motion.x), blend(from.motion.y, to.motion.y),
            blend(from.motion.scale, to.motion.scale), blend(from.motion.rotation, to.motion.rotation),
            blend(from.motion.opacity, to.motion.opacity)};
}

inline bool valid(const Effects& effects)
{
    for (const int value : {effects.exposure, effects.contrast, effects.saturation, effects.temperature, effects.tint}) {
        if (value < -100 || value > 100)
            return false;
    }
    for (const int value : {effects.blur, effects.sharpen, effects.vignette}) {
        if (value < 0 || value > 100)
            return false;
    }
    int previous = -1;
    if (effects.keys.size() > 2000)
        return false;
    for (const auto& key : effects.keys) {
        const auto& m = key.motion;
        if (key.frame <= previous || !(std::abs(m.x) <= 2 && std::abs(m.y) <= 2 && m.scale >= 0.05 && m.scale <= 6
            && std::abs(m.rotation) <= 1440 && m.opacity >= 0 && m.opacity <= 1)
            || static_cast<int>(key.easing) < 0 || static_cast<int>(key.easing) > 3)
            return false;
        previous = key.frame;
    }
    return true;
}

} // namespace TimelineLook
