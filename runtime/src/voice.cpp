// Voice chat in an online match: whoever is near hears you, enemies too. Off until the player switches it on (F7, or the launcher; userdata/voice.txt); the microphone is open only while it is on, and only during a match with somebody else in it.
//   talk (T, held): everybody within 40 m, the 8 nearest at most. radio (Y, held): the own side, wherever it is.
//   With a controller: voice_pad.h.
//   Who has it off hears nothing, gets nothing and tells nobody anything. For the others' copies: "voice" and "radio" say that this player can hear, "mic" that the microphone is on (only told, nothing depends on it).
//
// WAY and WHO CAN: peers.cpp. A voice is {SOUND, kind, u16 number, Opus}. It goes only to players whose copy has said "voice" (and "radio") in a version we know. The speaker's side chooses who gets it, so that nobody can
// listen to the whole map with a changed copy.
// SENT. The noise between the words is taken away first (voice_gate.h). While nobody speaks nothing is sent, although the key is held; the last packet before that says so, as the one at the end does.
// When the key goes down and up a packet of silence says so, for the clicks and the static of the radio. Copies from before that hear silence; and as they mark each pause as an end, their voices have neither ("key" in what a copy says it can).
// HEARD. Each speaker has a queue: 60 ms are collected first, a missing packet is filled in by Opus. Then the sound of the speaker's side (voice_filter.h), loudness and direction from where they stand and
// where this player's camera is, 50 ms smoothed, into the port's mix. ISA: natural up close, for their own side the game's radio sound beyond 16 m; Helghast: always the helmet, and a radio of their own.
// WHO IS WHERE (1.29). The world, 00EFCF3C: +80 {count, list}, the players of the match, people and bots. A player: +80 the name, a string whose letters start at +16; +84 the number, the same on every machine; +88 the soldier, 0 without
// one; +96 a player of this machine; +97 a bot; +100 the side, {+16 -> its name, "ISA" or "HGH"}, or none yet; +112, +116 {count, list}, the cameras, the last one counts: +128 its right, +176 its place. A soldier: +B0 the place; +5C4 the state (1 alive, 4 down).
// Tests: KZ_VOICE_TEST=file speaks in place of a microphone (mic.h), all the time; with KZ_VOICE_KEY=1 as a player would: while a key is held, and only once voice is on; KZ_VOICE_DUMP=file gets the mixed voices (two channels, 32-bit float), KZ_VOICE_LOG=1. tests/voice.
#include "voice.h"
#include "peers.h"
#include "voice_filter.h"
#include "voice_gate.h"
#include "voice_pad.h"
#include "mic.h"
#include "hle.h"
#include "kbm.h"
#include "port_text.h"
#include "services.h"
#include "gpu/notice.h"
#include "gpu/voice_sign.h"
#include <opus.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

constexpr u32 WORLD = 0xEFCF3C; constexpr int VOICE = 2, RADIO = 2; // the versions of the two that this copy knows. 1 was K2XPC 1.3.1 and 1.3.2: they mixed up the players' numbers, so a voice from or for such a copy can be somebody else's. Neither hears the other
int pad_prompts(); bool steam_hid_live(); bool net_online(); // input.cpp, steam_hid.cpp, net.cpp
constexpr PeerMessage SOUND{ 'k', 'V', 'o', 1 }; // {kind, u16 number, STRANGE, u16 ME of the sender, Opus}. 1.3.1 had its Opus where STRANGE is: as the begin of Opus that would be a piece of 2.5 ms, so it throws such a packet away by itself, should one ever come there. With another SOUND it would hand it to the game
constexpr u8 STRANGE = 0xE0; constexpr int BEFORE_OPUS = 6;
static u16 me_number() { static const u16 n = [] { std::random_device r; u16 v; do v = (u16)r(); while (!v); return v; }(); return n; } // this run of the program. Also in the greeting: a packet of somebody who has left is told from one of who has their number now
constexpr float LOUD = 1.5f, FULL = 5, FAR_AWAY = 40, RADIO_FROM = 16; constexpr int NEAREST = 8, FRAME = 960, PACKET = 160, SPEAKERS = 32; enum : u8 { NEAR_VOICE = 0, RADIO_VOICE = 1, LAST = 0x80, HELD = 0x40 /* with LAST: silence, but the key is down */ };
static bool testing() { return !mic_test_files().empty(); } static bool speaks_alone() { return testing() && !getenv("KZ_VOICE_KEY"); } /* sound files are the microphones: only then may anything speak by itself */ static const bool say = getenv("KZ_VOICE_LOG") != nullptr;
static std::atomic<bool> hear{ false }, on{ false }, used{ false };                    // on: the microphone. used: voice was on at some time
static std::atomic<int> volume{ 100 }; static std::atomic<bool> masks{ true }, radios{ true };
static u64 ms() { return GetTickCount64(); }
static const bool bots_speak = getenv("KZ_VOICE_BOTS") != nullptr; // tests: bots count as people with voice chat, for the page, and above 1 so many more rows are made up
static bool ok(u32 a) { return a >= 0x10000 && a < 0xE0000000 && !(a & 3); }
static float f(u32 a) { return std::bit_cast<float>(ld32(P(a))); }

