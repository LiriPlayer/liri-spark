// Companion protocol for the MeshCore phone apps, included inside class Node (ultra_meshcore.cpp). Same frames as
// examples/companion_radio/MyMesh.cpp of MeshCore companion-v1.19.0 (MIT), protocol level 13.
// Different on purpose: radio settings stay on the Swiss community values, the private key never leaves the watch,
// "factory reset" is refused (it would format the storage of the whole watch), "reboot" only restarts Bluetooth.
// Everything runs in the MeshCore task under the lock.
    struct AppPrefs {
        uint32_t magic = 0x4C4D4331;
        uint8_t manualAdd = 1, autoAdd = 0x03, autoAddHops = 0;   // as before: chat devices, the oldest one makes room
        uint8_t telemetry = 0, locPolicy = 0, multiAcks = 0, pathMode = 1;
        int8_t power = 20;
        int32_t lat = 0, lon = 0;
        char scopeName[32] = "#ch";
        uint8_t scopeKey[16] = {};
        uint32_t reserved[4] = {};
    } app;
    struct AppFrame { uint8_t len, buf[UltraPhone::kFrame]; };
    PsVector<AppFrame> waiting;                       // received messages the phone has not fetched yet, RAM only
    static constexpr size_t kWaiting = 64;
    struct AppAck { uint32_t ack, at, id, stamp; uint8_t key[8]; } appAcks[8] = {};
    uint8_t appAckAt = 0, appVer = 0;
    uint32_t appLast = 0;                             // private message of the phone whose answer is due
    uint32_t pLogin = 0, pStatus = 0, pTelemetry = 0, pDiscovery = 0, pReq = 0;
    uint8_t scopeOnce[16] = {};
    bool scopeOnceSet = false, unscoped = false;
    bool listing = false;
    uint32_t listSince = 0, listNewest = 0;
    int listAt = 0;
    PsVector<uint8_t> signing;
    bool signOpen = false;
    struct Heard { uint8_t key[7], len; uint32_t at; uint8_t path[MAX_PATH_SIZE]; } heardPath[16] = {};
    bool wantPower = false;                           // the task hands the new value to the radio

    void loadApp() {
        AppPrefs p;
        File f = LittleFS.open("/mesh/app1.bin", "r");
        if (f && f.read((uint8_t *)&p, sizeof p) == sizeof p && p.magic == AppPrefs().magic) app = p;
        if (f) f.close();
        app.scopeName[31] = 0;
        app.power = constrain(app.power, -9, 20);
        app.pathMode = min<uint8_t>(app.pathMode, 2);
    }
    bool saveApp() {
        if (!keep) return true;
        File f = LittleFS.open("/mesh/app1.bin", "w");
        const bool ok = f && f.write((const uint8_t *)&app, sizeof app) == sizeof app;
        if (f) f.close();
        return ok;
    }

    // ---- answers ----
    uint8_t o[UltraPhone::kFrame];
    std::function<void(const uint8_t *, size_t)> tap; // self test: takes the answers instead of the phone
    bool toApp(const uint8_t *d, size_t n) { if (tap) { tap(d, n); return true; } return keep && UltraPhone::send(d, n); }
    void ok() { const uint8_t b = 0; toApp(&b, 1); }
    void err(uint8_t code) { const uint8_t b[2] = {1, code}; toApp(b, 2); }   // 1 unsupported 2 not found 3 full 4 state 5 file 6 argument
    void okIf(bool good, uint8_t code) { if (good) ok(); else err(code); }
    void sent(int result, uint32_t tag, uint32_t timeout) {
        uint8_t b[10] = {6, uint8_t(result == MSG_SEND_SENT_FLOOD)};
        memcpy(b + 2, &tag, 4); memcpy(b + 6, &timeout, 4);
        toApp(b, 10);
    }
    void contactFrame(uint8_t code, const ContactInfo &c) {
        int i = 0;
        o[i++] = code;
        memcpy(o + i, c.id.pub_key, 32); i += 32;
        o[i++] = c.type; o[i++] = c.flags; o[i++] = c.out_path_len;
        memcpy(o + i, c.out_path, MAX_PATH_SIZE); i += MAX_PATH_SIZE;
        StrHelper::strzcpy((char *)o + i, c.name, 32); i += 32;
        for (const void *v : {(const void *)&c.last_advert_timestamp, (const void *)&c.gps_lat, (const void *)&c.gps_lon, (const void *)&c.lastmod}) { memcpy(o + i, v, 4); i += 4; }
        toApp(o, i);
    }
    void keyPush(uint8_t code, const uint8_t *key) {
        uint8_t b[33] = {code};
        memcpy(b + 1, key, 32);
        toApp(b, 33);
    }
    void enqueue(const uint8_t *d, size_t n) {
        if (!tap && (!keep || !phoneWanted())) return;
        AppFrame f;
        f.len = min(n, sizeof f.buf);
        memcpy(f.buf, d, f.len);
        if (waiting.size() >= kWaiting) {             // channel messages make room first
            auto it = std::find_if(waiting.begin(), waiting.end(), [](const AppFrame &x) { return x.buf[0] == 8 || x.buf[0] == 17 || x.buf[0] == 27; });
            waiting.erase(it == waiting.end() ? waiting.begin() : it);
        }
        waiting.push_back(f);
        const uint8_t tickle = 0x83;
        toApp(&tickle, 1);
    }
    int messageHead(uint8_t code, uint8_t codeV3, mesh::Packet *p) {
        if (appVer < 3) { o[0] = code; return 1; }
        o[0] = codeV3; o[1] = (int8_t)(p->getSNR() * 4); o[2] = o[3] = 0;
        return 4;
    }
    void messageTail(int i, const char *text) {
        size_t n = min(strlen(text), sizeof o - i);
        memcpy(o + i, text, n);
        enqueue(o, i + n);
    }
    void appPrivate(const ContactInfo &c, uint8_t type, mesh::Packet *p, uint32_t when, const uint8_t *extra, const char *text) {
        int i = messageHead(7, 16, p);
        memcpy(o + i, c.id.pub_key, 6); i += 6;
        o[i++] = p->isRouteFlood() ? p->path_len : 0xFF;
        o[i++] = type;
        memcpy(o + i, &when, 4); i += 4;
        if (extra) { memcpy(o + i, extra, 4); i += 4; }
        messageTail(i, text);
    }
    void appChannel(int channel, mesh::Packet *p, uint32_t when, const char *text) {
        int i = messageHead(8, 17, p);
        o[i++] = channel;
        o[i++] = p->isRouteFlood() ? p->path_len : 0xFF;
        o[i++] = TXT_TYPE_PLAIN;
        memcpy(o + i, &when, 4); i += 4;
        messageTail(i, text);
    }
    void appAdvert(const ContactInfo &c, bool isNew, uint8_t len, const uint8_t *path) {
        if (isNew) contactFrame(0x8A, c); else keyPush(0x80, c.id.pub_key);
        if (!path || !mesh::Packet::isValidPathLen(len)) return;
        Heard *h = heardPath;
        for (auto &x : heardPath) { if (!memcmp(x.key, c.id.pub_key, 7)) { h = &x; break; } if (x.at < h->at) h = &x; }
        memcpy(h->key, c.id.pub_key, 7);
        h->at = utcNow();
        h->len = mesh::Packet::copyPath(h->path, path, len);
    }
    ContactInfo *appAck(uint32_t crc) {
        for (auto &a : appAcks) if (a.ack == crc) {
            uint8_t b[9] = {0x82};
            const uint32_t trip = millis() - a.at;
            memcpy(b + 1, &crc, 4); memcpy(b + 5, &trip, 4);
            toApp(b, 9);
            setState(a.id, Confirmed);
            if (appLast == a.id) appLast = 0;
            a.ack = 0;
            return lookupContactByPubKey(a.key, 8);
        }
        return nullptr;
    }
    void clearPending() { pLogin = pStatus = pTelemetry = pDiscovery = pReq = 0; }

    void onChannelDataRecv(const mesh::GroupChannel &ch, mesh::Packet *p, uint16_t type, const uint8_t *d, size_t n) override {
        if (n > UltraPhone::kFrame - 9) return;
        const uint8_t head[9] = {27, uint8_t(p->getSNR() * 4), 0, 0, uint8_t(findChannelIdx(ch)), uint8_t(p->isRouteFlood() ? p->path_len : 0xFF),
                                 uint8_t(type), uint8_t(type >> 8), uint8_t(n)};
        memcpy(o, head, 9); memcpy(o + 9, d, n);
        enqueue(o, 9 + n);
    }
    void onContactResponse(const ContactInfo &c, const uint8_t *d, uint8_t n) override {
        if (n < 5 || askAnswer(c, d, n)) return;
        uint32_t tag;
        memcpy(&tag, d, 4);
        int i = 0;
        const size_t body = min<size_t>(n - 4, sizeof o - 8);
        if (pLogin && !memcmp(&pLogin, c.id.pub_key, 4)) {
            pLogin = 0;
            const bool old = n >= 6 && !memcmp(d + 4, "OK", 2), good = !old && d[4] == RESP_SERVER_LOGIN_OK && n >= 8;
            o[i++] = old || good ? 0x85 : 0x86;
            o[i++] = good ? d[6] : 0;
            memcpy(o + i, c.id.pub_key, 6); i += 6;
            if (good) {
                if (d[5]) startConnection(c, uint16_t(d[5]) * 16);
                memcpy(o + i, &tag, 4); i += 4;
                o[i++] = d[7]; o[i++] = n > 12 ? d[12] : 0;
            }
        } else if (pStatus && !memcmp(&pStatus, c.id.pub_key, 4)) {
            pStatus = 0;
            o[i++] = 0x87; o[i++] = 0;
            memcpy(o + i, c.id.pub_key, 6); i += 6;
            memcpy(o + i, d + 4, body); i += body;
        } else if (tag == pTelemetry) {
            pTelemetry = 0;
            o[i++] = 0x8B; o[i++] = 0;
            memcpy(o + i, c.id.pub_key, 6); i += 6;
            memcpy(o + i, d + 4, body); i += body;
        } else {
            if (tag == pReq) pReq = 0;
            o[i++] = 0x8C; o[i++] = 0;
            memcpy(o + i, &tag, 4); i += 4;
            memcpy(o + i, d + 4, body); i += body;
        }
        toApp(o, i);
    }
    bool onContactPathRecv(ContactInfo &c, uint8_t *in, uint8_t inLen, uint8_t *out, uint8_t outLen, uint8_t type, uint8_t *extra, uint8_t extraLen) override {
        uint32_t tag = 0;
        if (type == PAYLOAD_TYPE_RESPONSE && extraLen > 4) memcpy(&tag, extra, 4);
        if (tag && tag == pDiscovery) {
            pDiscovery = 0;
            if (mesh::Packet::isValidPathLen(inLen) && mesh::Packet::isValidPathLen(outLen)) {
                int i = 0;
                o[i++] = 0x8D; o[i++] = 0;
                memcpy(o + i, c.id.pub_key, 6); i += 6;
                o[i++] = outLen; i += mesh::Packet::writePath(o + i, out, outLen);
                o[i++] = inLen; i += mesh::Packet::writePath(o + i, in, inLen);
                toApp(o, i);
            }
            return false;                             // only asked for, no path is sent back
        }
        return BaseChatMesh::onContactPathRecv(c, in, inLen, out, outLen, type, extra, extraLen);
    }
    void onControlDataRecv(mesh::Packet *p) override { noteNearby(p); lowPush(0x8E, p, true); }
    void onRawDataRecv(mesh::Packet *p) override { lowPush(0x84, p, false); }
    void lowPush(uint8_t code, mesh::Packet *p, bool path) {
        if (p->payload_len + 4 > (int)sizeof o) return;
        o[0] = code; o[1] = (int8_t)(p->getSNR() * 4); o[2] = (int8_t)rxRssi; o[3] = path ? p->path_len : 0xFF;
        memcpy(o + 4, p->payload, p->payload_len);
        toApp(o, 4 + p->payload_len);
    }
    void onTraceRecv(mesh::Packet *p, uint32_t tag, uint32_t auth, uint8_t flags, const uint8_t *snrs, const uint8_t *hashes, uint8_t n) override {
        const uint8_t sz = flags & 3;
        if (12u + n + (n >> sz) + 1 > sizeof o) return;
        int i = 0;
        o[i++] = 0x89; o[i++] = 0; o[i++] = n; o[i++] = flags;
        memcpy(o + i, &tag, 4); i += 4; memcpy(o + i, &auth, 4); i += 4;
        memcpy(o + i, hashes, n); i += n;
        memcpy(o + i, snrs, n >> sz); i += n >> sz;
        o[i++] = (int8_t)(p->getSNR() * 4);
        toApp(o, i);
    }

    // ---- commands ----
    ContactInfo *who(const uint8_t *f, size_t n, size_t at) { return n >= at + 32 ? lookupContactByPubKey(f + at, 32) : nullptr; }
    mesh::Packet *selfAdvert() { return app.locPolicy ? createSelfAdvert(name.c_str(), app.lat / 1e6, app.lon / 1e6) : createSelfAdvert(name.c_str()); }
    void appText(uint8_t *f, size_t n) {
        const uint8_t type = f[1], tries = f[2];
        uint32_t stamp, ack = 0, timeout = 0;
        memcpy(&stamp, f + 3, 4);
        ContactInfo *c = lookupContactByPubKey(f + 7, 6);
        const char *text = (const char *)f + 13;
        if (!c) { err(2); return; }
        if (type == TXT_TYPE_CLI_DATA || type == TXT_TYPE_CLI_COMMAND) {
            const int r = sendCommandData(*c, getRTCClock()->getCurrentTimeUnique(), tries, type, text, timeout);
            if (r == MSG_SEND_FAILED) err(3); else sent(r, 0, timeout);
            return;
        }
        if (type != TXT_TYPE_PLAIN) { err(1); return; }
        uint32_t id = 0;                              // the app repeats with the same time stamp: same line on the watch
        for (auto &a : appAcks) if (tries && a.id && a.stamp == stamp && !memcmp(a.key, c->id.pub_key, 8)) id = a.id;
        if (!find(id)) { Msg &m = add(true, c->id.pub_key, name.c_str(), text, Waiting, true); id = m.id; store(m, true); }
        sendingId = id;
        const int r = sendMessage(*c, stamp, tries, text, ack, timeout);
        sendingId = 0;
        if (r == MSG_SEND_FAILED) { setState(id, Failed); err(3); return; }
        if (find(id)->state == Failed) setState(id, Waiting);
        AppAck &a = appAcks[appAckAt];
        appAckAt = (appAckAt + 1) & 7;
        a.ack = ack; a.at = millis(); a.id = id; a.stamp = stamp;
        memcpy(a.key, c->id.pub_key, 8);
        appLast = id;
        sent(r, ack, timeout);
    }
    void contactFromFrame(ContactInfo &c, const uint8_t *f, size_t n) {
        memcpy(c.id.pub_key, f + 1, 32);
        c.type = f[33]; c.flags = f[34];
        c.shared_secret_valid = false;
        c.lastmod = utcNow();
        if (n < 36 + MAX_PATH_SIZE + 32 + 4) return;
        c.out_path_len = f[35] == OUT_PATH_UNKNOWN || mesh::Packet::isValidPathLen(f[35]) ? f[35] : OUT_PATH_UNKNOWN;
        const uint8_t *p = f + 36;
        memcpy(c.out_path, p, MAX_PATH_SIZE); p += MAX_PATH_SIZE;
        memcpy(c.name, p, 32); c.name[31] = 0; p += 32;
        memcpy(&c.last_advert_timestamp, p, 4); p += 4;
        if (n >= size_t(p - f) + 8) { memcpy(&c.gps_lat, p, 4); memcpy(&c.gps_lon, p + 4, 4); p += 8; }
        if (n >= size_t(p - f) + 4) memcpy(&c.lastmod, p, 4);
    }
    void appCommand(uint8_t *f, size_t n) {           // f has room for one more byte
        f[n] = 0;
        const uint8_t cmd = f[0];
        uint32_t tag = 0, timeout = 0, v = 0;
        if (n >= 5) memcpy(&v, f + 1, 4);
        ContactInfo *c;
        auto asked = [&](int r, uint32_t &slot, uint32_t match) { if (r == MSG_SEND_FAILED) { err(3); return; } clearPending(); slot = match; sent(r, tag, timeout); };
        auto prefix = [&] { uint32_t k; memcpy(&k, c->id.pub_key, 4); return k; };
        switch (cmd) {
        case 22: if (n < 2) break; {                  // device query
            appVer = f[1];
            int i = 0;
            memset(o, 0, 82);
            o[i++] = 13; o[i++] = 13; o[i++] = MAX_CONTACTS / 2; o[i++] = MAX_GROUP_CHANNELS;
            const uint32_t pin = phonePin();
            memcpy(o + i, &pin, 4); i += 4;
            strlcpy((char *)o + i, "29 Dec 2026", 12); i += 12;
            strlcpy((char *)o + i, "LilyGO T-Watch Ultra", 40); i += 40;
            strlcpy((char *)o + i, "v1.19.0-liri", 20); i += 20;
            o[i++] = 0; o[i++] = app.pathMode;
            toApp(o, i);
            return; }
        case 1: if (n < 8) break; {                   // the app starts
            listing = false;
            int i = 0;
            o[i++] = 5; o[i++] = ADV_TYPE_CHAT; o[i++] = app.power; o[i++] = 20;
            memcpy(o + i, self_id.pub_key, 32); i += 32;
            memcpy(o + i, &app.lat, 4); i += 4; memcpy(o + i, &app.lon, 4); i += 4;
            o[i++] = app.multiAcks; o[i++] = app.locPolicy; o[i++] = app.telemetry; o[i++] = app.manualAdd;
            const uint32_t khz = 869618, hz = 62500;
            memcpy(o + i, &khz, 4); i += 4; memcpy(o + i, &hz, 4); i += 4;
            o[i++] = 8; o[i++] = 8;
            memcpy(o + i, name.c_str(), name.length()); i += name.length();
            toApp(o, i);
            return; }
        case 2: if (n < 14) break; appText(f, n); return;
        case 3: if (n < 7) break; {                   // channel text
            uint32_t stamp;
            memcpy(&stamp, f + 3, 4);
            if (f[1] != TXT_TYPE_PLAIN) err(1); else okIf(say(f[2], (const char *)f + 7, stamp), 2);
            return; }
        case 4: {                                     // contacts, the rest follows from appList()
            if (listing) { err(4); return; }
            listSince = n >= 5 ? v : 0; listNewest = 0; listAt = 0; listing = true;
            uint8_t b[5] = {2};
            const uint32_t count = getNumContacts();
            memcpy(b + 1, &count, 4);
            toApp(b, 5);
            return; }
        case 5: { uint8_t b[5] = {9}; const uint32_t t = utcNow(); memcpy(b + 1, &t, 4); toApp(b, 5); return; }
        case 6: {                                     // the watch keeps its own time
            if (n < 5) break;
            const int32_t d = (int32_t)(v - utcNow());
            if (abs(d) > 5) Serial.printf("[Handy] Uhr weicht %+ld s vom Handy ab\n", (long)d);
            okIf(abs(d) <= 60, 6);
            return; }
        case 7: {                                     // introduce myself
            mesh::Packet *p = selfAdvert();
            if (p) { if (n >= 2 && f[1] == 1) floodCh(p); else sendZeroHop(p); }
            okIf(p, 3);
            return; }
        case 8: if (n < 2) break; { char b[24]; cut(b, sizeof b, (const char *)f + 1); setName(b); ++rev; ok(); return; }
        case 9: {                                     // add or change a contact
            if (n < 36) break;
            if ((c = who(f, n, 1))) contactFromFrame(*c, f, n);
            else if (n >= 9 && isBlocked(f + 1)) { err(3); return; }   // the phone must not bring it back
            else { ContactInfo x{}; x.out_path_len = OUT_PATH_UNKNOWN; contactFromFrame(x, f, n); if (!addContact(x)) { err(3); return; } }
            contactsDirty = true; ++rev; ok();
            return; }
        case 10:                                      // next message
            if (waiting.empty()) { const uint8_t b = 10; toApp(&b, 1); }
            else if (toApp(waiting.front().buf, waiting.front().len)) waiting.erase(waiting.begin());
            return;
        case 11: { uint32_t bw = 0; if (n < 11) break; memcpy(&bw, f + 5, 4); okIf(v == 869618 && bw == 62500 && f[9] == 8 && f[10] == 8 && (n < 12 || !f[11]), 6); return; }
        case 12: if (n < 2) break; if ((int8_t)f[1] < -9 || (int8_t)f[1] > 20) { err(6); return; } app.power = (int8_t)f[1]; wantPower = true; okIf(saveApp(), 5); return;
        case 13: if ((c = who(f, n, 1))) { resetPathTo(*c); contactsDirty = true; } okIf(c, 2); return;
        case 14: { int32_t lat, lon; if (n < 9) break; memcpy(&lat, f + 1, 4); memcpy(&lon, f + 5, 4);
            if (abs(lat) > 90000000 || abs(lon) > 180000000) { err(6); return; }
            app.lat = lat; app.lon = lon; okIf(saveApp(), 5); return; }
        case 15: { c = who(f, n, 1); const bool gone = c && removeContact(*c); if (gone) { contactsDirty = true; ++rev; } okIf(gone, 2); return; }
        case 16: if (!(c = who(f, n, 1))) err(2); else okIf(shareContactZeroHop(*c), 3); return;
        case 17: {                                    // contact as a card for others
            size_t len = 0;
            if (n < 33) { if (mesh::Packet *p = selfAdvert()) { p->header |= ROUTE_TYPE_FLOOD; if (p->getRawLength() < (int)sizeof o) len = p->writeTo(o + 1); releasePacket(p); } }
            else if ((c = who(f, n, 1))) len = exportContact(*c, o + 1);
            if (!len) { err(2); return; }
            o[0] = 11;
            toApp(o, len + 1);
            return; }
        case 18: if (n <= 98) break; okIf(importContact(f + 1, n - 1), 6); return;
        case 19: if (n < 7 || memcmp(f + 1, "reboot", 6)) break; UltraPhone::restart(); return;
        case 20: {                                    // battery and storage
            static uint32_t used = 0, total = 0, at = 0;
            if (!total || millis() - at > 60000) { used = LittleFS.usedBytes() / 1024; total = LittleFS.totalBytes() / 1024; at = millis(); }
            uint8_t b[11] = {12};
            const uint16_t mv = ultraBatteryMillivolt();
            memcpy(b + 1, &mv, 2); memcpy(b + 3, &used, 4); memcpy(b + 7, &total, 4);
            toApp(b, 11);
            return; }
        case 21: ok(); return;                        // tuning values: the library defaults stay
        case 43: { uint8_t b[9] = {23}; const uint32_t af = getAirtimeBudgetFactor() * 1000; memcpy(b + 5, &af, 4); toApp(b, 9); return; }
        case 23: case 24: case 51: { const uint8_t b = 15; toApp(&b, 1); return; }   // private key out/in, factory reset: refused
        case 25: {                                    // raw data on a given path
            if (n < 6 || !mesh::Packet::isValidPathLen(f[1])) break;
            uint8_t path[MAX_PATH_SIZE];
            const size_t i = 2 + mesh::Packet::writePath(path, f + 2, f[1]);
            if (i + 4 > n) { err(6); return; }
            mesh::Packet *p = createRawData(f + i, n - i);
            if (p) sendDirect(p, path, f[1]);
            okIf(p, 3);
            return; }
        case 26: if (!(c = who(f, n, 1))) { err(2); return; } { const int r = sendLogin(*c, (const char *)f + 33, timeout); tag = prefix(); asked(r, pLogin, tag); return; }
        case 27: if (!(c = who(f, n, 1))) { err(2); return; } { const int r = sendRequest(*c, REQ_TYPE_GET_STATUS, tag, timeout); asked(r, pStatus, prefix()); return; }
        case 28: if (n < 33) break; okIf(hasConnectionTo(f + 1), 2); return;
        case 29: if (n < 33) break; stopConnection(f + 1); ok(); return;
        case 30: if ((c = who(f, n, 1))) contactFrame(3, *c); else err(2); return;
        case 31: {                                    // channel
            ChannelDetails d;
            if (n < 2 || f[1] >= MAX_GROUP_CHANNELS || !getChannel(f[1], d)) { err(2); return; }
            o[0] = 18; o[1] = f[1];
            StrHelper::strzcpy((char *)o + 2, d.name, 32);
            memcpy(o + 34, d.channel.secret, 16);
            toApp(o, 50);
            return; }
        case 32: {
            if (n < 50 || n >= 66) break;
            ChannelDetails d{};
            memcpy(d.name, f + 2, 31);
            memcpy(d.channel.secret, f + 34, 16);
            if (f[1] == 0 || f[1] >= MAX_GROUP_CHANNELS) {   // place 0 is always the public channel
                ChannelDetails now;
                okIf(f[1] == 0 && getChannel(0, now) && !memcmp(now.channel.secret, d.channel.secret, 16), 2);
                return;
            }
            okIf(setChannel(f[1], d), 2);
            saveChannels(); ++rev;
            return; }
        case 33: { signing.clear(); signOpen = true; uint8_t b[6] = {19}; const uint32_t most = 8192; memcpy(b + 2, &most, 4); toApp(b, 6); return; }
        case 34: if (!signOpen || signing.size() + n - 1 > 8192) { err(signOpen ? 3 : 4); return; } signing.insert(signing.end(), f + 1, f + n); ok(); return;
        case 35: if (!signOpen) { err(4); return; } self_id.sign(o + 1, signing.data(), signing.size()); signOpen = false; signing.clear(); o[0] = 20; toApp(o, 1 + SIGNATURE_SIZE); return;
        case 36: {                                    // trace
            if (n <= 10 || n - 10 >= MAX_PACKET_PAYLOAD - 5) break;
            const uint8_t len = n - 10, sz = f[9] & 3;
            if ((len >> sz) > MAX_PATH_SIZE || len % (1 << sz)) { err(6); return; }
            uint32_t auth;
            memcpy(&auth, f + 5, 4);
            mesh::Packet *p = createTrace(v, auth, f[9]);
            if (!p) { err(3); return; }
            sendDirect(p, f + 10, len);
            sent(0, v, calcDirectTimeoutMillisFor(_radio->getEstAirtimeFor(p->payload_len + p->path_len + 2), len >> sz));
            return; }
        case 37: if (n < 5) break; if (v < 100000 || v > 999999) { err(6); return; } okIf(setPhonePin(v), 5); return;   // valid from the next start of the link
        case 38: if (n < 2) break; app.manualAdd = f[1]; if (n >= 3) app.telemetry = f[2] & 0x3F; if (n >= 4) app.locPolicy = f[3]; if (n >= 5) app.multiAcks = f[4]; okIf(saveApp(), 5); return;
        case 39: if (!(c = who(f, n, 4))) { err(2); return; } { const int r = sendRequest(*c, 0x03, tag, timeout); asked(r, pTelemetry, tag); return; }
        case 40: { const uint8_t b = 21; toApp(&b, 1); return; }
        case 42: {
            if (n < 34) break;
            for (auto &h : heardPath) if (h.at && !memcmp(h.key, f + 2, 7)) {
                o[0] = 22; memcpy(o + 1, &h.at, 4); o[5] = h.len;
                toApp(o, 6 + mesh::Packet::writePath(o + 6, h.path, h.len));
                return;
            }
            err(2);
            return; }
        case 50: if (n < 34) break; if (!(c = who(f, n, 1))) { err(2); return; } { const int r = sendRequest(*c, f + 33, n - 33, tag, timeout); asked(r, pReq, tag); return; }
        case 52: {                                    // find the path: a telemetry request to everybody
            if (n < 34 || f[1]) break;
            if (!(c = who(f, n, 2))) { err(2); return; }
            uint8_t q[9] = {0x03, uint8_t(~0x01)};
            getRNG()->random(q + 5, 4);
            const uint8_t was = c->out_path_len;
            c->out_path_len = OUT_PATH_UNKNOWN;
            const int r = sendRequest(*c, q, sizeof q, tag, timeout);
            c->out_path_len = was;
            asked(r, pDiscovery, tag);
            return; }
        case 54: if (n < 2 || f[1] > 1) break; unscoped = f[1] == 1; scopeOnceSet = !unscoped && n >= 18; if (scopeOnceSet) memcpy(scopeOnce, f + 2, 16); ok(); return;
        case 55: { if (n < 2 || !(f[1] & 0x80)) break; mesh::Packet *p = createControlData(f + 1, n - 1); if (p) sendZeroHop(p); okIf(p, 3); return; }
        case 56: {                                    // statistics
            if (n < 2 || f[1] > 2) { err(6); return; }
            int i = 0;
            auto put = [&](const void *d, int k) { memcpy(o + i, d, k); i += k; };
            o[i++] = 24; o[i++] = f[1];
            if (f[1] == 0) { const uint16_t mv = ultraBatteryMillivolt(); const uint32_t up = millis() / 1000; put(&mv, 2); put(&up, 4); put(&_err_flags, 2); o[i++] = _mgr->getOutboundTotal(); }
            else if (f[1] == 1) { const int16_t nf = _radio->getNoiseFloor(); const uint32_t a = getTotalAirTime() / 1000, b = getReceiveAirTime() / 1000;
                put(&nf, 2); o[i++] = (int8_t)rxRssi; o[i++] = (int8_t)(rxSnr * 4); put(&a, 4); put(&b, 4); }
            else { const uint32_t sf = getNumSentFlood(), sd = getNumSentDirect(), rf = getNumRecvFlood(), rd = getNumRecvDirect(), all[7] = {rf + rd, sf + sd, sf, sd, rf, rd, 0}; put(all, 28); }
            toApp(o, i);
            return; }
        case 57: {                                    // anonymous request
            if (n <= 33) break;
            ContactInfo x{};
            if (!(c = who(f, n, 1))) { memcpy(x.id.pub_key, f + 1, 32); x.type = ADV_TYPE_NONE; x.lastmod = utcNow(); if (addContact(x)) c = &x; }
            if (!c) { err(3); return; }
            const int r = sendAnonReq(*c, f + 33, n - 33, tag, timeout);
            asked(r, pReq, tag);
            return; }
        case 58: if (n < 2) break; app.autoAdd = f[1]; if (n >= 3) app.autoAddHops = min<uint8_t>(f[2], 64); okIf(saveApp(), 5); return;
        case 59: { const uint8_t b[3] = {25, app.autoAdd, app.autoAddHops}; toApp(b, 3); return; }
        case 60: { const uint8_t b = 26; toApp(&b, 1); return; }   // the watch is no repeater: no frequency for it
        case 61: if (n < 3 || f[1]) break; if (f[2] > 2) { err(6); return; } app.pathMode = f[2]; okIf(saveApp(), 5); return;
        case 63: {
            if (n >= 48) { if (!f[1] || !memchr(f + 1, 0, 31)) { err(6); return; } strlcpy(app.scopeName, (const char *)f + 1, 32); memcpy(app.scopeKey, f + 32, 16); }
            else { app.scopeName[0] = 0; memset(app.scopeKey, 0, 16); }
            okIf(saveApp(), 5);
            return; }
        case 64: { o[0] = 28; if (!app.scopeName[0]) { toApp(o, 1); return; } StrHelper::strzcpy((char *)o + 1, app.scopeName, 31); memcpy(o + 32, app.scopeKey, 16); toApp(o, 48); return; }
        }
        Serial.printf("[Handy] Befehl %u (%u B) nicht unterstuetzt\n", cmd, (unsigned)n);
        err(1);
    }
    void appList() {                                  // contacts one by one, never faster than Bluetooth takes them
        ContactInfo c;
        for (int turns = 0; listing && turns < 40 && UltraPhone::room() > 6; ++turns) {
            if (getContactByIdx(listAt, c)) {
                ++listAt;
                if (c.type == ADV_TYPE_NONE || c.lastmod <= listSince) continue;
                listNewest = max(listNewest, c.lastmod);
                contactFrame(3, c);
            } else {
                uint8_t b[5] = {4};
                memcpy(b + 1, &listNewest, 4);
                toApp(b, 5);
                listing = false;
            }
        }
    }
    void appLoop() {
        if (!UltraPhone::connected()) { listing = false; scopeOnceSet = unscoped = false; return; }
        static uint8_t f[UltraPhone::kFrame + 1];
        for (int i = 0; i < 4 && UltraPhone::room() > 2; ++i) {
            const size_t n = UltraPhone::receive(f);
            if (!n) break;
            appCommand(f, n);
        }
        if (listing) appList();
    }
