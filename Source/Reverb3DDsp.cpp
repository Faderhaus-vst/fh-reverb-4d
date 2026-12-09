#include "Reverb3DDsp.h"

using namespace r3d;

namespace
{
    constexpr float headRadius = 0.0875f;     // Meter
    constexpr float micSpacing = 0.5f;        // AB: Abstand der beiden Mikrofone
    constexpr float minDistance = 0.25f;      // näher wird es nicht lauter
    constexpr float frontShadow = 0.7564f;    // Kopfschatten-Kennwert bei Schall von vorn (darauf normiert)
    constexpr float twoPi = 6.283185307f;

    // Längen der 16 FDN-Leitungen als Vielfache der mittleren freien Weglänge (leicht unregelmäßig)
    constexpr float lineMultiplier[16] = { 0.553f, 0.589f, 0.657f, 0.701f, 0.773f, 0.827f, 0.911f, 0.973f,
                                           1.071f, 1.149f, 1.263f, 1.357f, 1.489f, 1.603f, 1.757f, 1.893f };

    float dbToGain (float db) { return db <= -59.9f ? 0.0f : std::pow (10.0f, db / 20.0f); }
    float dbToLin (float db)  { return std::exp (0.115129255f * db); }
    float clamp (float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

    Vec3 unit (Vec3 v, Vec3 fallback)
    {
        const float len = v.length();
        return len > 1.0e-6f ? v * (1.0f / len) : fallback;
    }

    float smoothstep (float edge0, float edge1, float x)
    {
        const float t = clamp ((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    /** Lage der Spiegelquelle entlang einer Achse nach n Reflexionen (n < 0: zuerst an der Wand bei 0). */
    float mirror (float s, float size, int n)
    {
        return (n & 1) != 0 ? (float) (n + 1) * size - s : s + (float) n * size;
    }

    Bands reflectance (int materialIndex)
    {
        const auto& a = material (materialIndex).absorption;
        return { std::sqrt (1.0f - a[0]), std::sqrt (1.0f - a[1]), std::sqrt (1.0f - a[2]) };
    }

    void multiply (Bands& a, const Bands& b)
    {
        for (size_t k = 0; k < (size_t) numBands; ++k)
            a[k] *= b[k];
    }

    bool sameSettings (const Reverb3DDsp::Settings& a, const Reverb3DDsp::Settings& b)
    {
        for (int i = 0; i < numRoomFields; ++i)
            if (a.room.v[i] != b.room.v[i])
                return false;
        return a.srcX == b.srcX && a.srcY == b.srcY && a.srcZ == b.srcZ && a.srcDirDeg == b.srcDirDeg
            && a.pattern == b.pattern && a.earlyDb == b.earlyDb && a.lateDb == b.lateDb
            && a.mix == b.mix && a.outputDb == b.outputDb
            && a.preDelayMs == b.preDelayMs && a.decayMul == b.decayMul && a.decayLowMul == b.decayLowMul
            && a.decayHighMul == b.decayHighMul && a.lowCutHz == b.lowCutHz && a.highCutHz == b.highCutHz
            && a.eqLowDb == b.eqLowDb && a.eqMidHz == b.eqMidHz && a.eqMidDb == b.eqMidDb && a.eqHighDb == b.eqHighDb
            && a.ducking == b.ducking && a.width == b.width && a.modulation == b.modulation && a.freeze == b.freeze;
    }

    /** Nachhallzeit je Band mit den Faktoren des Reglers "Länge" (und Tief/Hoch). */
    Bands scaledRt60 (const Acoustics& a, const Reverb3DDsp::Settings& s)
    {
        const float lo = Reverb3DDsp::minDecayMul, hi = Reverb3DDsp::maxDecayMul;
        const float overall = clamp (s.decayMul, lo, hi);
        const float mul[numBands] = { overall * clamp (s.decayLowMul, lo, hi), overall, overall * clamp (s.decayHighMul, lo, hi) };
        Bands rt;
        for (int b = 0; b < numBands; ++b)
            rt[(size_t) b] = clamp (a.rt60[(size_t) b] * mul[b], 0.05f, 60.0f);
        return rt;
    }

    /** Lage der 16 Modulations-LFOs: langsam (0,3 ... 1 Hz), jede Leitung mit eigener Rate und Phase. */
    constexpr float lfoRate (int line) { return 0.31f + 0.047f * (float) line; }

    void hadamard16 (float* v) noexcept
    {
        for (int len = 1; len < 16; len <<= 1)
            for (int i = 0; i < 16; i += len << 1)
                for (int j = i; j < i + len; ++j)
                {
                    const float a = v[j], b = v[j + len];
                    v[j] = a + b;
                    v[j + len] = a - b;
                }
    }
}

//==============================================================================
// 1.1: Pre-Delay im Takt, Nachhallzeit mit Faktoren

juce::StringArray Reverb3DDsp::syncNames()
{
    return { "choice.presync.free", "1/64", "1/32", "1/16T", "1/16", "1/16.", "1/8T", "1/8", "1/8.", "1/4", "1/4.", "1/2" };
}

float Reverb3DDsp::syncedPreDelayMs (int index, double bpm)
{
    static const double beats[] = { 0.0, 1.0 / 16, 1.0 / 8, 1.0 / 6, 1.0 / 4, 3.0 / 8, 1.0 / 3, 1.0 / 2, 3.0 / 4, 1.0, 1.5, 2.0 };
    index = juce::jlimit (0, (int) std::size (beats) - 1, index);
    bpm = bpm > 1.0 ? bpm : 120.0;
    return (float) juce::jmin ((double) maxSyncedPreDelayMs, beats[index] * 60000.0 / bpm);
}

Bands Reverb3DDsp::effectiveRt60 (const Settings& s)
{
    return scaledRt60 (computeAcoustics (s.room), s);
}

//==============================================================================
// Geometrie

Reverb3DDsp::Scene Reverb3DDsp::buildScene (const Settings& s)
{
    Scene sc;
    sc.geometry = geometryOf (s.room);
    sc.numItems = placeItems (s.room, sc.items);
    sc.source = sc.geometry.place (s.srcX, s.srcY, s.srcZ);
    sc.listener = sc.geometry.place (s.room.v[fLisX], s.room.v[fLisY], s.room.v[fLisZ]);

    const float a = s.srcDirDeg * pi / 180.0f, y = s.room.v[fLisDir] * pi / 180.0f;
    sc.sourceFacing = { std::sin (a), std::cos (a), 0.0f };
    sc.listenerFront = { std::sin (y), std::cos (y), 0.0f };
    sc.listenerRight = { std::cos (y), -std::sin (y), 0.0f };
    return sc;
}

float Reverb3DDsp::distance (const Settings& s)
{
    const auto sc = buildScene (s);
    return (sc.listener - sc.source).length();
}

Reverb3DDsp::SoundPath Reverb3DDsp::directPath (const Scene& sc, float furnish)
{
    SoundPath p;
    const Vec3 d = sc.listener - sc.source;
    p.from = sc.source;
    p.length = d.length();
    p.emit = unit (d, sc.sourceFacing);
    p.spreading = 1.0f / std::max (p.length, minDistance);
    p.gain = occlusion (sc.source, sc.listener, sc.items, sc.numItems, furnish);
    p.order = 0;
    return p;
}

int Reverb3DDsp::topologyOf (const Settings& s, int numChannels)
{
    const auto g = geometryOf (s.room);
    int kind = 0;
    switch (g.kind)
    {
        case SceneKind::room:   kind = g.round ? 1 : 0; break;
        case SceneKind::canyon: kind = 2; break;
        case SceneKind::meadow: kind = 3; break;
        case SceneKind::forest: kind = 4; break;
    }
    // Dachform der Kirche zählt mit: wechselt sie, springen die Deckenwege - also kurz ausblenden
    return g.roof * 64 + kind * 8 + (numChannels < 2 ? (int) modeMicMono : s.room.mode());
}

int Reverb3DDsp::reflectionPaths (const Settings& s, const Scene& sc, SoundPath* out)
{
    const auto& g = sc.geometry;
    const Vec3 S = sc.source, L = sc.listener;
    const float furnish = clamp (s.room.v[fFurnish], 0.0f, 1.0f);
    const Bands wallR = reflectance (s.room.wall()), floorR = reflectance (s.room.floor()), ceilR = reflectance (s.room.ceiling());
    int n = 0;

    // Dach der Kirche (Näherung): die Decke spiegelt in der Höhe, die sie zwischen Quelle und Hörer hat. Das
    // Satteldach lenkt einen Teil zur Seite ab (leiser), das Gewölbe bündelt zur Raummitte hin (lauter).
    const float between = 0.5f * (S.x + L.x);
    const float ceilingHeight = std::max (g.ceilingAt (between), std::max (S.z, L.z) + 0.2f);
    const float offCentre = std::min (1.0f, std::abs (2.0f * between / g.W - 1.0f));
    const float roofGain = g.roof == roofGable ? 0.75f : g.roof == roofVault ? 1.3f - 0.5f * offCentre : 1.0f;

    // Streuung an einem Körper (Baumstamm, Heuballen): feste Plätze, damit beim Regeln nichts springt -
    // ein Platz ohne Körper bleibt stumm.
    auto addScatter = [&] (const PlacedItem* it, Bands tint)
    {
        auto& p = out[n++];
        p = SoundPath();
        if (it == nullptr)
        {
            p.from = S;
            p.length = std::max (minDistance, (L - S).length());
            p.emit = sc.sourceFacing;
            p.spreading = 0.0f;
            p.gain = { 0.0f, 0.0f, 0.0f };
            return;
        }

        Vec3 T { 0.5f * (it->lo.x + it->hi.x), 0.5f * (it->lo.y + it->hi.y), 0.0f };
        const float h1 = std::hypot (T.x - S.x, T.y - S.y), h2 = std::hypot (T.x - L.x, T.y - L.y);
        T.z = std::min (it->hi.z, S.z + (L.z - S.z) * (h1 / std::max (1.0e-3f, h1 + h2)));
        const float d1 = std::max (0.5f, (T - S).length()), d2 = std::max (0.5f, (T - L).length());
        const float radius = 0.5f * (it->hi.x - it->lo.x);
        p.from = T;
        p.length = d1 + d2;
        p.emit = unit (T - S, sc.sourceFacing);
        p.spreading = std::sqrt (0.5f * radius) / std::sqrt (d1 * d2 * (d1 + d2));
        p.gain = { tint[0] * furnish, tint[1] * furnish, tint[2] * furnish };
        p.bounce = T;
        p.hasBounce = true;
    };

    auto addScatterers = [&] (ItemKind kind, int slots, Bands tint)
    {
        int used = 0;
        for (int i = 0; i < sc.numItems && used < slots; ++i)
            if (sc.items[i].kind == kind)
            {
                addScatter (&sc.items[i], tint);
                ++used;
            }
        for (; used < slots; ++used)
            addScatter (nullptr, tint);
    };

    // Spiegelquelle im Quader: nx/ny/nz = Zahl der Reflexionen je Achse (Vorzeichen = erste Wand)
    auto addBox = [&] (int nx, int ny, int nz)
    {
        auto& p = out[n++];
        p = SoundPath();
        p.from = { mirror (S.x, g.W, nx), mirror (S.y, g.D, ny), mirror (S.z, ceilingHeight, nz) };
        const Vec3 d = L - p.from;
        p.length = d.length();
        const Vec3 dir = unit (d, sc.sourceFacing);
        p.emit = { (nx & 1) != 0 ? -dir.x : dir.x, (ny & 1) != 0 ? -dir.y : dir.y, (nz & 1) != 0 ? -dir.z : dir.z };
        p.spreading = 1.0f / std::max (p.length, minDistance);
        p.order = std::abs (nx) + std::abs (ny) + std::abs (nz);

        for (int i = 0; i < std::abs (nx) + std::abs (ny); ++i)
            multiply (p.gain, wallR);
        if (nz == -1 || std::abs (nz) == 2) multiply (p.gain, floorR);
        if (nz == 1 || std::abs (nz) == 2)
        {
            multiply (p.gain, ceilR);
            for (auto& v : p.gain)
                v *= roofGain;
        }

        if (p.order == 1)
        {
            // Reflexionspunkt: wo die Gerade Hörer-Spiegelquelle die Wand trifft
            float t = 0.5f;
            if (nx != 0)      t = ((nx < 0 ? 0.0f : g.W) - L.x) / (p.from.x - L.x);
            else if (ny != 0) t = ((ny < 0 ? 0.0f : g.D) - L.y) / (p.from.y - L.y);
            else              t = ((nz < 0 ? 0.0f : ceilingHeight) - L.z) / (p.from.z - L.z);
            p.bounce = L + (p.from - L) * clamp (t, 0.0f, 1.0f);
            p.hasBounce = true;
            multiply (p.gain, occlusion (S, p.bounce, sc.items, sc.numItems, furnish));
            multiply (p.gain, occlusion (p.bounce, L, sc.items, sc.numItems, furnish));
        }
    };

    switch (g.kind)
    {
        case SceneKind::meadow:
            addBox (0, 0, -1);
            addScatterers (ItemKind::hayBale, 8, { 0.15f, 0.45f, 0.55f });      // Heuballen: weiche, schwache Streuung
            break;

        case SceneKind::canyon:
            // zwei Hauswände links und rechts, offen nach oben und in der Länge: Echos pendeln zwischen den Wänden
            addBox (0, 0, -1);
            for (int i = 1; i <= 7; ++i)
                for (int sign = -1; sign <= 1; sign += 2)
                {
                    addBox (sign * i, 0, 0);
                    addBox (sign * i, 0, -1);
                }
            // parkende Autos werfen den Schall zurück: je Auto ein Weg (harte Fläche, fast alle Frequenzen)
            addScatterers (ItemKind::car, 10, { 0.5f, 0.9f, 1.0f });
            break;

        case SceneKind::forest:
        {
            addBox (0, 0, -1);
            // Baumstämme streuen den Schall (schwach in den Tiefen, deutlich in den Höhen); je Baum ein Weg
            addScatterers (ItemKind::tree, 24, { 0.3f, 0.8f, 1.0f });
            break;
        }

        case SceneKind::room:
            if (! g.round)
            {
                addBox (-1, 0, 0); addBox (1, 0, 0); addBox (0, -1, 0); addBox (0, 1, 0); addBox (0, 0, -1); addBox (0, 0, 1);
                addBox (-2, 0, 0); addBox (2, 0, 0); addBox (0, -2, 0); addBox (0, 2, 0); addBox (0, 0, -2); addBox (0, 0, 2);
                for (int a = -1; a <= 1; a += 2)
                    for (int b = -1; b <= 1; b += 2)
                    {
                        addBox (a, b, 0);
                        addBox (a, 0, b);
                        addBox (0, a, b);
                    }
            }
            else
            {
                // Runder Raum, genähert: die Wand als Achteck. Jede Seite spiegelt nur, wenn der Reflexionspunkt
                // auf ihr liegt - mit weichem Rand, damit beim Bewegen nichts springt.
                const float radius = 0.5f * g.W;
                const Vec3 c { radius, radius, 0.0f };
                const float half = radius * 0.41421356f;
                float weights[8];
                Vec3 images[8], normals[8];

                for (int k = 0; k < 8; ++k)
                {
                    const float phi = ((float) k + 0.5f) * pi / 4.0f;
                    const Vec3 normal { std::cos (phi), std::sin (phi), 0.0f }, tangent { -std::sin (phi), std::cos (phi), 0.0f };
                    const float distS = radius - normal.dot (S - c);
                    const Vec3 image = S + normal * (2.0f * distS);
                    const float denom = normal.dot (image - L);
                    const float t = denom > 1.0e-6f ? clamp ((radius - normal.dot (L - c)) / denom, 0.0f, 1.0f) : 0.5f;
                    const Vec3 hit = L + (image - L) * t;
                    weights[k] = 1.0f - smoothstep (0.75f * half, 1.35f * half, std::abs (tangent.dot (hit - c)));
                    images[k] = image;
                    normals[k] = normal;

                    auto& p = out[n++];
                    p = SoundPath();
                    p.from = image;
                    const Vec3 d = L - image;
                    p.length = d.length();
                    const Vec3 dir = unit (d, sc.sourceFacing);
                    p.emit = dir - normal * (2.0f * dir.dot (normal));
                    p.spreading = 1.0f / std::max (p.length, minDistance);
                    p.gain = { wallR[0] * weights[k], wallR[1] * weights[k], wallR[2] * weights[k] };
                    p.bounce = hit;
                    p.hasBounce = weights[k] > 0.05f;
                    multiply (p.gain, occlusion (S, hit, sc.items, sc.numItems, furnish));
                    multiply (p.gain, occlusion (hit, L, sc.items, sc.numItems, furnish));
                }

                addBox (0, 0, -1);
                addBox (0, 0, 1);

                for (int k = 0; k < 8; ++k)
                    for (int up = 0; up < 2; ++up)
                    {
                        auto& p = out[n++];
                        p = SoundPath();
                        p.from = images[k];
                        p.from.z = up != 0 ? 2.0f * g.H - S.z : -S.z;
                        const Vec3 d = L - p.from;
                        p.length = d.length();
                        Vec3 dir = unit (d, sc.sourceFacing);
                        dir = dir - normals[k] * (2.0f * dir.dot (normals[k]));
                        dir.z = -dir.z;
                        p.emit = dir;
                        p.spreading = 1.0f / std::max (p.length, minDistance);
                        p.order = 2;
                        const auto& other = up != 0 ? ceilR : floorR;
                        for (size_t b = 0; b < (size_t) numBands; ++b)
                            p.gain[b] = wallR[b] * other[b] * weights[k];
                    }

                addBox (0, 0, -2);
                addBox (0, 0, 2);
            }
            break;
    }

    return n;
}

//==============================================================================
// Filter

void Reverb3DDsp::Biquad::setPeak (float hz, float q, float gainDb, float fs)
{
    const float A = std::pow (10.0f, gainDb / 40.0f);
    const float w = twoPi * hz / fs, alpha = std::sin (w) / (2.0f * q), c = std::cos (w);
    const float a0 = 1.0f + alpha / A;
    b0 = (1.0f + alpha * A) / a0;
    b1 = -2.0f * c / a0;
    b2 = (1.0f - alpha * A) / a0;
    a1 = b1;
    a2 = (1.0f - alpha / A) / a0;
}

void Reverb3DDsp::Biquad::setHighShelf (float hz, float gainDb, float fs)
{
    const float A = std::pow (10.0f, gainDb / 40.0f);
    const float w = twoPi * hz / fs, c = std::cos (w);
    const float beta = 2.0f * std::sqrt (A) * std::sin (w) * 0.70710678f;
    const float a0 = (A + 1.0f) - (A - 1.0f) * c + beta;
    b0 = A * ((A + 1.0f) + (A - 1.0f) * c + beta) / a0;
    b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * c) / a0;
    b2 = A * ((A + 1.0f) + (A - 1.0f) * c - beta) / a0;
    a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * c) / a0;
    a2 = ((A + 1.0f) - (A - 1.0f) * c - beta) / a0;
}

//==============================================================================
void Reverb3DDsp::prepare (double sr, int, int numChannels)
{
    sampleRate = sr;
    channels = juce::jlimit (1, 2, numChannels);

    // längster Weg: Reflexion 2. Ordnung im größten Raum (gut 1,3 s) plus Pre-Delay
    const int ringSize = juce::nextPowerOfTwo ((int) std::ceil ((1.4 + maxSyncedPreDelayMs / 1000.0 + 0.01) * sr));
    ring.assign ((size_t) ringSize, 0.0f);
    ringMask = ringSize - 1;
    maxDelay = (double) ringSize - 8.0 - (double) controlInterval;

    lineSize = juce::nextPowerOfTwo ((int) std::ceil (0.085 * sr));
    lineMask = lineSize - 1;
    lineData.assign ((size_t) (lineSize * numLines), 0.0f);

    work.assign ((size_t) (7 * controlInterval), 0.0f);
    for (int ch = 0; ch < 2; ++ch)
    {
        directBuf[ch] = work.data() + (size_t) (ch * controlInterval);
        earlyBuf[ch] = work.data() + (size_t) ((2 + ch) * controlInterval);
        lateBuf[ch] = work.data() + (size_t) ((4 + ch) * controlInterval);
    }
    feedBuf = work.data() + (size_t) (6 * controlInterval);

    const auto fs = (float) sr;
    splitLow = 1.0f - std::exp (-twoPi * bandSplitLowHz / fs);
    splitHigh = 1.0f - std::exp (-twoPi * bandSplitHighHz / fs);
    shadowCoef = 1.0f - std::exp (-twoPi * 1248.0f / fs);     // Kopfschatten: Pol bei 2c/a
    positionCoef = 1.0f - std::exp (-(float) controlInterval / (fs * 0.035f));
    gainCoef = 1.0f - std::exp (-(float) controlInterval / (fs * 0.015f));
    staticAfterTicks = (int) (0.7 * sr / controlInterval);
    duckAttack = 1.0f - std::exp (-1.0f / (0.005f * fs));
    preDelayCoef = 1.0f - std::exp (-(float) controlInterval / (fs * 0.05f));
    duckRelease = 1.0f - std::exp (-1.0f / (0.25f * fs));

    // Anteil der drei Bänder in der Mitte jedes Bandes (100 Hz, 950 Hz, 9,5 kHz) - und die Umkehrung davon
    {
        const float centres[numBands] = { 100.0f, 950.0f, 9500.0f };
        float w[3][3];
        // Realteil des einpoligen Tiefpasses y += a (x - y) bei der Frequenz hz
        auto lowpassReal = [fs] (float a, float hz)
        {
            const float c = std::cos (twoPi * std::min (hz, 0.45f * fs) / fs), p = 1.0f - a;
            return a * (1.0f - p * c) / (1.0f - 2.0f * p * c + p * p);
        };
        for (int r = 0; r < 3; ++r)
        {
            const float low = lowpassReal (splitLow, centres[r]), high = lowpassReal (splitHigh, centres[r]);
            w[r][0] = low;
            w[r][1] = high - low;
            w[r][2] = 1.0f - high;
        }
        const float det = w[0][0] * (w[1][1] * w[2][2] - w[1][2] * w[2][1])
                        - w[0][1] * (w[1][0] * w[2][2] - w[1][2] * w[2][0])
                        + w[0][2] * (w[1][0] * w[2][1] - w[1][1] * w[2][0]);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
            {
                const int r1 = (c + 1) % 3, r2 = (c + 2) % 3, c1 = (r + 1) % 3, c2 = (r + 2) % 3;
                bandFix[r][c] = (w[r1][c1] * w[r2][c2] - w[r1][c2] * w[r2][c1]) / det;
            }
    }
    sleepAfterSamples = (juce::int64) (4.0 * sr);

    clearState();
}

void Reverb3DDsp::reset()
{
    clearState();
}

void Reverb3DDsp::clearState()
{
    std::fill (ring.begin(), ring.end(), 0.0f);
    std::fill (lineData.begin(), lineData.end(), 0.0f);

    for (auto& t : taps)
        for (auto& ch : t.lp)
            ch[0] = ch[1] = 0.0f;

    for (auto& e : ears)
    {
        e.lp = 0.0f;
        e.notch.z1 = e.notch.z2 = e.shelf.z1 = e.shelf.z2 = 0.0f;
    }

    for (auto& l : lineLp)
        l[0] = l[1] = 0.0f;
    feedLp[0] = feedLp[1] = 0.0f;

    for (auto& channel : eqFilters)
        for (auto& f : channel)
            f.clear();
    for (int i = 0; i < 5; ++i)
    {
        eqRun[i] = eqOn[i] = false;
        eqBlend[i] = eqBlendInc[i] = 0.0f;
    }
    eqActive = false;
    for (int i = 0; i < numLines; ++i)
        thiran[i] = modOffset[i] = 0.0f;
    duckEnv = 0.0f;
    holding = false;

    writePos = linePos = 0;
    tailQuietSamples = 0;
    tailCleared = false;
    frozen = false;
    controlCountdown = 0;
    quietSamples = 0;
    snap = true;
    asleep = true;
    haveLast = false;
    isStatic = false;
    fade = 1.0f;
    fadeInc = 0.0f;
    fadingOut = false;
}

//==============================================================================
int Reverb3DDsp::computeTargets (const Settings& s, TapTarget* targets, EarTarget* earTargets) const
{
    const auto sc = buildScene (s);
    const float furnishNow = clamp (s.room.v[fFurnish], 0.0f, 1.0f);

    SoundPath paths[maxTaps];
    paths[0] = directPath (sc, furnishNow);
    const int n = 1 + reflectionPaths (s, sc, paths + 1);

    const int mode = channels < 2 ? (int) modeMicMono : s.room.mode();
    const double samplesPerMetre = sampleRate / speedOfSound;
    const Vec3 up { 0.0f, 0.0f, 1.0f };

    for (int i = 0; i < n; ++i)
    {
        const auto& p = paths[i];
        auto& t = targets[i];

        const Vec3 toFrom = p.from - sc.listener;
        const float dist = toFrom.length();
        const Vec3 u = unit (toFrom, sc.listenerFront);
        const float ur = u.dot (sc.listenerRight), uf = u.dot (sc.listenerFront), uz = u.dot (up);

        Bands g = p.gain;
        multiply (g, directivity (s.pattern, p.emit.dot (sc.sourceFacing)));
        multiply (g, airGain (p.length));
        for (auto& v : g)
            v *= p.spreading;

        float lengths[2] = { p.length, p.length };
        float scale[2][numBands];
        for (int ch = 0; ch < 2; ++ch)
            for (int b = 0; b < numBands; ++b)
                scale[ch][b] = 1.0f;
        t.pan[0] = t.pan[1] = 1.0f;

        switch (mode)
        {
            case modeSpeakers:
            {
                // Stereo-Panorama gleicher Leistung aus dem seitlichen Winkel (vorn und hinten fallen zusammen)
                const float angle = (std::asin (clamp (ur, -1.0f, 1.0f)) / (0.5f * pi) + 1.0f) * 0.25f * pi;
                t.pan[0] = 1.41421356f * std::cos (angle);
                t.pan[1] = 1.41421356f * std::sin (angle);
                break;
            }

            case modeMicXY:
                // zwei Nieren am selben Punkt, je 45° nach links und rechts gedreht
                t.pan[0] = (0.5f + 0.5f * 0.70710678f * (uf - ur)) / 0.85355339f;
                t.pan[1] = (0.5f + 0.5f * 0.70710678f * (uf + ur)) / 0.85355339f;
                break;

            case modeMicAB:
                // zwei Kugeln mit Abstand: Laufzeit- und kleine Pegelunterschiede
                for (int ch = 0; ch < 2; ++ch)
                {
                    const Vec3 mic = sc.listener + sc.listenerRight * ((ch == 0 ? -0.5f : 0.5f) * micSpacing);
                    const float delta = (p.from - mic).length() - dist;
                    lengths[ch] = std::max (0.01f, p.length + delta);
                    const float level = p.length / std::max (minDistance, p.length + delta);
                    for (int b = 0; b < numBands; ++b)
                        scale[ch][b] = level;
                }
                break;

            case modeHeadphones:
            {
                const float lateral = std::asin (clamp (ur, -1.0f, 1.0f));
                const float rear = std::max (0.0f, -uf), above = std::max (0.0f, uz), below = std::max (0.0f, -uz);
                const float elevation = std::asin (clamp (uz, -1.0f, 1.0f));

                for (int ch = 0; ch < 2; ++ch)
                {
                    const float side = ch == 0 ? -1.0f : 1.0f;
                    const float toEar = side * lateral;      // > 0: Schall kommt von der Seite dieses Ohrs
                    lengths[ch] = std::max (0.01f, p.length + (toEar >= 0.0f ? -headRadius * std::sin (toEar) : -headRadius * toEar));

                    // Kopfschatten nach Brown/Duda: Höhen am abgewandten Ohr leiser, am zugewandten lauter
                    const float incidence = std::acos (clamp (side * ur, -1.0f, 1.0f));
                    const float shadow = std::min (2.0f, (1.05f + 0.95f * std::cos (1.2f * incidence)) / frontShadow);

                    if (i == 0)
                    {
                        // Direktschall: eigener Ohr-Filter (Schatten genau, dazu Ohrmuschel für oben/unten/hinten)
                        auto& e = earTargets[ch];
                        e.shadow = shadow;
                        // Kerbe der Ohrmuschel: wandert mit der Höhe von etwa 6 kHz (unten) bis 12 kHz (oben),
                        // ist von vorn am tiefsten und verschwindet steil über dem Kopf
                        const float horizontal = std::hypot (uf, ur);
                        const float frontness = horizontal > 1.0e-3f ? std::max (0.0f, uf / horizontal) : 1.0f;
                        const float overhead = smoothstep (0.87f, 1.5f, elevation);
                        e.notchHz = 8000.0f * std::exp (0.6585f * elevation / (0.5f * pi));
                        e.notchDb = -11.0f * (0.35f + 0.65f * frontness) * (1.0f - 0.8f * overhead);
                        e.shelfDb = -6.0f * rear + 2.5f * above - 3.5f * below;
                    }
                    else
                    {
                        // Reflexionen: Schatten und Klangfarbe in den drei Bändern
                        const float x2 = 0.58f;     // (950 Hz / 1248 Hz)²
                        scale[ch][1] = std::sqrt ((1.0f + shadow * shadow * x2) / (1.0f + x2));
                        scale[ch][2] = shadow * dbToLin (-5.0f * rear + 2.0f * above - 3.0f * below);
                    }
                }
                break;
            }

            default:
                break;
        }

        // Pre-Delay: nur der Raumanteil kommt später, der Direktschall bleibt, wo er ist
        const double extra = i > 0 ? (double) s.preDelayMs * sampleRate / 1000.0 : 0.0;

        for (int ch = 0; ch < 2; ++ch)
        {
            double delay = (double) lengths[ch] * samplesPerMetre + extra;
            const bool tooFar = delay > maxDelay;
            t.delay[ch] = juce::jlimit (2.0, maxDelay, delay);
            for (int b = 0; b < numBands; ++b)
                t.gain[ch][b] = tooFar ? 0.0f : g[(size_t) b] * scale[ch][b];
        }
    }

    return n;
}

void Reverb3DDsp::updateTail (const Settings& s, bool snapNow)
{
    const auto acoustics = computeAcoustics (s.room);
    const auto rt60 = scaledRt60 (acoustics, s);
    const float holdAmount = clamp (hold.s2, 0.0f, 1.0f);
    const auto fs = (float) sampleRate;
    const float base = clamp (acoustics.meanFreePath / speedOfSound, 0.004f, 0.040f);

    double total = 0.0;
    lineGliding = false;
    for (int i = 0; i < numLines; ++i)
    {
        lineTarget[i] = juce::jlimit (16, lineSize - 8, 2 * juce::roundToInt (0.5f * base * lineMultiplier[i] * fs) + 1);
        total += lineTarget[i];

        const double diff = (double) lineTarget[i] - lineLength[i];
        if (snapNow || std::abs (diff) < 0.02)
        {
            lineLength[i] = lineTarget[i];
            lineLengthInc[i] = 0.0;
        }
        else
        {
            // Raumgröße ändert sich: Länge weich nachziehen (kurzes Schweben statt Knacksen)
            lineLengthInc[i] = 0.012 * diff / controlInterval;
            lineGliding = true;
        }

        // Dämpfung je Umlauf für die gewünschte Abklingzeit. Die drei Bänder überlappen sich; die Korrektur
        // sorgt dafür, dass die Abklingzeit in der Mitte jedes Bandes stimmt.
        float wanted[numBands];
        for (int b = 0; b < numBands; ++b)
            wanted[b] = -6.9078f * (float) lineLength[i] / (rt60[(size_t) b] * fs);

        // Freeze: alle Bänder gleich (keine Färbung), Abklingzeit 10 Minuten - bleibt sicher unter 1
        const float frozenGain = std::exp (-6.9078f * (float) lineLength[i] / (freezeSec * fs));

        for (int b = 0; b < numBands; ++b)
        {
            float x = bandFix[b][0] * wanted[0] + bandFix[b][1] * wanted[1] + bandFix[b][2] * wanted[2];
            x = clamp (x, 4.0f * wanted[b], 0.25f * wanted[b]);     // bleibt sicher unter 1
            const float target = std::exp (x) + holdAmount * (frozenGain - std::exp (x));
            if (snapNow)
            {
                lineGain[i][b] = target;
                lineGainInc[i][b] = 0.0f;
            }
            else
            {
                // weich umstellen: ein Sprung der Dämpfung wäre in der klingenden Fahne ein Knackser
                lineGainInc[i][b] = gainCoef * (target - lineGain[i][b]) / (float) controlInterval;
            }
        }
    }

    // Pegel der Fahne: Energie des Nachhalls aus der Raumakustik, verteilt auf die Abklingzeit
    const auto power = radiatedPower (s.pattern);
    // Mit dem Faktor "Länge" ändert sich der Raum so, als wäre er weniger (mehr) gedämpft: die Energie des
    // Nachhalls wächst mit der Nachhallzeit (16 pi / A, A ~ 1/T), der Einsatz nach der Mischzeit ebenso.
    const float totalSeconds = (float) (total / sampleRate);
    const float mixTime = 2.0f * acoustics.meanFreePath / speedOfSound;
    for (int b = 0; b < numBands; ++b)
    {
        const auto k = (size_t) b;
        const float rt0 = acoustics.rt60[k], rt = rt60[k];
        const float energy = acoustics.tailEnergy[k] * (rt / rt0) * std::exp (-13.8155f * mixTime * (1.0f / rt - 1.0f / rt0));
        const float target = acoustics.hasTail
                                 ? (1.0f - holdAmount) * std::sqrt (energy * power[k] * 13.8155f * totalSeconds / rt)
                                 : 0.0f;
        if (snapNow)
        {
            feedGain[b] = target;
            feedGainInc[b] = 0.0f;
        }
        else
        {
            feedGainInc[b] = gainCoef * (target - feedGain[b]) / (float) controlInterval;
        }
    }
    tailActive = acoustics.hasTail;

    // Die Fahne setzt nach etwa einer freien Weglänge ein - und nie vor dem Direktschall
    const float directSeconds = distance (s) / speedOfSound;
    const float pre = std::max (acoustics.meanFreePath / speedOfSound, directSeconds - 0.5f * base) + s.preDelayMs / 1000.0f;
    const double target = juce::jlimit (2.0, maxDelay, (double) pre * sampleRate);
    if (snapNow)
    {
        feedDelay = target;
        feedDelayInc = 0.0;
    }
    else
    {
        feedDelayInc = (double) positionCoef * (target - feedDelay) / controlInterval;     // gezogen, nicht gesprungen
    }

    const float longest = std::max (rt60[0], std::max (rt60[1], rt60[2]));
    sleepAfterSamples = (juce::int64) ((1.5 + 2.2 * (double) longest) * sampleRate) + (juce::int64) ring.size();
}

void Reverb3DDsp::updateControl (const Settings& s)
{
    const bool changed = ! haveLast || ! sameSettings (s, lastSettings);
    lastSettings = s;
    haveLast = true;
    ticksSinceChange = changed ? 0 : ticksSinceChange + 1;

    // Ziele der geglätteten Werte
    const float srcAngle = s.srcDirDeg * pi / 180.0f, lisAngle = s.room.v[fLisDir] * pi / 180.0f;
    src[0].target = s.srcX;  src[1].target = s.srcY;  src[2].target = s.srcZ;
    lis[0].target = s.room.v[fLisX];  lis[1].target = s.room.v[fLisY];  lis[2].target = s.room.v[fLisZ];
    dims[0].target = s.room.v[fWidth];  dims[1].target = s.room.v[fDepth];  dims[2].target = s.room.v[fHeight];
    srcDir[0].target = std::sin (srcAngle);  srcDir[1].target = std::cos (srcAngle);
    lisDir[0].target = std::sin (lisAngle);  lisDir[1].target = std::cos (lisAngle);
    furnish.target = s.room.v[fFurnish];
    preDelay.target = clamp (s.preDelayMs, 0.0f, maxSyncedPreDelayMs);

    Smoothed* all[] = { &src[0], &src[1], &src[2], &lis[0], &lis[1], &lis[2], &dims[0], &dims[1], &dims[2],
                        &srcDir[0], &srcDir[1], &lisDir[0], &lisDir[1], &furnish };

    // Freeze, Modulation und EQ gleiten schneller (Pegel, keine Orte)
    hold.target = s.freeze ? 1.0f : 0.0f;
    modDepth.target = clamp (s.modulation, 0.0f, 1.0f);
    // Low Cut "aus" (20 Hz) gleitet auf 2 Hz und schaltet erst dort ab - bei 20 Hz abzuschalten wäre ein Phasensprung
    eqS[0].target = std::log (s.lowCutHz <= 20.0f ? 2.0f : clamp (s.lowCutHz, 20.0f, 20000.0f));
    eqS[1].target = std::log (clamp (s.highCutHz, 20.0f, 20000.0f));
    eqS[2].target = clamp (s.eqLowDb, -24.0f, 24.0f);
    eqS[3].target = std::log (clamp (s.eqMidHz, 20.0f, 20000.0f));
    eqS[4].target = clamp (s.eqMidDb, -24.0f, 24.0f);
    eqS[5].target = clamp (s.eqHighDb, -24.0f, 24.0f);
    // Pre-Delay gleitet langsam (etwa 0,1 s): ein Sprung wäre ein Tonhöhenschlenker im Hall
    if (snap) preDelay.snap (preDelay.target);
    else      preDelay.step (preDelayCoef);

    for (auto* v : { &hold, &modDepth, &eqS[0], &eqS[1], &eqS[2], &eqS[3], &eqS[4], &eqS[5] })
    {
        if (snap) v->snap (v->target);
        else      v->step (gainCoef);
    }
    holding = s.freeze || hold.s2 > 1.0e-4f;
    updateRoomEq();

    const int wanted = topologyOf (s, channels);
    bool snapTaps = snap;

    if (snap)
    {
        topology = wanted;
        fade = 1.0f;
        fadeInc = 0.0f;
        fadingOut = false;
    }
    else if (wanted == topology)
    {
        fadingOut = false;      // zurückgeschaltet, bevor ausgeblendet war
    }
    else
    {
        // andere Raumform oder anderer Hörer-Modus: kurz ausblenden, umstellen, einblenden
        if (fade <= 1.0e-4f)
        {
            topology = wanted;
            fadingOut = false;
            snapTaps = true;
            fade = 0.0f;
        }
        else
        {
            fadingOut = true;
        }
    }

    const float fadeStep = 1.0f / (float) (4 * controlInterval);
    fadeInc = fadingOut ? -fadeStep : (fade < 1.0f ? fadeStep : 0.0f);

    // Hallfahne: Stereo oder (Mono-Mikrofon) auf beiden Kanälen gleich - weich überblenden
    const float monoTarget = channels < 2 || (topology % 8) == modeMicMono ? 1.0f : 0.0f;
    if (snap)
        monoBlend = monoTarget;
    monoBlendInc = monoTarget > monoBlend ? fadeStep : (monoTarget < monoBlend ? -fadeStep : 0.0f);

    const bool nowStatic = ! snap && ! snapTaps && ! fadingOut && fade >= 1.0f && ! lineGliding
                           && ticksSinceChange > staticAfterTicks;

    for (auto* v : all)
    {
        if (snap || snapTaps || nowStatic) v->snap (v->target);
        else                               v->step (positionCoef);
    }

    // Pegelregler
    auto ramp = [this, snapNow = snap] (float& value, float& inc, float target)
    {
        if (snapNow) { value = target; inc = 0.0f; }
        else         inc = gainCoef * (target - value) / (float) controlInterval;
    };
    ramp (earlyGain, earlyInc, dbToGain (s.earlyDb) * (s.freeze ? 0.0f : 1.0f));     // Freeze: frühe Reflexionen aus
    ramp (duckAmount, duckInc, clamp (s.ducking, 0.0f, 1.0f));
    ramp (widthGain, widthInc, clamp (s.width, 0.0f, 1.5f));
    ramp (lateGain, lateInc, dbToGain (s.lateDb));
    ramp (mixGain, mixInc, clamp (s.mix, 0.0f, 1.0f));
    ramp (outGain, outInc, std::pow (10.0f, s.outputDb / 20.0f));

    auto freeze = [this]
    {
        for (auto& t : taps)
            for (int ch = 0; ch < 2; ++ch)
            {
                t.delayInc[ch] = 0.0;
                t.panInc[ch] = 0.0f;
                for (int b = 0; b < numBands; ++b)
                    t.gainInc[ch][b] = 0.0f;
            }
        for (auto& e : ears)
            e.shadowInc = 0.0f;
        for (auto& inc : feedGainInc)
            inc = 0.0f;
        for (auto& line : lineGainInc)
            line[0] = line[1] = line[2] = 0.0f;
        feedDelayInc = 0.0;
    };

    if (nowStatic && isStatic)
    {
        if (! frozen)
            freeze();           // nichts bewegt sich: Abgriffe bleiben, wie sie sind
        frozen = true;
        return;
    }
    frozen = false;

    if (fadingOut)
    {
        freeze();               // alte Wege unverändert ausklingen lassen
        isStatic = false;
        return;
    }

    // geglättete Einstellungen
    Settings sm = s;
    sm.srcX = src[0].s2;  sm.srcY = src[1].s2;  sm.srcZ = src[2].s2;
    sm.room.v[fLisX] = lis[0].s2;  sm.room.v[fLisY] = lis[1].s2;  sm.room.v[fLisZ] = lis[2].s2;
    sm.room.v[fWidth] = dims[0].s2;  sm.room.v[fDepth] = dims[1].s2;  sm.room.v[fHeight] = dims[2].s2;
    sm.room.v[fFurnish] = furnish.s2;
    sm.preDelayMs = preDelay.s2;
    if (std::hypot (srcDir[0].s2, srcDir[1].s2) > 1.0e-3f)
        sm.srcDirDeg = std::atan2 (srcDir[0].s2, srcDir[1].s2) * 180.0f / pi;
    if (std::hypot (lisDir[0].s2, lisDir[1].s2) > 1.0e-3f)
        sm.room.v[fLisDir] = std::atan2 (lisDir[0].s2, lisDir[1].s2) * 180.0f / pi;

    TapTarget targets[maxTaps];
    EarTarget earTargets[2];
    const int n = computeTargets (sm, targets, earTargets);
    const int mode = channels < 2 ? (int) modeMicMono : sm.room.mode();
    const auto fs = (float) sampleRate;

    if (snapTaps)
    {
        numTaps = n;
        splitEars = mode == modeHeadphones || mode == modeMicAB;
        binaural = mode == modeHeadphones;
    }

    const float inv = 1.0f / (float) controlInterval;
    for (int i = 0; i < numTaps && i < n; ++i)
    {
        auto& t = taps[i];
        const auto& target = targets[i];
        bool audible = false;

        for (int ch = 0; ch < 2; ++ch)
        {
            if (snapTaps)
            {
                t.delay[ch] = target.delay[ch];
                t.delayInc[ch] = 0.0;
                t.pan[ch] = target.pan[ch];
                t.panInc[ch] = 0.0f;
                t.lp[ch][0] = t.lp[ch][1] = 0.0f;
            }
            else
            {
                // Ein Weg, der verschwindet (Baum weg, Auto weg), bleibt, wo er ist, und wird nur leiser; einer, der
                // neu erscheint, springt stumm an seinen Platz. Ein Gleiten quer durch den Raum wäre hörbar.
                const float nowLevel = std::abs (t.gain[ch][0]) + std::abs (t.gain[ch][1]) + std::abs (t.gain[ch][2]);
                const float wantLevel = std::abs (target.gain[ch][0]) + std::abs (target.gain[ch][1]) + std::abs (target.gain[ch][2]);
                if (wantLevel <= 0.0f)
                {
                    t.delayInc[ch] = 0.0;
                }
                else if (nowLevel < 1.0e-6f)
                {
                    t.delay[ch] = target.delay[ch];
                    t.delayInc[ch] = 0.0;
                    t.lp[ch][0] = t.lp[ch][1] = 0.0f;
                }
                else
                {
                    t.delayInc[ch] = (target.delay[ch] - t.delay[ch]) / controlInterval;
                }
                t.panInc[ch] = nowStatic ? 0.0f : gainCoef * (target.pan[ch] - t.pan[ch]) * inv;
            }

            for (int b = 0; b < numBands; ++b)
            {
                if (snapTaps)
                {
                    t.gain[ch][b] = target.gain[ch][b];
                    t.gainInc[ch][b] = 0.0f;
                }
                else
                {
                    t.gainInc[ch][b] = nowStatic ? 0.0f : gainCoef * (target.gain[ch][b] - t.gain[ch][b]) * inv;
                }
                audible = audible || std::abs (t.gain[ch][b]) > 1.0e-7f || std::abs (target.gain[ch][b]) > 1.0e-7f;
            }
        }
        t.audible = audible;
    }

    if (binaural)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& e = ears[ch];
            const auto& target = earTargets[ch];
            if (snapTaps)
            {
                e.shadow = target.shadow;
                e.shadowInc = 0.0f;
                e.lp = 0.0f;
                e.notch.z1 = e.notch.z2 = e.shelf.z1 = e.shelf.z2 = 0.0f;
            }
            else
            {
                e.shadowInc = nowStatic ? 0.0f : (target.shadow - e.shadow) * inv;
            }
            e.notch.setPeak (std::min (target.notchHz, 0.42f * fs), 4.5f, target.notchDb, fs);
            e.shelf.setHighShelf (std::min (5000.0f, 0.3f * fs), target.shelfDb, fs);
        }
    }