// ---- who is where
namespace { // no other file has anything to do with them, nor with their names
struct Who { std::string name; int number = 0; enum { NO_SIDE, ISA, HGH } side = NO_SIDE; bool has_place = false, up = false, key = false; float x = 0, y = 0, z = 0; };
}
static std::mutex lock; static std::vector<Who> others; static Who me; static float ear[3], ear_x, ear_y; static u64 seen; static std::atomic<bool> online{ false }; static std::atomic<u32> epoch{ 1 }; /* another one: another match, or voice was off in between. What is kept of anybody's voice belongs to one */ // ear_x, ear_y: which way the camera's right points
static bool match() { return ms() - seen < 1000; }                      // under the lock
static decltype(Who::side) side_of(u32 p) { const u32 s = ld32(P(p + 100)), n = ok(s) ? ld32(P(s + 16)) : 0; if (!ok(n) || !readable(n)) return Who::NO_SIDE; const char* const t = (const char*)P(n + 16); return !memcmp(t, "HGH", 4) ? Who::HGH : !memcmp(t, "ISA", 4) ? Who::ISA : Who::NO_SIDE; }
static bool together(const Who& a, const Who& b) { return a.side && a.side == b.side; }
void voice_tick() {
    if (!hear && !used) return; // never switched on: nobody asks where who is
    if (static u64 at; ms() - at > 250) at = ms(), online = net_online(); // it looks into the game, so the game's thread asks
    const u32 world = ld32(P(WORLD)); static u32 was_world = 0; const auto nobody = [] { if (was_world) was_world = 0, epoch++; std::lock_guard g(lock); others.clear(); }; if (!ok(world)) return nobody(); const u32 n = ld32(P(world + 80)), list = ld32(P(world + 84)); if (!n || n > 64 || !ok(list)) return nobody(); // the players of before count no longer
    std::vector<Who> all; Who mine; bool found = false; float e[3]{}, rx = 1, ry = 0;
    for (u32 i = 0; i < n; i++) {
        const u32 p = ld32(P(list + i * 4)); if (!ok(p) || (P(p + 97)[0] && !bots_speak)) continue; Who w; w.number = (int)ld32(P(p + 84)); w.side = side_of(p); if (const u32 a = ld32(P(p + 80)); ok(a) && readable(a)) w.name.assign((const char*)P(a + 16), strnlen((const char*)P(a + 16), 40)); // bots do not talk
        const u32 body = ld32(P(p + 88));
        if (ok(body)) { w.has_place = true; w.up = ld32(P(body + 0x5C4)) == 1; w.x = f(body + 0xB0); w.y = f(body + 0xB4); w.z = f(body + 0xB8) + (w.up ? 1.6f : .4f); }
        if (!P(p + 96)[0] || P(p + 97)[0]) { all.push_back(w); continue; } // a bot is one of this machine too
        mine = w; found = true; const u32 k = ld32(P(p + 112)), cams = ld32(P(p + 116)); if (k && k < 32 && ok(cams)) if (const u32 c = ld32(P(cams + k * 4 - 4)); ok(c)) { for (int a = 0; a < 3; a++) e[a] = f(c + 176 + a * 4); rx = f(c + 128); ry = f(c + 132); }
    }
    if (!found) return nobody(); if (world != was_world) { if (was_world) epoch++; was_world = world; } std::lock_guard g(lock); others = std::move(all); me = mine; memcpy(ear, e, sizeof ear); const float l = sqrtf(rx * rx + ry * ry); ear_x = l > .01f ? rx / l : 1; ear_y = l > .01f ? ry / l : 0; seen = ms();
}
// ---- sending
namespace { // no other file has anything to do with them, nor with their names
struct Encoder { OpusEncoder* e; Encoder() { int bad; e = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &bad); if (e) { opus_encoder_ctl(e, OPUS_SET_BITRATE(24000)); opus_encoder_ctl(e, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE)); opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(1)); opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(5)); } } ~Encoder() { if (e) opus_encoder_destroy(e); } };
}
static std::vector<PeerWho> receivers(bool radio, int side, u32 in) { // of what was said on that side in that match
    std::vector<std::pair<float, const Who*>> c; std::lock_guard g(lock); if (!match() || !me.has_place || me.side != side || epoch != in) return {};
    for (auto& w : others) { if (!peers_can(w.number, radio ? "radio" : "voice", radio ? RADIO : VOICE) || w.name.empty()) continue; if (radio) { if (together(w, me)) c.push_back({ 0.f, &w }); continue; } if (!w.has_place) continue; const float d = sqrtf((w.x - me.x) * (w.x - me.x) + (w.y - me.y) * (w.y - me.y) + (w.z - me.z) * (w.z - me.z)); if (d < FAR_AWAY) c.push_back({ d, &w }); }
    std::sort(c.begin(), c.end()); if (!radio && c.size() > NEAREST) c.resize(NEAREST); std::vector<PeerWho> r; for (auto& [d, w] : c) r.push_back({ w->number, w->name }); return r; }
