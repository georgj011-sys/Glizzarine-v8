#pragma once
// Weird FX for the KeyLab pads: 16 effects that bend the whole synth output in very different directions.
// Each one runs while its pad is held (or latched), fades in and out without clicks and has Intensity + Mix.
// Effects that are switched on run one after the other; the "space" FX share one huge dark reverb whose tail
// keeps ringing after you let go. Bass stays mono, wet signals are high-passed where they would muddy the mix.
// No allocation in process(), no JUCE dependency (used by the plugin and the offline renderer).
#include <vector>
#include <cmath>
#include <cstdint>
#include <algorithm>

class PadFX
{
public:
    enum Id { FreezeCloud = 0, GrainCloud, Chaos, Stutter, TapeStop, ReverseSpace, Abyss, Implosion,
              Ascension, SpectralSmear, AlienRing, MetalResonator, Underwater, Swarm, Wormhole, Doppler, Count };

    static const char* name (int i)
    {
        static const char* n[Count] = { "Freeze Cloud", "Granular Cloud", "Chaos", "Stutter", "Tape Stop", "Reverse Space",
                                        "Abyss", "Implosion", "Ascension", "Spectral Smear", "Alien Ring", "Metal Resonator",
                                        "Underwater", "Swarm", "Wormhole", "Doppler" };
        return n[std::clamp (i, 0, Count - 1)];
    }
    static const char* group (int i)
    {
        static const char* g[Count] = { "TIME", "TEXTURE", "PITCH", "TIME", "TIME", "SPACE", "DEPTH", "GRAVITY",
                                        "SPACE", "SPECTRAL", "ALIEN", "METAL", "TEXTURE", "CREATURE", "SPACE", "MOTION" };
        return g[std::clamp (i, 0, Count - 1)];
    }
    static const char* describe (int i)
    {
        static const char* d[Count] = {
            "Grabs the last second and lets it hang in the air as a slowly drifting cloud of grains.",
            "Tears the sound into tiny grains that bubble and rise like air in water. More = denser, wilder pitches.",
            "Every step the sound jumps to a random octave and position. More = faster steps, bigger jumps.",
            "Repeats the last slice in time with the song. More = shorter slices and each repeat falls in pitch.",
            "The tape slows down to a stop. More = faster stop.",
            "Plays everything backwards into a giant room. More = longer reverse chunks, more room.",
            "An octave and two octaves below, a resonant rumble that growls and moves. Bass stays mono.",
            "Blows the sound apart into scattered blocks, then sucks them back in: they shrink, speed up and collapse into one point. More = faster, more violent.",
            "The sound spirals up forever (endless rising pitch) into a bright space.",
            "Melts the sound into an endless spectral fog: notes blur into each other and hang in the air. More = longer smear and a bright shimmer.",
            "Ring modulation with a drifting carrier: metallic, alien, unpredictable. Bass is kept clean.",
            "Resonating metal bars tuned to D ring along with everything you play.",
            "Muffled, wobbling and bubbling, as if the music was under water.",
            "Your sound becomes a swarm: many buzzing, detuned copies that crawl around you. More = wilder, wider and creepier.",
            "A swirling flanger falling into an endless octave-down feedback spiral.",
            "The sound flies past you from left to right and back, with real pitch shift and distance." };
        return d[std::clamp (i, 0, Count - 1)];
    }
    static float defaultMix (int i)
    {
        static const float m[Count] = { 1.0f, 0.8f, 1.0f, 1.0f, 1.0f, 0.9f, 0.7f, 0.9f, 0.8f, 0.8f, 0.8f, 0.75f, 1.0f, 0.8f, 0.8f, 1.0f };
        return m[std::clamp (i, 0, Count - 1)];
    }

    void prepare (double sampleRate)
    {
        sr = (float) std::max (8000.0, sampleRate);
        size = 1; while (size < (int64_t) (sr * 8.0f)) size <<= 1;
        mask = size - 1;
        hl.assign ((size_t) size, 0.0f); hr.assign ((size_t) size, 0.0f);
        frzLen = (int) (sr * 1.0f);
        frzL.assign ((size_t) frzLen + 8, 0.0f); frzR.assign ((size_t) frzLen + 8, 0.0f);
        stLen = (int) (sr * 1.0f);
        stL.assign ((size_t) stLen + 8, 0.0f); stR.assign ((size_t) stLen + 8, 0.0f);
        lsize = 1; while (lsize < (int64_t) (sr * 0.7f)) lsize <<= 1;
        lmask = lsize - 1;
        loopL.assign ((size_t) lsize, 0.0f); loopR.assign ((size_t) lsize, 0.0f); abyssBuf.assign ((size_t) lsize, 0.0f);
        dsize = 1; while (dsize < (int64_t) (sr * 0.12f)) dsize <<= 1;
        dmask = dsize - 1;
        dlL.assign ((size_t) dsize, 0.0f); dlR.assign ((size_t) dsize, 0.0f);
        flL.assign ((size_t) dsize, 0.0f); flR.assign ((size_t) dsize, 0.0f);
        spec.prepare (sr);
        for (auto& c : combs) { c.buf.assign (8192, 0.0f); c.w = 0; c.lp = 0.0f; }
        space.prepare (sr);
        attC = 1.0f - std::exp (-1.0f / (0.012f * sr));
        smC = 1.0f - std::exp (-1.0f / (0.05f * sr));
        for (int i = 0; i < Count; ++i)
        {
            relC[i] = 1.0f - std::exp (-1.0f / (releaseSec (i) * sr));
            slot[i].mix = slot[i].tMix = defaultMix (i);
        }
        reset();
    }

    void reset()
    {
        std::fill (hl.begin(), hl.end(), 0.0f); std::fill (hr.begin(), hr.end(), 0.0f);
        std::fill (loopL.begin(), loopL.end(), 0.0f); std::fill (loopR.begin(), loopR.end(), 0.0f);
        for (auto* v : { &dlL, &dlR, &flL, &flR, &abyssBuf }) std::fill (v->begin(), v->end(), 0.0f);
        for (auto& c : combs) { std::fill (c.buf.begin(), c.buf.end(), 0.0f); c.lp = 0.0f; }
        for (auto& g : grains) g.on = false;
        for (auto& s : slot) { const float m = s.tMix, it = s.tInt; const bool on = s.on; s = Slot(); s.mix = s.tMix = m; s.inten = s.tInt = it; s.on = on; }
        for (auto& f : filt) f.reset();
        for (auto& m : mb) m.reset();
        space.reset(); spec.reset();
        w = 8; spaceHold = 0;
        rng = 0x9e3779b9u;
    }

