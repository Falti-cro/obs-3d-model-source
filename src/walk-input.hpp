#pragma once
namespace walk_input {
struct Directions { int horizontal; int forward; };
constexpr bool eligible(bool foreground, bool previewFocus, bool dragging) {
    return foreground && (previewFocus || dragging);
}
constexpr Directions directions(bool w, bool a, bool s, bool d, bool modified) {
    return modified ? Directions{0,0} :
        Directions{int(a)-int(d),int(w)-int(s)};
}
constexpr bool keepPolling(bool dragging, bool anyHeld) {
    return dragging || anyHeld;
}
}