static std::atomic<u32> sent_packets, got_packets, lost_packets, late_packets, talked; static std::atomic<int> talking{ 0 };                       // 1 to those near, 2 on the radio
static bool pass_on(const std::vector<PeerWho>& to, u8 kind, u16 number, const u8* d, int n) { std::string m(SOUND.data(), 4); m += (char)kind; m += (char)(number >> 8); m += (char)number; m += (char)STRANGE; m += (char)(me_number() >> 8); m += (char)me_number(); m.append((const char*)d, (size_t)n); return peers_pass(to, m); }
enum { NOBODY = 0, NEAR_BY = 1, BY_RADIO = 2 };                         // for whom a piece of sound is
namespace { // Some drivers' clocks are wrong: then it is as if there were none. How late the sound comes says nothing about that, it can really be that late. But nothing can be from the time to come, nor from before the microphone was opened
struct MicClock { double opened = 0, said = -1, late = -1, good = 0, asked = 0, faults = 0; bool fits = false, wrong = false; void open(double now) { *this = {}; opened = asked = now; }
    // One that does not fit counts for its own piece only. The clock is left alone for good if the first one does not fit already, or if it goes on: a second of it, and ten that fit make up for one that does not
    // The answer: when the last of it was said. Below 0: nobody knows, but it came that late the last time, so it may be that old (see Air::take)
    double ask(double spoken, size_t values, double now) {
        if (spoken >= 0 && spoken != said && !wrong) { said = spoken; const double step = std::clamp(now - asked, 0., 100.); asked = now; fits = spoken <= now + 20 && spoken - (double)values / 48 >= opened - 100;
            if (fits) { late = std::max(0., now - spoken); good = now; faults = std::max(0., faults - step / 10); } else if (late < 0 || (faults += step) > 1000) { wrong = true; kz_log("voice: the microphone's clock is %.0f ms off, so it is not used", spoken - now); } }
        if (spoken >= 0 && fits && !wrong) return std::min(spoken, now); return -std::max(1., now - good > 5000 ? std::min(late, 500.) : late); } }; // what was five seconds ago is no reason to wait for longer than half a second
struct Air { // what goes out. One thread
    std::unique_ptr<VoiceGate> gate; struct Piece { int whom = NOBODY; double since = -1; }; std::array<Piece, VoiceGate::AHEAD * VoiceGate::STEP / FRAME> late{}; int whom = NOBODY, on_air = NOBODY; u64 since = 0, sure = 0, asked = 0; /* since: nobody but `whom` was meant from then on, for certain; sure: since then somebody has looked all the time */ bool was_up = true, held = false, cut = false; int side = -1; u32 in = 0; int open = NOBODY; /* who was told that the key is down */ u16 number = 0; std::vector<PeerWho> to; bool good = false; int quiet_for = 0; std::atomic<int> shows{ 0 }; std::atomic<u64> sent_at{ 0 }, came{ 0 }; /* when the last packet went out, and the last piece came from the microphone */ // the sign: what goes out, and whether there is a way to anybody
    static Encoder& enc() { static Encoder e; return e; }
    void send(const float* x, u8 kind) { u8 d[PACKET]; const int n = opus_encode_float(enc().e, x, FRAME, d, sizeof d); number++; good = n > 0 && !to.empty() && pass_on(to, kind, number, d, n); if (good) sent_packets++, sent_at = ms(); }
    void end(bool pause = false) { // those who heard the last piece get silence, marked as the end; and the encoder forgets, because each packet also holds a copy of the piece before it
        if (on_air || (open && !pause)) silence((u8)((open == BY_RADIO ? RADIO_VOICE : NEAR_VOICE) | LAST | (pause ? HELD : 0))); on_air = NOBODY; if (!pause) open = NOBODY; }
    void silence(u8 kind) { static const float none[FRAME]{}; opus_encoder_ctl(enc().e, OPUS_RESET_STATE); send(none, kind); opus_encoder_ctl(enc().e, OPUS_RESET_STATE); }
    void stop() { quiet(); gate.reset(); held = false; talking = 0; } // the microphone closes
    void frame(const float* x, int for_whom, double begun = -1) { came = ms(); piece(x, for_whom, begun); shows = !open ? 0 : good ? open : open | rsx::OWN_ALONE; }
    void piece(const float* x, int for_whom, double begun) { // 20 ms from the microphone, for whom they are, and when they began at the earliest. What leaves the gate is as old as the gate is slow, and goes to those for whom it was when it was spoken
        if (!enc().e) return; if (!gate) gate = std::make_unique<VoiceGate>(); float y[FRAME], sound = 0; for (int k = 0; k < FRAME; k += VoiceGate::STEP) sound = std::max(sound, (*gate)(x + k, y + k)); // also when it is for nobody: it learns the room
        int now = late[0].whom; for (size_t i = 0; i + 1 < late.size(); i++) late[i] = late[i + 1]; late.back() = { for_whom, begun };
        held = now; talking = now; if (now) talked++; if ((on_air && (now != on_air || sound <= 0)) || (open && now != open)) end(now && now == open);
        if (now && !open) { open = now; to = receivers(now == BY_RADIO, side, in); if (sound <= 0) silence((u8)((now == BY_RADIO ? RADIO_VOICE : NEAR_VOICE) | LAST | HELD)); quiet_for = 0; } if (!now) return; if (sound <= 0) { if (++quiet_for % 5) return; to = receivers(now == BY_RADIO, side, in); if (to.empty() || !peers_pass(to, "")) good = false; else if (!good || quiet_for % 25 == 0) silence((u8)((now == BY_RADIO ? RADIO_VOICE : NEAR_VOICE) | LAST | HELD)); return; } quiet_for = 0; // between the words: is there still somebody? And twice a second, and to who has just come near, that the key is down. The others take it for let go after three seconds without; and the sign goes by what was sent
        to = receivers(now == BY_RADIO, side, in); send(y, now == BY_RADIO ? RADIO_VOICE : NEAR_VOICE); on_air = now; }
    void quiet() { if (enc().e) end(); shows = 0; late.fill({}); whom = NOBODY; asked = 0; }
    // For whom the key is, after a look at the player. What is still on its way through the gate was said to the old side, or in the match before, or before the shot: it goes to nobody
    int look(int for_whom) {
        bool up; int s; { std::lock_guard g(lock); up = me.up; s = me.side; } const u32 e = epoch; if (s != side || e != in) { if (in) quiet(); side = s; in = e; }
        if (was_up && !up && (for_whom || held)) cut = true, quiet(); was_up = up; if (up || !for_whom) cut = false; return cut ? (int)NOBODY : for_whom; } // shot: the voice breaks off. Who lies wounded can press again and call; after a respawn a held key goes on
    // All that has come. The buttons are looked at every few milliseconds, and sound comes later than it was spoken, sometimes much later. So a piece is for somebody only if the button was certainly held already when the piece began:
    // spoken says when that was, if the system does (Windows). Nothing counts as younger than EARLY, whatever it says; where it says nothing (Linux), sound can be as old as UNSURE, or older if it came later than that before (below 0: by how much). If nobody looked for GAP, the button may have been let go meanwhile. held: for so long it was already held when that was first known
    static constexpr u64 EARLY = 40, UNSURE = 150, GAP = 80;
    void take(std::vector<float>& x, int now_whom, u64 now, u64 held_for = 0, double spoken = -1, u64 looked = ~0ull) { // looked: when the button was looked at, if that was before now. What was said later waits in x for the next look
        now_whom = look(now_whom); if (spoken < 0 && !held_for && now_whom != whom) x.clear(); // nobody says when it was: what waited until now was said before the key
        const double last = spoken < 0 ? (double)now - std::max((double)UNSURE, -spoken) : std::min(spoken, (double)now - (double)EARLY), youngest = spoken < 0 ? (double)now : spoken; // when it was said at the earliest, which counts when the key goes down, and at the latest, which counts when it is let go
        if (!asked || now - asked > GAP) { since = sure = now; whom = now_whom; } asked = now;
        if (now_whom != whom) { whom = now_whom; since = std::max(sure, now - std::min(now, held_for)); if (whom) for (Piece& p : late) if (!p.whom && p.since >= (double)since) p.whom = whom; }
        size_t at = 0; for (; at + FRAME <= x.size(); at += FRAME) { const double begun = last - (double)(x.size() - at) / 48; if (youngest - (double)(x.size() - at - FRAME) / 48 > (double)looked) break; frame(&x[at], begun >= (double)since ? whom : NOBODY, begun); } x.erase(x.begin(), x.begin() + (ptrdiff_t)at); if (x.size() > 48000) x.erase(x.begin(), x.end() - 24000); }
}; }
static Air air;

