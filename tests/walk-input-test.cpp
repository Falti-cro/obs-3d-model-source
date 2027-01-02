#include "../src/walk-input.hpp"
using namespace walk_input;
static_assert(eligible(true,true,false));
static_assert(eligible(true,false,true)); // Native mouse grab steals Qt keyboard focus.
static_assert(!eligible(true,false,false)); // Typing in Properties fields.
static_assert(!eligible(false,true,true)); // Alt-tab, even with held mouse/key.
static_assert(keepPolling(true,false)); // Start drag, THEN press a key.
static_assert(keepPolling(false,true)); // Release mouse before releasing W.
static_assert(!keepPolling(false,false)); // No stuck movement after release.
static_assert(directions(true,false,false,true,false,false,false).horizontal==-1);
static_assert(directions(true,false,false,true,false,false,false).forward==1);
static_assert(directions(true,true,true,true,false,false,false).horizontal==0);
static_assert(directions(true,true,true,true,false,false,false).forward==0);
static_assert(directions(true,true,false,false,false,false,true).forward==0);
static_assert(directions(true,true,false,false,false,false,true).horizontal==0);
static_assert(directions(false,false,false,false,true,false,false).vertical==-1);
static_assert(directions(false,false,false,false,false,true,false).vertical==1);
static_assert(directions(false,false,false,false,true,true,false).vertical==0);
static_assert(directions(false,false,false,false,false,true,true).vertical==0);
static_assert(keepPolling(false,false,true));
static_assert(alt_eligible(true,true,true,false,true,false,false,false));
static_assert(alt_eligible(true,true,true,false,false,true,false,false));
static_assert(!alt_eligible(false,true,true,false,true,false,false,false));
static_assert(!alt_eligible(true,false,true,false,true,false,false,false));
static_assert(!alt_eligible(true,true,true,true,true,false,false,false));
static_assert(!alt_eligible(true,true,true,false,true,false,true,false));
static_assert(!alt_eligible(true,true,true,false,true,false,false,true));
static_assert(!alt_eligible(true,true,false,false,true,false,false,false));
int main(){
    AltPointer a;
    auto b=a.sample(true,100,200);
    if(!b.began||b.dx||b.dy)return 8;
    auto m=a.sample(true,104,197);
    if(m.began||m.dx!=4||m.dy!=-3)return 9;
    // Timer and Qt event can see the same coordinates, but never double-count.
    auto duplicate=a.sample(true,104,197);
    if(duplicate.dx||duplicate.dy)return 10;
    auto end=a.sample(false,2000,2000);
    if(!end.ended||end.dx||end.dy)return 11;
    auto again=a.sample(true,2000,2000);
    if(!again.began||again.dx||again.dy)return 12;
    if(std::abs(speed(0,false)-0.025)>1e-10)return 1;
    if(std::abs(speed(0,true)-0.20)>1e-10)return 2;
    if(std::abs(speed(0.001,false)-0.001)>1e-10)return 3;
    if(step_seconds(1.0)>0.033)return 4;
    if(speed(0,false)*step_seconds(.008)>=0.001)return 5;
    if(std::abs(direction_norm({1,1,1})-std::sqrt(3.0))>1e-10)return 6;
    if(speed(.2,true)>1.0)return 7;
    return 0;
}
