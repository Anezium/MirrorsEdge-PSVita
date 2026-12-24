// The linker of macOS has no --wrap. This is the world without its two event functions, which host.cpp gives.
#ifdef __APPLE__
#define event event_of_the_game
#define event_parms event_parms_of_the_game
#include "core/world.cpp"
#endif