// What this player sees and hears of the own microphone: which key is held, as a sign, and whether anybody gets it. And on the radio the same tone as the others hear, when the key goes down and up. It goes to this player's speakers only
static std::atomic<int> own{ 0 }; static std::atomic<bool> own_radio{ false }; static std::atomic<u64> own_at{ 0 }; // rsx::OWN_MIC ..; the microphone's thread, and when it last said so: it can wait two seconds for a microphone
static bool own_fresh() { return ms() - own_at < 250; }
static u64 last_tone = 0; static bool own_open = false; // the radio is one channel, for the own voice as for the others': who joins in or leaves while somebody is on it makes no tone. Both under `hearing`
static float own_tone(std::vector<float>& mix, int frames, u64 t, bool busy) { // the sound thread; busy: somebody else is on the radio. How loud it was
    static VoiceKey key; static bool was = false, heard = false; static u64 opened = 0, since = 0; static u32 in = 0; const bool down = own_radio && own_fresh(); if (in != epoch) in = epoch, key = {}, was = down, heard = false; own_open = down; // another match, or voice was off
    if (down != was) { was = down; if (down) { since = t; heard = busy || t - opened > 1000; if (heard && !busy) opened = last_tone = t, key.click(true); } else if (heard && !busy && t - since > 300) last_tone = t, key.click(false); } // pressed again and again: once a second, and never two at a time
    float top = 0; const float loud = radios ? .45f * LOUD * (float)volume / 100 : 0; for (int k = 0; k < frames && key.at < key.tone; k++) { const float y = key(false, 0) * loud; mix[(size_t)k * 2] += y; mix[(size_t)k * 2 + 1] += y; top = std::max(top, fabsf(y)); } return top; }

// ---- hearing
namespace { // no other file has anything to do with them, nor with their names
struct Speaker { // one person in one match, so never the next one with the same number
    std::string name; int program = 0; u32 in = 0; // who, and which run of their program
    OpusDecoder* dec = nullptr; std::map<u16, std::string> wait; u16 next = 0; bool playing = false; u64 first = 0, last = 0; int filled = 0, at = FRAME, credit = 60; u64 credited = 0; u8 kind = 0; float pcm[FRAME]{}, left = 0, right = 0, far_radio = 0; bool held = false, was_held = false, on_radio = false, no_end = false; u64 told = 0, since = 0, last_click = 0; // held: their key is down, as was told then; on_radio: and it is heard as a radio
    VoiceHelghast helmet; VoiceIsaClose close; VoiceRadio radio; VoiceHelghastRadio hgh_radio; VoiceKey key; ~Speaker() { if (dec) opus_decoder_destroy(dec); } };
}
static std::mutex hearing; static std::map<int, std::unique_ptr<Speaker>> speakers; 
// MUTE PLAYERS, a page in the pause menu of an online match (port_menu.cpp): whose voice this player does not hear. By name, as numbers are given anew in each match, and kept in userdata/voice_muted.txt, one name in a line. The one who is muted is not told.
// The rows stand still while the page is open: a name that leaves keeps its row, so nobody else is muted in its place. Who was heard last stands first. All of it under `lock`
static std::set<std::string> muted; static std::map<std::string, u64> heard_at; static std::vector<std::string> rows;
static std::filesystem::path muted_file() { return fs_user_root() / "voice_muted.txt"; }
static void muted_read() { std::ifstream in(muted_file()); std::string l; std::lock_guard g(lock); while (muted.size() < 1000 && std::getline(in, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty() && l.size() <= 40) muted.insert(l); } }
static std::mutex muted_writes; // one at a time, and never under `lock`: the sound thread needs that every 5 ms, and a disk can take long
static void muted_write(const std::set<std::string>& names) { // under muted_writes
    std::error_code bad; auto f = muted_file(), t = f; t += ".tmp"; { std::ofstream o(t, std::ios::trunc); for (auto& n : names) if (std::none_of(n.begin(), n.end(), [](char c) { return (u8)c < 32; })) o << n << "\n"; if (!o.flush()) { kz_log("voice: who is muted cannot be kept: userdata cannot be written"); return; } }
    std::filesystem::rename(t, f, bad); if (bad) kz_log("voice: who is muted cannot be kept: userdata cannot be written"); }
bool voice_rows_can() { return hear || used ? net_online() || bots_speak : false; }
void voice_rows_open() {
    std::vector<Who> all; { std::lock_guard g(lock); all = others; } std::erase_if(all, [](const Who& w) { return w.name.empty() || !(bots_speak || peers_can(w.number, "voice", VOICE)); }); std::lock_guard g(lock);
    rows.clear(); for (auto& w : all) if (std::find(rows.begin(), rows.end(), w.name) == rows.end()) rows.push_back(w.name); if (bots_speak) for (int i = 1, n = atoi(getenv("KZ_VOICE_BOTS")); i < n; i++) rows.push_back("Tester" + std::to_string(i));
    std::erase_if(heard_at, [](auto& h) { return std::find(rows.begin(), rows.end(), h.first) == rows.end(); });
    std::stable_sort(rows.begin(), rows.end(), [](auto& a, auto& b) { auto at = [](const std::string& n) { const auto i = heard_at.find(n); return i == heard_at.end() ? 0 : i->second; }; const u64 x = at(a), y = at(b); return x != y ? x > y : a < b; }); if (rows.size() > VOICE_ROWS) rows.resize(VOICE_ROWS); }
std::string voice_row(int r, bool state) { // the name, or whether it is muted; " " nobody
    std::lock_guard g(lock); if (r == 0 && rows.empty() && !state) return tr(hear ? "NOBODY ELSE WITH VOICE CHAT" : "VOICE CHAT IS OFF"); if (r < 0 || r >= (int)rows.size()) return " "; return !state ? rows[(size_t)r] : tr(muted.contains(rows[(size_t)r]) ? "MUTED" : "NOT MUTED"); }
void voice_row_press(int r) {
    const std::lock_guard one(muted_writes); bool undone; std::vector<int> quiet; std::set<std::string> names; { std::lock_guard g(lock); if (r < 0 || r >= (int)rows.size()) return; const std::string& n = rows[(size_t)r]; const bool was = muted.erase(n); if (!was) { muted.insert(n); for (auto& w : others) if (w.name == n) quiet.push_back(w.number); } undone = was; names = muted; }
    { std::lock_guard g(hearing); for (int k : quiet) speakers.erase(k); } /* at once, not after what has come already */ kz_log("voice: a player is %s, %zu in all", undone ? "heard again" : "muted", names.size()); muted_write(names); }
