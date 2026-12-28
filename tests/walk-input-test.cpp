#include "../src/walk-input.hpp"
using namespace walk_input;
static_assert(eligible(true,true,false));
static_assert(eligible(true,false,true)); // Native mouse grab steals Qt keyboard focus.
static_assert(!eligible(true,false,false)); // Typing in Properties fields.
static_assert(!eligible(false,true,true)); // Alt-tab, even with held mouse/key.
static_assert(keepPolling(true,false)); // Start drag, THEN press a key.
static_assert(keepPolling(false,true)); // Release mouse before releasing W.
static_assert(!keepPolling(false,false)); // No stuck movement after release.
static_assert(directions(true,false,false,true,false).horizontal==-1);
static_assert(directions(true,false,false,true,false).forward==1);
static_assert(directions(true,true,true,true,false).horizontal==0);
static_assert(directions(true,true,true,true,false).forward==0);
static_assert(directions(true,true,false,false,true).forward==0);
static_assert(directions(true,true,false,false,true).horizontal==0);
int main(){return 0;}
