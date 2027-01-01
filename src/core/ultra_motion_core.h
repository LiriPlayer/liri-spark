// Movement from WLAN paths: pure rules without hardware, tested on the PC (vorbereitung/bewegung/erkennung/test_motion.cpp).
// One number per path: how much the shape of the 52 carriers varies within one second, compared with the calm
// this path had lately. Measured 30.12.2026: calm up to 1.4 x (stick), door 3-6 x; behind the wall routers ~2 x, stick 1.3 x.
#pragma once
#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <string.h>
namespace UltraMotionCore {
constexpr int carriers = 52, parts = 4, calmMax = 180, calmMin = 10;
constexpr uint32_t partUs = 250000;
constexpr float stickAt = 1.8f, routerAt = 1.5f, routerAlone = 3.0f;
// Second rule (night 30.12.2026): quarter-second means. A body changes neighbouring carriers together, noise changes each
// on its own; so the common change is divided by the spread that packet noise alone would give. Nothing to learn, so
// somebody walking for minutes cannot become the new calm.
// Stick: 2 s back. Router: changes over half a second, 3 s of them, without the four largest: a router now and then
// jumps by itself (one of them every ~70 s), a person keeps changing.
constexpr int longParts = 8, apart = 3, steps = 12, stepBack = 2, jumps = 4, kept = steps + stepBack;
// The score grows with the packet rate, also for tiny real changes of an empty room. So the change must also have a size,
// which is the same at every rate (30.12.2026: calm nights up to 3900, weakest walk 12300, 12 to 100 packets/s compared).
constexpr float stickSize = 6000;
constexpr float stickScore = 20, routerScore = 25, routerPair = 12;
struct Mean { bool good; float mean[carriers], noise[carriers]; };
struct Part { int n; float sum[carriers], square[carriers]; };
struct Track {
    Part part[parts];
    float calm[calmMax];          // one value per second, the last three minutes
    int now, filled, calmN, calmAt, second;
    uint32_t from;
    bool begun;
    float value, base, ratio;     // ratio 0 = not known yet
    Mean mean[kept];
    int meanAt, meanN;
    float score, moving, size; bool scored, stepped;     // second rule: stick, router
    int hits;                     // quarter seconds in a row above stickScore
};
inline void restart(Track &t) { memset(t.part, 0, sizeof t.part); t.now = t.filled = 0; t.begun = false; t.ratio = 0; t.meanAt = t.meanN = 0; t.score = t.moving = t.size = 0; t.scored = t.stepped = false; t.hits = 0; }
inline float pick(float *v, int n, int k) { std::nth_element(v, v + k, v + n); return v[k]; }
inline void together(Track &t) {
    const Part &p = t.part[t.now];
    Mean &m = t.mean[t.meanAt];
    t.meanAt = (t.meanAt + 1) % kept;
    m.good = p.n >= 3;
    if (m.good) for (int k = 0; k < carriers; ++k) {
        m.mean[k] = p.sum[k] / p.n;
        m.noise[k] = std::max(0.f, p.square[k] / p.n - m.mean[k] * m.mean[k]) / (p.n - 1);
    }
    t.meanN = m.good ? std::min(t.meanN + 1, kept) : 0;             // good ones in a row
    auto back = [&](int i) -> const Mean & { return t.mean[(t.meanAt + 2 * kept - 1 - i) % kept]; };   // 0 = newest
    t.scored = t.stepped = false; t.score = t.moving = t.size = 0;
    if (t.meanN >= longParts) {
        float mid[carriers] = {}, noise[carriers] = {}, common = 0, expected = 0;
        for (int i = 0; i < longParts; ++i) for (int k = 0; k < carriers; ++k) { mid[k] += back(i).mean[k] / longParts; noise[k] += back(i).noise[k] / longParts; }
        for (int i = 0; i < longParts; ++i) for (int k = 0; k + apart < carriers; ++k)
            common += (back(i).mean[k] - mid[k]) * (back(i).mean[k + apart] - mid[k + apart]);
        for (int k = 0; k + apart < carriers; ++k) expected += noise[k] * noise[k + apart];
        t.size = 1e6f * common / (longParts - 1);
        if (expected > 0) { t.score = common / sqrtf(expected * (longParts - 1)); t.scored = true; }
    }
    t.hits = t.scored && t.score > stickScore && t.size > stickSize ? t.hits + 1 : 0;
    if (t.meanN >= kept) {
        float change[steps], expected = 0, sum = 0;
        for (int i = 0; i < steps; ++i) {
            const Mean &x = back(i), &y = back(i + stepBack);
            float c = 0;
            for (int k = 0; k + apart < carriers; ++k) {
                c += (x.mean[k] - y.mean[k]) * (x.mean[k + apart] - y.mean[k + apart]);
                expected += (x.noise[k] + y.noise[k]) * (x.noise[k + apart] + y.noise[k + apart]);
            }
            change[i] = c;
        }
        std::sort(change, change + steps);
        for (int i = 0; i < steps - jumps; ++i) sum += change[i];
        if (expected > 0) { t.moving = sum / sqrtf(expected / steps * (steps - jumps)); t.stepped = true; }
    }
}
inline void close(Track &t) {
    together(t);
    if (t.filled < parts) ++t.filled;
    if (t.filled == parts) {
        int n = 0;
        for (auto &p : t.part) n += p.n;
        if (n >= 12) {
            float dev[carriers];
            for (int k = 0; k < carriers; ++k) {
                float s = 0, q = 0;
                for (auto &p : t.part) { s += p.sum[k]; q += p.square[k]; }
                const float m = s / n;
                dev[k] = sqrtf(std::max(0.f, q / n - m * m));
            }
            t.value = pick(dev, carriers, carriers / 2);
            if (++t.second >= parts) {
                t.second = 0;
                t.calm[t.calmAt] = t.value;
                t.calmAt = (t.calmAt + 1) % calmMax;
                if (t.calmN < calmMax) ++t.calmN;
                float copy[calmMax];
                memcpy(copy, t.calm, t.calmN * sizeof(float));
                t.base = pick(copy, t.calmN, t.calmN / 5);
            }
            t.ratio = t.calmN >= calmMin && t.base > 0 ? t.value / t.base : 0;
        } else t.ratio = 0;
    }
    t.now = (t.now + 1) % parts;
    memset(&t.part[t.now], 0, sizeof(Part));
}
// us: receive time of the chip, wraps. true = a new ratio is there.
inline bool feed(Track &t, uint32_t us, const uint8_t *a) {
    bool fresh = false;
    if (t.begun && us - t.from >= 4 * partUs) restart(t);          // gap: do not mix before and after
    if (!t.begun) { t.begun = true; t.from = us; }
    while (us - t.from >= partUs) { close(t); t.from += partUs; fresh = true; }
    float mean = 0;
    for (int k = 0; k < carriers; ++k) mean += a[k];
    mean /= carriers;
    if (mean < 1) return fresh;
    Part &p = t.part[t.now];
    ++p.n;
    for (int k = 0; k < carriers; ++k) { const float v = a[k] / mean; p.sum[k] += v; p.square[k] += v * v; }
    return fresh;
}
// A stick counts alone. A router has single restless seconds, so two of them have to agree; alone only clearly.
inline void decide(const float *ratio, const bool *stick, int n, bool *active) {
    int routers = 0;
    for (int i = 0; i < n; ++i) routers += !stick[i] && ratio[i] > routerAt;
    for (int i = 0; i < n; ++i)
        active[i] = stick[i] ? ratio[i] > stickAt : ratio[i] > routerAt && (routers >= 2 || ratio[i] > routerAlone);
}
// Night of 30.12.2026 (3 h, 19 recordings): a weak router alone rose to 104 again and again while stick and second router
// stayed calm, and the stick had single quarter seconds just above 20. So the stick needs two in a row and routers have to
// agree. Only where one router is all there is, it counts alone: rather restless than blind.
inline void decideNew(const Track *const *t, const bool *stick, int n, bool *active) {
    int routers = 0, heard = 0; bool withStick = false;
    for (int i = 0; i < n; ++i) {
        if (stick[i]) { withStick |= t[i]->scored; continue; }
        heard += t[i]->stepped;
        routers += t[i]->moving > routerPair;
    }
    const bool lone = !withStick && heard == 1;
    for (int i = 0; i < n; ++i)
        active[i] = stick[i] ? t[i]->hits >= 2 : (routers >= 2 && t[i]->moving > routerPair) || (lone && t[i]->moving > routerScore);
}
inline int percent(float ratio) { return ratio <= 1 ? 0 : std::min(100, int((ratio - 1) * 25 + 0.5f)); }   // 5 x = full
// Strength of the new rule: how far above its own threshold, in powers of ten. At the threshold 10 %, 100 x = 100 %.
inline float above(const Track &t, bool stick) { return stick ? std::min(t.score / stickScore, t.size / stickSize) : t.moving / routerPair; }
inline int percentNew(float above) { return above <= 1 ? 0 : std::min(100, int(10 + 45 * log10f(above) + 0.5f)); }
} // namespace UltraMotionCore