    updateTail (sm, snap);

    isStatic = nowStatic;
    snap = false;
}

//==============================================================================
/** EQ auf dem Hall: Koeffizienten aus den geglätteten Werten (Formeln nach A. Simper). Ein Band, das nichts
    tut, wird übersprungen - ohne Einstellung bleibt der Hall bitgenau wie in 1.0. */
void Reverb3DDsp::updateRoomEq()
{
    const auto fs = (float) sampleRate;
    auto gFor = [fs] (float hz) { return std::tan (pi * std::min (hz, 0.49f * fs) / fs); };
    constexpr float butterworth = 1.41421356f;

    const float lowCut = std::exp (eqS[0].s2), highCut = std::exp (eqS[1].s2), midHz = std::exp (eqS[3].s2);
    const float lowDb = eqS[2].s2, midDb = eqS[4].s2, highDb = eqS[5].s2;

    bool on[5];
    on[0] = lowCut > 2.2f;
    on[1] = highCut < 19900.0f && highCut < 0.49f * fs;
    on[2] = std::abs (lowDb) > 0.01f;
    on[3] = std::abs (midDb) > 0.01f;
    on[4] = std::abs (highDb) > 0.01f;

    SvfCoefs target[5];
    target[0] = { gFor (lowCut), butterworth, 1.0f, -butterworth, -1.0f };     // Hochpass
    target[1] = { gFor (highCut), butterworth, 0.0f, 0.0f, 1.0f };            // Tiefpass
    {
        const float a = std::pow (10.0f, lowDb / 40.0f);
        target[2] = { gFor (eqLowHz) / std::sqrt (a), butterworth, 1.0f, butterworth * (a - 1.0f), a * a - 1.0f };
    }
    {
        const float a = std::pow (10.0f, midDb / 40.0f), k = 1.0f / (0.9f * a);
        target[3] = { gFor (midHz), k, 1.0f, k * (a * a - 1.0f), 0.0f };
    }
    {
        const float a = std::pow (10.0f, highDb / 40.0f);
        target[4] = { gFor (eqHighHz) * std::sqrt (a), butterworth, a * a, butterworth * (1.0f - a) * a, 1.0f - a * a };
    }

    // Koeffizienten gleiten je Sample zum neuen Ziel (ein Sprung je Teilblock wäre bei großen Änderungen hörbar).
    // Ein Band, das an- oder ausgeht, wird über etwa 5 ms ein- oder ausgeblendet: so muss sein Zustand nicht
    // von null anlaufen, während es schon klingt.
    const float inv = 1.0f / (float) controlInterval;
    const float blendStep = 1.0f / (0.005f * fs);
    eqActive = false;
    for (int i = 0; i < 5; ++i)
    {
        auto& c = eqCoefs[i];
        auto& d = eqCoefInc[i];
        const bool fresh = snap || ! eqRun[i];
        if (fresh)
        {
            c = target[i];
            d = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        }
        else
        {
            d = { (target[i].g - c.g) * inv, (target[i].k - c.k) * inv, (target[i].m0 - c.m0) * inv,
                  (target[i].m1 - c.m1) * inv, (target[i].m2 - c.m2) * inv };
        }

        if (on[i] && ! eqRun[i])
        {
            for (auto& channel : eqFilters)
                channel[i].clear();
            eqBlend[i] = snap ? 1.0f : 0.0f;
        }
        eqRun[i] = on[i] || eqBlend[i] > 0.0f;
        eqBlendInc[i] = on[i] ? (eqBlend[i] < 1.0f ? blendStep : 0.0f) : -blendStep;
        if (! eqRun[i])
            eqBlendInc[i] = 0.0f;
        eqOn[i] = on[i];
        eqActive = eqActive || eqRun[i];
    }
}