    void setSeed (uint32_t s) { rng = s ? s : 1u; }
    void setTempo (double b) { if (std::isfinite (b)) bpm = (float) std::clamp (b, 30.0, 300.0); }
    void setIntensity (int id, float v) { if (id >= 0 && id < Count && std::isfinite (v)) slot[id].tInt = std::clamp (v, 0.0f, 1.0f); }
    void setMix (int id, float v)       { if (id >= 0 && id < Count && std::isfinite (v)) slot[id].tMix = std::clamp (v, 0.0f, 1.0f); }
    bool isOn (int id) const { return id >= 0 && id < Count && slot[id].on; }
    float level (int id) const { return id >= 0 && id < Count ? slot[id].wet : 0.0f; }
    int heals() const { return healCount; }

    void set (int id, bool on)
    {
        if (id < 0 || id >= Count) return;
        Slot& s = slot[id];
        if (on && ! s.on) start (id, s);
        s.on = on;
    }

    void process (float* L, float* R, int n)
    {
        if (L == nullptr || R == nullptr || n <= 0) return;
        for (int i = 0; i < n; ++i)
        {
            float dl = L[i], dr = R[i];
            if (! std::isfinite (dl)) dl = 0.0f;
            if (! std::isfinite (dr)) dr = 0.0f;
            hl[(size_t) (w & mask)] = dl; hr[(size_t) (w & mask)] = dr;
            float l = dl, r = dr, sendL = 0.0f, sendR = 0.0f;

            for (int id = 0; id < Count; ++id)
            {
                Slot& s = slot[id];
                if (! s.on && s.wet < 1.0e-5f) { s.wet = 0.0f; continue; }
                s.wet += ((s.on ? 1.0f : 0.0f) - s.wet) * (s.on ? attC : relC[id]);
                s.inten += (s.tInt - s.inten) * smC;
                s.mix += (s.tMix - s.mix) * smC;
                if (s.on) s.time += 1.0f / sr;
                const float ws = s.wet * s.wet * (3.0f - 2.0f * s.wet);     // S-curve: no corner at start or end
                const float wm = ws * s.mix;
                float yl = 0.0f, yr = 0.0f, send = 0.0f;
                const float duck = run (id, s, l, r, yl, yr, send);
                l = l * (1.0f - duck * wm) + yl * makeup[id] * wm;
                r = r * (1.0f - duck * wm) + yr * makeup[id] * wm;
                if (send > 0.0f) { sendL += yl * send * wm; sendR += yr * send * wm; spaceHold = (int) (sr * 12.0f); }
            }

            if (spaceHold > 0)
            {
                --spaceHold;
                float ol, orr;
                space.tick (sendL, sendR, ol, orr);
                l += ol; r += orr;
            }

            // safety: soft limit far above normal levels, heal on NaN
            l = guard (l); r = guard (r);
            if (! std::isfinite (l) || ! std::isfinite (r)) { ++healCount; reset(); l = dl; r = dr; }
            L[i] = l; R[i] = r;
            ++w;
        }
    }

    // loudness match of each effect against the dry sound (measured with tools/padfx_level.py)
    float makeup[Count] = { 1.65f, 0.87f, 1.02f, 1.21f, 1.00f, 1.21f, 0.86f, 1.38f, 1.65f, 1.65f, 1.21f, 1.09f, 1.15f, 1.45f, 0.90f, 1.46f };

private:
    static constexpr float kPi = 3.14159265358979f, kTwoPi = 6.28318530717959f;

    static float releaseSec (int id)
    {
        static const float r[Count] = { 0.35f, 0.25f, 0.05f, 0.02f, 0.03f, 0.2f, 0.4f, 0.3f, 0.5f, 1.2f, 0.08f, 0.6f, 0.15f, 0.3f, 0.4f, 0.2f };
        return r[std::clamp (id, 0, Count - 1)];
    }
    static float guard (float x) { const float a = std::abs (x); return a < 2.0f ? x : std::copysign (2.0f + std::tanh (a - 2.0f), x); }