static void voice_heard(const PeerWho& who, const u8* d, int n) { const int from = who.player;                     // {kind, u16 number, Opus}: from anybody in the match, so nothing in it is trusted
    const u32 now_in = epoch; if (!hear || n <= BEFORE_OPUS || n > BEFORE_OPUS + PACKET + 40 || d[3] != STRANGE) return; const int their = d[4] << 8 | d[5]; { std::lock_guard g(lock); const Who* w = nullptr; for (auto& o : others) if (o.number == from && o.name == who.name) w = &o; if (!w || w->name.empty() || !match() || !peers_can(from, "voice", VOICE) || !peers_can(from, "me", their)) return; if (heard_at.size() < 64 || heard_at.contains(w->name)) heard_at[w->name] = ms(); if (muted.contains(w->name)) return; }
    const u8 kind = d[0]; const u16 number = (u16)(d[1] << 8 | d[2]); d += BEFORE_OPUS; n -= BEFORE_OPUS; if (opus_packet_get_nb_samples(d, n, 48000) != FRAME || opus_packet_get_nb_channels(d) != 1) return;
    std::lock_guard g(hearing); { std::lock_guard g2(lock); if (!hear || epoch != now_in || muted.contains(who.name)) return; } // muted or switched off in this very moment: who does that looks through the queues after us
    auto& s = speakers[from]; if (s && (s->name != who.name || s->program != their || s->in != now_in)) s.reset(); if (!s) { if (speakers.size() > SPEAKERS) { speakers.erase(from); return; } s = std::make_unique<Speaker>(); s->name = who.name; s->program = their; s->in = now_in; static unsigned dice = 1; s->key.dice = dice += 0x9E3779B9u; /* each radio hisses for itself: the same noise from several would add up */ int bad; s->dec = opus_decoder_create(48000, 1, &bad); }
    if (!s->dec) return; const u64 t = ms(); if (t - s->credited >= 1000) { s->credited = t; s->credit = 60; } if (s->credit-- <= 0) return; // 60 packets a second at most
    if (s->playing && (s16)(number - s->next) < 0) { late_packets++; return; } if (s->wait.size() >= 16) s->wait.clear(); if (s->wait.empty() && !s->playing) s->first = t;
    s->wait[number] = std::string(1, (char)kind) + std::string((const char*)d, (size_t)n); s->last = t; got_packets++;
}
static bool next_frame(Speaker& s) {                                    // 20 ms more, or false: silence
    if (!s.playing) { if (s.wait.empty() || (ms() - s.first < 60 && s.wait.size() < 4)) return false; s.playing = true; s.next = s.wait.begin()->first; for (auto& [k, v] : s.wait) if ((s16)(k - s.next) < 0) s.next = k; s.filled = 0; }
    if (s.wait.size() > 7) { // more than 140 ms wait: the oldest go, and it goes on with what is there, however far that is
        const auto oldest = [&] { return std::min_element(s.wait.begin(), s.wait.end(), [&](auto& a, auto& b) { return (s16)(a.first - s.next) < (s16)(b.first - s.next); }); }; while (s.wait.size() > 7) s.wait.erase(oldest()); s.next = oldest()->first; }
    auto i = s.wait.find(s.next); int n = -1;
    if (i != s.wait.end()) { const std::string p = std::move(i->second); s.wait.erase(i); s.kind = (u8)p[0]; s.held = !(s.kind & LAST) || s.kind & HELD; s.told = ms(); s.next++; s.filled = 0; n = opus_decode_float(s.dec, (const u8*)p.data() + 1, (int)p.size() - 1, s.pcm, FRAME, 0); if (s.kind & LAST) { s.playing = false; if (!s.wait.empty()) s.first = ms(); } }
    else { auto after = s.wait.find((u16)(s.next + 1)); lost_packets += !s.wait.empty(); if (after != s.wait.end()) n = opus_decode_float(s.dec, (const u8*)after->second.data() + 1, (int)after->second.size() - 1, s.pcm, FRAME, 1); else if (s.filled < 4) n = opus_decode_float(s.dec, nullptr, 0, s.pcm, FRAME, 0); s.next++; if (++s.filled > 4) { s.playing = false; if (!s.wait.empty()) s.first = ms(); return false; } }
    if (n != FRAME) memset(s.pcm, 0, sizeof s.pcm); return true; }
// The clicks: only where somebody begins or ends as a radio, not where one who speaks crosses the 16 m. A channel that is in use does not click again for the next one, a start clicks once in two seconds, and then its end does not either, nor that of a very short one
static void key_moved(Speaker& s, bool as_radio, u64 t) {
    bool busy = own_open; for (auto& [k, o] : speakers) busy |= o.get() != &s && o->on_radio; s.was_held = s.held; const bool may = as_radio && !busy && t - last_tone > 400;
    if (s.held) { s.far_radio = as_radio ? 1.f : 0.f; s.since = t; const bool now = may && t - s.last_click > 2000; s.no_end = as_radio && !busy && !now; if (!now) return; } else if (!may || s.no_end || t - s.since < 500) return;
    s.key.click(s.held); s.last_click = last_tone = t; }
