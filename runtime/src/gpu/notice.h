#pragma once
// A message in the place of the trophy pop-ups, shown also with those switched off. text: a key of port_text.cpp; again within 6 seconds: once. Any thread, returns at once
namespace rsx { void notice_online(const char* text); }
#include <atomic>
// The sign for this player's microphone (voice_sign.h), shown under the FPS counter or in its place. Null, or 0: nothing. Any thread
namespace rsx { extern std::atomic<int (*)()> voice_shown; }
