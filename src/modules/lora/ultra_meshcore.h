#pragma once
// MeshCore chat on the watch (29.12.2026, user: MeshCore in Liri Spark, ohne Handy). Plain interface for the
// screens (core/ultra_mesh_ui.inc); the protocol itself is lib/MeshCore, run by its own task.
#include <Arduino.h>
#include <vector>
#include "ultra_mc_log.h"

namespace UltraMC {
enum State : uint8_t { Received, Queued, Waiting, Confirmed, Failed, Sent };
struct Msg {
    uint32_t id;        // running number, 0 = empty
    uint32_t time;      // local time of the watch
    uint8_t direct;     // 1 = private message, 0 = channel
    uint8_t key[8];     // contact: first bytes of the public key; channel: channel name hash
    char from[32];
    char text[164];
    uint8_t state, hops, repeats, mine;
    int8_t snr;
    uint8_t quiet;      // own group message: no repeater heard passing it on within 30 s
    uint8_t reserved[2];
};
struct Peer {
    uint8_t key[8];
    char name[32];
    uint8_t type;       // 1 chat, 2 repeater, 3 room, 4 sensor
    uint32_t heard;     // local time
    uint8_t hops;       // 0 = heard directly, 255 = unknown
    int16_t rssi; int8_t snr;   // of the last relay, or of the device itself when hops is 0
    uint8_t hashSize, way[64];  // relays on the way, first = next to the device
    int32_t lat, lon;           // degrees * 1e6, both 0 = not told
    uint8_t pub[32];            // whole key, needed to ask a repeater
};
struct Nearby {                 // answer to discover(): a repeater that hears the watch directly
    uint8_t pub[32];
    uint32_t heard;
    float snrIn, snrOut;        // we hear it, it hears us
    int16_t rssi;
};
struct Neighbour { uint8_t key[4]; uint32_t ago; float snr; };
struct RepeaterInfo {
    enum : uint8_t { Idle, Login, Status, Neighbours, Done, Silent } step = Idle;
    uint8_t pub[32] = {};
    uint16_t milliVolt = 0;
    int16_t noise = 0;
    uint32_t received = 0, sent = 0, airSeconds = 0, upSeconds = 0;
    int neighbours = -1;        // -1 = not told; the list holds the strongest 14
    std::vector<Neighbour> list;
    bool busy() const { return step >= Login && step <= Neighbours; }
};
struct Channel { uint8_t key[8]; char name[32]; };
struct Chat {                   // one row of the overview: a group (channel) or a private chat
    uint8_t key[8];
    char name[32];
    bool direct;                // private, else group
    bool room;                  // private chat with a room server: several people write there
    bool known;                 // false = contact is gone, the messages can still be read
    bool pinned, muted;
    bool fresh, blocked;        // private only: not kept yet; blocked, only the old messages are left
    bool open;                  // group anybody can read: the public one and every "#name"
    bool removable;             // not the public group
    uint16_t unread, mentions;  // mentions = unread ones with "@[my name]"
    uint32_t firstUnread;       // Msg::id, 0 = none
    uint16_t count;             // stored messages
    Msg last;                   // last.id 0 = no message yet
};
struct Contact {
    Peer peer;                  // hops 255 = way unknown
    bool favourite;             // = pinned; never dropped when the list is full, the phone app sees it too
    uint16_t unread, count;
    bool fresh;                 // introduced itself, neither kept nor blocked yet
};
struct Blocked {
    uint8_t pub[32];            // the first 8 bytes are the key; the rest is 0 when only messages were left
    char name[32];
    uint8_t type;               // as in Peer
    uint32_t since;             // local time
};
struct Stats { uint32_t rx, bad, tx, txFail, airMs, minutes; int noise; int lastRssi, lastSnr; unsigned stackFree; int contacts; char self[9]; };

const char *start(bool quiet = false); // nullptr = running, else the reason; quiet = nothing on the screen
void stop();
bool running();
bool listening();                    // false while another tool has the radio chip
bool background();                   // stored: goes on after the screens close and starts with the watch
bool setBackground(bool on);
bool phone();                        // stored: link to the MeshCore phone apps over Bluetooth, keeps MeshCore running
bool setPhone(bool on);
bool setPhonePin(uint32_t pin);      // 100000..999999, valid after the next start of MeshCore
uint32_t pin();
const char *phoneText();
void autostart();
void screen(bool open);              // the MeshCore screens open or close
unsigned unread();                   // all chats; of muted ones only mentions
void testUnread(unsigned n);         // USB "nav mesh:neu3": pretend n new messages, nothing stored
struct RadioHold {                   // every other user of the SX1262 keeps one of these while it works
    RadioHold();
    ~RadioHold();
    RadioHold(const RadioHold &) = delete;
    RadioHold &operator=(const RadioHold &) = delete;
};
uint32_t revision();                 // changes with every new message, state or contact
String myName();
void setName(const String &name);
std::vector<Channel> channels();
const char *addChannel(const String &name, const String &hexKey); // hexKey empty: "#name" derives the key
bool removeChannel(const uint8_t key[8]);
std::vector<Peer> peers(bool people); // people = chat contacts, else everything else; newest first
std::vector<Msg> messages(bool direct, const uint8_t key[8]);     // newest first, at most 100
std::vector<Chat> chats();           // every group, private chats with messages; pinned first, then newest first
std::vector<Contact> contacts();     // people and rooms; favourites first, then by name
bool markRead(bool direct, const uint8_t key[8], uint32_t upTo = 0);  // up to this Msg::id, 0 = everything
void markAllRead();
bool setPinned(bool direct, const uint8_t key[8], bool on);           // private: the contact's favourite flag
bool setMuted(bool direct, const uint8_t key[8], bool on);            // no vibration, not in unread(); mentions still count
const char *failReason();                      // why the last of the contact and chat actions here returned false
bool clearChat(bool direct, const uint8_t key[8]);                    // deletes the stored messages, cannot be undone
bool removeContact(const uint8_t key[8]);                             // messages stay; comes back as fresh when it is heard again
bool keepContact(const uint8_t key[8]);        // no longer fresh; writing to it or making it a favourite does the same
bool blockContact(const uint8_t key[8], bool alsoMessages);  // removes it for good, its private messages are dropped; groups only
                                               // carry names, so it stays visible there. false = nothing changed
std::vector<Blocked> blocked();                // newest first
bool unblock(const uint8_t key[8]);            // back in the contacts at once, kept
const char *newGroup(const String &name);      // private group with a random key, others join with channelLink()
String channelLink(const uint8_t key[8]);      // text for a QR code, official MeshCore format; contains the group key
String myLink();                               // same for my own contact card, public data only
bool lastMessage(bool direct, const uint8_t key[8], Msg &out);
const char *send(bool direct, const uint8_t key[8], const String &text);
size_t maxText(bool direct);
const char *advert(bool wide);       // wide = passed on by repeaters, else only direct neighbours
Stats stats();
std::vector<Packet> packets();       // the last 50 since the start, newest first
void packetCounts(uint32_t out[16]); // since the start, by type
uint32_t packetRevision();
Match relay(const uint8_t *hash, size_t bytes);      // heard devices and the built-in table of Swiss repeaters
const char *discover();              // one short packet to direct neighbours; answers in nearby()
bool discovering();
std::vector<Nearby> nearby();        // best first, since the start
const char *ask(const uint8_t pub[32], bool direct);  // guest without password, up to four packets, no repeats
RepeaterInfo asked();
std::vector<uint8_t> carriers(uint32_t id, int &size);  // relays that passed on own message id, RAM only
void setFix(double lat, double lon);                 // from the GPS tools
bool position(int32_t &lat, int32_t &lon, uint32_t &when);   // last GPS fix, else the place set by the phone (when = 0)
void testPackets();                  // USB "nav mesh:demo": three made-up packets in the list, RAM only
const char *simulate(bool on);       // USB "nav mesh:sim1": packets go to the PC instead of the antenna, nothing is stored
bool simulated(const char *hex, float snr, float rssi);   // a packet from the PC
bool simulating();
uint32_t simulatedTx();
bool usb(const String &what);        // USB "nav mesh:...", true = handled here
void selfTest();                     // USB "nav mesh:test": crypto and packet round trip, nothing radiated
} // namespace UltraMC