//==============================================================================
void Reverb3DDsp::renderTaps (int count)
{
    const float* data = ring.data();
    const int mask = ringMask, w = writePos;
    const float aLow = splitLow, aHigh = splitHigh;

    for (int ch = 0; ch < 2; ++ch)
    {
        std::fill (directBuf[ch], directBuf[ch] + count, 0.0f);
        std::fill (earlyBuf[ch], earlyBuf[ch] + count, 0.0f);
    }

    for (int ti = 0; ti < numTaps; ++ti)
    {
        auto& t = taps[ti];
        const bool isDirect = ti == 0;

        if (! t.audible)
        {
            for (int ch = 0; ch < 2; ++ch)
                t.delay[ch] += t.delayInc[ch] * count;
            continue;
        }

        float* outL = isDirect ? directBuf[0] : earlyBuf[0];
        float* outR = isDirect ? directBuf[1] : earlyBuf[1];

        // ein Abgriff: Sample mit gebrochener Verzögerung lesen (Direktschall kubisch, Reflexionen linear)
        auto read = [data, mask, isDirect] (int pos, double delay) noexcept
        {
            const int whole = (int) delay;
            const auto frac = (float) (delay - (double) whole);
            const int i0 = (pos - whole) & mask;
            const float x0 = data[i0], x1 = data[(i0 - 1) & mask];
            if (! isDirect)
                return x0 + frac * (x1 - x0);

            const float xm = data[(i0 + 1) & mask], x2 = data[(i0 - 2) & mask];
            const float f = frac, fm = f - 1.0f, fp = f + 1.0f, f2 = f - 2.0f;
            return -f * fm * f2 * (1.0f / 6.0f) * xm + fp * fm * f2 * 0.5f * x0
                   - fp * f * f2 * 0.5f * x1 + fp * f * fm * (1.0f / 6.0f) * x2;
        };

        if (! splitEars)
        {
            // beide Kanäle gleich weit: einmal lesen und filtern, dann aufs Panorama verteilen
            double delay = t.delay[0];
            const double delayInc = t.delayInc[0];
            float g0 = t.gain[0][0], g1 = t.gain[0][1], g2 = t.gain[0][2];
            const float i0 = t.gainInc[0][0], i1 = t.gainInc[0][1], i2 = t.gainInc[0][2];
            float panL = t.pan[0], panR = t.pan[1];
            float lpLow = t.lp[0][0], lpHigh = t.lp[0][1];

            for (int i = 0; i < count; ++i)
            {
                const float x = read (w + i, delay);
                lpLow += aLow * (x - lpLow);
                lpHigh += aHigh * (x - lpHigh);
                const float y = g0 * lpLow + g1 * (lpHigh - lpLow) + g2 * (x - lpHigh);
                outL[i] += panL * y;
                outR[i] += panR * y;
                delay += delayInc;
                g0 += i0;  g1 += i1;  g2 += i2;
                panL += t.panInc[0];
                panR += t.panInc[1];
            }

            t.delay[0] = t.delay[1] = delay;
            t.gain[0][0] = t.gain[1][0] = g0;
            t.gain[0][1] = t.gain[1][1] = g1;
            t.gain[0][2] = t.gain[1][2] = g2;
            t.pan[0] = panL;
            t.pan[1] = panR;
            t.lp[0][0] = lpLow;
            t.lp[0][1] = lpHigh;
        }
        else
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                float* out = ch == 0 ? outL : outR;
                double delay = t.delay[ch];
                const double delayInc = t.delayInc[ch];
                float g0 = t.gain[ch][0], g1 = t.gain[ch][1], g2 = t.gain[ch][2];
                const float i0 = t.gainInc[ch][0], i1 = t.gainInc[ch][1], i2 = t.gainInc[ch][2];
                float lpLow = t.lp[ch][0], lpHigh = t.lp[ch][1];

                for (int i = 0; i < count; ++i)
                {
                    const float x = read (w + i, delay);
                    lpLow += aLow * (x - lpLow);
                    lpHigh += aHigh * (x - lpHigh);
                    out[i] += g0 * lpLow + g1 * (lpHigh - lpLow) + g2 * (x - lpHigh);
                    delay += delayInc;
                    g0 += i0;  g1 += i1;  g2 += i2;
                }

                t.delay[ch] = delay;
                t.gain[ch][0] = g0;
                t.gain[ch][1] = g1;
                t.gain[ch][2] = g2;
                t.lp[ch][0] = lpLow;
                t.lp[ch][1] = lpHigh;
            }
        }
    }

    if (binaural)
    {
        // Ohr-Filter des Direktschalls: Kopfschatten, Ohrmuschel-Kerbe (Höhe), Höhen-Kuhschwanz (hinten/oben/unten)
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& e = ears[ch];
            float* d = directBuf[ch];
            for (int i = 0; i < count; ++i)
            {
                const float x = d[i];
                e.lp += shadowCoef * (x - e.lp);
                float y = e.lp + e.shadow * (x - e.lp);
                e.shadow += e.shadowInc;
                y = e.notch.tick (y);
                d[i] = e.shelf.tick (y);
            }
        }
    }
}