void voice_mix(float* bus, int frames) {
    static FILE* const dump = [] { const char* e = getenv("KZ_VOICE_DUMP"); return e ? fopen(e, "wb") : nullptr; }(); static std::vector<float> mix; if (!hear && !dump) return; mix.assign((size_t)frames * 2, 0.f);
    if (hear) {
        std::vector<Who> all; Who mine; float e[3], rx, ry; { std::lock_guard g(lock); if (match()) all = others; mine = me; memcpy(e, ear, sizeof e); rx = ear_x; ry = ear_y; } for (auto& w : all) w.key = peers_can(w.number, "key", 1); // before `hearing` is locked
        std::lock_guard g(hearing); const u64 t = ms(); int radio_n = 0; for (auto& [k, s] : speakers) radio_n += s->on_radio; const float share = 1 / sqrtf((float)std::max(1, radio_n)); /* all their static together is as loud as one's */ static VoiceCrowd crowd; float one = 0; /* the loudest of them */ int heard_n = 0; const float slow = 1.f / (.05f * 48000 / 3);
        for (auto i = speakers.begin(); i != speakers.end();) {
            Speaker& s = *i->second; const Who* w = nullptr; for (auto& o : all) if (o.number == i->first) w = &o; if (s.in != epoch || (w && w->name != s.name) || t - s.last > 5000 || (!w && t - s.last > 300)) { i = speakers.erase(i); continue; } i++;
            const bool keys = w && w->key; if (!keys || (s.held && !s.playing && t - s.told > 3000)) s.held = false; // a long silence, or the end was lost
            float l = 0, r = 0, far_radio = 0; bool distant = false; /* a radio because it is far away */ const bool same = w && together(*w, mine);
            if (w && s.kind & RADIO_VOICE) { if (same) l = r = .45f, far_radio = 1; }
            else if (w && w->has_place) { const float x = w->x - e[0], y = w->y - e[1], z = w->z - e[2], d = sqrtf(x * x + y * y + z * z), flat = sqrtf(x * x + y * y), k = std::min(1.f, std::max(0.f, (d - FULL) / (FAR_AWAY - FULL)));
                float v = d <= FULL ? 1.f : FULL / d * (1 - k * k), p = flat > .05f ? (x * rx + y * ry) / flat * .85f * std::min(1.f, flat / 1.5f) : 0; if (y * rx - x * ry < 0) v *= .85f; // to the right 1, to the left -1; behind a little quieter
                if (radios && same && w->side == Who::ISA && d > RADIO_FROM && d < FAR_AWAY) { const float q = (d - RADIO_FROM) / (FAR_AWAY - RADIO_FROM); v = std::max(v, .3f * (1 - q * q)); far_radio = 1; distant = true; p *= .5f; }
                l = v * sqrtf((1 - p) / 2) * 1.4142f; r = v * sqrtf((1 + p) / 2) * 1.4142f; }
            const float loud = LOUD * (float)volume / 100; l *= loud; r *= loud; const bool hgh = w && w->side == Who::HGH; float top = 0; // the filters keep what they were doing: they run on through silence
            for (int k = 0; k < frames; k++) {
                if (s.at >= FRAME) { if (!next_frame(s)) memset(s.pcm, 0, sizeof s.pcm); if (!keys) s.held = false; const bool as_radio = s.kind & RADIO_VOICE ? same : distant; if (s.held != s.was_held) key_moved(s, as_radio, t); s.on_radio = s.held && as_radio; s.at = 0; } const float x = s.pcm[s.at++];
                s.left += (l - s.left) * slow; s.right += (r - s.right) * slow; s.far_radio += (far_radio - s.far_radio) * 1.f / 8000; // the radio fades in over half a second, as in the game
                float y = !masks ? x : hgh ? s.helmet(x) : s.close(x); if (const float q = !radios ? 0.f : s.kind & RADIO_VOICE ? 1.f : s.far_radio; q > .001f) y = y * (1 - q) + ((hgh && masks ? s.hgh_radio(s.helmet.deep) : s.radio(x)) + s.key(s.held, share)) * q;
                mix[(size_t)k * 2] += y * s.left; mix[(size_t)k * 2 + 1] += y * s.right; top = std::max(top, fabsf(y) * std::max(s.left, s.right)); }
            one = std::max(one, top); heard_n += top > .002f;
        }
        one = std::max(one, own_tone(mix, frames, t, radio_n > 0)); crowd(mix.data(), frames, one, heard_n < 2); for (int k = 0; k < frames; k++) { bus[k * 8] += mix[(size_t)k * 2]; bus[k * 8 + 1] += mix[(size_t)k * 2 + 1]; }
    }
    if (dump) { static LARGE_INTEGER q; if (!q.QuadPart) { QueryPerformanceCounter(&q); LARGE_INTEGER h; QueryPerformanceFrequency(&h); kz_log("voice: the dump begins at %lld", q.QuadPart / h.QuadPart * 1000000 + q.QuadPart % h.QuadPart * 1000000 / h.QuadPart); } fwrite(mix.data(), 4, mix.size(), dump); }
    if (say) { static u64 at; if (ms() - at > 5000) { at = ms(); std::vector<Who> all; Who me_; { std::lock_guard g(lock); all = others; me_ = me; } for (auto& w : all) kz_log("voice: player %d voice %d side %s at %.1f %.1f, this one %d at %.1f %.1f", w.number, (int)peers_can(w.number, "voice", VOICE), w.side == Who::HGH ? "HGH" : w.side == Who::ISA ? "ISA" : "none", w.x, w.y, me_.number, me_.x, me_.y); kz_log("voice: on %d, %zu others, talking %d, sent %u, got %u, missing %u, late %u", (int)on, all.size(), (int)talking, sent_packets.load(), got_packets.load(), lost_packets.load(), late_packets.load()); } }
}

static rsx::Voices shown() { // on the screen: the own microphone, and who of the own side is heard. Not the enemies': a voice behind a wall is enough
    rsx::Voices r; if (!hear) return r; r.own = own_fresh() ? own.load() : 0;
    std::vector<int> n; { std::lock_guard g(hearing); for (auto& [k, s] : speakers) if (s->playing && s->left + s->right > .02f) n.push_back(k); } std::lock_guard g(lock);
    for (auto& w : others) if (together(w, me) && r.names.size() < 5) for (int k : n) if (k == w.number) { std::wstring s(w.name.size(), L'?'); const int c = MultiByteToWideChar(CP_UTF8, 0, w.name.data(), (int)w.name.size(), s.data(), (int)s.size()); s.resize((size_t)std::max(0, c)); r.names.push_back(s); }
    return r; }

// ---- the microphone
static VoiceSettings chosen;                                             // userdata/voice.txt; the microphone's thread
static void offer() { peers_offer("voice", VOICE, hear); peers_offer("radio", RADIO, hear); peers_offer("mic", 1, on); peers_offer("key", 1, hear); if (hear) peers_offer("me", me_number(), true); } // the last one stays: with it the others know which greeting of ours is the newer one
static void take(VoiceSettings::State s) { on = s == VoiceSettings::ON; if (on) used = true; hear = s != VoiceSettings::OFF; if (!hear) epoch++; /* nothing of now is heard when it is switched on again. In this order: voice_heard looks at both */ rsx::voices_shown = hear ? shown : nullptr; }
// One line in the log when a match ends (or its next round is loaded, or the program ends): enough to see afterwards why somebody was not heard. No names, no addresses
static std::mutex tally_lock; static bool counting = false; static size_t most, most_hear, most_mic; static u32 opened; static u64 last_in;
static void tell_match() { // under tally_lock
    if (!counting) return; counting = false; kz_log("voice: match over. Here: %s, microphone opened %u times, talked %u s; packets sent %u, received %u, missing %u, late %u. Other players: %zu at most, %zu could hear, %zu had the microphone on", on ? "microphone on" : hear ? "only hearing" : "voice off", opened, talked / 50, sent_packets.load(), got_packets.load(), lost_packets.load(), late_packets.load(), most, most_hear, most_mic); }
