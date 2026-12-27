#pragma once
// Liri Spark Watch chat, wire version 1. Pure C++ for host tests.
// Maximum includes the UTF-8 "name: " prefix. Set on BOTH endpoints.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef ULTRA_CHAT_MAX_BYTES
#define ULTRA_CHAT_MAX_BYTES 4096
#endif

namespace LoRaFragment {
constexpr size_t maxMessage = ULTRA_CHAT_MAX_BYTES;
constexpr size_t packetBytes = 255, headerBytes = 14, chunk = packetBytes - headerBytes;
constexpr size_t parts(size_t n) { return (n + chunk - 1) / chunk; }
constexpr size_t maskSize(size_t n) { return (n + 7) / 8; }
constexpr size_t maskBytes = maskSize(parts(maxMessage));
static_assert(maxMessage >= 256 && maxMessage <= 16384, "Ultra chat capacity: 256..16384");
static_assert(parts(4096) == 17 && parts(16384) == 68, "wire layout");
// FE is not a valid leading UTF-8 byte. Never parse unknown versions as chat text.
constexpr uint8_t magic = 0xfe, version = 0x31, request = 0xfe, receipt = 0xff;
constexpr uint32_t replyDelayMs = 350, replyTimeoutMs = 60000, idleMs = 900000;
// The shared airtime budget (ultra_tx.h) earns a full packet in about 215 s and a receipt in about 33 s.
constexpr uint8_t maxRetries = 3;

inline uint32_t checksum(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (int i=0;i<8;++i) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
    }
    return ~c;
}
inline bool chatText(const uint8_t *p, size_t n) {
    // chats.txt stores one text record per line.
    return p && n && n <= maxMessage && !memchr(p,0,n) && !memchr(p,'\r',n) &&
           !memchr(p,'\n',n) && p[0] != magic;
}
inline uint32_t get32(const uint8_t *b) {
    return uint32_t(b[0]) | uint32_t(b[1])<<8 | uint32_t(b[2])<<16 | uint32_t(b[3])<<24;
}
inline void put32(uint8_t *b, uint32_t v) {
    for (int i=0; i<4; ++i) b[i]=uint8_t(v>>(8*i));
}
struct Key {
    uint32_t id, crc;
    uint16_t length;
    bool same(const Key &k) const { return id==k.id && crc==k.crc && length==k.length; }
    uint8_t count() const { return uint8_t(parts(length)); }
    size_t bytesAt(uint8_t i) const { return i+1 == count() ? length-size_t(i)*chunk : chunk; }
    // magic, version, id LE32, index/control, count, length LE16, CRC32 LE
    void write(uint8_t *b, uint8_t index) const {
        b[0]=magic; b[1]=version; put32(b+2,id);
        b[6]=index; b[7]=count(); b[8]=uint8_t(length); b[9]=uint8_t(length>>8);
        put32(b+10,crc);
    }
};
struct Mask {
    uint8_t bits[maskBytes] = {};
    bool has(unsigned i) const { return bits[i/8] & (1u<<(i%8)); }
    void mark(unsigned i) { bits[i/8] |= uint8_t(1u<<(i%8)); }
    void clear(unsigned i) { bits[i/8] &= uint8_t(~(1u<<(i%8))); }
    void fill(unsigned n) {
        memset(bits,0,sizeof(bits));
        for (unsigned i=0;i<n;++i) mark(i);
    }
    int first(unsigned n) const {
        for (unsigned i=0;i<n;++i) if (has(i)) return int(i);
        return -1;
    }
};
struct Frame {
    Key key;
    uint8_t index;
    const uint8_t *data;
    bool parse(const uint8_t *b, size_t n) {
        if (!b || n<headerBytes || n>packetBytes || b[0]!=magic || b[1]!=version) return false;
        key = {get32(b+2),get32(b+10),uint16_t(b[8] | (uint16_t(b[9])<<8))};
        if (key.length<=packetBytes || key.length>maxMessage || key.count()!=b[7]) return false;
        index=b[6]; data=b+headerBytes;
        if (index==receipt) return n==headerBytes;
        if (index==request) {
            if (n!=headerBytes+maskSize(key.count())) return false;
            const unsigned used=key.count()%8;
            if (used && (data[key.count()/8]>>used)) return false;
            for (size_t i=0;i<n-headerBytes;++i) if (data[i]) return true;
            return false;
        }
        return index<key.count() && n==headerBytes+key.bytesAt(index);
    }
};