void Reverb3DDsp::renderTail (int count)
{
    // Speisung: Quelle, um die Einsatzzeit verzögert, mit dem Pegel der Fahne je Band
    {
        const float* data = ring.data();
        double delay = feedDelay;
        float lpLow = feedLp[0], lpHigh = feedLp[1];
        for (int i = 0; i < count; ++i)
        {
            const int whole = (int) delay;
            const auto frac = (float) (delay - (double) whole);
            const int i0 = (writePos + i - whole) & ringMask;
            const float x = data[i0] + frac * (data[(i0 - 1) & ringMask] - data[i0]);
            lpLow += splitLow * (x - lpLow);
            lpHigh += splitHigh * (x - lpHigh);
            feedBuf[i] = 0.25f * (feedGain[0] * lpLow + feedGain[1] * (lpHigh - lpLow) + feedGain[2] * (x - lpHigh));
            delay += feedDelayInc;
            for (int b = 0; b < numBands; ++b)
                feedGain[b] += feedGainInc[b];
        }
        feedDelay = delay;
        feedLp[0] = lpLow;
        feedLp[1] = lpHigh;
    }

    // Draußen gibt es keine Fahne: ist die letzte ausgeklungen, ruht das FDN
    const bool feeding = feedGain[0] > 1.0e-9f || feedGain[1] > 1.0e-9f || feedGain[2] > 1.0e-9f || holding;
    tailQuietSamples = feeding ? 0 : tailQuietSamples + count;
    if (tailQuietSamples > sleepAfterSamples)
    {
        if (! tailCleared)
        {
            std::fill (lineData.begin(), lineData.end(), 0.0f);
            for (auto& l : lineLp)
                l[0] = l[1] = 0.0f;
            tailCleared = true;
        }
        std::fill (lateBuf[0], lateBuf[0] + count, 0.0f);
        std::fill (lateBuf[1], lateBuf[1] + count, 0.0f);
        return;
    }
    tailCleared = false;

    float* lines = lineData.data();
    const float aLow = splitLow, aHigh = splitHigh;

    // Modulation: jede Leitung schwingt langsam um ihre Länge (Hub bis 0,45 ms). Die Lage wird je Teilblock
    // berechnet und dazwischen gerade verbunden - kein Sinus je Sample.
    float modInc[numLines] {};
    const float depth = modDepth.s2 * maxModulationMs * 0.001f * (float) sampleRate;
    const bool modulating = depth > 1.0e-3f || modOffset[0] != 0.0f;
    if (modulating)
    {
        for (int i = 0; i < numLines; ++i)
        {
            lfoPhase[i] += twoPi * lfoRate (i) * (float) count / (float) sampleRate;
            if (lfoPhase[i] > twoPi)
                lfoPhase[i] -= twoPi;
            const float next = depth > 1.0e-3f ? depth * std::sin (lfoPhase[i] + 0.39f * (float) i) : 0.0f;
            modInc[i] = (next - modOffset[i]) / (float) count;
        }
    }

    // Gebrochene Längen (gleiten, modulieren) über Allpass-Interpolation (Thiran 1. Ordnung): Betrag 1 bei allen
    // Frequenzen, die Abklingzeit bleibt (lineare Interpolation würde bei jedem Umlauf die Höhen dämpfen).
    const bool fractional = lineGliding || modulating;
    if (fractional && ! fractionalLines)
        for (auto& t : thiran)
            t = 0.0f;
    fractionalLines = fractional;

    for (int n = 0; n < count; ++n)
    {
        float v[numLines];

        for (int i = 0; i < numLines; ++i)
        {
            const float* line = lines + (size_t) (i * lineSize);
            float y;
            if (fractional)
            {
                const double len = (lineGliding ? lineLength[i] : (double) lineTarget[i]) + (double) modOffset[i];
                const double delay = std::max (2.0, len);
                const int whole = (int) (delay - 0.5);
                const auto f = (float) (delay - (double) whole);           // 0,5 .. 1,5
                const float a = (1.0f - f) / (1.0f + f);
                y = a * line[(linePos - whole) & lineMask] + line[(linePos - whole - 1) & lineMask] - a * thiran[i];
                thiran[i] = y;
                if (lineGliding)
                    lineLength[i] += lineLengthInc[i];
                modOffset[i] += modInc[i];
            }
            else
            {
                y = line[(linePos - lineTarget[i]) & lineMask];
            }

            float& lpLow = lineLp[i][0];
            float& lpHigh = lineLp[i][1];
            lpLow += aLow * (y - lpLow);
            lpHigh += aHigh * (y - lpHigh);
            v[i] = lineGain[i][0] * lpLow + lineGain[i][1] * (lpHigh - lpLow) + lineGain[i][2] * (y - lpHigh);
            lineGain[i][0] += lineGainInc[i][0];
            lineGain[i][1] += lineGainInc[i][1];
            lineGain[i][2] += lineGainInc[i][2];
        }

        // zwei unabhängige Abgriffe für links und rechts
        float outL = 0.0f, outR = 0.0f;
        for (int i = 0; i < numLines; ++i)
        {
            outL += (i & 1) != 0 ? -v[i] : v[i];
            outR += (i & 2) != 0 ? -v[i] : v[i];
        }
        lateBuf[0][n] = 0.25f * outL;
        lateBuf[1][n] = 0.25f * outR;

        hadamard16 (v);
        const float in = feedBuf[n];
        for (int i = 0; i < numLines; ++i)
            lines[(size_t) (i * lineSize + linePos)] = in + 0.25f * v[i];

        linePos = (linePos + 1) & lineMask;
    }

    // Lage am Ende des Teilblocks genau setzen (Rundungsfehler laufen nicht auf; aus heißt wirklich 0)
    if (modulating)
        for (int i = 0; i < numLines; ++i)
            modOffset[i] = depth > 1.0e-3f ? depth * std::sin (lfoPhase[i] + 0.39f * (float) i) : 0.0f;
}

