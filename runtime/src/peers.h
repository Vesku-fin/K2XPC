// What the other copies in a match can do, and messages of our own to them (peers.cpp).
#pragma once
#include "runtime.h"
#include <array>
#include <string>
#include <vector>
void peers_init();                                                      // after the game code is linked, before the game starts
void peers_tick();                                                      // once per game tick, on the game's thread
void peers_offer(const char* feature, int version, bool can);           // what this copy can do now; the others are told of every change. A copy that can do several versions offers each. As long as nothing was ever offered this copy says nothing to anybody, not even that it is one of ours. Any thread
bool peers_can(int player, const char* feature, int version);           // whether that player's copy has said so. player: the game's number. Any thread
bool peers_took(char* datagram, int& size, bool look);                  // net.cpp: takes our messages out of a datagram from the match server. True: nothing is left for the game. look: only peeked at
struct PeerWho { int player = 0; std::string name; };                   // a number is given to somebody else when its player leaves: so who is meant is said with the name, both from the same look at the match
bool peers_pass(const std::vector<PeerWho>& players, const std::string& message); // to these players only, by the match server. Who has another number by now is left out.  False: it went to nobody. An empty message is not sent: whether there is a way to any of them now. Never to one that has not said it understands us: that is the caller's to see to
using PeerMessage = std::array<char, 4>;                                // how messages of one kind begin. Its last byte is the version of their form
void peers_listen(PeerMessage kind, void (*heard)(const PeerWho& from, const unsigned char* d, int n)); // before the game starts: gets what follows the beginning. From anybody in the match: nothing in it is trusted
bool peers_own(const char* datagram, size_t size);                       // whether a datagram on its way to the match server is one of ours
bool net_match_send(const std::string& datagram);                       // net.cpp: to where the game sends its own datagrams of the match, from the same socket. Empty: nothing is sent. False: no match, or no connection