struct Sender {
    Key key{};
    uint8_t text[maxMessage];
    Mask pending;
    bool active=false, waiting=false;
    uint8_t retries=0;
    uint32_t lastSent=0;

    bool begin(const uint8_t *p, size_t n, uint32_t id) {
        if (active || n<=packetBytes || !chatText(p,n)) return false;
        memcpy(text,p,n);
        key={id,checksum(p,n),uint16_t(n)};
        pending.fill(key.count());
        active=true; waiting=false; retries=0;
        return true;
    }
    // A lost last packet or lost receipt is recovered by repeating only the tail.
    bool timedOut(uint32_t now) {
        if (active && waiting && now-lastSent>=replyTimeoutMs) {
            if (retries>=maxRetries) { active=false; return true; }
            ++retries; pending.mark(key.count()-1); waiting=false;
        }
        return false;
    }
    size_t prepare(uint8_t *out) const {
        if (!active || waiting) return 0;
        const int i=pending.first(key.count());
        if (i<0) return 0;
        key.write(out,uint8_t(i));
        const size_t n=key.bytesAt(uint8_t(i));
        memcpy(out+headerBytes,text+size_t(i)*chunk,n);
        return headerBytes+n;
    }
    void sent(uint8_t i, uint32_t now) {
        pending.clear(i);
        lastSent=now;
        waiting=pending.first(key.count())<0;
    }
    enum Result { Ignored, Confirmed, Repair, Failed };
    Result control(const Frame &f) {
        if (!active || !key.same(f.key)) return Ignored;
        // A receipt is meaningful only after the first complete transmission.
        if (f.index==receipt && (waiting || retries)) { active=false; return Confirmed; }
        if (f.index!=request || !waiting) return Ignored;
        if (retries>=maxRetries) { active=false; return Failed; }
        ++retries;
        memcpy(pending.bits,f.data,maskSize(key.count()));
        waiting=false;
        return Repair;
    }
};

struct Receiver {
    Key key{};
    uint8_t text[maxMessage];
    Mask missing;
    uint8_t received=0;
    bool active=false, reply=false;
    uint32_t last=0, due=0;
    // A lost receipt must not duplicate a line in the log.
    Key delivered{};
    uint32_t deliveredAt=0;
    bool ack=false;

    bool expire(uint32_t now) {
        if (delivered.length && now-deliveredAt>=idleMs) { delivered={}; ack=false; }
        if (!active || now-last<idleMs) return false;
        active=false; reply=false; return true;
    }
    enum Result { Ignored, Partial, Complete, Corrupt };
    Result accept(const Frame &f, uint32_t now) {
        expire(now);
        if (f.index>=f.key.count()) return Ignored;
        if (delivered.same(f.key)) {
            if (f.index+1==f.key.count()) { ack=true; due=now+replyDelayMs; }
            return Ignored;
        }
        if (!active) {
            key=f.key; missing.fill(key.count()); received=0; active=true;
        }
        if (!key.same(f.key)) return Ignored;
        const unsigned i=f.index;
        if (i+1==key.count()) { reply=true; due=now+replyDelayMs; }
        if (!missing.has(i)) return Ignored;
        memcpy(text+i*chunk,f.data,key.bytesAt(f.index));
        missing.clear(i); ++received; last=now;
        if (received!=key.count()) return Partial;
        active=false; reply=false;
        if (checksum(text,key.length)!=key.crc || !chatText(text,key.length)) return Corrupt;
        return Complete;
    }
    // Call only after successfully accepting the entire message into the chat.
    void commit(uint32_t now) {
        delivered=key; deliveredAt=now; ack=true; due=now+replyDelayMs;
    }
    size_t response(uint8_t *out, uint32_t now) const {
        if (int32_t(now-due)<0) return 0;
        if (ack) { delivered.write(out,receipt); return headerBytes; }
        if (!active || !reply) return 0;
        key.write(out,request);
        const size_t n=maskSize(key.count());
        memcpy(out+headerBytes,missing.bits,n);
        return headerBytes+n;
    }
    void responded(uint8_t index) {
        if (index==receipt) ack=false;
        else reply=false;
    }
};
} // namespace LoRaFragment