//==============================================================================
void Reverb3DDsp::process (juce::AudioBuffer<float>& buffer, const Settings& s)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int nch = juce::jmin (2, buffer.getNumChannels());
    if (numSamples == 0 || nch == 0 || ring.empty())
        return;

    if (s.listenerOnly)
    {
        wasListenerOnly = true;     // Überblick-Instanz: Ton unverändert durchreichen
        return;
    }

    if (wasListenerOnly)
    {
        clearState();
        wasListenerOnly = false;
    }

    // Stille: ist alles ausgeklungen, wird nichts mehr gerechnet (viele Instanzen kosten dann nichts)
    float inputPeak = 0.0f;
    for (int ch = 0; ch < nch; ++ch)
        inputPeak = juce::jmax (inputPeak, buffer.getMagnitude (ch, 0, numSamples));
    const bool inputSilent = inputPeak < 1.0e-9f;
    quietSamples = inputSilent ? quietSamples + numSamples : 0;

    if (asleep)
    {
        if (inputSilent)
        {
            buffer.clear();
            return;
        }
        asleep = false;
        snap = true;
    }

    float* left = buffer.getWritePointer (0);
    float* right = nch > 1 ? buffer.getWritePointer (1) : nullptr;
    int done = 0;

    while (done < numSamples)
    {
        if (controlCountdown <= 0)
        {
            updateControl (s);
            controlCountdown = controlInterval;
        }

        const int count = juce::jmin (numSamples - done, controlCountdown);

        // Punktquelle: Mono-Summe in die Verzögerungsleitung
        for (int i = 0; i < count; ++i)
            ring[(size_t) ((writePos + i) & ringMask)] = right != nullptr ? 0.5f * (left[done + i] + right[done + i]) : left[done + i];

        renderTaps (count);
        renderTail (count);
        writePos = (writePos + count) & ringMask;

        for (int i = 0; i < count; ++i)
        {
            float lateL = lateBuf[0][i], lateR = lateBuf[1][i];

            // Breite der Fahne (Mitte/Seite)
            const float mid = 0.5f * (lateL + lateR), side = 0.5f * (lateL - lateR) * widthGain;
            lateL = mid + side;
            lateR = mid - side;
            widthGain += widthInc;

            const float lateMono = 0.70710678f * (lateL + lateR);
            lateL += monoBlend * (lateMono - lateL);
            lateR += monoBlend * (lateMono - lateR);
            monoBlend = clamp (monoBlend + monoBlendInc, 0.0f, 1.0f);

            // Raumanteil: frühe Reflexionen und Fahne - darauf wirken EQ und Ducking
            float roomL = fade * earlyGain * earlyBuf[0][i] + lateGain * lateL;
            float roomR = fade * earlyGain * earlyBuf[1][i] + lateGain * lateR;

            if (eqActive)
            {
                for (int f = 0; f < 5; ++f)
                    if (eqRun[f])
                    {
                        auto& c = eqCoefs[f];
                        const auto& d = eqCoefInc[f];
                        const float blend = eqBlend[f];
                        const float yl = eqFilters[0][f].tick (roomL, c.g, c.k, c.m0, c.m1, c.m2);
                        roomL += blend * (yl - roomL);
                        if (right != nullptr)
                        {
                            const float yr = eqFilters[1][f].tick (roomR, c.g, c.k, c.m0, c.m1, c.m2);
                            roomR += blend * (yr - roomR);
                        }
                        c.g += d.g;  c.k += d.k;  c.m0 += d.m0;  c.m1 += d.m1;  c.m2 += d.m2;
                        eqBlend[f] = clamp (blend + eqBlendInc[f], 0.0f, 1.0f);
                        if (eqBlend[f] <= 0.0f && ! eqOn[f])
                            eqRun[f] = false;       // ausgeblendet: ab hier nicht mehr rechnen
                    }
            }

            // Ducking: Hüllkurve der Quelle (-40 dBFS .. -10 dBFS = 0 .. voll), bis -24 dB
            const float x = std::abs (ring[(size_t) ((writePos - count + i) & ringMask)]);
            duckEnv += (x > duckEnv ? duckAttack : duckRelease) * (x - duckEnv);
            if (duckAmount > 1.0e-5f)
            {
                const float duck = 1.0f - 0.94f * duckAmount * clamp ((duckEnv - 0.01f) / 0.3f, 0.0f, 1.0f);
                roomL *= duck;
                roomR *= duck;
            }
            duckAmount += duckInc;

            const float wetL = fade * directBuf[0][i] + roomL;
            const float wetR = fade * directBuf[1][i] + roomR;

            left[done + i] = outGain * (left[done + i] * (1.0f - mixGain) + wetL * mixGain);
            if (right != nullptr)
                right[done + i] = outGain * (right[done + i] * (1.0f - mixGain) + wetR * mixGain);

            fade = clamp (fade + fadeInc, 0.0f, 1.0f);
            earlyGain += earlyInc;
            lateGain += lateInc;
            mixGain += mixInc;
            outGain += outInc;
        }

        done += count;
        controlCountdown -= count;
    }

    if (quietSamples > sleepAfterSamples && ! holding)     // eingefrorener Hall schläft nicht ein
        clearState();
}