static void tally(bool in) {
    std::vector<int> n; if (in) { std::lock_guard g(lock); for (auto& w : others) n.push_back(w.number); } size_t h = 0, m = 0; for (int k : n) h += peers_can(k, "voice", VOICE), m += peers_can(k, "mic", 1); std::lock_guard g(tally_lock);
    if (in) { if (!counting) { counting = true; most = most_hear = most_mic = 0; opened = 0; sent_packets = got_packets = lost_packets = late_packets = talked = 0; } last_in = ms(); most = std::max(most, n.size()); most_hear = std::max(most_hear, h); most_mic = std::max(most_mic, m); } else if (counting && ms() - last_in > 4000) tell_match(); }
void voice_over() { std::lock_guard g(tally_lock); tell_match(); }
static std::string key_for(int act) { const int k = kbm_binding(act); return k ? kbm_key_name(k) : "(" + std::string(tr("NO KEY")) + ")"; } // as it is printed on this player's keyboard: Y is Z on a German one
static std::string filled(std::string s, const char* mark, const std::string& what) { if (const size_t i = s.find(mark); i != s.npos) s.replace(i, strlen(mark), what); return s; }
static std::string then(const std::string& a, const std::string& b) { const int l = text_lang(); return a + (l == LANG_JA || l == LANG_ZH ? "\u3002" : ". ") + b; } // two sentences
// What the player reads about the buttons, for the device used last
static std::string words(int what) { // 0 it is on, 1 it is off, 2 a voice button was pressed while the microphone is closed
    const bool keys = kbm_active(), back = !keys && pad_back_wanted && pad_prompts() == 3; const std::string f7 = keys && kbm_voice_f7() ? kbm_key_name(0x41) : "", both = tr("HOLD L4 AND R4 FOR A SECOND");
    std::string s = what == 0 ? then(tr("VOICE CHAT IS ON"), keys || back ? filled(filled(tr("HOLD {TALK} TO TALK TO EVERYBODY NEAR YOU, {RADIO} FOR THE RADIO"), "{TALK}", keys ? key_for(A_TALK) : "R4"), "{RADIO}", keys ? key_for(A_RADIO) : "L4") : tr("HOLD THE D-PAD UP TO TALK TO EVERYBODY NEAR YOU"))
        : what == 1 ? then(tr("VOICE CHAT IS OFF"), tr("YOU DO NOT HEAR THE OTHERS EITHER")) : tr("YOUR MICROPHONE IS OFF");
    if (what == 2) return then(s, back ? both + ": " + tr("SWITCH ON") : f7.empty() ? tr("SWITCH IT ON IN THE LAUNCHER: ONLINE, MORE, VOICE CHAT") : filled(tr("PRESS {KEY} TO SWITCH IT ON AND TALK"), "{KEY}", f7));
    return back || !f7.empty() ? then(s, (back ? both : f7) + ": " + tr(what == 0 ? "SWITCH OFF" : "SWITCH ON")) : s; }
static void turn() { // it holds for this match at once, whether it can be kept or not
    const VoiceSettings::State to = on ? VoiceSettings::OFF : VoiceSettings::ON; chosen.state = to; chosen.used = true; take(to); if (!on) air.stop(); /* before the file, which can take a moment */ offer(); kz_log("voice: %s", on ? "on" : "off");
    const bool kept = voice_settings_change(fs_user_root(), [&](VoiceSettings& s) { s.state = to; s.used = true; }); rsx::notice_online((kept ? words(!on) : then(tr(on ? "VOICE CHAT IS ON" : "VOICE CHAT IS OFF"), tr("ONLY THIS TIME: THE USERDATA FOLDER CANNOT BE WRITTEN"))).c_str()); }
