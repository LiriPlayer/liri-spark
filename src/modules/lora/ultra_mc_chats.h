#pragma once
// Chats of the MeshCore client: what is read, pinned, muted, and which messages go first when the store is full.
// Pure logic without Arduino, tested on the PC (vorbereitung/lora/uebersicht/chats_test.cpp).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace UltraMC {
struct Mark {                    // stored per chat; a chat without one is read up to Marks::base
    uint8_t key[8];
    uint8_t direct, pinned, muted, fresh;   // fresh = introduced itself, not kept yet (0 in older files)
    uint32_t read;               // Msg::id
};
struct Marks {
    std::vector<Mark> list;
    uint32_t base = 0;
    bool dirty = false;

    const Mark *find(bool direct, const uint8_t *key) const {
        for (auto &m : list) if (m.direct == direct && !memcmp(m.key, key, 8)) return &m;
        return nullptr;
    }
    Mark &at(bool direct, const uint8_t *key) {
        if (const Mark *m = find(direct, key)) return const_cast<Mark &>(*m);
        Mark m{};
        memcpy(m.key, key, 8);
        m.direct = direct; m.read = base;
        list.push_back(m);
        return list.back();
    }
    uint32_t read(bool direct, const uint8_t *key) const { const Mark *m = find(direct, key); return m ? m->read : base; }
    bool readUpTo(bool direct, const uint8_t *key, uint32_t id) {   // never backwards
        if (id <= read(direct, key)) return false;
        at(direct, key).read = id;
        return dirty = true;
    }
    bool fresh(const uint8_t *key) const { const Mark *m = find(true, key); return m && m->fresh; }
    void setFresh(const uint8_t *key, bool on) { if (fresh(key) != on) { at(true, key).fresh = on; dirty = true; } }
    void clamp(uint32_t newest) {     // message numbers restarted (older firmware, lost file): nothing new may hide
        if (base > newest) { base = newest; dirty = true; }
        for (auto &m : list) if (m.read > newest) { m.read = newest; dirty = true; }
    }
    template <class V> void prune(const V &msgs) {   // chats without messages and settings need no entry
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Mark &k) {
            if (k.pinned || k.muted || k.fresh) return false;
            for (auto &m : msgs) if (m.direct == k.direct && !memcmp(m.key, k.key, 8)) return false;
            return true;
        }), list.end());
    }
};

// The chat with the most messages gives up its oldest ones, so a busy group never pushes out a private chat.
template <class V> size_t trimChats(V &msgs, size_t keep) {
    if (msgs.size() <= keep) return 0;
    struct Load { const uint8_t *key; uint8_t direct; size_t n, drop; };
    std::vector<Load> loads;
    auto of = [&](const uint8_t *key, uint8_t direct) -> Load & {
        for (auto &l : loads) if (l.direct == direct && !memcmp(l.key, key, 8)) return l;
        loads.push_back({key, direct, 0, 0});
        return loads.back();
    };
    for (auto &m : msgs) ++of(m.key, m.direct).n;
    const size_t gone = msgs.size() - keep;
    for (size_t i = 0; i < gone; ++i) {
        auto &l = *std::max_element(loads.begin(), loads.end(), [](const Load &a, const Load &b) { return a.n < b.n; });
        --l.n; ++l.drop;
    }
    // the keys above point into msgs, which moves now
    std::vector<uint8_t> drop(msgs.size());
    for (size_t i = 0; i < msgs.size(); ++i) { Load &l = of(msgs[i].key, msgs[i].direct); if (l.drop) { --l.drop; drop[i] = 1; } }
    size_t to = 0;
    for (size_t i = 0; i < msgs.size(); ++i) if (!drop[i]) { if (to != i) msgs[to] = msgs[i]; ++to; }
    msgs.resize(to);
    return gone;
}
template <class V> auto findMsg(V &msgs, uint32_t id) -> decltype(&msgs[0]) {   // ascending, with gaps
    size_t lo = 0, hi = msgs.size();
    while (lo < hi) { const size_t mid = (lo + hi) / 2; if (msgs[mid].id < id) lo = mid + 1; else hi = mid; }
    return id && lo < msgs.size() && msgs[lo].id == id ? &msgs[lo] : nullptr;
}
inline bool mentions(const char *text, const char *name) {   // "@[name]"
    if (!*name) return false;
    const size_t n = strlen(name);
    for (const char *p = text; (p = strstr(p, "@[")); p += 2) if (!strncmp(p + 2, name, n) && p[2 + n] == ']') return true;
    return false;
}
inline std::string urlText(const char *s) {
    static const char *const hex = "0123456789ABCDEF";
    std::string o;
    for (; *s; ++s) {
        const uint8_t c = *s;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("-_.~", c)) o += char(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}
} // namespace UltraMC
