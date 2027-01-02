// What the other copies in a match can do, so that new things never disturb a copy that does not know them. Two steps:
//  1. The game tells every other copy whether a player has a headset (byte 188 of what it sends of a player, A4610 -> A4CA0). An old copy only asks whether it is 0. Its bit 1 (2 or 3) says "I understand such messages". It is set only once this copy has something to offer.
//  2. Only to those: a greeting with what this copy can do. {GREETING, flags (1: I do not know yet whether you have mine), u16 id of my list, u16 id of the list I have from you (0: none), count, count times {length, name, u16 version}}, high bytes first.
//     It is sent when somebody appears, and again after 0.5, 1, 2 s and then every 4 until the other names its id, then every 10; at once when the other asks. A changed list has the next id. "me" in it is no ability: a number of this run of the program (voice.cpp). Names we do not know are left out.
// WAY of all our messages: as the game's own datagrams of a match, from the same socket to the match server, as its message "for these players of my match" (RT_MSG_CLIENT_APP_LIST: 4, size as u16 low byte first, n, n bytes
// with a bit for each player, what is to be passed on). The server hands it to each as RT_MSG_CLIENT_APP_SINGLE (3, size, u16 sender, ..) and writes the sender itself. They are taken out again before the game sees them.
#include "peers.h"
#include "hle.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
constexpr u32 WORLD = 0xEFCF3C, SEND_PLAYER = 0xA4610, CHANGED = 0x4AA958, HEADSET = 188; constexpr u8 OURS = 2; constexpr int LISTED = 24, NAME = 24;
static u64 ms() { return GetTickCount64(); }
static bool ok(u32 a) { return a >= 0x10000 && a < 0xE0000000 && !(a & 3); }
static PPUFunc*& code(u32 a) { return kz_func_table[(a - kz_text_begin) / 4]; }
using Features = std::map<std::string, std::vector<int>>;
namespace { // no other file has anything to do with them: kbm.cpp has a Way of its own
struct Way { int id; std::string name; };
struct Peer { std::string name; int id = -1; /* the server's number */ bool ours = false; Features can; u16 theirs = 0, has = 0; u64 due = 0, wait = 0, again = 0, second = 0; int in_second = 0; }; // theirs: the id of the list we have from it; has: the id of ours it has
}
static std::mutex lock; static std::map<int, Peer> peers; static Features mine; static u16 my_id = 0;
static std::atomic<bool> offers{ false }; // something has been offered since the program began: from then on the others are greeted, also to say that it is over
constexpr PeerMessage GREETING{ 'k', 'X', 'p', 1 }; static std::vector<std::pair<PeerMessage, void (*)(const PeerWho&, const unsigned char*, int)>> listeners;
void peers_listen(PeerMessage kind, void (*heard)(const PeerWho&, const unsigned char*, int)) { listeners.push_back({ kind, heard }); }
static u16 new_id() { if (!my_id) { std::random_device r; my_id = (u16)r(); } u16 n = (u16)(my_id + 1); return n ? n : (u16)1; } // each one higher than the last, so that an old greeting that comes late is known
void peers_offer(const char* f, int v, bool can) {
    std::lock_guard g(lock); auto& l = mine[f]; const auto i = std::find(l.begin(), l.end(), v); if ((i != l.end()) == can) { if (l.empty()) mine.erase(f); return; } if (can) l.push_back(v), offers = true; else l.erase(i); if (l.empty()) mine.erase(f); my_id = new_id(); for (auto& [n, p] : peers) p.due = 0, p.wait = 500; }
bool peers_can(int n, const char* f, int v) { std::lock_guard g(lock); const auto p = peers.find(n); if (p == peers.end() || !p->second.ours) return false; const auto i = p->second.can.find(f); return i != p->second.can.end() && std::find(i->second.begin(), i->second.end(), v) != i->second.end(); }
// The match server has numbers of its own, in the order in which the players connected. The game's (+84) are in the order in which they had loaded, so a slow PC swaps them. Each player's for the server stands at +20 of the player.
// ways: {the game's number, {the server's, the name}} of the others, made anew every tick. One that is missing or there twice is left out: nothing is sent to such a player, and nothing of theirs is taken
static std::map<int, Way> ways;
bool peers_pass(const std::vector<PeerWho>& to, const std::string& m) {
    if (m.size() > 400) return false; std::vector<int> l; { std::lock_guard g(lock); for (auto& t : to) if (const auto i = ways.find(t.player); i != ways.end() && i->second.name == t.name) l.push_back(i->second.id); } if (l.empty()) return false; if (m.empty()) return net_match_send(m);
    const int top = *std::max_element(l.begin(), l.end()); std::string in((size_t)top / 8 + 2, '\0'); in[0] = (char)(top / 8 + 1); for (int t : l) in[1 + (size_t)t / 8] |= (char)(1 << (t % 8));
    in += m; std::string b(1, (char)4); b += (char)in.size(); b += (char)(in.size() >> 8); return net_match_send(b + in); }