static std::atomic<u32> switches{ 0 };
static void microphone_main() {
    VoiceBack back; unsigned rises[16]{}, was_back = 0, spent = 0, away = 0; std::vector<u32> pressed(KEY_COUNT); VoiceBack::Out b;
    struct Key { int key = 0; u32 n = 0; } keys[2]; u32 plays = 0; bool was_may = false, up_spent = false; // a key that was down before the player could talk (a menu, another window) is over until it is pressed anew, as a controller's button is. Not when only the game stands still for a moment
    MicSource mic; MicClock clock; double spoken = -1; std::vector<float> x; voice_buttons = true; u64 again = 0; std::string was; int told = -1; u32 key = 0; const bool always = speaks_alone();
    for (bool in = false;;) {
        Sleep(in ? 5 : 20); if (const u32 k = switches; k != key) { const bool odd = (k - key) & 1; key = k; if (odd) turn(); } // pressed twice while this thread was busy: as it was
        bool with, body, up_now; { std::lock_guard g(lock); in = match(); with = in && !others.empty(); body = me.has_place; up_now = me.up; } static bool was_up = false; static u64 shot_at = 0; const bool shot = was_up && !up_now; was_up = up_now; if (shot) shot_at = ms(); const bool front = testing() || kbm_front(), may = front && kbm_listening(); /* alone: in a match all the same, or offline */ const bool there = with || (in && online); voice_takes_up = there && on && body && may && pad_up_free() && ms() - shot_at > 150; /* also what is down and does not count yet ends with the shot */ // may: this window is in front, and the game takes the player's controls, no menu
        const u64 looked = voice_pad_ms(); const u32 play = kbm_plays(); const bool anew = play != plays; plays = play; /* a menu came and went since the last look */ bool key_down[2]; for (int i = 0; i < 2; i++) { const int act = i ? A_RADIO : A_TALK, k = kbm_binding(act); const u32 n = kbm_presses(k); if (!in || !front || anew || kbm_menu() || k != keys[i].key) keys[i] = { k, n }; key_down[i] = may && n != keys[i].n && kbm_holds(act); }
        bool up = voice_up_held.ask(voice_pad_ms()); if (!may || anew || shot) up_spent |= up; up_spent &= up; up &= !up_spent; /* the d-pad's: the same */
        if ((was_may && !may) || anew) air.quiet(); was_may = may; // also what is still on its way through the gate
        pad_back_wanted = in && chosen.used; if (pad_back_wanted) { // the Deck's back buttons, and what goes down at the same time
            const u64 t = ms(); for (int i = 0; i < 16; i++) if (const unsigned n = pad_rises[i]; n != rises[i]) { rises[i] = n; back.rose(i, t); } for (int k = 1; k < KEY_COUNT; k++) if (const u32 n = kbm_presses(k); n != pressed[(size_t)k]) { pressed[(size_t)k] = n; back.rose(100 + k, t); }
            const unsigned now = pad_back.ask(voice_pad_ms()); if (now & ~was_back) kbm_pad_used(); was_back = now; if (!may || anew || shot) spent |= now; spent &= now; /* held into a menu: over until it is let go */ if (!front) away |= now; away &= now; b = back.tick(front ? now & ~away : 0, t); if (b.held & (int)spent) b.held = 0; if (b.toggled) turn(); if (b.taken) { kz_log("voice: Steam uses %s for something else", b.taken == 1 ? "R4" : "L4"); rsx::notice_online(filled(tr("STEAM USES {KEY} FOR SOMETHING ELSE: NOT FOR VOICE CHAT"), "{KEY}", b.taken == 1 ? "R4" : "L4").c_str()); }
        } else b = {};
        const int hand = always ? NEAR_BY : key_down[1] ? BY_RADIO : key_down[0] ? NEAR_BY : NOBODY, pad = b.held == 2 ? BY_RADIO : b.held == 1 || up ? NEAR_BY : NOBODY, pressed_for = !on || !there || b.both ? NOBODY : hand ? hand : pad;
        static u64 since = 0; if (!pressed_for) since = 0; else if (!since) since = ms(); static u64 held_last = 0; if (pressed_for) held_last = ms(); static int was_for = NOBODY; static u64 other_key = 0; if (pressed_for != was_for) was_for = pressed_for, other_key = ms(); int goes = air.shows; if (goes && (ms() - air.sent_at > 700 || ms() - air.came > 300)) goes |= rsx::OWN_ALONE; /* the microphone gives nothing any more. Between the words there is a packet only every 500 ms */ if (goes && pressed_for && (goes & ~rsx::OWN_ALONE) != pressed_for && ms() - other_key > 300) goes = pressed_for | rsx::OWN_ALONE; /* from T to Y, and nothing has come since */ if (!pressed_for && ms() - held_last > 200) goes = 0; if (goes) own = goes; else own = pressed_for && (!with || !on || ms() - since > 300) ? pressed_for | rsx::OWN_ALONE : 0; /* what is pressed is on its way after a moment, or nothing goes out at all */ own_radio = pressed_for == BY_RADIO && !air.cut; own_at = ms(); // cut: shot
        static u64 last_with; const bool really = with; if (with) last_with = ms(); with = last_with && ms() - last_with < 4000; // while a match loads the others are gone for up to two seconds: one that is open stays open, but none is opened
        static bool was_in = false; if (static u64 at; in != was_in || ms() - at > 250) { was_in = in; at = ms(); tally(in); } // at once when a match begins: before the microphone is opened, which is counted
        if (with && !on && (kbm_holds(A_TALK) || kbm_holds(A_RADIO) || b.held)) if (static u64 said; !said || ms() - said > 180000) { said = ms(); kz_log("voice: a voice key was pressed while the microphone is off"); rsx::notice_online(words(2).c_str()); } // not at every press: again after three minutes at the earliest
        if (static bool said = false; body && with && on && !said && kbm_listening()) { said = true; rsx::notice_online(words(0).c_str()); } // once: a controller has no key that says so
        if (!with || !on) { air.stop(); if (mic.is_open()) { mic.close(); kz_log("voice: microphone closed"); } x.clear(); again = 0; continue; } // open only during a match, and not while nobody else is there
        if (mic.other() && chosen.mic.empty()) { air.stop(); mic.close(); x.clear(); again = ms() + 200; } // the system's default one is another now
        if (!mic.is_open()) {
            if (!really || ms() < again) continue; clock.open((double)voice_pad_ms()); spoken = -1; const auto f = mic.open(chosen.mic); again = ms() + (f == MicSource::GONE ? 2000 : 5000); if (f != told) { if (f == MicSource::GONE) { kz_log("voice: the chosen microphone is not there: closed until it is"); rsx::notice_online(tr("YOUR MICROPHONE IS GONE: NOBODY HEARS YOU. PLUG IT IN, OR CHOOSE ANOTHER ONE IN THE LAUNCHER")); was.clear(); } const bool back_again = told == MicSource::GONE; told = f; if (back_again && mic.is_open()) was = "?"; if (f == MicSource::REFUSED) rsx::notice_online(tr(mic_system_refused)); if (f == MicSource::NONE) rsx::notice_online(tr("NO MICROPHONE FOUND. YOU STILL HEAR THE OTHERS")); }
            if (!mic.is_open()) continue; { std::lock_guard g(tally_lock); opened++; } kz_log("voice: microphone \"%s\"", mic.now.name.c_str()); if (!was.empty() && was != mic.now.id) rsx::notice_online((tr("MICROPHONE") + (": " + mic.now.name)).c_str()); was = mic.now.id; }
        if (!mic.read(x, &spoken)) { air.stop(); mic.close(); x.clear(); again = ms() + 500; continue; }
        const u64 now = voice_pad_ms(); if (b.both) { air.quiet(); air.take(x, NOBODY, now); continue; } // both back buttons: nothing goes out
        air.take(x, hand ? hand : pad, now, hand ? 0 : b.held ? VoiceBack::JUDGE : VoiceUp::HOLD, clock.ask(spoken, x.size(), (double)now), looked); // a controller's button is known to talk only after 80 or 300 ms: what was said since it went down counts
    }
}
static void begin() { static std::once_flag o; std::call_once(o, [] { std::thread(microphone_main).detach(); }); }
void voice_switch() { if (!getenv("KZ_NET")) return; switches++; begin(); }
void voice_init() {
    if (!getenv("KZ_NET")) return; // no online play (net.cpp)
    chosen = voice_settings_read(fs_user_root()); if (speaks_alone()) chosen.state = VoiceSettings::ON; take(chosen.state); volume = chosen.volume; muted_read(); masks = chosen.masks; radios = chosen.radio;
    used = used || chosen.used; peers_listen(SOUND, voice_heard); offer(); if (hear || used) begin(); // else the first F7 begins it
}