    float rand01() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float) (rng & 0xffffff) / 16777216.0f; }
    float randBi() { return rand01() * 2.0f - 1.0f; }

    static float hermite (const float* b, int64_t m, double pos)
    {
        if (! std::isfinite (pos)) return 0.0f;
        const double fl = std::floor (pos);
        const int64_t i = (int64_t) fl; const float f = (float) (pos - fl);
        const float xm1 = b[(i - 1) & m], x0 = b[i & m], x1 = b[(i + 1) & m], x2 = b[(i + 2) & m];
        const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
    static float linear (const std::vector<float>& b, double pos)
    {
        const int n = (int) b.size() - 2;
        if (! std::isfinite (pos) || n < 1) return 0.0f;
        pos = std::clamp (pos, 0.0, (double) n);
        const int i = (int) pos; const float f = (float) (pos - i);
        return b[(size_t) i] + (b[(size_t) i + 1] - b[(size_t) i]) * f;
    }
    float g (float fc) const { return std::tan (kPi * std::clamp (fc, 10.0f, 0.45f * sr) / sr); }

    struct SVF
    {
        float ic1 = 0.0f, ic2 = 0.0f, lp = 0.0f, bp = 0.0f, hp = 0.0f;
        void reset() { ic1 = ic2 = lp = bp = hp = 0.0f; }
        void tick (float x, float gg, float k)
        {
            const float a1 = 1.0f / (1.0f + gg * (gg + k)), a2 = gg * a1, a3 = gg * a2;
            const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
            lp = v2; bp = v1; hp = x - k * v1 - v2;
        }
    };

    // keeps everything below 150 Hz mono (Linkwitz-Riley 4th order), used on wide moving effects
    struct MonoBass
    {
        SVF a[4], b[4];
        void reset() { for (auto& f : a) f.reset(); for (auto& f : b) f.reset(); }
        void tick (float& l, float& r, float gg)
        {
            const float k = 1.41421356f;
            a[0].tick (l, gg, k); a[1].tick (a[0].lp, gg, k); a[2].tick (l, gg, k); a[3].tick (a[2].hp, gg, k);
            b[0].tick (r, gg, k); b[1].tick (b[0].lp, gg, k); b[2].tick (r, gg, k); b[3].tick (b[2].hp, gg, k);
            const float low = 0.5f * (a[1].lp + b[1].lp);
            l = low + a[3].hp; r = low + b[3].hp;
        }
    };

    // pitch shifter: two crossfaded taps that drift through a window (any ratio, reads from a ring buffer)
    struct Shifter
    {
        double ph = 0.0;
        void read (const float* bl, const float* br, int64_t m, int64_t wi, double ratio, double base, double win, float& yl, float& yr)
        {
            ph += (1.0 - ratio) / win; ph -= std::floor (ph);
            double p2 = ph + 0.5; if (p2 >= 1.0) p2 -= 1.0;
            const double d1 = base + 3.0 + ph * win, d2 = base + 3.0 + p2 * win;
            // constant power and smooth at both ends (no corner in the gain where a tap jumps)
            const double s1 = std::sin (3.14159265358979 * ph);
            const double q = 0.5 * 3.14159265358979 * s1 * s1;
            const float g1 = (float) std::sin (q), g2 = (float) std::cos (q);
            yl = hermite (bl, m, (double) wi - d1) * g1 + hermite (bl, m, (double) wi - d2) * g2;
            yr = br == nullptr ? yl : hermite (br, m, (double) wi - d1) * g1 + hermite (br, m, (double) wi - d2) * g2;
        }
    };

    struct Grain { bool on = false; double pos = 0.0, inc = 1.0, dinc = 0.0; int age = 0, len = 1, edge = 0, owner = 0; float gl = 0.7f, gr = 0.7f, amp = 1.0f; };
    enum { OwnFreeze = 0, OwnCloud = 1, OwnImplosion = 2 };

    struct Comb { std::vector<float> buf; int w = 0; float lp = 0.0f; };

    struct Allpass
    {
        std::vector<float> b; int i = 0;
        void prepare (int n) { b.assign ((size_t) std::max (1, n), 0.0f); i = 0; }
        void reset() { std::fill (b.begin(), b.end(), 0.0f); }
        float tick (float x, float c)
        {
            const float d = b[(size_t) i], v = x - c * d;
            b[(size_t) i] = v; if (++i >= (int) b.size()) i = 0;
            return d + c * v;
        }
    };

    // one big, dark 8-line reverb shared by the space FX; its tail rings on after the pad is released
    struct Space
    {
        std::vector<float> line[8]; int idx[8] = {}; float lp[8] = {}, fb[8] = {};
        Allpass apL[2], apR[2];
        SVF hpL, hpR, lpL, lpR;
        float ghp = 0.0f, glp = 0.0f;
        void prepare (float s)
        {
            static const int base[8] = { 1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116 };
            const float scale = 1.7f * s / 44100.0f;
            for (int i = 0; i < 8; ++i)
            {
                const int n = std::max (16, (int) (base[i] * scale));
                line[i].assign ((size_t) n, 0.0f); idx[i] = 0;
                fb[i] = std::pow (10.0f, -3.0f * (float) n / (7.0f * s));    // about 7 s decay
            }
            apL[0].prepare ((int) (0.0047f * s)); apL[1].prepare ((int) (0.0113f * s));
            apR[0].prepare ((int) (0.0053f * s)); apR[1].prepare ((int) (0.0127f * s));
            ghp = std::tan (3.14159265f * 160.0f / s); glp = std::tan (3.14159265f * 5500.0f / s);
        }
        void reset()
        {
            for (auto& l : line) std::fill (l.begin(), l.end(), 0.0f);
            for (auto& v : lp) v = 0.0f;
            for (auto& a : apL) a.reset(); for (auto& a : apR) a.reset();
            hpL.reset(); hpR.reset(); lpL.reset(); lpR.reset();
        }
        void tick (float inL, float inR, float& oL, float& oR)
        {
            hpL.tick (inL, ghp, 1.414f); hpR.tick (inR, ghp, 1.414f);
            lpL.tick (hpL.hp, glp, 1.414f); lpR.tick (hpR.hp, glp, 1.414f);
            const float xl = apL[1].tick (apL[0].tick (lpL.lp, 0.6f), 0.6f);
            const float xr = apR[1].tick (apR[0].tick (lpR.lp, 0.6f), 0.6f);
            float o[8], sum = 0.0f;
            for (int i = 0; i < 8; ++i) { const float v = line[i][(size_t) idx[i]]; lp[i] += 0.32f * (v - lp[i]); o[i] = lp[i]; sum += o[i]; }
            sum *= 0.25f;
            for (int i = 0; i < 8; ++i)
            {
                line[i][(size_t) idx[i]] = (o[i] - sum) * fb[i] + ((i & 1) ? xr : xl) * 0.5f;
                if (++idx[i] >= (int) line[i].size()) idx[i] = 0;
            }
            oL = (o[0] + o[2] - o[4] + o[6]) * 0.35f;
            oR = (o[1] - o[3] + o[5] + o[7]) * 0.35f;
        }
    };

    struct Slot
    {
        bool on = false;
        float wet = 0.0f, inten = 0.5f, tInt = 0.5f, mix = 1.0f, tMix = 1.0f, time = 0.0f;
        double rp = 0.0, rate = 1.0, ph = 0.0, ph2 = 0.0, cnt = 0.0;
        int step = 0, rep = 0, prevLen = 0;
        float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f, e = 0.0f, f = 0.0f, pan = 0.0f, pan2 = 0.0f, xf = 1.0f, hold = 1.0f;
        Shifter sh[3];
    };

    void start (int id, Slot& s)
    {
        const float m = s.tMix, it = s.tInt, wt = s.wet;
        Shifter keep[3] = { s.sh[0], s.sh[1], s.sh[2] };
        s = Slot(); s.mix = s.tMix = m; s.inten = s.tInt = it; s.wet = wt;
        for (int k = 0; k < 3; ++k) s.sh[k] = keep[k];
        s.rp = (double) w; s.rate = 1.0;
        if (id == FreezeCloud)
        {
            for (int k = 0; k < frzLen; ++k)
            {
                const int64_t p = w - frzLen + k;
                frzL[(size_t) k] = hl[(size_t) (p & mask)]; frzR[(size_t) k] = hr[(size_t) (p & mask)];
            }
            frzL[(size_t) frzLen] = frzL[(size_t) frzLen - 1]; frzR[(size_t) frzLen] = frzR[(size_t) frzLen - 1];
            for (auto& gr : grains) if (gr.owner == OwnFreeze) gr.on = false;
        }
        if (id == Stutter)
        {
            for (int k = 0; k < stLen; ++k)
            {
                const int64_t p = w - stLen + k;
                stL[(size_t) k] = hl[(size_t) (p & mask)]; stR[(size_t) k] = hr[(size_t) (p & mask)];
            }
            stL[(size_t) stLen] = stL[(size_t) stLen - 1]; stR[(size_t) stLen] = stR[(size_t) stLen - 1];
        }
        if (id == MetalResonator) { s.hold = 0.0f; filt[18].reset(); for (auto& c : combs) { std::fill (c.buf.begin(), c.buf.end(), 0.0f); c.lp = 0.0f; } }
        if (id == GrainCloud) for (auto& gr : grains) if (gr.owner == OwnCloud) gr.on = false;
        if (id == Implosion) { for (auto& gr : grains) if (gr.owner == OwnImplosion) gr.on = false; s.step = 0; s.e = std::log2 (15000.0f); s.f = 0.85f; filt[8].reset(); filt[9].reset(); }
        if (id == SpectralSmear) spec.reset();
        if (id == Swarm) for (int v = 0; v < 6; ++v) { swDet[v] = swTgt[v] = randBi() * 20.0f; swFl[v] = rand01(); swRate[v] = 14.0f + 24.0f * rand01(); swPan[v] = rand01(); swPr[v] = 0.05f + 0.25f * rand01(); swCnt[v] = 0.0f; }
        if (id == Underwater || id == Wormhole)
        {
            for (int64_t k = 1; k <= dsize; ++k)
            {
                const int64_t p = w - k; const float a = hl[(size_t) (p & mask)], b = hr[(size_t) (p & mask)];
                if (id == Underwater) { dlL[(size_t) (p & dmask)] = a; dlR[(size_t) (p & dmask)] = b; }
                if (id == Wormhole) { flL[(size_t) (p & dmask)] = a; flR[(size_t) (p & dmask)] = b; }
            }
        }
        if (id == Wormhole || id == Abyss)
        {
            for (int64_t k = 1; k <= lsize; ++k)
            {
                const int64_t p = w - k; const float m = 0.5f * (hl[(size_t) (p & mask)] + hr[(size_t) (p & mask)]);
                if (id == Wormhole) { loopL[(size_t) (p & lmask)] = m * 0.6f; loopR[(size_t) (p & lmask)] = m * 0.6f; }
                else abyssBuf[(size_t) (p & lmask)] = m;
            }
        }
        if (id == Wormhole) { s.hold = 0.0f; s.a = s.b = 0.0f; }
        if (id == Chaos) { s.a = 1.0f; s.b = 1.0f; s.pan = 0.0f; s.pan2 = 0.0f; s.xf = 1.0f; s.cnt = 0.0; }
        if (id == AlienRing) { s.a = 200.0f; s.b = 200.0f; }
    }

    // one sample of effect `id`. x = running signal, y = effect output; returns how much of x is replaced (0..1)
    float run (int id, Slot& s, float xl, float xr, float& yl, float& yr, float& send)
    {
        const float I = s.inten;
        const float* HL = hl.data(); const float* HR = hr.data();
        switch (id)
        {
            case FreezeCloud:
            {
                const float density = 4.0f + 5.0f * I;
                s.cnt -= 1.0;
                if (s.cnt <= 0.0)
                {
                    const float len = (0.12f + 0.2f * rand01()) * sr;
                    s.cnt = len / density;
                    float ratio = std::exp2 (randBi() * I * 0.15f / 12.0f);
                    const float q = rand01();
                    if (q < 0.22f * I) ratio *= 2.0f; else if (q < 0.34f * I) ratio *= 0.5f;
                    const float maxStart = (float) frzLen - len * ratio - 8.0f;
                    if (maxStart > 4.0f) spawn ((double) (rand01() * maxStart + 2.0f), ratio, 0.0f, (int) len, randBi() * (0.45f + 0.55f * I), OwnFreeze);
                }
                float sl = 0.0f, srr = 0.0f; runGrains (OwnFreeze, sl, srr);
                const float gn = 1.25f / std::sqrt (density);
                yl = sl * gn; yr = srr * gn;
                mb[0].tick (yl, yr, g (150.0f));
                send = 0.15f + 0.3f * I;
                return 1.0f;
            }
            case GrainCloud:
            {
                const float rate = 18.0f + 170.0f * I;
                if (rand01() < rate / sr)
                {
                    const float len = (0.032f + 0.06f * rand01()) * sr;
                    float ratio = std::exp2 (randBi() * (0.1f + 0.4f * I) / 12.0f);
                    const float q = rand01();
                    if (q < 0.16f * I) ratio *= 0.5f; else if (q < 0.4f * I) ratio *= 2.0f;
                    const float chirp = rand01() * (0.15f + 0.55f * I);        // grains rise like bubbles
                    float back = (0.04f + rand01() * (0.12f + 0.6f * I)) * sr;
                    back = std::max (back, len * (ratio * (1.0f + chirp) - 1.0f) + 64.0f);
                    spawn ((double) w - back, ratio, ratio * chirp / len, (int) len, randBi() * (0.6f + 0.4f * I), OwnCloud);
                }
                float sl = 0.0f, srr = 0.0f; runGrains (OwnCloud, sl, srr);
                const float gn = 2.2f / std::sqrt (std::max (1.0f, rate * 0.05f));
                filt[0].tick (sl * gn, g (90.0f), 1.414f); filt[1].tick (srr * gn, g (90.0f), 1.414f);
                yl = filt[0].hp; yr = filt[1].hp;
                send = 0.2f;
                return 0.35f;
            }
            case Chaos:
            {
                const float beat = 60.0f / bpm;
                const float stepSec = beat / (float) (2 << std::min (2, (int) (I * 2.99f)));
                s.cnt -= 1.0;
                if (s.cnt <= 0.0)
                {
                    s.cnt = stepSec * sr;
                    // move the old setting to slot 2 and crossfade to a new random octave + position
                    s.b = s.a; s.pan2 = s.pan; s.sh[1] = s.sh[0];
                    const float q = rand01();
                    const int oct = q < 0.33f ? -1 : q < 0.6f ? 0 : 1;
                    s.a = std::exp2 ((float) oct);
                    s.pan = randBi() * (0.4f + 0.5f * I);
                    s.xf = 0.0f;
                }
                s.xf = std::min (1.0f, s.xf + 1.0f / (0.03f * sr));
                const double win = 0.06 * sr;
                float al, ar, bl, br;
                s.sh[0].read (HL, HR, mask, w, s.a, 0.0, win, al, ar);
                s.sh[1].read (HL, HR, mask, w, s.b, 0.0, win, bl, br);
                const float sm = s.xf * s.xf * (3.0f - 2.0f * s.xf);
                const float ga = std::sin (0.5f * kPi * sm), gb = std::cos (0.5f * kPi * sm);
                auto pan = [] (float p, float& gl, float& gr) { gl = std::cos ((p + 1.0f) * 0.25f * kPi) * 1.41421356f; gr = std::sin ((p + 1.0f) * 0.25f * kPi) * 1.41421356f; };
                float pl, pr, ql, qr; pan (s.pan, pl, pr); pan (s.pan2, ql, qr);
                yl = (al * pl) * ga + (bl * ql) * gb;
                yr = (ar * pr) * ga + (br * qr) * gb;
                mb[1].tick (yl, yr, g (150.0f));
                send = 0.08f;
                return 1.0f;
            }
            case Stutter:
            {
                const float beat = 60.0f / bpm;
                const int want = std::clamp ((int) (beat * sr / (float) (2 << std::min (2, (int) (I * 2.99f)))), 64, stLen - 4);
                if (s.prevLen == 0) { s.prevLen = want; s.rate = 1.0; }
                const int len = s.prevLen;                 // a new length only starts with the next repeat
                const double rate = s.rate;
                const double startPos = (double) (stLen - len);
                const float t = (float) s.ph;
                const float fadeN = 0.004f * sr;
                const float e0 = std::min (1.0f, std::min (t / fadeN, ((float) len - t) / fadeN));
                const float env = std::sin (0.5f * kPi * e0) * std::sin (0.5f * kPi * e0);
                yl = linear (stL, startPos + s.ph * rate) * env;
                yr = linear (stR, startPos + s.ph * rate) * env;
                s.ph += 1.0;
                if (s.ph >= len)
                {
                    s.ph = 0.0; ++s.rep;
                    if (want != s.prevLen) { s.prevLen = want; s.rep = 0; }
                    s.rate = std::exp2 (-std::min (12.0f, (float) s.rep * I) / 12.0f);
                }
                mb[3].tick (yl, yr, g (150.0f));
                return 1.0f;
            }
            case TapeStop:
            {
                const double T = 2.2 - 1.8 * I;
                s.rate = std::max (0.0, s.rate - 1.0 / (T * sr));
                s.rp += s.rate;
                const float fade = (float) std::min (1.0, s.rate * 5.0);
                const float rl = hermite (HL, mask, s.rp - 3.0), rr = hermite (HR, mask, s.rp - 3.0);
                const float fc = 250.0f + 17000.0f * (float) (s.rate * s.rate);
                filt[2].tick (rl, g (fc), 1.414f); filt[3].tick (rr, g (fc), 1.414f);
                yl = filt[2].lp * fade; yr = filt[3].lp * fade;
                mb[4].tick (yl, yr, g (150.0f));
                return 1.0f;
            }
            case ReverseSpace:
            {
                const double lc = (0.25 + 0.55 * I) * sr;
                s.ph += 1.0; if (s.ph >= lc) s.ph -= lc;
                double p2 = s.ph + 0.5 * lc; if (p2 >= lc) p2 -= lc;
                const float g1 = std::sin ((float) (s.ph / lc) * kPi), g2 = std::sin ((float) (p2 / lc) * kPi);
                const double d1 = 4.0 + 2.0 * s.ph, d2 = 4.0 + 2.0 * p2;
                yl = (hermite (HL, mask, (double) w - d1) * g1 + hermite (HL, mask, (double) w - d2) * g2) * 0.8f;
                yr = (hermite (HR, mask, (double) w - d1) * g1 + hermite (HR, mask, (double) w - d2) * g2) * 0.8f;
                mb[5].tick (yl, yr, g (150.0f));
                send = 0.35f + 0.55f * I;
                return 1.0f;
            }
            case Abyss:
            {
                const float m = 0.5f * (xl + xr);
                filt[4].tick (m, g (420.0f), 1.0f);
                // write the low band into the loop buffer and pitch it down from there
                abyssBuf[(size_t) (w & lmask)] = filt[4].lp;
                float o1, o2, dummy;
                s.sh[0].read (abyssBuf.data(), nullptr, lmask, w, 0.5, 0.0, 0.09 * sr, o1, dummy);
                s.sh[1].read (abyssBuf.data(), nullptr, lmask, w, 0.25, 0.0, 0.12 * sr, o2, dummy);
                float sub = 0.65f * o1 + (0.2f + 0.45f * I) * o2;
                // the growl: a resonant low-pass that wanders around 45-260 Hz
                s.cnt -= 1.0;
                if (s.cnt <= 0.0) { s.cnt = sr / (0.6f + 3.5f * I); s.b = rand01(); }
                s.a += (s.b - s.a) * (1.0f / (0.15f * sr));
                const float fc = 45.0f + (90.0f + 130.0f * I) * s.a;
                filt[5].tick (sub, g (fc), 0.45f - 0.2f * I);
                // rumble: slow noise amplitude flutter
                s.c += (std::abs (randBi()) - s.c) * (kTwoPi * (6.0f + 14.0f * I) / sr);
                const float amp = 1.0f - 0.5f * I + 0.5f * I * (s.c * 2.0f);
                const float out = (filt[5].lp * 0.8f + sub * 0.35f) * amp;
                yl = yr = out;
                send = 0.05f;
                return 0.15f;
            }
            case Ascension:
            {
                const double period = (9.0 - 6.0 * I) * sr;
                s.ph += 1.0 / period; s.ph -= std::floor (s.ph);
                float sl = 0.0f, srr = 0.0f;
                for (int v = 0; v < 3; ++v)
                {
                    double pv = s.ph + v / 3.0; pv -= std::floor (pv);
                    const double semis = -12.0 + 24.0 * pv;
                    float vl, vr;
                    s.sh[v].read (HL, HR, mask, w, std::exp2 (semis / 12.0), 0.0, 0.07 * sr, vl, vr);
                    const float gv = (float) std::pow (std::sin (3.14159265358979 * pv), 2.0);
                    const float p = std::sin (kTwoPi * (float) (pv + v * 0.37));
                    sl += vl * gv * (1.0f - 0.5f * p); srr += vr * gv * (1.0f + 0.5f * p);
                }
                sl *= 0.66f; srr *= 0.66f;
                filt[6].tick (sl, g (220.0f), 1.414f); filt[7].tick (srr, g (220.0f), 1.414f);
                yl = filt[6].hp; yr = filt[7].hp;
                mb[6].tick (yl, yr, g (150.0f));
                send = 0.45f + 0.3f * I;
                return 0.85f;
            }
            case Implosion:
            {
                // one cycle: an explosion scatters the sound into blocks (wide, pitched apart, far apart in time),
                // then the blocks are pulled back in: shorter, faster, closer in pitch and position, sinking and
                // darker, more of them reversed (sucked in), until everything collapses into one point. Repeat.
                const double period = (4.8 - 2.8 * I) * sr;
                s.ph += 1.0 / period;
                const bool burst = s.ph >= 1.0 || s.step == 0;
                if (burst) { s.ph -= std::floor (s.ph); s.step = 1; s.cnt = 0.02 * sr; }
                const float c = (float) s.ph;
                const float k = c < 0.3f ? 0.0f : (c - 0.3f) / 0.7f;          // 0 = scattered .. 1 = collapsed
                const float k2 = k * k, spread = 1.0f - k2;
                if (burst) for (int b = 0; b < 9; ++b) spawnBlock (1.0f, 0.0f, I, 0.32f);
                s.cnt -= 1.0;
                if (s.cnt <= 0.0)
                {
                    const float rate = 6.0f + (25.0f + 120.0f * I) * k2 * k;   // blocks per second, accelerating
                    s.cnt = sr / rate * (0.6f + 0.8f * rand01());
                    const float lenSec = 0.15f * std::pow (0.1f, k);
                    spawnBlock (spread, k, I, 1.0f / std::sqrt (std::max (1.0f, rate * lenSec)));
                }
                float sl = 0.0f, srr = 0.0f; runGrains (OwnImplosion, sl, srr);
                // tone falls dark and the level swells as it is sucked in; both glide (6 ms) so the burst never clicks
                const float sc = 1.0f / (0.006f * sr);
                s.e += (std::log2 (15000.0f) + k2 * std::log2 (0.16f) - s.e) * sc;
                s.f += (0.85f + 0.45f * k2 - s.f) * sc;
                const float fc = std::exp2 (s.e);
                filt[8].tick (sl, g (fc), 1.2f); filt[9].tick (srr, g (fc), 1.2f);
                const float swell = s.f;
                yl = filt[8].lp * swell; yr = filt[9].lp * swell;
                mb[7].tick (yl, yr, g (150.0f));
                send = 0.18f + 0.3f * spread * (0.5f + 0.5f * I);
                return 0.9f;
            }
            case SpectralSmear:
            {
                float ol, orr;
                spec.tick (xl, xr, I, rng, ol, orr);
                yl = ol; yr = orr;
                mb[12].tick (yl, yr, g (150.0f));
                send = 0.2f + 0.15f * I;
                return 0.8f;
            }
            case AlienRing:
            {
                s.cnt -= 1.0;
                if (s.cnt <= 0.0) { s.cnt = (0.25f + 1.2f * rand01()) * sr; s.b = 30.0f * std::exp2 (rand01() * (1.0f + 5.5f * I)); }
                s.a += (s.b - s.a) * (1.0f / (0.12f * sr));
                s.ph += s.a / sr; s.ph -= std::floor (s.ph);
                s.ph2 += s.a * 1.013f / sr; s.ph2 -= std::floor (s.ph2);
                const float gx = g (150.0f);
                filt[16].tick (xl, gx, 1.414f); filt[17].tick (xr, gx, 1.414f);
                yl = filt[16].hp * std::sin (kTwoPi * (float) s.ph) * 1.41f + filt[16].lp;
                yr = filt[17].hp * std::sin (kTwoPi * (float) s.ph2) * 1.41f + filt[17].lp;
                mb[8].tick (yl, yr, g (150.0f));
                return 1.0f;
            }
            case MetalResonator:
            {
                static const float ratios[6] = { 1.0f, 2.756f, 5.404f, 8.933f, 13.344f, 18.64f };
                const float base = 73.42f;   // D2, the tonic of the review phrase
                const float fb = 0.86f + 0.125f * I;
                filt[18].tick (0.5f * (xl + xr), g (180.0f), 1.414f);
                s.hold = std::min (1.0f, s.hold + 1.0f / (0.03f * sr));
                const float in = filt[18].hp * 0.5f * s.hold * s.hold;
                float ol = 0.0f, orr = 0.0f;
                for (int k = 0; k < 6; ++k)
                {
                    Comb& c = combs[k];
                    const float d = std::clamp (sr / (base * ratios[k]), 4.0f, 8000.0f);
                    double rp = (double) c.w - d; if (rp < 0) rp += 8192.0;
                    const int i0 = (int) rp; const float fr = (float) (rp - i0);
                    const float v = c.buf[(size_t) i0] + (c.buf[(size_t) ((i0 + 1) & 8191)] - c.buf[(size_t) i0]) * fr;
                    c.lp += 0.55f * (v - c.lp);
                    c.buf[(size_t) c.w] = in + c.lp * fb;
                    c.w = (c.w + 1) & 8191;
                    const float pan = (k & 1) ? 0.8f : 0.2f;
                    ol += v * (1.0f - pan); orr += v * pan;
                }
                const float norm = 3.2f * std::sqrt (1.0f - fb);
                yl = ol * norm; yr = orr * norm;
                mb[11].tick (yl, yr, g (150.0f));
                send = 0.15f;
                return 0.5f;
            }
            case Underwater:
            {
                dlL[(size_t) (w & dmask)] = xl; dlR[(size_t) (w & dmask)] = xr;
                s.ph += 0.13 / sr; s.ph -= std::floor (s.ph);
                s.ph2 += 0.47 / sr; s.ph2 -= std::floor (s.ph2);
                // bubbles: short rising wobbles of the delay
                if (rand01() < (2.0f + 10.0f * I) / sr) { s.e = 1.0f; s.f = 0.0f; }
                s.e *= std::exp (-1.0f / (0.07f * sr));
                s.f += (8.0f + 30.0f * (1.0f - s.e)) / sr;
                const float bubble = s.e * 0.0022f * sr * std::sin (kTwoPi * s.f);
                const float c1 = 0.012f * sr + 0.006f * sr * std::sin (kTwoPi * (float) s.ph2) + bubble;
                const float c2 = 0.015f * sr + 0.006f * sr * std::cos (kTwoPi * (float) s.ph2 * 1.3f) - bubble;
                const float wl = hermite (dlL.data(), dmask, (double) w - c1), wr = hermite (dlR.data(), dmask, (double) w - c2);
                const float fc = (320.0f + 650.0f * (1.0f - I)) * (1.0f + 0.35f * std::sin (kTwoPi * (float) s.ph));
                filt[19].tick (wl, g (fc), 0.9f); filt[20].tick (wr, g (fc * 1.07f), 0.9f);
                yl = filt[19].lp; yr = filt[20].lp;
                mb[9].tick (yl, yr, g (150.0f));
                return 1.0f;
            }
            case Swarm:
            {
                // six buzzing copies: each drifts in pitch, flutters like wings and crawls around the stereo field
                float sl = 0.0f, srr = 0.0f;
                const float depth = 0.35f + 0.55f * I;
                for (int v = 0; v < 6; ++v)
                {
                    swCnt[v] -= 1.0f;
                    if (swCnt[v] <= 0.0f) { swCnt[v] = (0.15f + 0.6f * rand01()) * sr; swTgt[v] = randBi() * (15.0f + 75.0f * I); }
                    swDet[v] += (swTgt[v] - swDet[v]) * (1.0f / (0.25f * sr));
                    double ratio = std::exp2 (swDet[v] / 1200.0);
                    if (v == 4 && I > 0.4f) ratio *= 2.0;            // one copy an octave up, one down at higher Intensity
                    if (v == 5 && I > 0.4f) ratio *= 0.5;
                    const float vg = (v >= 4) ? std::clamp ((I - 0.4f) * 2.5f, 0.0f, 1.0f) * 0.7f : 1.0f;
                    float vl, vr;
                    swSh[v].read (HL, HR, mask, w, ratio, (double) (v * 0.004f * sr), 0.045 * sr, vl, vr);
                    swFl[v] += swRate[v] * (1.0f + 0.6f * I) / sr; swFl[v] -= std::floor (swFl[v]);
                    const float wing = 0.5f + 0.5f * std::sin (kTwoPi * swFl[v]);
                    const float am = (1.0f - depth) + depth * wing * wing;
                    swPan[v] += swPr[v] * (0.5f + I) / sr; swPan[v] -= std::floor (swPan[v]);
                    const float p = (std::sin (kTwoPi * swPan[v]) * (0.5f + 0.5f * I) + 1.0f) * 0.25f * kPi;
                    const float m = 0.5f * (vl + vr) * am * vg;
                    sl += m * std::cos (p); srr += m * std::sin (p);
                }
                sl *= 0.62f; srr *= 0.62f;
                filt[21].tick (sl, g (120.0f), 1.414f); filt[22].tick (srr, g (120.0f), 1.414f);
                yl = filt[21].hp; yr = filt[22].hp;
                mb[13].tick (yl, yr, g (150.0f));
                send = 0.12f;
                return 0.6f;
            }
            case Wormhole:
            {
                s.hold = std::min (1.0f, s.hold + 1.0f / (0.25f * sr));   // feedback fades in, so the buffers never jump
                const float ramp = s.hold * s.hold;
                flL[(size_t) (w & dmask)] = xl - s.a * (0.5f + 0.4f * I) * ramp;
                flR[(size_t) (w & dmask)] = xr - s.b * (0.5f + 0.4f * I) * ramp;
                s.ph += (0.08 + 0.3 * I) / sr; s.ph -= std::floor (s.ph);
                const float d1 = (0.0006f + 0.006f * (0.5f + 0.5f * std::sin (kTwoPi * (float) s.ph))) * sr;
                const float d2 = (0.0006f + 0.006f * (0.5f - 0.5f * std::sin (kTwoPi * (float) s.ph))) * sr;
                s.a = hermite (flL.data(), dmask, (double) w - d1 - 3.0);
                s.b = hermite (flR.data(), dmask, (double) w - d2 - 3.0);
                // the spiral: a 300 ms loop that drops an octave on every pass
                const double base = 0.3 * sr;
                float sl, sr2;
                s.sh[0].read (loopL.data(), loopR.data(), lmask, w, 0.5, base, 0.08 * sr, sl, sr2);
                filt[23].tick (sl, g (70.0f), 1.414f); filt[24].tick (sr2, g (70.0f), 1.414f);
                const float fbs = (0.45f + 0.35f * I) * ramp;
                loopL[(size_t) (w & lmask)] = 0.5f * (xl + xr) * 0.6f + filt[24].hp * fbs;     // cross-feed L/R: it circles
                loopR[(size_t) (w & lmask)] = 0.5f * (xl + xr) * 0.6f + filt[23].hp * fbs;
                yl = (xl + s.a) * 0.6f + filt[23].hp * (0.3f + 0.4f * I);
                yr = (xr + s.b) * 0.6f + filt[24].hp * (0.3f + 0.4f * I);
                mb[10].tick (yl, yr, g (150.0f));
                send = 0.2f;
                return 0.7f;
            }
            case Doppler:
            {
                const double period = (4.0 - 2.8 * I) * sr;
                s.ph += 1.0 / period; s.ph -= std::floor (s.ph);
                const float x = std::sin (kTwoPi * (float) s.ph);
                const float dist = std::sqrt (x * x + 0.04f);
                const float delay = (0.002f + 0.04f * dist * (0.5f + 0.5f * I)) * sr;
                float vl = hermite (HL, mask, (double) w - delay - 3.0), vr = hermite (HR, mask, (double) w - delay - 3.0);
                const float amp = std::min (1.7f, 0.42f / dist);
                const float fc = std::clamp (2400.0f / dist, 1200.0f, 18000.0f);
                filt[25].tick (vl, g (fc), 1.414f); filt[26].tick (vr, g (fc), 1.414f);
                const float p = (x + 1.0f) * 0.25f * kPi;
                const float m = 0.5f * (filt[25].lp + filt[26].lp);
                yl = m * std::cos (p) * 1.41f * amp; yr = m * std::sin (p) * 1.41f * amp;
                mb[2].tick (yl, yr, g (150.0f));
                send = 0.12f;
                return 1.0f;
            }
            default: break;
        }
        yl = xl; yr = xr;
        return 0.0f;
    }

    void spawn (double pos, float ratio, float dinc, int len, float pan, int owner, int edge = 0, float amp = 1.0f)
    {
        for (auto& gr : grains)
        {
            if (gr.on) continue;
            gr.on = true; gr.pos = pos; gr.inc = ratio; gr.dinc = dinc; gr.age = 0; gr.len = std::max (16, len); gr.owner = owner;
            gr.edge = std::min (edge, gr.len / 3); gr.amp = amp;
            const float p = (std::clamp (pan, -1.0f, 1.0f) + 1.0f) * 0.25f * kPi;
            gr.gl = std::cos (p) * 1.41421356f; gr.gr = std::sin (p) * 1.41421356f;
            return;
        }
    }

    // a block for the Implosion: hard-ish edges (still click free), pitch, pan and time scattered by `spread`
    void spawnBlock (float spread, float k, float I, float amp)
    {
        const float lenSec = 0.15f * std::pow (0.1f, k) * (0.7f + 0.6f * rand01());
        const int len = std::max (32, (int) (lenSec * sr));
        const float semis = randBi() * spread * (5.0f + 7.0f * I) - k * k * (3.0f + 9.0f * I);
        const float ratio = std::exp2 (semis / 12.0f);
        const bool reverse = rand01() < 0.2f + 0.65f * k;
        float back = (0.03f + rand01() * (0.08f + 0.6f * spread)) * sr;
        if (! reverse) back = std::max (back, (float) len * (ratio - 1.0f) + 64.0f);
        spawn ((double) w - back, reverse ? -ratio : ratio, 0.0f, len, randBi() * spread, OwnImplosion, (int) (0.003f * sr), amp);
    }

    void runGrains (int owner, float& sl, float& sr2)
    {
        for (auto& gr : grains)
        {
            if (! gr.on || gr.owner != owner) continue;
            float e2;
            if (gr.edge > 0)
            {
                const int a = std::min (gr.age, gr.len - 1 - gr.age);
                const float e = a >= gr.edge ? 1.0f : std::sin (0.5f * kPi * (float) a / (float) gr.edge);
                e2 = e * e;
            }
            else { const float env = std::sin (kPi * (float) gr.age / (float) gr.len); e2 = env * env; }
            e2 *= gr.amp;
            const bool frozen = owner == OwnFreeze;
            float vl, vr;
            if (frozen) { vl = linear (frzL, gr.pos); vr = linear (frzR, gr.pos); }
            else { vl = hermite (hl.data(), mask, gr.pos); vr = hermite (hr.data(), mask, gr.pos); }
            const float v = 0.5f * (vl + vr), keep = frozen ? 0.8f : owner == OwnImplosion ? 0.3f : 0.5f;
            sl += (keep * vl + (1.0f - keep) * v) * e2 * gr.gl;
            sr2 += (keep * vr + (1.0f - keep) * v) * e2 * gr.gr;
            gr.pos += gr.inc; gr.inc += gr.dinc;
            if (++gr.age >= gr.len) gr.on = false;
        }
    }

    // spectral fog: STFT (Hann, 4x overlap), magnitudes smeared over time and frequency, random phases
    struct Spectral
    {
        int N = 2048, hop = 512, pos = 0, bits = 11; float fs = 44100.0f;
        std::vector<float> win, inL, inR, outL, outR, re, im, magL, magR, tmp;
        std::vector<int> rev;
        std::vector<float> cosT, sinT;
        void prepare (float s)
        {
            fs = s; N = 512; bits = 9; while (N < (int) (0.04f * s)) { N <<= 1; ++bits; }
            hop = N / 4;
            win.resize ((size_t) N);
            for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (6.28318530717959f * (float) i / (float) N);
            for (auto* v : { &inL, &inR, &outL, &outR, &re, &im, &tmp }) v->assign ((size_t) N, 0.0f);
            magL.assign ((size_t) N / 2 + 1, 0.0f); magR.assign ((size_t) N / 2 + 1, 0.0f);
            rev.resize ((size_t) N);
            for (int i = 0; i < N; ++i) { int r = 0; for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b); rev[(size_t) i] = r; }
            cosT.resize ((size_t) N / 2); sinT.resize ((size_t) N / 2);
            for (int i = 0; i < N / 2; ++i) { cosT[(size_t) i] = std::cos (6.28318530717959f * (float) i / (float) N); sinT[(size_t) i] = std::sin (6.28318530717959f * (float) i / (float) N); }
            reset();
        }
        void reset()
        {
            for (auto* v : { &inL, &inR, &outL, &outR, &magL, &magR }) std::fill (v->begin(), v->end(), 0.0f);
            pos = 0;
        }
        void fft (bool inverse)
        {
            for (int i = 0; i < N; ++i) { const int r = rev[(size_t) i]; if (r > i) { std::swap (re[(size_t) i], re[(size_t) r]); std::swap (im[(size_t) i], im[(size_t) r]); } }
            for (int len = 2; len <= N; len <<= 1)
            {
                const int half = len >> 1, step = N / len;
                for (int i = 0; i < N; i += len)
                    for (int j = 0; j < half; ++j)
                    {
                        const float c = cosT[(size_t) (j * step)], sn = inverse ? sinT[(size_t) (j * step)] : -sinT[(size_t) (j * step)];
                        const size_t a = (size_t) (i + j), b = (size_t) (i + j + half);
                        const float tr = re[b] * c - im[b] * sn, ti = re[b] * sn + im[b] * c;
                        re[b] = re[a] - tr; im[b] = im[a] - ti; re[a] += tr; im[a] += ti;
                    }
            }
        }
        static float rnd (uint32_t& r) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return (float) (r & 0xffffff) / 16777216.0f; }
        void frame (std::vector<float>& in, std::vector<float>& out, std::vector<float>& mag, float I, uint32_t& rng)
        {
            // input ring is in[pos..] oldest first
            for (int i = 0; i < N; ++i) { re[(size_t) i] = in[(size_t) ((pos + i) % N)] * win[(size_t) i]; im[(size_t) i] = 0.0f; }
            fft (false);
            const int H = N / 2;
            const float tau = 0.25f + 3.0f * I * I;                                   // seconds of smear
            const float a = 1.0f - std::exp (-(float) hop / (tau * fs));
            for (int k = 0; k <= H; ++k) tmp[(size_t) k] = std::sqrt (re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k]);
            const float blur = 0.15f + 0.3f * I;
            for (int k = 1; k < H; ++k)
            {
                const float m = tmp[(size_t) k] * (1.0f - blur) + 0.5f * blur * (tmp[(size_t) k - 1] + tmp[(size_t) k + 1]);
                mag[(size_t) k] += (m - mag[(size_t) k]) * a;
            }
            mag[0] = 0.0f; mag[(size_t) H] = 0.0f;
            const float shimmer = std::max (0.0f, I - 0.35f) * 0.55f;                  // octave-up ghost at high Intensity
            for (int k = 0; k <= H; ++k)
            {
                float m = mag[(size_t) k];
                if (shimmer > 0.0f && k >= 2) m += shimmer * mag[(size_t) (k / 2)] * (k < H / 2 ? 1.0f : 0.0f);
                const float ph = 6.28318530717959f * rnd (rng);
                re[(size_t) k] = m * std::cos (ph); im[(size_t) k] = m * std::sin (ph);
                if (k > 0 && k < H) { re[(size_t) (N - k)] = re[(size_t) k]; im[(size_t) (N - k)] = -im[(size_t) k]; }
            }
            im[0] = 0.0f; im[(size_t) H] = 0.0f;
            fft (true);
            const float norm = 2.0f / (3.0f * (float) N);
            for (int i = 0; i < N; ++i) out[(size_t) ((pos + i) % N)] += re[(size_t) i] * win[(size_t) i] * norm;
        }
        void tick (float xl, float xr, float I, uint32_t& rng, float& ol, float& orr)
        {
            inL[(size_t) pos] = xl; inR[(size_t) pos] = xr;
            ol = outL[(size_t) pos]; orr = outR[(size_t) pos];
            outL[(size_t) pos] = 0.0f; outR[(size_t) pos] = 0.0f;
            pos = (pos + 1) % N;
            if (pos % hop == 0) { frame (inL, outL, magL, I, rng); frame (inR, outR, magR, I, rng); }
        }
    };

    float sr = 44100.0f, bpm = 120.0f, attC = 0.01f, smC = 0.001f, relC[Count] = {};
    int64_t size = 1, mask = 0, w = 8, lsize = 1, lmask = 0, dsize = 1, dmask = 0;
    std::vector<float> hl, hr, frzL, frzR, stL, stR, loopL, loopR, abyssBuf, dlL, dlR, flL, flR;
    int frzLen = 1, stLen = 1, spaceHold = 0, healCount = 0;
    Slot slot[Count];
    Grain grains[64];
    Comb combs[6];
    SVF filt[28];
    MonoBass mb[14];
    Spectral spec;
    Shifter swSh[6];
    float swDet[6] = {}, swTgt[6] = {}, swFl[6] = {}, swRate[6] = {}, swPan[6] = {}, swPr[6] = {}, swCnt[6] = {};
    Space space;
    uint32_t rng = 0x9e3779b9u;
};
