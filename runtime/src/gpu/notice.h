#pragma once
// A message in the place of the trophy pop-ups, shown also with those switched off. text: a key of port_text.cpp; again within 6 seconds: once. Any thread, returns at once
namespace rsx { void notice_online(const char* text); }
#include <atomic>
#include <string>
#include <vector>
// Who is talking (voice.cpp), shown under the FPS counter or in its place. own: the sign for this player's microphone (voice_sign.h), 0 none. Null, or empty: nothing. Any thread
namespace rsx { struct Voices { int own = 0; std::vector<std::wstring> names; bool empty() const { return !own && names.empty(); } }; extern std::atomic<Voices (*)()> voices_shown; }