bool peers_own(const char* d, size_t n) { if (n < 5 || d[0] != 4) return false; const size_t at = 4 + (size_t)(u8)d[3]; if (n < at + 4) return false; bool own = !memcmp(d + at, GREETING.data(), 4); for (auto& [kind, heard] : listeners) own |= !memcmp(d + at, kind.data(), 4); return own; }
static void put16(std::string& s, u16 v) { s += (char)(v >> 8); s += (char)v; }
static std::string greeting(const Peer& p) { // under the lock
    std::string s(GREETING.data(), 4); s += (char)(p.has != my_id); put16(s, my_id); put16(s, p.theirs); size_t n = 0; std::string l; for (auto& [f, vs] : mine) for (int v : vs) if (n < LISTED) { n++; l += (char)f.size(); l += f; put16(l, (u16)v); } s += (char)n; return s + l; }
static void greeted(const PeerWho& who, const u8* d, int n) {
    struct Later { int from; std::string s; ~Later() { if (!s.empty()) kz_log("peers: player %d can%s", from, s.c_str()); } } told{ who.player, {} }; // without the lock: the sound thread needs it, and a log is a disk
    if (n < 6) return; std::lock_guard g(lock); const int from = who.player; const auto i = peers.find(from); if (i == peers.end() || i->second.name != who.name) return; Peer& p = i->second; const u64 t = ms(); if (t - p.second >= 1000) { p.second = t; p.in_second = 0; } if (++p.in_second > 10) return;
    Features f; const int count = d[5]; int at = 6; if (count > LISTED) return; for (int k = 0; k < count; k++) { if (at >= n) return; const int l = d[at++]; if (!l || l > NAME || at + l + 2 > n) return; std::string s((const char*)d + at, (size_t)l); at += l; for (char c : s) if (c < 33 || c > 126) return; f[s].push_back(d[at] << 8 | d[at + 1]); at += 2; }
    const u16 id = (u16)(d[1] << 8 | d[2]); if (!id) return;
    if (const auto was = p.can.find("me"), is = f.find("me"); was != p.can.end() && is != f.end() && was->second == is->second && (s16)(id - p.theirs) < 0) return; // the same program said this before what we have from it
    if (id != p.theirs) { for (auto& [k, vs] : f) for (int v : vs) told.s += " " + k + (k == "me" ? "" : ":" + std::to_string(v)); if (told.s.empty()) told.s = " do nothing of ours"; }
    p.ours = true; p.can = std::move(f); p.theirs = id; p.has = (u16)(d[3] << 8 | d[4]); if (d[0] & 1) p.due = 0; } // it asks: an answer at the next tick
bool peers_took(char* b, int& size, bool look) {
    int at = 0, left = size; bool any = false; struct Found { PeerWho from; void (*to)(const PeerWho&, const u8*, int); std::string d; }; std::vector<Found> found; std::map<int, PeerWho> who; { std::lock_guard g(lock); for (auto& [n, w] : ways) who[w.id] = { n, w.name }; }
    while (at + 3 <= left) { const u8* q = (const u8*)b + at; const int len = q[1] | q[2] << 8, all = 3 + (q[0] & 0x80 ? 4 : 0) + len; if (at + all > left) break;
        void (*to)(const PeerWho&, const u8*, int) = nullptr; if (offers && q[0] == 3 && len >= 6) { if (!memcmp(q + 5, GREETING.data(), 4)) to = greeted; for (auto& [kind, heard] : listeners) if (!memcmp(q + 5, kind.data(), 4)) to = heard; }
        if (to) { const auto w = who.find(q[3] | q[4] << 8); found.push_back({ w == who.end() ? PeerWho{ -1, "" } : w->second, to, std::string((const char*)q + 9, (size_t)len - 6) }); memmove(b + at, b + at + all, (size_t)(left - at - all)); left -= all; any = true; } else at += all; }
    if (!any) return false; if (!look || !left) for (auto& x : found) if (x.from.player >= 0) x.to(x.from, (const u8*)x.d.data(), (int)x.d.size()); size = left; return !left; } // only peeked at and something of the game in it too: it comes again
