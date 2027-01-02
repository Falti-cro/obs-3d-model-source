#pragma once
#include <algorithm>
#include <cmath>

namespace walk_input {
struct Directions { int horizontal; int forward; int vertical; };
inline constexpr double default_speed=0.025, min_speed=0.001, max_speed=0.2;
inline constexpr double max_tick_seconds=0.033;
constexpr bool eligible(bool foreground, bool previewFocus, bool dragging) {
    return foreground && (previewFocus || dragging);
}
// Native OBSQTDisplay may not receive hover events or retain Qt focus
// while Alt is down. The cursor must still be over the foreground preview
// (or a LeftButton drag that started there), never over another application.
constexpr bool alt_eligible(bool foreground,bool walk,bool alt,bool competing,
                            bool inside,bool leftDrag,bool overlay,bool otherButtons) {
    return foreground && walk && alt && !competing && !otherButtons &&
        (leftDrag || (inside && !overlay));
}
struct AltDelta {
    bool began=false,ended=false;
    double dx=0,dy=0;
};
struct AltPointer {
    bool active=false;
    double x=0,y=0;
    AltDelta sample(bool enabled,double nextX,double nextY) {
        if(!enabled) {
            const bool was=active;active=false;
            return {false,was,0,0};
        }
        if(!active) {
            active=true;x=nextX;y=nextY;
            return {true,false,0,0};
        }
        const AltDelta d{false,false,nextX-x,nextY-y};
        x=nextX;y=nextY;
        return d;
    }
};
constexpr Directions directions(bool w, bool a, bool s, bool d, bool q, bool e, bool modified) {
    return modified ? Directions{0,0,0} :
        Directions{int(a)-int(d),int(w)-int(s),int(e)-int(q)};
}
constexpr bool keepPolling(bool dragging, bool anyHeld, bool altOrbit=false) {
    return dragging || anyHeld || altOrbit;
}
inline double speed(double requested,bool fast) {
    const double base=std::isfinite(requested)&&requested>0.0?
        std::clamp(requested,min_speed,max_speed):default_speed;
    return fast?std::min(1.0,base*8.0):base;
}
inline double step_seconds(double elapsed) {
    return std::isfinite(elapsed)?std::clamp(elapsed,0.0,max_tick_seconds):0.0;
}
inline double direction_norm(Directions d) {
    return std::max(1.0,std::sqrt(double(d.horizontal*d.horizontal+
        d.forward*d.forward+d.vertical*d.vertical)));
}
}