// Another match, or the same one entered again (another world): nobody knows us any more, and we start anew
void peers_tick() {
    if (!offers) return; // nothing of ours was ever switched on
    const u32 world = ld32(P(WORLD)); const u32 n = ok(world) ? ld32(P(world + 80)) : 0, list = n && n <= 64 ? ld32(P(world + 84)) : 0; struct Here { std::string first; bool second; int id; }; std::map<int, Here> here; std::map<int, Way> way; std::map<int, int> times;
    if (ok(list)) for (u32 i = 0; i < n; i++) { const u32 p = ld32(P(list + i * 4)); if (!ok(p) || P(p + 97)[0]) continue; const int number = (int)ld32(P(p + 84)); const u32 id = ld32(P(p + 20)); if (id < 256) times[(int)id]++; if (P(p + 96)[0]) continue; const u32 sent = ld32(P(p + 4)), s = ld32(P(p + 80)); here[number] = { ok(s) && readable(s) ? std::string((const char*)P(s + 16), strnlen((const char*)P(s + 16), 40)) : "", ok(sent) && P(sent + HEADSET)[0] & OURS, (int)id }; if (id < 256) way[number] = { (int)id, here[number].first }; }
    std::vector<std::pair<int, std::string>> out; {
        std::lock_guard g(lock); static u32 was_world; if (world != was_world) { was_world = world; peers.clear(); } std::erase_if(way, [&](auto& w) { return times[w.second.id] > 1; }); ways = std::move(way); if (!my_id) my_id = new_id(); const u64 t = ms();
        for (auto i = peers.begin(); i != peers.end();) { const auto h = here.find(i->first); if (h == here.end() || h->second.first != i->second.name || h->second.id != i->second.id || !h->second.second) i = peers.erase(i); else i++; } // gone, somebody else in its place, or no longer one of ours: what it could do is forgotten
        for (auto& [number, who] : here) { if (!who.second || !offers) continue; Peer& p = peers[number]; if (p.id < 0) p.name = who.first, p.id = who.id, p.wait = 500; p.ours = true; if (t < p.due || (p.due && p.has == my_id && t < p.again)) continue; p.again = t + 10000; // now and then also to those who know: whatever went wrong between two copies lasts no longer than that
            out.push_back({ number, greeting(p) }); p.due = t + p.wait; p.wait = std::min<u64>(p.wait * 2, 4000); } }
    for (auto& [number, m] : out) if (!peers_pass({ { number, here[number].first } }, m)) { std::lock_guard g(lock); if (const auto i = peers.find(number); i != peers.end()) i->second.due = ms() + 250, i->second.wait = 500; } } // there is no way yet: soon again
static PPUFunc* send_player;
static void sending(PPUContext& ctx, u8* base) { // (player): what of it has changed is marked for the others. Our bit is taken away first, so that the engine finds nothing changed there
    const u32 p = (u32)ctx.r[3], sent = ok(p) ? ld32(P(p + 4)) : 0; if (!offers || !ok(sent) || !P(p + 96)[0] || P(p + 97)[0]) { send_player(ctx, base); return; }
    const u8 was = P(sent + HEADSET)[0]; P(sent + HEADSET)[0] = (u8)(was & ~OURS); send_player(ctx, base); const u8 now = P(sent + HEADSET)[0] |= OURS; if (was & OURS) return;
    PPUContext c = ctx; c.r[1] -= 0x200; c.r[3] = p; c.r[4] = HEADSET; c.r[5] = 0; c.r[6] = now; code(CHANGED)(c, base); }
void peers_init() { if (!getenv("KZ_NET")) return; /* no online play (net.cpp) */ if (ld32(P(SEND_PLAYER)) >> 16 != 0xF821 || !code(SEND_PLAYER) || !code(CHANGED)) { kz_log("peers: %06X is not what it should be: the others are not told what this copy can do", SEND_PLAYER); return; } send_player = code(SEND_PLAYER); code(SEND_PLAYER) = sending; }
