// Messprogramm für FH Reverb 4D - läuft im Release-CI, Release nur wenn alles grün ist.
//
// Misst, was das Plugin verspricht: Laufzeit und Pegel folgen dem Abstand, die Abklingzeit folgt Raum und
// Material, links/rechts folgt dem Ort, draußen gibt es keine Hallfahne, keine Latenz, keine Knackser,
// und zwei Instanzen teilen sich über Shared Memory Raum und Hörer.

#include "FhDereverb.h"
#include "Reverb3DDsp.h"
#include "RoomLink.h"
#include "PbTest.h"
#include <chrono>

using namespace r3d;
using Settings = Reverb3DDsp::Settings;
using pbtest::Buffer;

namespace
{
    constexpr double sr = 48000.0;

    /** Text mit Umlauten (Quelltext ist UTF-8). */
    juce::String operator""_s (const char* text, size_t length) { return juce::String::fromUTF8 (text, (int) length); }

    /** Leerer Quader ohne Einrichtung, Hörer blickt nach hinten (+Y), Lautsprecher-Modus, nur Direktschall. */
    Settings boxRoom (float w, float d, float h)
    {
        Settings s;
        s.room = defaultRoom (sceneStudio);
        s.room.v[fWidth] = w;
        s.room.v[fDepth] = d;
        s.room.v[fHeight] = h;
        s.room.v[fFurnish] = 0.0f;
        s.room.v[fLisMode] = (float) modeSpeakers;
        s.room.v[fLisX] = 0.5f;  s.room.v[fLisY] = 0.3f;  s.room.v[fLisZ] = 0.5f * h;  s.room.v[fLisDir] = 0.0f;
        s.srcX = 0.5f;  s.srcY = 0.6f;  s.srcZ = 0.5f * h;
        s.earlyDb = -60.0f;
        s.lateDb = -60.0f;
        return s;
    }

    void setMaterials (Settings& s, int wall, int floor, int ceiling)
    {
        s.room.v[fWall] = (float) wall;
        s.room.v[fFloor] = (float) floor;
        s.room.v[fCeiling] = (float) ceiling;
    }

    /** Quelle in 'metres' Abstand genau vor den Hörer setzen (Raum 30 x 30 x 6). */
    Settings atDistance (float metres)
    {
        auto s = boxRoom (30.0f, 30.0f, 6.0f);
        s.room.v[fLisY] = 0.2f;
        s.srcY = (6.0f + metres) / 30.0f;
        return s;
    }

    void run (Reverb3DDsp& dsp, Buffer& b, const Settings& s, int block = 512)
    {
        for (int pos = 0; pos < b.getNumSamples(); pos += block)
        {
            const int n = juce::jmin (block, b.getNumSamples() - pos);
            Buffer view (b.getArrayOfWritePointers(), b.getNumChannels(), pos, n);
            dsp.process (view, s);
        }
    }

    Buffer response (const Settings& s, double seconds, double sampleRate = sr, int channels = 2)
    {
        Reverb3DDsp dsp;
        dsp.prepare (sampleRate, 512, channels);
        auto x = pbtest::impulse ((int) (seconds * sampleRate), 0, channels);
        run (dsp, x, s);
        return x;
    }

    Buffer processed (const Settings& s, Buffer x)
    {
        Reverb3DDsp dsp;
        dsp.prepare (sr, 512, x.getNumChannels());
        run (dsp, x, s);
        return x;
    }

    /** Schwerpunkt der Energie in Samples: die Ankunftszeit, auch zwischen zwei Samples. */
    double arrival (const Buffer& b, int channel, int start, int length)
    {
        double sum = 0.0, weighted = 0.0;
        for (int i = start; i < start + length && i < b.getNumSamples(); ++i)
        {
            const double e = (double) b.getSample (channel, i) * b.getSample (channel, i);
            sum += e;
            weighted += e * i;
        }
        return sum > 0.0 ? weighted / sum : -1.0;
    }

    /** Bandpass (2. Ordnung, zweimal) an Ort und Stelle. */
    void bandpass (Buffer& b, double hz, double q)
    {
        const double w = juce::MathConstants<double>::twoPi * hz / sr, alpha = std::sin (w) / (2.0 * q);
        const double a0 = 1.0 + alpha, b0 = alpha / a0, a1 = -2.0 * std::cos (w) / a0, a2 = (1.0 - alpha) / a0;
        for (int pass = 0; pass < 2; ++pass)
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
            {
                double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
                auto* d = b.getWritePointer (ch);
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const double x = d[i], y = b0 * x - b0 * x2 - a1 * y1 - a2 * y2;
                    x2 = x1;  x1 = x;  y2 = y1;  y1 = y;
                    d[i] = (float) y;
                }
            }
    }

    /** Abklingzeit nach Schroeder: Gerade durch -5 ... -25 dB, hochgerechnet auf 60 dB. */
    double rt60 (const Buffer& b, int channel, int start)
    {
        const int n = b.getNumSamples();
        std::vector<double> energy ((size_t) n, 0.0);
        double sum = 0.0;
        for (int i = n - 1; i >= start; --i)
        {
            sum += (double) b.getSample (channel, i) * b.getSample (channel, i);
            energy[(size_t) i] = sum;
        }
        if (sum <= 0.0)
            return 0.0;

        int at5 = -1, at25 = -1;
        for (int i = start; i < n; ++i)
        {
            const double db = 10.0 * std::log10 (energy[(size_t) i] / sum + 1.0e-30);
            if (at5 < 0 && db <= -5.0)   at5 = i;
            if (at25 < 0 && db <= -25.0) { at25 = i; break; }
        }
        return at5 >= 0 && at25 > at5 ? 3.0 * (at25 - at5) / sr : 0.0;
    }

    /** Abklingzeit eines Raums bei einer Frequenz, gemessen an der Hallfahne. */
    double measuredRt60 (Settings s, double hz, double seconds)
    {
        s.earlyDb = -60.0f;
        s.lateDb = 0.0f;
        auto ir = response (s, seconds);
        bandpass (ir, hz, 3.0);
        const int afterDirect = (int) ((Reverb3DDsp::distance (s) / speedOfSound + 0.03) * sr);
        return rt60 (ir, 0, afterDirect);
    }

    /** Erwartung unabhängig vom Plugin: Eyring mit Luftdämpfung für einen leeren Quader. */
    double eyring (double w, double d, double h, double aWall, double aFloor, double aCeiling, double airM)
    {
        const double volume = w * d * h, floorArea = w * d, wallArea = 2.0 * (w + d) * h;
        const double surface = 2.0 * floorArea + wallArea;
        const double mean = (floorArea * (aFloor + aCeiling) + wallArea * aWall) / surface;
        return 0.161 * volume / (-surface * std::log (1.0 - mean) + 4.0 * airM * volume);
    }

    float rmsDbOf (const Buffer& b, int channel, double fromSeconds)
    {
        const int start = (int) (fromSeconds * sr);
        return pbtest::rmsDb (b, start, b.getNumSamples() - start, channel);
    }

    /** Um wie viele Samples der linke Kanal dem rechten nachläuft (> 0: rechts kommt zuerst). */
    int lagOfLeft (const Buffer& b, int maxLag)
    {
        const int n = b.getNumSamples();
        double best = -1.0e30;
        int bestLag = 0;
        for (int lag = -maxLag; lag <= maxLag; ++lag)
        {
            double sum = 0.0;
            for (int i = maxLag; i < n - maxLag; ++i)
                sum += (double) b.getSample (0, i + lag) * b.getSample (1, i);
            if (sum > best)
            {
                best = sum;
                bestLag = lag;
            }
        }
        return bestLag;
    }

    float toneDb (const Buffer& ir, double hz, int channel)
    {
        return pbtest::toDb (pbtest::magnitudeAt (ir, hz, sr, channel) * (float) ir.getNumSamples() * 0.5f);
    }

    juce::String f2 (double v, int decimals = 2) { return decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v)); }
}

int main()
{
    pbtest::Report r ("FH Reverb 4D");


    //==============================================================================
    std::printf ("Grundlagen\n");
    {
        Reverb3DDsp dsp;
        dsp.prepare (sr, 512, 2);
        Settings s;
        s.room = defaultRoom (sceneStudio);

        auto x = pbtest::silence (0.5, sr);
        run (dsp, x, s);
        r.check (pbtest::peak (x) == 0.0f, "Stille bleibt still");

        // Latenz 0: bei Mix 0 % kommt der Eingang Sample für Sample unverändert heraus
        auto dry = pbtest::noise (0.5, sr, 0.5f);
        auto ref = dry;
        s.mix = 0.0f;
        Reverb3DDsp dsp2;
        dsp2.prepare (sr, 512, 2);
        run (dsp2, dry, s);
        float diff = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < dry.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (dry.getSample (ch, i) - ref.getSample (ch, i)));
        r.check (diff < 1.0e-6f, "Latenz 0: Mix 0 % gibt den Eingang unverzögert und unverändert aus"_s);

        // Ausklingen: nach der Fahne ist wirklich Stille (und die Instanz rechnet nicht mehr)
        Reverb3DDsp dsp3;
        dsp3.prepare (sr, 512, 2);
        s.mix = 1.0f;
        auto burst = pbtest::noise (0.2, sr, 0.5f);
        run (dsp3, burst, s);
        auto after = pbtest::silence (8.0, sr);
        run (dsp3, after, s);
        r.check (pbtest::peak (after, (int) (7.5 * sr)) == 0.0f && pbtest::peak (after, 0, (int) (0.3 * sr)) > 1.0e-4f,
                 "nach dem Ausklingen: Hallfahne da, danach exakt Stille");
    }

    //==============================================================================
    std::printf ("\nAbstand: Laufzeit und Pegel\n");
    {
        bool delayOk = true, mappingOk = true;
        juce::String delays;
        for (float metres : { 1.0f, 2.5f, 3.43f, 8.0f, 20.0f })
        {
            const auto s = atDistance (metres);
            const float actual = Reverb3DDsp::distance (s);
            mappingOk = mappingOk && pbtest::near (actual, metres, 0.001f);

            const double expected = actual / speedOfSound * sr;
            const auto ir = response (s, 0.2);
            const double measured = arrival (ir, 0, 0, ir.getNumSamples());
            delayOk = delayOk && std::abs (measured - expected) < 0.3;
            delays << f2 (metres, 2) << " m: " << f2 (measured / sr * 1000.0, 3) << " ms (soll " << f2 (expected / sr * 1000.0, 3) << ")  ";
        }
        r.check (mappingOk, "Plätze in Metern stimmen (Quelle 1 ... 20 m vor dem Hörer)"_s);
        r.check (delayOk, "Direktschall kommt nach Abstand / 343 m/s an: " + delays);

        // Pegel: 1/Abstand, in 1 m so laut wie der Eingang
        juce::String levels;
        bool levelOk = true;
        float at1m = 0.0f, previous = 0.0f;
        for (float metres : { 1.0f, 2.0f, 4.0f, 8.0f, 16.0f })
        {
            const auto out = processed (atDistance (metres), pbtest::sine (1000.0, 1.0, sr, 0.5f));
            const float db = rmsDbOf (out, 0, 0.6) - pbtest::toDb (0.5f * 0.70710678f);
            if (metres == 1.0f)
                at1m = db;
            else
                levelOk = levelOk && pbtest::near (db - previous, -6.02f, 0.25f);
            previous = db;
            levels << f2 (metres, 0) << " m: " << f2 (db, 2) << " dB  ";
        }
        r.check (pbtest::near (at1m, 0.0f, 0.2f), "in 1 m Abstand so laut wie der Eingang (" + f2 (at1m) + " dB)");
        r.check (levelOk, "Pegel fällt mit 6 dB je Verdopplung des Abstands: "_s + levels);

        // Draußen dämpft die Luft die Höhen: weit weg wird es dumpfer
        auto meadow = [] (float metres)
        {
            Settings s;
            s.room = defaultRoom (sceneMeadow);
            s.room.v[fWidth] = 100.0f;
            s.room.v[fDepth] = 100.0f;
            s.room.v[fLisMode] = (float) modeSpeakers;
            s.room.v[fLisY] = 0.1f;
            s.srcX = 0.5f;
            s.srcY = (10.0f + metres) / 100.0f;
            s.srcZ = s.room.v[fLisZ];
            s.earlyDb = -60.0f;
            return s;
        };
        auto tilt = [&] (float metres)
        {
            const auto ir = response (meadow (metres), 0.5);
            return toneDb (ir, 10000.0, 0) - toneDb (ir, 200.0, 0);
        };
        const float nearTilt = tilt (5.0f), farTilt = tilt (80.0f);
        r.check (nearTilt > -1.0f && farTilt < nearTilt - 3.0f,
                 "draußen dumpfer mit dem Abstand: Höhen gegenüber Tiefen "_s + f2 (nearTilt, 1) + " dB in 5 m, "
                     + f2 (farTilt, 1) + " dB in 80 m");
    }

    //==============================================================================
    std::printf ("\nAbklingzeit (RT60) aus Raum und Material\n");
    {
        // Luft: Energie-Dämpfung je Meter (tief, mitte, hoch) - dieselben physikalischen Werte wie im Plugin
        const double air[3] = { 0.00012, 0.0012, 0.0138 };
        const double centres[3] = { 100.0, 950.0, 9500.0 };

        struct Case { const char* name; float w, d, h; int wall, floor, ceiling; };
        const Case cases[] = {
            { "Beton 6 x 8 x 3 m",                    6.0f,  8.0f, 3.0f, matConcrete, matConcrete, matConcrete },
            { "Holz/Parkett/Putz 5 x 4 x 2,5 m",      5.0f,  4.0f, 2.5f, matWood,     matParquet,  matPlaster },
            { "Vorhang/Teppich/Putz 5 x 4 x 2,5 m",   5.0f,  4.0f, 2.5f, matCurtain,  matCarpet,   matPlaster },
            { "Ziegel/Fliesen/Putz 15 x 30 x 12 m",  15.0f, 30.0f, 12.0f, matBrick,   matTiles,    matPlaster },
        };

        for (const auto& c : cases)
        {
            auto s = boxRoom (c.w, c.d, c.h);
            setMaterials (s, c.wall, c.floor, c.ceiling);

            juce::String text;
            bool ok = true;
            for (int b = 0; b < 3; ++b)
            {
                const auto k = (size_t) b;
                const double expected = eyring (c.w, c.d, c.h, material (c.wall).absorption[k], material (c.floor).absorption[k],
                                                material (c.ceiling).absorption[k], air[b]);
                const double measured = measuredRt60 (s, centres[b], juce::jmax (1.0, 1.15 * expected + 0.3));
                ok = ok && std::abs (measured / expected - 1.0) < 0.12;
                text << (b == 0 ? "tief " : b == 1 ? "mitte " : "hoch ") << f2 (measured) << " s (soll " << f2 (expected) << ")  ";
            }
            r.check (ok, juce::String::fromUTF8 (c.name) + ": " + text);
        }

        // Raum doppelt so groß (alle Kanten): Abklingzeit etwa doppelt (Sabine)
        auto small = boxRoom (4.0f, 5.0f, 2.5f), big = boxRoom (8.0f, 10.0f, 5.0f);
        setMaterials (small, matWood, matParquet, matPlaster);
        setMaterials (big, matWood, matParquet, matPlaster);
        const double tSmall = measuredRt60 (small, 950.0, 1.5), tBig = measuredRt60 (big, 950.0, 2.5);
        r.check (tBig / tSmall > 1.75 && tBig / tSmall < 2.15,
                 "doppelte Kantenlänge: Abklingzeit "_s + f2 (tSmall) + " s -> " + f2 (tBig) + " s");

        // Möbel schlucken wirklich: mit Einrichtung klingt das Studio kürzer aus
        Settings studio;
        studio.room = defaultRoom (sceneStudio);
        studio.room.v[fLisMode] = (float) modeSpeakers;
        auto empty = studio;
        empty.room.v[fFurnish] = 0.0f;
        const double furnished = measuredRt60 (studio, 950.0, 1.5), bare = measuredRt60 (empty, 950.0, 2.5);
        const double model = computeAcoustics (studio.room).rt60[1];
        r.check (furnished < 0.7 * bare && std::abs (furnished / model - 1.0) < 0.15,
                 "Einrichtung schluckt Schall: Studio leer " + f2 (bare) + " s, eingerichtet " + f2 (furnished)
                     + " s (Modell " + f2 (model) + " s)");

        // Pegel des Nachhalls: Energie aller Reflexionen zum Direktschall, wie es die Raumakustik erwartet
        // (16 pi r² (1 - a) / A, mittleres Band), und der Anteil der Hallfahne wie im Modell
        {
            auto s = boxRoom (5.0f, 4.0f, 2.5f);
            setMaterials (s, matWood, matParquet, matPlaster);
            const float d = Reverb3DDsp::distance (s);
            auto energy = [&] (float earlyDb, float lateDb)
            {
                auto t = s;
                t.earlyDb = earlyDb;
                t.lateDb = lateDb;
                auto ir = response (t, 2.5);
                bandpass (ir, 950.0, 3.0);
                double sum = 0.0;
                for (int i = 0; i < ir.getNumSamples(); ++i)
                    sum += (double) ir.getSample (0, i) * ir.getSample (0, i);
                return sum;
            };
            const double direct = energy (-60.0f, -60.0f), tail = energy (-60.0f, 0.0f) - direct, all = energy (0.0f, 0.0f) - direct;

            const double surface = 2.0 * 20.0 + 2.0 * 9.0 * 2.5;
            const double mean = (20.0 * 0.07 + 20.0 * 0.06 + 45.0 * 0.13) / surface;
            const double area = -surface * std::log (1.0 - mean) + 4.0 * 0.0012 * 50.0;
            const double expectedAll = 16.0 * juce::MathConstants<double>::pi * d * d * (1.0 - mean) / area;
            const double expectedTail = computeAcoustics (s.room).tailEnergy[1] * d * d;
            const double allDb = 10.0 * std::log10 (all / direct), tailDb = 10.0 * std::log10 (tail / direct);
            const double wantAllDb = 10.0 * std::log10 (expectedAll), wantTailDb = 10.0 * std::log10 (expectedTail);
            r.check (std::abs (allDb - wantAllDb) < 3.0 && std::abs (tailDb - wantTailDb) < 2.0,
                     "Pegel des Nachhalls zum Direktschall (1,2 m): alle Reflexionen "_s + f2 (allDb, 1) + " dB (Raumakustik: " + f2 (wantAllDb, 1)
                         + " dB), davon Hallfahne " + f2 (tailDb, 1) + " dB (Modell: " + f2 (wantTailDb, 1) + " dB)");
        }

        std::printf ("\n  Abklingzeiten der Raumarten nach dem Modell (tief / mitte / hoch):\n");
        for (int i = 0; i < numScenes; ++i)
        {
            const auto a = computeAcoustics (defaultRoom (i));
            if (a.hasTail)
                std::printf ("    %-18s %5.2f / %5.2f / %5.2f s\n", scene (i).name, a.rt60[0], a.rt60[1], a.rt60[2]);
            else
                std::printf ("    %-18s keine Hallfahne\n", scene (i).name);
        }
    }

    //==============================================================================
    std::printf ("\nRichtung: links/rechts, vorn/hinten, oben/unten\n");
    {
        // Quelle 3 m rechts und 3 m vor dem Hörer (45° rechts), dann gespiegelt
        auto placed = [] (int mode, float srcX, float lisDir)
        {
            auto s = boxRoom (10.0f, 10.0f, 3.0f);
            s.room.v[fLisMode] = (float) mode;
            s.room.v[fLisDir] = lisDir;
            s.srcX = srcX;
            return s;
        };
        const auto input = pbtest::noise (0.5, sr, 0.5f);
        auto sideDb = [&] (const Settings& s)
        {
            const auto out = processed (s, input);
            return rmsDbOf (out, 1, 0.1) - rmsDbOf (out, 0, 0.1);      // > 0: rechts lauter
        };
        auto lag = [&] (const Settings& s) { return lagOfLeft (processed (s, input), 80); };

        const float spR = sideDb (placed (modeSpeakers, 0.8f, 0.0f)), spL = sideDb (placed (modeSpeakers, 0.2f, 0.0f));
        r.check (spR > 5.0f && spL < -5.0f && pbtest::near (spR, -spL, 0.1f),
                 "Lautsprecher: rechts " + f2 (spR, 1) + " dB, links " + f2 (spL, 1) + " dB");

        const float spTurned = sideDb (placed (modeSpeakers, 0.8f, 180.0f));
        r.check (spTurned < -1.0f, "Hörer umgedreht: die Quelle wandert auf die andere Seite ("_s + f2 (spTurned, 1) + " dB)");

        const float hpR = sideDb (placed (modeHeadphones, 0.8f, 0.0f)), hpL = sideDb (placed (modeHeadphones, 0.2f, 0.0f));
        const int hpLagR = lag (placed (modeHeadphones, 0.8f, 0.0f)), hpLagL = lag (placed (modeHeadphones, 0.2f, 0.0f));
        r.check (hpR > 3.0f && hpL < -3.0f, "Kopfhörer: Pegelunterschied der Ohren rechts "_s + f2 (hpR, 1) + " dB, links " + f2 (hpL, 1) + " dB");
        r.check (hpLagR >= 12 && hpLagR <= 25 && hpLagL == -hpLagR,
                 "Kopfhörer: Laufzeitunterschied der Ohren "_s + f2 (hpLagR / sr * 1000.0, 2) + " ms (45°, erwartet etwa 0,38 ms)"_s);

        const float xyR = sideDb (placed (modeMicXY, 0.8f, 0.0f)), xyL = sideDb (placed (modeMicXY, 0.2f, 0.0f));
        const int xyLag = lag (placed (modeMicXY, 0.8f, 0.0f));
        r.check (xyR > 4.0f && xyL < -4.0f && xyLag == 0, "Mikrofon XY: nur Pegelunterschied (" + f2 (xyR, 1) + " / " + f2 (xyL, 1) + " dB), keine Laufzeit");

        const int abLagR = lag (placed (modeMicAB, 0.8f, 0.0f)), abLagL = lag (placed (modeMicAB, 0.2f, 0.0f));
        r.check (abLagR >= 42 && abLagR <= 56 && abLagL == -abLagR,
                 "Mikrofon AB: Laufzeitunterschied " + f2 (abLagR / sr * 1000.0, 2) + " ms (50 cm Abstand, 45°: etwa 1,03 ms)"_s);

        const auto mono = processed (placed (modeMicMono, 0.8f, 0.0f), input);
        float monoDiff = 0.0f;
        for (int i = 0; i < mono.getNumSamples(); ++i)
            monoDiff = juce::jmax (monoDiff, std::abs (mono.getSample (0, i) - mono.getSample (1, i)));
        r.check (monoDiff == 0.0f && pbtest::peak (mono) > 0.01f, "Mikrofon Mono: beide Kanäle gleich"_s);

        // Kopfhörer: hinten dumpfer als vorn, oben und unten klingen verschieden
        auto binaural = [] (float srcY, float srcZ)
        {
            auto s = boxRoom (10.0f, 10.0f, 6.0f);
            s.room.v[fLisMode] = (float) modeHeadphones;
            s.room.v[fLisY] = 0.5f;
            s.srcY = srcY;
            s.srcZ = srcZ * 6.0f;
            return s;
        };
        const auto front = response (binaural (0.7f, 0.5f), 0.1), back = response (binaural (0.3f, 0.5f), 0.1);
        // 2 m vor dem Hörer, 40° über bzw. unter Ohrhöhe: die Kerbe der Ohrmuschel liegt oben bei etwa 10,7 kHz,
        // unten bei etwa 6 kHz
        const auto above = response (binaural (0.7f, 0.78f), 0.1), below = response (binaural (0.7f, 0.22f), 0.1);
        const float rearLoss = toneDb (front, 13000.0, 0) - toneDb (back, 13000.0, 0);
        const float lowSame = toneDb (front, 200.0, 0) - toneDb (back, 200.0, 0);
        r.check (rearLoss > 3.0f && std::abs (lowSame) < 0.5f,
                 "Kopfhörer: von hinten "_s + f2 (rearLoss, 1) + " dB weniger Höhen als von vorn, Tiefen gleich"_s);

        const float at6k = toneDb (above, 6000.0, 0) - toneDb (below, 6000.0, 0);
        const float at11k = toneDb (above, 10700.0, 0) - toneDb (below, 10700.0, 0);
        r.check (at6k > 4.0f && at11k < -3.0f,
                 "Kopfhörer: oben und unten klingen verschieden (oben gegen unten: "_s + f2 (at6k, 1) + " dB bei 6 kHz, "
                     + f2 (at11k, 1) + " dB bei 10,7 kHz)");

        // Richtcharakteristik: Niere von hinten deutlich leiser in den Höhen, Kugel gleich
        auto aimed = [] (int pattern, float dirDeg)
        {
            auto s = boxRoom (10.0f, 10.0f, 3.0f);
            s.pattern = pattern;
            s.srcDirDeg = dirDeg;      // 180 = zum Hörer (der sitzt bei kleinerem Y)
            return s;
        };
        auto high = [&] (const Settings& s) { return toneDb (response (s, 0.1), 10000.0, 0); };
        const float omni = high (aimed (patternOmni, 180.0f)) - high (aimed (patternOmni, 0.0f));
        const float cardioid = high (aimed (patternCardioid, 180.0f)) - high (aimed (patternCardioid, 0.0f));
        const float amp = high (aimed (patternGuitarAmp, 180.0f)) - high (aimed (patternGuitarAmp, 90.0f));
        r.check (std::abs (omni) < 0.1f && cardioid > 20.0f && amp > 10.0f,
                 "Richtung der Quelle: Kugel gleich, Niere von hinten " + f2 (cardioid, 0) + " dB leiser, Gitarrenamp seitlich "
                     + f2 (amp, 0) + " dB leiser (Höhen)"_s);
    }

    //==============================================================================
    std::printf ("\nReflexionen und Draußen\n");
    {
        // Erste Reflexion am Boden: Laufweg aus der Spiegelquelle
        auto s = boxRoom (30.0f, 30.0f, 12.0f);
        setMaterials (s, matFoam, matConcrete, matFoam);
        s.room.v[fLisY] = 0.2f;
        s.room.v[fLisZ] = 1.5f;        // 1,5 m hoch
        s.srcY = 0.4f;                 // 6 m entfernt
        s.srcZ = 1.5f;
        s.earlyDb = 0.0f;
        const auto ir = response (s, 0.3);
        const double floorPath = std::sqrt (6.0 * 6.0 + 3.0 * 3.0);
        const int expected = (int) std::round (floorPath / speedOfSound * sr);
        const double found = arrival (ir, 0, expected - 20, 40);
        const float level = pbtest::toDb (pbtest::rms (ir, expected - 20, 40, 0)) - pbtest::toDb (pbtest::rms (ir, (int) (6.0 / speedOfSound * sr) - 20, 40, 0));
        r.check (std::abs (found - floorPath / speedOfSound * sr) < 1.0 && pbtest::near (level, -1.0f, 0.8f),
                 "Bodenreflexion kommt nach " + f2 (found / sr * 1000.0, 2) + " ms (Spiegelquelle: " + f2 (floorPath / speedOfSound * 1000.0, 2)
                     + " ms), Pegel " + f2 (level, 1) + " dB zum Direktschall");

        // Draußen: die Hallfahne trägt nichts bei (Regler "Spät"_s ändert das Signal nicht)
        for (int id : { sceneMeadow, sceneCanyon })
        {
            Settings out;
            out.room = defaultRoom (id);
            out.room.v[fLisMode] = (float) modeSpeakers;
            auto withTail = out, withoutTail = out;
            withTail.lateDb = 12.0f;
            withoutTail.lateDb = -60.0f;
            const auto a = response (withTail, 2.5), b = response (withoutTail, 2.5);
            float diff = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < a.getNumSamples(); ++i)
                    diff = juce::jmax (diff, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));
            const float tailEnd = pbtest::peak (a, (int) (2.0 * sr));      // Filterreste unter -700 dB zaehlen nicht
            r.check (diff == 0.0f && tailEnd < 1.0e-30f && pbtest::peak (a) > 0.01f,
                     juce::String::fromUTF8 (scene (id).name) + ": keine Hallfahne (Spät +12 dB und aus sind gleich, nach 2 s Stille)"_s);
        }

        // Wiese: nach Direktschall und Boden kommt nichts mehr; Studio klingt an derselben Stelle noch
        Settings meadow, studio;
        meadow.room = defaultRoom (sceneMeadow);
        studio.room = defaultRoom (sceneStudio);
        const auto irMeadow = response (meadow, 1.0), irStudio = response (studio, 1.0);
        const int from = (int) (0.12 * sr);
        r.check (pbtest::peak (irMeadow, from) < 1.0e-30f && pbtest::peak (irStudio, from) > 1.0e-4f,
                 "Wiese: nach 120 ms nichts mehr (fast trocken) - im Studio klingt es dort noch");

        // Straßenschlucht: Echos von den Hauswänden im Abstand der Straßenbreite
        Settings canyon;
        canyon.room = defaultRoom (sceneCanyon);
        canyon.room.v[fLisMode] = (float) modeMicMono;
        canyon.room.v[fFurnish] = 0.0f;
        const auto irCanyon = response (canyon, 1.0);
        const auto sc = Reverb3DDsp::buildScene (canyon);
        Reverb3DDsp::SoundPath paths[Reverb3DDsp::maxPaths];
        const int numPaths = Reverb3DDsp::reflectionPaths (canyon, sc, paths);
        int echoes = 0;
        for (int i = 0; i < numPaths; ++i)
        {
            const int at = (int) std::round (paths[i].length / speedOfSound * sr);
            if (paths[i].order >= 2 && at + 8 < irCanyon.getNumSamples() && pbtest::peak (irCanyon, at - 4, 8) > 1.0e-4f)
                ++echoes;
        }
        r.check (numPaths == 39 && echoes >= 20, "Straßenschlucht: "_s + juce::String (echoes) + " Echos zwischen den Hauswänden an den berechneten Stellen"_s);

        // Wald: schwacher, kurzer, diffuser Rest
        Settings forest;
        forest.room = defaultRoom (sceneForest);
        const auto irForest = response (forest, 3.0);
        const float early = pbtest::rmsDb (irForest, (int) (0.15 * sr), (int) (0.2 * sr));
        const float late = pbtest::rmsDb (irForest, (int) (2.6 * sr), (int) (0.3 * sr));
        r.check (early > -90.0f && early < -40.0f && late < early - 40.0f,
                 "Wald: diffuser Rest, leise und kurz (" + f2 (early, 0) + " dB nach 150 ms, " + f2 (late, 0) + " dB nach 2,6 s)");

        // Runder Raum: Reflexionen von der Wand kommen aus dem Achteck
        auto round = boxRoom (8.0f, 8.0f, 3.0f);
        round.room.v[fShape] = (float) shapeRound;
        const auto rs = Reverb3DDsp::buildScene (round);
        const int roundPaths = Reverb3DDsp::reflectionPaths (round, rs, paths);
        int wallHits = 0;
        for (int i = 0; i < 8; ++i)
            wallHits += paths[i].gain[1] > 0.05f ? 1 : 0;
        r.check (roundPaths == 28 && wallHits >= 2 && wallHits <= 8, "Runder Raum: " + juce::String (wallHits) + " Wandreflexionen 1. Ordnung (Achteck-Näherung)"_s);

        // Möbel im Weg: das Auto in der Garage steht zwischen Quelle und Hörer
        Settings garage;
        garage.room = defaultRoom (sceneGarage);
        garage.room.v[fLisMode] = (float) modeMicMono;
        garage.room.v[fLisX] = 0.4f;  garage.room.v[fLisY] = 0.06f;  garage.room.v[fLisZ] = 0.75f;
        garage.srcX = 0.4f;  garage.srcY = 0.94f;  garage.srcZ = 0.75f;
        garage.earlyDb = garage.lateDb = -60.0f;
        auto bare = garage;
        bare.room.v[fFurnish] = 0.0f;
        const auto blocked = response (garage, 0.1), open = response (bare, 0.1);
        const float lossHigh = toneDb (open, 10000.0, 0) - toneDb (blocked, 10000.0, 0);
        const float lossLow = toneDb (open, 100.0, 0) - toneDb (blocked, 100.0, 0);
        r.check (lossHigh > 10.0f && lossLow < 4.0f,
                 "Hindernis im Weg (Auto in der Garage): Höhen "_s + f2 (lossHigh, 1) + " dB leiser, Tiefen nur " + f2 (lossLow, 1) + " dB");
    }

    //==============================================================================
    std::printf ("\nBewegung ohne Knackser\n");
    {
        auto base = [] (int mode)
        {
            Settings s;
            s.room = defaultRoom (sceneLivingRoom);
            s.room.v[fLisMode] = (float) mode;
            return s;
        };

        // Knackser-Maß: größter Sprung zwischen zwei Samples, gemessen an dem, was ein 150-Hz-Sinus mit der
        // Lautstärke an dieser Stelle höchstens macht. 1 = reiner Sinus, Fahrten liegen wegen des Dopplers etwas
        // darüber, ein Knackser von 10 % der Lautstärke läge bei 5.
        auto roughness = [] (const std::function<void (Settings&, double)>& automate, Settings s, double seconds)
        {
            Reverb3DDsp dsp;
            dsp.prepare (sr, 256, 2);
            auto x = pbtest::sine (150.0, seconds, sr, 0.5f);
            for (int pos = 0; pos < x.getNumSamples(); pos += 256)
            {
                automate (s, pos / sr);
                const int n = juce::jmin (256, x.getNumSamples() - pos);
                Buffer view (x.getArrayOfWritePointers(), 2, pos, n);
                dsp.process (view, s);
            }

            constexpr int hop = 240;
            const float sineStep = (float) (juce::MathConstants<double>::twoPi * 150.0 / sr);
            const int blocks = x.getNumSamples() / hop;
            float worst = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
            {
                std::vector<float> peaks ((size_t) blocks, 0.0f);
                for (int b = 0; b < blocks; ++b)
                    peaks[(size_t) b] = x.getMagnitude (ch, b * hop, hop);

                for (int i = (int) (0.3 * sr); i < blocks * hop; ++i)
                {
                    const int b = i / hop;
                    float local = 0.0f;
                    for (int k = juce::jmax (0, b - 2); k <= juce::jmin (blocks - 1, b + 2); ++k)
                        local = juce::jmax (local, peaks[(size_t) k]);
                    const float step = std::abs (x.getSample (ch, i) - x.getSample (ch, i - 1));
                    worst = juce::jmax (worst, step / (local * sineStep + 2.0e-5f));
                }
            }
            return worst;
        };

        for (int mode : { modeHeadphones, modeSpeakers, modeMicAB })
        {
            const auto name = juce::String (mode == modeHeadphones ? "Kopfhörer"_s : mode == modeSpeakers ? "Lautsprecher" : "Mikrofon AB");
            const float still = roughness ([] (Settings&, double) {}, base (mode), 2.0);

            const float drive = roughness ([] (Settings& s, double t)
            {
                s.srcX = 0.5f + 0.4f * (float) std::sin (2.0 * t);        // Fahrt durch den Raum
                s.srcY = 0.5f + 0.4f * (float) std::cos (2.0 * t);
                s.srcZ = 1.25f + 0.75f * (float) std::sin (3.1 * t);
                s.room.v[fLisDir] = (float) (200.0 * t);
            }, base (mode), 3.0);

            const float jump = roughness ([] (Settings& s, double t)
            {
                const bool flip = std::fmod (t, 0.5) < 0.25;              // Sprünge quer durch den Raum
                s.srcX = flip ? 0.1f : 0.9f;
                s.srcY = flip ? 0.9f : 0.15f;
                s.room.v[fLisX] = flip ? 0.7f : 0.3f;
            }, base (mode), 3.0);

            r.check (still < 1.2f && drive < 2.0f && jump < 3.0f,
                     name + ": kein Knackser (Maß ruhend "_s + f2 (still, 2) + ", bei Fahrt " + f2 (drive, 2) + ", bei Sprüngen "_s + f2 (jump, 2)
                         + "; Knackser ab etwa 5)");
        }

        juce::String parts;
        float worst = 0.0f;
        const char* names[] = { "Hörer-Modus", "Form", "Material", "Raumart", "Größe", "Einrichtung", "Richtcharakteristik", "alles zugleich" };
        for (int which = 0; which < 8; ++which)
        {
            const float v = roughness ([which] (Settings& s, double t)
            {
                const int step = (int) (t / 0.4);
                const bool all = which == 7;
                if (all || which == 0) s.room.v[fLisMode] = (float) (step % numListenerModes);
                if (all || which == 1) s.room.v[fShape] = (float) ((step / 2) % numShapes);
                if (all || which == 2) s.room.v[fWall] = (float) (step % numMaterials);
                if (all || which == 3) s.room.v[fScene] = (float) ((step * 5) % numScenes);
                if (all || which == 4) s.room.v[fWidth] = 3.0f + (float) (step % 4) * 6.0f;
                if (all || which == 5) s.room.v[fFurnish] = (step % 2) != 0 ? 1.0f : 0.0f;
                if (all || which == 6) s.pattern = step % numPatterns;
            }, base (modeHeadphones), 8.0);
            worst = juce::jmax (worst, v);
            parts << juce::String::fromUTF8 (names[which]) << " " << f2 (v, 2) << (which < 7 ? ", " : "");
        }
        r.check (worst < 3.0f, "Umschalten ohne Knackser: "_s + parts);

        // 1.1: die Mischpult-Regler springen lassen
        juce::String parts11;
        float worst11 = 0.0f;
        const char* names11[] = { "Pre-Delay", "Länge", "Low Cut", "Ducking", "Breite", "Modulation", "Freeze", "High Cut", "Mid", "Low/High" };
        for (int which = 0; which < 10; ++which)
        {
            const float v = roughness ([which] (Settings& s, double t)
            {
                const int step = (int) (t / 0.4);
                const bool odd = (step % 2) != 0;
                if (which == 0) s.preDelayMs = odd ? 180.0f : 0.0f;
                if (which == 1) { s.decayMul = odd ? 2.0f : 0.5f; s.decayLowMul = odd ? 0.5f : 2.0f; }
                if (which == 2) s.lowCutHz = odd ? 600.0f : 20.0f;
                if (which == 7) s.highCutHz = odd ? 2000.0f : 20000.0f;
                if (which == 8) s.eqMidDb = odd ? 12.0f : -12.0f;
                if (which == 9) { s.eqLowDb = odd ? 12.0f : -12.0f; s.eqHighDb = odd ? -12.0f : 12.0f; }
                if (which == 3) s.ducking = odd ? 1.0f : 0.0f;
                if (which == 4) s.width = odd ? 0.0f : 1.5f;
                if (which == 5) s.modulation = odd ? 1.0f : 0.0f;
                if (which == 6) s.freeze = odd;
            }, base (modeSpeakers), 4.0);
            worst11 = juce::jmax (worst11, v);
            parts11 << juce::String::fromUTF8 (names11[which]) << " " << f2 (v, 2) << (which < 9 ? ", " : "");
        }
        r.check (worst11 < 3.0f, "Mischpult-Regler springen ohne Knackser: "_s + parts11);

        // 1.2: den Spezial-Regler der Raumart springen lassen (Bäume, Möbel, Autos, Etagen, Dach)
        juce::String parts12;
        float worst12 = 0.0f;
        for (int id : { sceneForest, sceneBarStage, sceneCanyon, sceneStairwell, sceneChurch, sceneGarage })
        {
            Settings s;
            s.room = defaultRoom (id);
            s.room.v[fLisMode] = (float) modeSpeakers;
            const float v = roughness ([] (Settings& t, double time)
            {
                const int step = (int) (time / 0.3);
                t.room.v[fSpecial] = (float) (step % 3) * 0.5f;
            }, s, 4.0);
            worst12 = juce::jmax (worst12, v);
            parts12 << juce::String::fromUTF8 (scene (id).name) << " " << f2 (v, 2) << "  ";
        }
        r.check (worst12 < 3.0f, "Spezial-Regler springt ohne Knackser: "_s + parts12);
    }

    //==============================================================================
    std::printf ("\nMischpult-Funktionen (1.1)\n");
    {
        // Raum mit hörbarer Fahne: Holz/Parkett/Putz 5 x 4 x 2,5 m (RT60 mitte 0,88 s), Lautsprecher
        auto room = boxRoom (5.0f, 4.0f, 2.5f);
        setMaterials (room, matWood, matParquet, matPlaster);
        room.earlyDb = room.lateDb = 0.0f;        // boxRoom schaltet den Raum aus - hier wird er gebraucht

        // Raumanteil einer Impulsantwort: alles minus Direktschall allein (gleiche Einstellung, Früh/Spät aus)
        auto roomPart = [] (Settings s, double seconds)
        {
            auto all = response (s, seconds);
            s.earlyDb = s.lateDb = -60.0f;
            const auto direct = response (s, seconds);
            for (int ch = 0; ch < 2; ++ch)
                all.addFrom (ch, 0, direct, ch, 0, all.getNumSamples(), -1.0f);
            return all;
        };

        //--- Pre-Delay
        {
            auto s = boxRoom (30.0f, 30.0f, 12.0f);
            setMaterials (s, matFoam, matConcrete, matFoam);
            s.room.v[fLisY] = 0.2f;
            s.room.v[fLisZ] = 1.5f;
            s.srcY = 0.4f;
            s.srcZ = 1.5f;
            s.earlyDb = 0.0f;
            auto delayed = s;
            delayed.preDelayMs = 40.0f;

            const double floorPath = std::sqrt (6.0 * 6.0 + 3.0 * 3.0), directPath = 6.0;
            const int floorAt = (int) std::round (floorPath / speedOfSound * sr), shift = (int) (0.040 * sr);
            const int directAt = (int) std::round (directPath / speedOfSound * sr);
            const auto a = response (s, 0.4), b = response (delayed, 0.4);
            const double directA = arrival (a, 0, directAt - 20, 40), directB = arrival (b, 0, directAt - 20, 40);
            const double floorB = arrival (b, 0, floorAt + shift - 20, 40);
            const float leftover = pbtest::rms (b, floorAt - 20, 40, 0);
            r.check (std::abs (directA - directB) < 0.01 && std::abs (floorB - (floorPath / speedOfSound * sr + shift)) < 1.0 && leftover < 1.0e-6f,
                     "Pre-Delay 40 ms: Direktschall bleibt bei "_s + f2 (directB / sr * 1000.0, 2) + " ms, Bodenreflexion wandert von "
                         + f2 (floorPath / speedOfSound * 1000.0, 2) + " auf " + f2 (floorB / sr * 1000.0, 2) + " ms");

            // Fahne setzt um dieselbe Zeit später ein
            auto tailOnset = [] (const Buffer& ir)
            {
                const float threshold = 1.0e-3f * pbtest::peak (ir);
                for (int i = 0; i < ir.getNumSamples(); ++i)
                    if (std::abs (ir.getSample (0, i)) > threshold)
                        return i;
                return -1;
            };
            auto lateOnly = room;
            lateOnly.earlyDb = -60.0f;
            auto lateDelayed = lateOnly;
            lateDelayed.preDelayMs = 100.0f;
            const int onsetA = tailOnset (roomPart (lateOnly, 1.5)), onsetB = tailOnset (roomPart (lateDelayed, 1.5));
            r.check (std::abs ((onsetB - onsetA) - (int) (0.1 * sr)) <= 24,
                     "Pre-Delay 100 ms: Hallfahne setzt "_s + f2 ((onsetB - onsetA) / sr * 1000.0, 1) + " ms später ein");

            const float eighth = Reverb3DDsp::syncedPreDelayMs (7, 120.0), quarterSlow = Reverb3DDsp::syncedPreDelayMs (9, 40.0);
            r.check (pbtest::near (eighth, 250.0f, 0.01f) && pbtest::near (quarterSlow, Reverb3DDsp::maxSyncedPreDelayMs, 0.01f),
                     "Pre-Delay im Takt: 1/8 bei 120 BPM = "_s + f2 (eighth, 1) + " ms; 1/4 bei 40 BPM auf "
                         + f2 (quarterSlow, 0) + " ms begrenzt");
        }

        //--- Länge (Faktor auf die RT60)
        {
            const double base = measuredRt60 (room, 950.0, 1.5);
            auto longer = room, shorter = room, lowLonger = room, highShorter = room;
            longer.decayMul = 2.0f;
            shorter.decayMul = 0.5f;
            lowLonger.decayLowMul = 2.0f;
            highShorter.decayHighMul = 0.5f;
            const double tLong = measuredRt60 (longer, 950.0, 3.0), tShort = measuredRt60 (shorter, 950.0, 1.0);
            r.check (std::abs (tLong / base - 2.0) < 0.16 && std::abs (tShort / base - 0.5) < 0.04,
                     "Länge ×2 / ×0,5: RT60 "_s + f2 (base) + " s -> " + f2 (tLong) + " s / " + f2 (tShort) + " s");

            const double lowBase = measuredRt60 (room, 100.0, 1.5), lowLong = measuredRt60 (lowLonger, 100.0, 2.0);
            const double midWithLow = measuredRt60 (lowLonger, 950.0, 1.5);
            const double highBase = measuredRt60 (room, 9500.0, 1.5), highShort = measuredRt60 (highShorter, 9500.0, 1.0);
            r.check (std::abs (lowLong / lowBase - 2.0) < 0.2 && std::abs (midWithLow / base - 1.0) < 0.08
                         && std::abs (highShort / highBase - 0.5) < 0.06,
                     "Länge Tiefen ×2: 100 Hz "_s + f2 (lowBase) + " -> " + f2 (lowLong) + " s, Mitte bleibt " + f2 (midWithLow)
                         + " s; Länge Höhen ×0,5: 9,5 kHz " + f2 (highBase) + " -> " + f2 (highShort) + " s");

            // längerer Hall = weniger gedämpfter Raum = mehr Nachhall-Energie (etwa +3 dB je Verdopplung)
            auto energyOf = [&] (Settings s)
            {
                s.earlyDb = -60.0f;
                auto ir = roomPart (s, 3.0);
                bandpass (ir, 950.0, 3.0);
                return pbtest::rmsDb (ir, 0, ir.getNumSamples(), 0);
            };
            const float gain = energyOf (longer) - energyOf (room);
            r.check (gain > 2.0f && gain < 4.5f, "Länge ×2: Nachhall-Energie "_s + f2 (gain, 1) + " dB lauter (Raumakustik: etwa +3 dB)");
        }

        //--- Freeze
        {
            auto s = boxRoom (9.0f, 12.0f, 3.2f);
            setMaterials (s, matBrick, matParquet, matPlaster);
            s.earlyDb = s.lateDb = 0.0f;
            Reverb3DDsp dsp;
            dsp.prepare (sr, 512, 2);
            auto burst = pbtest::noise (0.5, sr, 0.5f);
            run (dsp, burst, s);
            auto held = s;
            held.freeze = true;
            auto silence = pbtest::silence (8.0, sr);
            run (dsp, silence, held);
            const float atOne = pbtest::rmsDb (silence, (int) (1.0 * sr), (int) (0.5 * sr), 0);
            const float atSeven = pbtest::rmsDb (silence, (int) (7.5 * sr), (int) (0.5 * sr), 0);

            // ohne Freeze ist an derselben Stelle nichts mehr da
            Reverb3DDsp free;
            free.prepare (sr, 512, 2);
            auto burst2 = pbtest::noise (0.5, sr, 0.5f);
            run (free, burst2, s);
            auto silence2 = pbtest::silence (8.0, sr);
            run (free, silence2, s);
            const float freeAtSeven = pbtest::rmsDb (silence2, (int) (7.5 * sr), (int) (0.5 * sr), 0);
            r.check (atOne > -50.0f && std::abs (atSeven - atOne) < 1.0f && freeAtSeven < atOne - 80.0f,
                     "Freeze hält die Fahne: "_s + f2 (atOne, 1) + " dB nach 1 s, " + f2 (atSeven, 1) + " dB nach 7,5 s (ohne Freeze "
                         + f2 (freeAtSeven, 0) + " dB)");

            // Neues kommt nicht hinein: Rauschen während Freeze, danach Freeze aus - der Pegel der Fahne
            // ändert sich durch das neue Rauschen nicht
            auto more = pbtest::noise (1.0, sr, 0.5f, 2, 9);
            Reverb3DDsp twin;
            twin.prepare (sr, 512, 2);
            auto burst3 = pbtest::noise (0.5, sr, 0.5f);
            run (twin, burst3, s);
            auto silence3 = pbtest::silence (8.0, sr);
            run (twin, silence3, held);
            auto quiet = pbtest::silence (1.0, sr);
            auto heldMore = held;
            heldMore.earlyDb = heldMore.lateDb = 0.0f;
            run (dsp, more, heldMore);           // dsp: mit Rauschen während Freeze
            run (twin, quiet, held);             // twin: ohne
            auto tailA = pbtest::silence (0.5, sr), tailB = pbtest::silence (0.5, sr);
            run (dsp, tailA, held);
            run (twin, tailB, held);
            const float withNoise = pbtest::rmsDb (tailA, 0, tailA.getNumSamples(), 0), without = pbtest::rmsDb (tailB, 0, tailB.getNumSamples(), 0);
            r.check (std::abs (withNoise - without) < 0.5f,
                     "Freeze: neues Signal kommt nicht in die Fahne ("_s + f2 (withNoise, 1) + " dB mit, " + f2 (without, 1) + " dB ohne)");

            // Freeze aus: die Fahne klingt wieder ab
            auto release = pbtest::silence (6.0, sr);
            run (twin, release, s);
            r.check (pbtest::peak (release, (int) (5.5 * sr)) < 1.0e-5f, "Freeze aus: die Fahne klingt wieder ab");
        }

        //--- Ducking
        {
            auto s = room;
            auto ducked = room;
            ducked.ducking = 1.0f;
            const auto input = [] { auto x = pbtest::noise (1.5, sr, 0.5f); auto tail = pbtest::silence (1.5, sr);
                                    Buffer b (2, x.getNumSamples() + tail.getNumSamples()); b.clear();
                                    for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, x, ch, 0, x.getNumSamples());
                                    return b; }();
            auto roomOf = [&] (Settings t)
            {
                auto all = processed (t, input);
                t.earlyDb = t.lateDb = -60.0f;
                const auto direct = processed (t, input);
                for (int ch = 0; ch < 2; ++ch)
                    all.addFrom (ch, 0, direct, ch, 0, all.getNumSamples(), -1.0f);
                return all;
            };
            const auto plain = roomOf (s), duckedRoom = roomOf (ducked);
            const int playing = (int) (0.5 * sr), playLen = (int) (1.0 * sr);
            const int after = (int) (2.3 * sr), afterLen = (int) (0.3 * sr);
            const float during = pbtest::rmsDb (duckedRoom, playing, playLen, 0) - pbtest::rmsDb (plain, playing, playLen, 0);
            const float later = pbtest::rmsDb (duckedRoom, after, afterLen, 0) - pbtest::rmsDb (plain, after, afterLen, 0);
            r.check (during < -15.0f && std::abs (later) < 1.5f,
                     "Ducking 100 %: Hall "_s + f2 (during, 1) + " dB leiser, solange die Quelle spielt; 0,8 s nach dem Ende "
                         + f2 (later, 1) + " dB");

            auto directOnly = s;
            directOnly.earlyDb = directOnly.lateDb = -60.0f;
            auto directDucked = directOnly;
            directDucked.ducking = 1.0f;
            const auto d1 = processed (directOnly, input), d2 = processed (directDucked, input);
            float diff = 0.0f;
            for (int i = 0; i < d1.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (d1.getSample (0, i) - d2.getSample (0, i)));
            r.check (diff == 0.0f, "Ducking lässt den Direktschall unberührt");
        }

        //--- EQ auf dem Hall
        {
            const auto plain = roomPart (room, 2.0);
            auto cut = room;
            cut.lowCutHz = 500.0f;
            auto bright = room;
            bright.eqHighDb = 6.0f;
            auto narrow = room;
            narrow.highCutHz = 2000.0f;
            const auto cutIr = roomPart (cut, 2.0), brightIr = roomPart (bright, 2.0), narrowIr = roomPart (narrow, 2.0);
            auto change = [&] (const Buffer& ir, double hz) { return toneDb (ir, hz, 0) - toneDb (plain, hz, 0); };

            const float cut100 = change (cutIr, 100.0), cut5k = change (cutIr, 5000.0);
            const float high15k = change (brightIr, 15000.0), high200 = change (brightIr, 200.0);
            const float narrow8k = change (narrowIr, 8000.0), narrow300 = change (narrowIr, 300.0);
            r.check (cut100 < -20.0f && std::abs (cut5k) < 0.3f, "Low Cut 500 Hz: Hall bei 100 Hz "_s + f2 (cut100, 1) + " dB, bei 5 kHz " + f2 (cut5k, 2) + " dB");
            r.check (narrow8k < -20.0f && std::abs (narrow300) < 0.3f, "High Cut 2 kHz: Hall bei 8 kHz "_s + f2 (narrow8k, 1) + " dB, bei 300 Hz " + f2 (narrow300, 2) + " dB");
            r.check (high15k > 4.5f && high15k < 6.5f && std::abs (high200) < 0.3f,
                     "High +6 dB: Hall bei 15 kHz "_s + f2 (high15k, 1) + " dB, bei 200 Hz " + f2 (high200, 2) + " dB");

            auto directOnly = cut;
            directOnly.earlyDb = directOnly.lateDb = -60.0f;
            auto reference = room;
            reference.earlyDb = reference.lateDb = -60.0f;
            const auto a = response (directOnly, 0.3), b = response (reference, 0.3);
            float diff = 0.0f;
            for (int i = 0; i < a.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (a.getSample (0, i) - b.getSample (0, i)));
            r.check (diff == 0.0f, "EQ wirkt nur auf den Hall, der Direktschall bleibt unverändert");
        }

        //--- Breite der Fahne
        {
            auto centred = boxRoom (8.0f, 10.0f, 3.0f);
            centred.srcX = 0.5f;
            centred.earlyDb = -60.0f;
            centred.lateDb = 0.0f;
            auto sideToMid = [&] (float width)
            {
                auto t = centred;
                t.width = width;
                const auto ir = response (t, 1.5);
                double m = 0.0, sd = 0.0;
                for (int i = (int) (0.03 * sr); i < ir.getNumSamples(); ++i)
                {
                    const double l = ir.getSample (0, i), rr = ir.getSample (1, i);
                    m += (l + rr) * (l + rr);
                    sd += (l - rr) * (l - rr);
                }
                return (float) (10.0 * std::log10 (sd / m + 1.0e-30));
            };
            const float w0 = sideToMid (0.0f), w1 = sideToMid (1.0f), w15 = sideToMid (1.5f);
            r.check (w0 < -60.0f && std::abs ((w15 - w1) - 3.52f) < 0.3f,
                     "Hall-Breite: Seite zu Mitte bei 0 % "_s + f2 (w0, 0) + " dB (mono), bei 100 % " + f2 (w1, 1) + " dB, bei 150 % "
                         + f2 (w15, 1) + " dB (+3,5 dB erwartet)");
        }

        //--- Modulation
        {
            const double still = measuredRt60 (room, 950.0, 1.5);
            auto gentle = room, full = room;
            gentle.modulation = 0.25f;
            full.modulation = 1.0f;
            const double tGentle = measuredRt60 (gentle, 950.0, 1.5), tFull = measuredRt60 (full, 950.0, 1.5);
            const auto a = response (room, 1.0), b = response (full, 1.0);
            double diff = 0.0, sum = 0.0;
            for (int i = (int) (0.2 * sr); i < (int) (0.6 * sr); ++i)
            {
                diff += std::pow ((double) a.getSample (0, i) - b.getSample (0, i), 2.0);
                sum += std::pow ((double) a.getSample (0, i), 2.0);
            }
            const float changed = (float) (10.0 * std::log10 (diff / sum));
            r.check (std::abs (tGentle / still - 1.0) < 0.05 && std::abs (tFull / still - 1.0) < 0.05 && changed > -30.0f,
                     "Modulation bewegt die Fahne ("_s + f2 (changed, 0) + " dB Unterschied), RT60 bleibt: " + f2 (still) + " / "
                         + f2 (tGentle) + " / " + f2 (tFull) + " s bei 0 / 25 / 100 %");
        }
    }

    //==============================================================================
    std::printf ("\nSpezial-Regler der Raumarten (1.2)\n");
    {
        auto withSpecial = [] (int id, float value)
        {
            Settings s;
            s.room = defaultRoom (id);
            s.room.v[fLisMode] = (float) modeSpeakers;
            s.room.v[fSpecial] = value;
            return s;
        };
        auto itemsOf = [] (const Settings& s, ItemKind kind)
        {
            PlacedItem items[maxItems];
            const int n = placeItems (s.room, items);
            int count = 0;
            for (int i = 0; i < n; ++i)
                count += items[i].kind == kind ? 1 : 0;
            return count;
        };
        auto rtMid = [&] (const Settings& s) { return (double) computeAcoustics (s.room).rt60[1]; };
        auto energyDb = [] (const Buffer& ir, double from, double to)
        {
            return pbtest::rmsDb (ir, (int) (from * sr), (int) ((to - from) * sr), 0);
        };

        // Wald: Anzahl Bäume - mehr Bäume streuen mehr
        {
            const auto none = withSpecial (sceneForest, 0.0f), few = withSpecial (sceneForest, 6.0f / 24.0f), many = withSpecial (sceneForest, 1.0f);
            const auto irNone = response (none, 2.0), irFew = response (few, 2.0), irMany = response (many, 2.0);
            const float fewDb = energyDb (irFew, 0.12, 1.0), manyDb = energyDb (irMany, 0.12, 1.0);
            const auto sc = Reverb3DDsp::buildScene (many);
            Reverb3DDsp::SoundPath paths[Reverb3DDsp::maxPaths];
            r.check (itemsOf (none, ItemKind::tree) == 0 && itemsOf (few, ItemKind::tree) == 6 && itemsOf (many, ItemKind::tree) == 24
                         && Reverb3DDsp::reflectionPaths (many, sc, paths) == 25
                         && pbtest::peak (irNone, (int) (0.12 * sr)) < 1.0e-30f && manyDb > fewDb + 4.0f,
                     "Wald: 0 / 6 / 24 Bäume - ohne Bäume kein Nachklang, mit 24 statt 6 Bäumen "_s + f2 (manyDb - fewDb, 1) + " dB mehr Streuung");
        }

        // Bar, Club, Wohnzimmer: Anzahl Möbel - mehr Möbel schlucken mehr
        {
            juce::String text;
            bool ok = true;
            for (int id : { sceneBarStage, sceneClub, sceneLivingRoom })
            {
                const auto empty = withSpecial (id, 0.0f), full = withSpecial (id, 1.0f);
                const double tEmpty = rtMid (empty), tFull = rtMid (full);
                ok = ok && tFull < 0.93 * tEmpty;
                text << juce::String::fromUTF8 (scene (id).name) << " " << f2 (tEmpty) << " -> " << f2 (tFull) << " s  ";
            }
            const auto bare = withSpecial (sceneBarStage, 0.0f), packed = withSpecial (sceneBarStage, 1.0f);
            const double measuredEmpty = measuredRt60 (bare, 950.0, 2.5), measuredFull = measuredRt60 (packed, 950.0, 2.5);
            r.check (ok && measuredFull < 0.95 * measuredEmpty && std::abs (measuredFull / rtMid (packed) - 1.0) < 0.15,
                     "Möbel leer -> voll, RT60 nach Modell: "_s + text + "(Bar gemessen " + f2 (measuredEmpty) + " -> " + f2 (measuredFull) + " s)");
        }

        // Straßenschlucht: Anzahl Autos - jedes Auto wirft Schall zurück
        {
            const auto none = withSpecial (sceneCanyon, 0.0f), many = withSpecial (sceneCanyon, 1.0f);
            const auto a = response (none, 1.0), b = response (many, 1.0);
            double diff = 0.0, sum = 0.0;
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                diff += std::pow ((double) a.getSample (0, i) - b.getSample (0, i), 2.0);
                sum += std::pow ((double) a.getSample (0, i), 2.0);
            }
            const float changed = (float) (10.0 * std::log10 (diff / sum + 1.0e-30));
            r.check (itemsOf (none, ItemKind::car) == 0 && itemsOf (many, ItemKind::car) == 10 && changed > -30.0f,
                     "Straßenschlucht: 0 / 10 Autos - die Echos der Autos ändern das Signal um "_s + f2 (changed, 1) + " dB (zum Ganzen)");
        }

        // Garage: Auto da / nicht da
        {
            const auto withCar = withSpecial (sceneGarage, 1.0f), without = withSpecial (sceneGarage, 0.0f);
            const double tCar = measuredRt60 (withCar, 950.0, 2.5), tEmpty = measuredRt60 (without, 950.0, 2.5);
            r.check (itemsOf (withCar, ItemKind::car) == 1 && itemsOf (without, ItemKind::car) == 0 && tCar < 0.92 * tEmpty,
                     "Garage: ohne Auto hallt es länger ("_s + f2 (tEmpty) + " s) als mit Auto (" + f2 (tCar) + " s)");
        }

        // Treppenhaus: gerade Läufe mit Wendepodest. Zwei Läufe je Etage, Stufen immer 18 cm; nur so viele Etagen,
        // wie in die Höhe passen; jede Etage hat ihr Podest mit Tür, und die Treppe endet am obersten Podest.
        {
            auto stairwell = [&] (float value, float height)
            {
                auto s = withSpecial (sceneStairwell, value);
                s.room.v[fHeight] = height;
                return s;
            };
            const auto one = stairwell (0.0f, 9.0f), three = stairwell (2.0f / 9.0f, 9.0f), tooMany = stairwell (1.0f, 9.0f);
            const auto taller = stairwell (2.0f / 9.0f, 10.5f), tower = stairwell (1.0f, 27.0f), towerOne = stairwell (0.0f, 27.0f);
            auto layout = [] (const Settings& s) { return stairsOf (geometryOf (s.room), specialCount (s.room)); };
            const auto st1 = layout (one), st3 = layout (three), stMany = layout (tooMany), stTall = layout (taller), stTower = layout (tower);

            // Türen und Podeste: jede Tür steht auf ihrem Etagenboden und endet unter dem nächsten Podest
            bool doorsFit = true, leadsSomewhere = true;
            {
                PlacedItem items[maxItems];
                const int n = placeItems (tower.room, items);
                int doors = 0;
                float topLanding = 0.0f;
                for (int i = 0; i < n; ++i)
                {
                    if (items[i].kind == ItemKind::door)
                    {
                        const float level = stTower.floorLevel (doors++);
                        doorsFit = doorsFit && std::abs (items[i].lo.z - level) < 1.0e-3f && items[i].hi.z <= level + stTower.storey - 0.18f + 1.0e-3f;
                    }
                    if (items[i].kind == ItemKind::landing && items[i].hi.x - items[i].lo.x > stTower.coreWidth() + 0.01f)
                        topLanding = std::max (topLanding, items[i].hi.z);
                }
                // der letzte Lauf endet genau auf dem obersten Etagenpodest
                const float lastStep = stTower.floorLevel (stTower.floors - 2) + 0.5f * stTower.storey + (float) stTower.stepsPerFlight * Stairs::rise;
                leadsSomewhere = std::abs (lastStep - topLanding) < 1.0e-3f && std::abs (topLanding - stTower.floorLevel (stTower.floors - 1)) < 1.0e-3f;
            }

            const double tOne = measuredRt60 (one, 950.0, 4.0), tThree = measuredRt60 (three, 950.0, 4.0);
            const double tTowerOne = rtMid (towerOne), tTower = rtMid (tower);
            r.check (st1.floors == 1 && st1.numSteps() == 0 && itemsOf (one, ItemKind::landing) == 0 && itemsOf (one, ItemKind::door) == 1
                         && st3.floors == 3 && st3.numFlights() == 4 && st3.numSteps() == 32
                         && itemsOf (three, ItemKind::landing) == 4 && itemsOf (three, ItemKind::door) == 3
                         && stMany.floors == 3 && stTall.numSteps() == 36 && stTower.floors == 10 && stTower.numFlights() == 18
                         && itemsOf (tower, ItemKind::door) == 10 && doorsFit && leadsSomewhere,
                     "Treppenhaus: 1 Etage ohne Treppe; 3 Etagen = 4 Läufe, 32 Stufen; 9 m fassen höchstens 3 Etagen; "_s
                         "10,5 m: 36 Stufen (gleiche Stufe); 27 m: 10 Etagen, 18 Läufe, jede Tür auf ihrem Podest, Treppe endet oben"_s);
            r.check (tThree < 0.97 * tOne && tTower < 0.85 * tTowerOne,
                     "Treppenhaus: mehr Etagen schlucken mehr - 9 m: RT60 "_s + f2 (tOne) + " -> " + f2 (tThree) + " s (1 -> 3 Etagen); 27 m: "
                         + f2 (tTowerOne) + " -> " + f2 (tTower) + " s (1 -> 10 Etagen, Modell)");
        }

        // Kirche: Dach oval (Gewölbe), eckig (Satteldach), flach
        {
            const auto vault = withSpecial (sceneChurch, 0.0f), gable = withSpecial (sceneChurch, 0.5f), flat = withSpecial (sceneChurch, 1.0f);
            const double tVault = rtMid (vault), tGable = rtMid (gable), tFlat = rtMid (flat);

            // Deckenreflexion abseits der Mitte: unter der Dachschräge ist der Weg kürzer; das Gewölbe bündelt
            auto ceilingPath = [] (Settings s)
            {
                s.room.v[fLisX] = 0.25f;
                s.srcX = 0.25f;
                const auto sc = Reverb3DDsp::buildScene (s);
                Reverb3DDsp::SoundPath paths[Reverb3DDsp::maxPaths];
                Reverb3DDsp::reflectionPaths (s, sc, paths);
                return paths[5];        // Decke, 1. Ordnung
            };
            const auto pVault = ceilingPath (vault), pGable = ceilingPath (gable), pFlat = ceilingPath (flat);
            r.check (geometryOf (vault.room).roof == roofVault && geometryOf (gable.room).roof == roofGable && geometryOf (flat.room).roof == roofFlat
                         && std::abs (tGable / tFlat - 1.0) > 0.02 && std::abs (tVault / tGable - 1.0) > 0.02
                         && pGable.length < pVault.length && pVault.length < pFlat.length
                         && pVault.gain[1] > pFlat.gain[1] && pFlat.gain[1] > pGable.gain[1],
                     "Kirche: RT60 Gewölbe "_s + f2 (tVault) + " s, Satteldach " + f2 (tGable) + " s, Flachdach " + f2 (tFlat)
                         + " s; Deckenweg (seitlich) " + f2 (pVault.length, 1) + " / " + f2 (pGable.length, 1) + " / " + f2 (pFlat.length, 1) + " m");
        }

        // die übrigen Raumarten
        {
            const double studioBare = rtMid (withSpecial (sceneStudio, 0.0f)), studioFull = rtMid (withSpecial (sceneStudio, 1.0f));
            const double bathOpen = rtMid (withSpecial (sceneBathroom, 0.0f)), bathClosed = rtMid (withSpecial (sceneBathroom, 1.0f));
            // im Auto ist der Nachhall so kurz, dass die Anzeige an der Untergrenze steht: hier zählt die Absorptionsfläche
            const double carAlone = computeAcoustics (withSpecial (sceneCar, 0.0f).room).absorptionArea[1];
            const double carFull = computeAcoustics (withSpecial (sceneCar, 1.0f).room).absorptionArea[1];
            const auto meadow = response (withSpecial (sceneMeadow, 0.0f), 0.6), bales = response (withSpecial (sceneMeadow, 1.0f), 0.6);
            const float baleEcho = pbtest::peak (bales, (int) (0.045 * sr));
            r.check (studioFull < 0.6 * studioBare && bathClosed < 0.8 * bathOpen && carFull > 1.08 * carAlone
                         && pbtest::peak (meadow, (int) (0.12 * sr)) < 1.0e-30f && baleEcho > 1.0e-4f,
                     "Studio Akustikmodule 0 -> 9: "_s + f2 (studioBare) + " -> " + f2 (studioFull) + " s; Bad Vorhang auf -> zu: " + f2 (bathOpen)
                         + " -> " + f2 (bathClosed) + " s; Auto 0 -> 4 Mitfahrer: Absorption " + f2 (carAlone, 1) + " -> " + f2 (carFull, 1)
                         + " m²; Wiese: Heuballen werfen Echos"_s);
        }

        // 1.5: Parkhaus, Auditorium, Orchesterhalle - drei deutlich verschiedene Räume; gemessen, nicht nur gerechnet
        {
            const auto carPark = withSpecial (sceneCarPark, scene (sceneCarPark).special);
            const auto auditorium = withSpecial (sceneAuditorium, scene (sceneAuditorium).special);
            const auto hall = withSpecial (sceneConcertHall, scene (sceneConcertHall).special);
            const double tPark = measuredRt60 (carPark, 950.0, 6.0), tAud = measuredRt60 (auditorium, 950.0, 4.0), tHall = measuredRt60 (hall, 950.0, 6.0);
            const double tChurch = rtMid (withSpecial (sceneChurch, 0.0f));
            r.check (tAud > 0.9 && tAud < 1.5 && tHall > 1.8 && tHall < 2.4 && tPark > 2.0 && tPark < 4.0 && tChurch > 1.8 * tHall,
                     "Parkhaus / Auditorium / Orchesterhalle: RT60 gemessen "_s + f2 (tPark) + " / " + f2 (tAud) + " / " + f2 (tHall)
                         + " s (Kirche nach Modell: " + f2 (tChurch) + " s)");
            r.check (std::abs (tPark / rtMid (carPark) - 1.0) < 0.15 && std::abs (tAud / rtMid (auditorium) - 1.0) < 0.15
                         && std::abs (tHall / rtMid (hall) - 1.0) < 0.15,
                     "  Messung passt zum Modell ("_s + f2 (rtMid (carPark)) + " / " + f2 (rtMid (auditorium)) + " / " + f2 (rtMid (hall)) + " s)");

            // Direktschall frei: weder Autos noch Sitze oder Publikum stehen zwischen Quelle und Hörer (auch voll)
            bool clear = true;
            juce::String range;
            for (int id : { sceneCarPark, sceneAuditorium, sceneConcertHall })
            {
                auto full = withSpecial (id, 1.0f);
                full.srcX = scene (id).srcX;  full.srcY = scene (id).srcY;  full.srcZ = scene (id).srcZ;
                const auto sc = Reverb3DDsp::buildScene (full);
                clear = clear && Reverb3DDsp::directPath (sc, 1.0f).gain[2] > 0.99f;
                const double empty = rtMid (withSpecial (id, 0.0f)), packed = rtMid (full);
                clear = clear && packed < 0.95 * empty;
                range << f2 (empty) << " -> " << f2 (packed) << " s  ";
            }
            r.check (clear && itemsOf (withSpecial (sceneCarPark, 1.0f), ItemKind::car) == 48
                         && itemsOf (withSpecial (sceneConcertHall, 1.0f), ItemKind::audience) == 24
                         && itemsOf (withSpecial (sceneAuditorium, 0.0f), ItemKind::audience) == 0,
                     "  leer -> voll: "_s + range + "(Direktschall bleibt frei)");
        }

        // Parkhaus: größer = mehr Stellplätze und Autos in echter Größe, kleiner = weniger; nie außerhalb, nie ineinander
        {
            auto sized = [&] (float w, float d, int shape)
            {
                auto s = withSpecial (sceneCarPark, 1.0f);
                s.room.v[fWidth] = w;  s.room.v[fDepth] = d;  s.room.v[fShape] = (float) shape;
                return s;
            };
            auto cars = [&] (const Settings& s) { return itemsOf (s, ItemKind::car); };
            bool ok = true;
            for (float w = 1.0f; w <= 100.0f; w += 3.0f)
                for (float d = 1.0f; d <= 100.0f; d += 3.0f)
                    for (int shape = 0; shape < numShapes; ++shape)
                    {
                        const auto s = sized (w, d, shape);
                        const auto g = geometryOf (s.room);
                        PlacedItem items[maxItems];
                        const int n = placeItems (s.room, items);
                        ok = ok && n <= maxItems;
                        for (int i = 0; i < n; ++i)
                        {
                            const auto& a = items[i];
                            ok = ok && a.lo.x > -0.01f && a.lo.y > -0.01f && a.hi.x < g.W + 0.01f && a.hi.y < g.D + 0.01f;
                            if (a.kind != ItemKind::car)
                                continue;
                            ok = ok && std::abs (a.hi.x - a.lo.x - 1.8f) < 0.01f;
                            for (int k = 0; k < i; ++k)
                                ok = ok && (items[k].kind != ItemKind::car && items[k].kind != ItemKind::concretePillar
                                            || items[k].hi.x <= a.lo.x || items[k].lo.x >= a.hi.x || items[k].hi.y <= a.lo.y || items[k].lo.y >= a.hi.y);
                        }
                    }
            const int small = cars (sized (16.0f, 17.0f, shapeRect)), normal = cars (sized (32.0f, 34.0f, shapeRect));
            const int wide = cars (sized (48.0f, 34.0f, shapeRect)), big = cars (sized (64.0f, 68.0f, shapeRect)), huge = cars (sized (100.0f, 100.0f, shapeRect));
            r.check (ok && small < normal && normal < wide && wide < big && big < huge,
                     "Parkhaus: Stellplätze wachsen mit - 16x17 m: "_s + juce::String (small) + ", 32x34 m: " + juce::String (normal) + ", 48x34 m: "
                         + juce::String (wide) + ", 64x68 m: " + juce::String (big) + ", 100x100 m: " + juce::String (huge) + " Autos");
        }

        // Auditorium und Orchesterhalle: größer = mehr Reihen und Plätze, kleiner = weniger; alles bleibt im Raum, nichts
        // steckt ineinander, und an den Standardplätzen bleibt der Direktschall frei - auch voll besetzt
        for (int id : { sceneAuditorium, sceneConcertHall })
        {
            const auto& info = scene (id);
            auto sized = [&] (float w, float d, float h, int shape)
            {
                auto s = withSpecial (id, 1.0f);
                s.room.v[fWidth] = w;  s.room.v[fDepth] = d;  s.room.v[fHeight] = h;  s.room.v[fShape] = (float) shape;
                s.srcX = info.srcX;  s.srcY = info.srcY;  s.srcZ = info.srcZ;
                return s;
            };
            auto seatsIn = [&] (const Settings& s)
            {
                PlacedItem items[maxItems];
                const int n = placeItems (s.room, items);
                int total = 0;
                for (int i = 0; i < n; ++i)
                    if (items[i].kind == ItemKind::seatRow)
                        for (int k = 0; k < juce::roundToInt ((items[i].hi.x - items[i].lo.x) / seatPitch); ++k)
                            total += isSideAisle (k) ? 0 : 1;
                return total;
            };
            bool inside = true, apart = true, clear = true;
            int most = 0;
            juce::String blocked;
            for (float w = 1.0f; w <= 100.0f; w += 4.5f)
                for (float d = 1.0f; d <= 100.0f; d += 4.5f)
                    for (float h : { 1.0f, 3.0f, 6.0f, info.height, 25.0f, 40.0f })
                        for (int shape = 0; shape < numShapes; ++shape)
                        {
                            const auto s = sized (w, d, h, shape);
                            const auto g = geometryOf (s.room);
                            PlacedItem items[maxItems];
                            const int n = placeItems (s.room, items);
                            most = std::max (most, n);
                            for (int i = 0; i < n; ++i)
                            {
                                const auto& a = items[i];
                                inside = inside && a.lo.x > -0.01f && a.lo.y > -0.01f && a.lo.z > -0.01f && a.hi.x < g.W + 0.01f
                                                && a.hi.y < g.D + 0.01f && a.hi.z < g.H + 0.01f && a.hi.z >= a.lo.z;
                                if (a.kind == ItemKind::seatRow)
                                    for (int k = 0; k < i; ++k)
                                        if (items[k].kind == ItemKind::seatRow || items[k].kind == ItemKind::podium || items[k].kind == ItemKind::riser)
                                            apart = apart && (items[k].hi.x <= a.lo.x + 0.01f || items[k].lo.x >= a.hi.x - 0.01f
                                                              || items[k].hi.y <= a.lo.y + 0.01f || items[k].lo.y >= a.hi.y - 0.01f);
                            }
                            if (w >= 8.0f && d >= 8.0f && h >= 4.0f
                                && Reverb3DDsp::directPath (Reverb3DDsp::buildScene (s), 1.0f).gain[2] < 0.99f)
                            {
                                clear = false;
                                blocked = " (verdeckt bei " + f2 (w, 1) + " x " + f2 (d, 1) + " x " + f2 (h, 1) + ", Form " + juce::String (shape) + ")";
                            }
                        }
            const float W = info.width, D = info.depth, H = info.height;
            const int small = seatsIn (sized (0.5f * W, 0.5f * D, H, shapeRect)), normal = seatsIn (sized (W, D, H, shapeRect));
            const int wide = seatsIn (sized (1.5f * W, D, H, shapeRect)), deep = seatsIn (sized (W, 1.5f * D, H, shapeRect));
            const int big = seatsIn (sized (2.0f * W, 2.0f * D, H, shapeRect)), huge = seatsIn (sized (100.0f, 100.0f, H, shapeRect));
            r.check (inside && apart && clear && most <= maxItems && small > 0 && small < normal && normal < wide && normal < deep && wide < big && big < huge,
                     juce::String (info.name) + ": Plätze wachsen mit - halb so groß "_s + juce::String (small) + ", Standard " + juce::String (normal)
                         + ", breiter " + juce::String (wide) + ", tiefer " + juce::String (deep) + ", doppelt " + juce::String (big) + ", 100x100 m "
                         + juce::String (huge) + "; RT60 halb/normal/doppelt (voll) " + f2 (rtMid (sized (0.5f * W, 0.5f * D, H, shapeRect))) + " / "
                         + f2 (rtMid (sized (W, D, H, shapeRect))) + " / " + f2 (rtMid (sized (2.0f * W, 2.0f * D, H, shapeRect))) + " s, höchstens "_s
                         + juce::String (most) + " Gegenstände"_s + (inside ? "" : " NICHT IM RAUM") + (apart ? "" : " UEBERLAPPT") + blocked);
        }

        // Anzeige des Reglers und Grenzen
        {
            bool fits = true;
            for (int id = 0; id < numScenes; ++id)
                for (float v : { 0.0f, 0.5f, 1.0f })
                {
                    auto s = withSpecial (id, v);
                    s.room.v[fHeight] = 40.0f;
                    PlacedItem items[maxItems];
                    fits = fits && placeItems (s.room, items) <= maxItems;
                }
            // Anzeige: Wörterbuch-Schlüssel mit Zahl (die Oberfläche übersetzt: "14 trees" / "14 Bäume")
            const auto text = [&] (int id, float v)
            {
                const auto value = specialValue (withSpecial (id, v).room);
                return juce::String (value.key) + " " + juce::String (value.count);
            };
            r.check (fits && text (sceneForest, 14.0f / 24.0f) == "value.trees 14" && text (sceneChurch, 0.0f) == "value.roofVault 0"
                         && text (sceneChurch, 0.5f) == "value.roofGable 1" && text (sceneStairwell, 2.0f / 9.0f) == "value.floors 3"
                         && text (sceneGarage, 0.0f) == "value.carAbsent 0" && text (sceneBarStage, 7.0f / 12.0f) == "value.pieces 7"
                         && text (sceneForest, 1.0f / 24.0f) == "value.tree 1",
                     "Anzeige: 14 Bäume, Gewölbe, Satteldach, 3 Etagen, kein Auto, 7 Möbel, 1 Baum; Einrichtung passt auch bei 40 m Höhe"_s);
        }
    }

    //==============================================================================
    std::printf ("\nRobustheit\n");
    {
        bool finite = true;
        float loudest = 0.0f;
        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (int channels : { 1, 2 })
            {
                Reverb3DDsp dsp;
                dsp.prepare (rate, 512, channels);
                juce::Random rng (7);
                for (int block = 0; block < 400; ++block)
                {
                    Settings s;
                    s.room = defaultRoom (rng.nextInt (numScenes));
                    s.room.v[fShape] = (float) rng.nextInt (numShapes);
                    s.room.v[fLisMode] = (float) rng.nextInt (numListenerModes);
                    s.room.v[fWidth] = 1.0f + 99.0f * rng.nextFloat();
                    s.room.v[fDepth] = 1.0f + 99.0f * rng.nextFloat();
                    s.room.v[fHeight] = 1.0f + 39.0f * rng.nextFloat();
                    s.room.v[fWall] = (float) rng.nextInt (numMaterials);
                    s.room.v[fFloor] = (float) rng.nextInt (numMaterials);
                    s.room.v[fCeiling] = (float) rng.nextInt (numMaterials);
                    s.room.v[fFurnish] = rng.nextFloat();
                    s.room.v[fSpecial] = rng.nextFloat();
                    s.room.v[fLisX] = rng.nextFloat();  s.room.v[fLisY] = rng.nextFloat();  s.room.v[fLisZ] = 40.0f * rng.nextFloat();
                    s.room.v[fLisDir] = -180.0f + 360.0f * rng.nextFloat();
                    s.srcX = rng.nextFloat();  s.srcY = rng.nextFloat();  s.srcZ = 40.0f * rng.nextFloat();
                    s.srcDirDeg = -180.0f + 360.0f * rng.nextFloat();
                    s.pattern = rng.nextInt (numPatterns);
                    s.earlyDb = 12.0f;
                    s.lateDb = 12.0f;
                    if (block % 50 == 49)
                    {
                        s.srcX = s.room.v[fLisX];       // Quelle genau im Hörer
                        s.srcY = s.room.v[fLisY];
                        s.srcZ = s.room.v[fLisZ];
                    }

                    auto x = pbtest::noise (0.02 + 0.01 * (block % 5), rate, 1.0f, channels, block + 1);
                    dsp.process (x, s);
                    finite = finite && pbtest::allFinite (x);
                    loudest = juce::jmax (loudest, pbtest::peak (x));
                }
            }
        r.check (finite && loudest < 200.0f,
                 "lautes Rauschen, zufällige Räume, Plätze und Modi, 44,1/48/96 kHz, Mono und Stereo: keine ungültigen Werte (Spitze "_s
                     + f2 (pbtest::toDb (loudest), 0) + " dB)");

        // andere Abtastrate: die Laufzeit bleibt dieselbe in Millisekunden
        const auto s = atDistance (3.43f);
        const auto ir96 = response (s, 0.1, 96000.0);
        const double ms96 = arrival (ir96, 0, 0, ir96.getNumSamples()) / 96.0;
        r.check (std::abs (ms96 - 10.0) < 0.01, "96 kHz: Laufzeit über 3,43 m bleibt "_s + f2 (ms96, 3) + " ms");

        // "Nur Hörer"_s: reicht den Ton unverändert durch
        Reverb3DDsp dsp;
        dsp.prepare (sr, 512, 2);
        Settings master;
        master.listenerOnly = true;
        auto x = pbtest::noise (0.2, sr, 0.5f), ref = x;
        run (dsp, x, master);
        bool same = true;
        for (int i = 0; i < x.getNumSamples(); ++i)
            same = same && x.getSample (0, i) == ref.getSample (0, i) && x.getSample (1, i) == ref.getSample (1, i);
        r.check (same, "Nur Hörer: der Ton läuft unverändert durch"_s);
    }

    //==============================================================================
    std::printf ("\nRechenlast\n");
    {
        auto load = [] (int mode, bool moving, int sceneId = sceneStudio, float size = 0.0f)
        {
            Reverb3DDsp dsp;
            dsp.prepare (sr, 512, 2);
            Settings s;
            s.room = defaultRoom (sceneId);
            if (size > 0.0f)
                s.room.v[fWidth] = s.room.v[fDepth] = size;
            s.room.v[fSpecial] = 1.0f;
            s.room.v[fLisMode] = (float) mode;
            auto x = pbtest::noise (10.0, sr, 0.25f);
            const auto start = std::chrono::steady_clock::now();
            for (int pos = 0; pos < x.getNumSamples(); pos += 512)
            {
                if (moving)
                    s.srcX = 0.5f + 0.4f * (float) std::sin (pos / sr);
                Buffer view (x.getArrayOfWritePointers(), 2, pos, juce::jmin (512, x.getNumSamples() - pos));
                dsp.process (view, s);
            }
            const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
            return 100.0 * seconds / 10.0;
        };

        const double hpStill = load (modeHeadphones, false), hpMoving = load (modeHeadphones, true);
        const double spStill = load (modeSpeakers, false), spMoving = load (modeSpeakers, true);
        std::printf ("  Anteil eines Kerns bei 48 kHz: Kopfhörer %.2f %% (in Bewegung %.2f %%), Lautsprecher %.2f %% (in Bewegung %.2f %%)\n",
                     hpStill, hpMoving, spStill, spMoving);
        std::printf ("  volles Parkhaus 100 x 100 m: %.2f %%\n", load (modeHeadphones, true, sceneCarPark, 100.0f));
        std::printf ("  volle Säle 100 x 100 m: Auditorium %.2f %%, Orchesterhalle %.2f %%\n",
                     load (modeHeadphones, true, sceneAuditorium, 100.0f), load (modeHeadphones, true, sceneConcertHall, 100.0f));
        std::printf ("  volles Parkhaus %.2f %%, volle Orchesterhalle %.2f %% (Kopfhörer, in Bewegung)\n",
                     load (modeHeadphones, true, sceneCarPark), load (modeHeadphones, true, sceneConcertHall));
        r.check (hpMoving < 10.0, "20 Instanzen passen: schlimmster Fall " + f2 (hpMoving, 2) + " % eines Kerns je Instanz (Grenze 10 %, damit langsame Build-Rechner nicht stolpern)");
    }

    //==============================================================================
    std::printf ("\nSync zwischen Instanzen (Shared Memory)\n");
    {
        const auto name = "PBReverb3D.Test." + juce::String (juce::Time::currentTimeMillis());
        auto a = std::make_unique<RoomLink> (name.toRawUTF8());
        auto b = std::make_unique<RoomLink> (name.toRawUTF8());
        auto c = std::make_unique<RoomLink> (name.toRawUTF8());
        r.check (a->isShared() && b->isShared() && a->id() != b->id(), "zwei Instanzen öffnen denselben benannten Speicher"_s);

        // jede Instanz sieht die anderen mit Name, Farbe und Ort
        RoomLink::Source sa, sb;
        std::snprintf (sa.name, sizeof (sa.name), "Gitarre");  sa.colour = 2;  sa.x = 0.25f;  sa.y = 0.75f;  sa.z = 0.4f;
        std::snprintf (sb.name, sizeof (sb.name), "Gesang");   sb.colour = 5;  sb.x = 0.6f;   sb.y = 0.5f;   sb.z = 0.5f;
        a->publish (sa);
        b->publish (sb);
        RoomLink::Source seen[RoomLink::maxInstances];
        const int count = a->list (seen, RoomLink::maxInstances);
        bool sawB = false;
        for (int i = 0; i < count; ++i)
            sawB = sawB || (seen[i].id == b->id() && ! seen[i].self && juce::String (seen[i].name) == "Gesang"
                            && seen[i].colour == 5 && seen[i].x == 0.6f && seen[i].y == 0.5f);
        r.check (count == 3 && sawB, "Instanz A sieht Instanz B: Name, Farbe und Ort der Quelle");

        // Gruppe: der Erste bringt seinen Raum mit, der Zweite übernimmt ihn
        RoomState roomA = defaultRoom (sceneChurch), roomB = defaultRoom (sceneBathroom), roomC = defaultRoom (sceneCar);
        const bool adoptedA = a->setGroup (1, roomA);
        const bool adoptedB = b->setGroup (1, roomB);
        const bool adoptedC = c->setGroup (2, roomC);
        bool equal = true;
        for (int i = 0; i < numRoomFields; ++i)
            equal = equal && roomB.v[i] == roomA.v[i];
        r.check (! adoptedA && adoptedB && equal && roomB.sceneId() == sceneChurch,
                 "Sync-Gruppe A: die zweite Instanz übernimmt Raum und Hörer der ersten"_s);
        r.check (! adoptedC && roomC.sceneId() == sceneCar, "Gruppe B bleibt für sich"_s);

        // Änderung in einer Instanz gilt in der ganzen Gruppe - in beide Richtungen
        a->localChange (fWidth, 23.5f);
        b->localChange (fLisX, 0.81f);
        b->localChange (fWall, (float) matCurtain);
        RoomState seenA, seenB, seenC;
        const bool okA = a->groupRoom (seenA), okB = b->groupRoom (seenB), okC = c->groupRoom (seenC);
        r.check (okA && okB && seenB.v[fWidth] == 23.5f && seenA.v[fLisX] == 0.81f && seenA.wall() == matCurtain && seenB.wall() == matCurtain,
                 "Raum oder Hörer in einer Instanz geändert: gilt in der ganzen Gruppe"_s);
        r.check (okC && seenC.sceneId() == sceneCar && seenC.v[fWidth] != 23.5f, "die andere Gruppe merkt davon nichts");

        // beide Instanzen rechnen mit demselben Raum: gleiche Quelle, gleiches Ergebnis
        Settings setA, setB;
        setA.room = seenA;
        setB.room = seenB;
        const auto input = pbtest::noise (0.3, sr, 0.5f);
        const auto outA = processed (setA, input), outB = processed (setB, input);
        bool identical = true;
        for (int i = 0; i < outA.getNumSamples(); ++i)
            identical = identical && outA.getSample (0, i) == outB.getSample (0, i) && outA.getSample (1, i) == outB.getSample (1, i);
        r.check (identical && pbtest::peak (outA) > 0.001f, "beide Instanzen der Gruppe rechnen denselben Raum (Ausgang identisch)");

        // ohne Sync: eigener Raum
        RoomState own = defaultRoom (sceneGarage), none;
        b->setGroup (0, own);
        a->localChange (fHeight, 7.0f);
        r.check (! b->groupRoom (none) && b->group() == 0, "Sync aus: die Instanz hat wieder ihren eigenen Raum");

        // fremde Quelle aus der Übersicht verschieben
        float mx = 0.0f, my = 0.0f, mz = 0.0f;
        const bool before = b->takeMoveRequest (mx, my, mz);
        a->requestMove (b->id(), 0.11f, 0.22f, 0.33f);
        const bool got = b->takeMoveRequest (mx, my, mz);
        r.check (! before && got && mx == 0.11f && my == 0.22f && mz == 0.33f && ! b->takeMoveRequest (mx, my, mz),
                 "Quelle einer anderen Instanz verschieben: die Bitte kommt genau einmal an");

        // Instanz geschlossen: verschwindet bei den anderen
        b.reset();
        r.check (a->list (seen, RoomLink::maxInstances) == 2, "geschlossene Instanz verschwindet aus der Liste");

        // neue Instanz tritt der laufenden Gruppe bei
        auto d = std::make_unique<RoomLink> (name.toRawUTF8());
        RoomState roomD = defaultRoom (sceneMeadow);
        r.check (d->setGroup (1, roomD) && roomD.v[fHeight] == 7.0f && roomD.v[fWidth] == 23.5f,
                 "neue Instanz tritt der Gruppe bei und bekommt den aktuellen Stand");
    }

    //==============================================================================
    // Enthallen am Eingang (kit/FhDereverb.h)
    {
        // Testklang: kurze Silben (Obertöne auf wechselnder Tonhöhe) mit Pausen, Raum = Direktschall + Rauschfahne
        const auto syllables = [] (double rate)
        {
            Buffer x (2, (int) (12.0 * rate));
            x.clear();
            double phase = 0.0;
            for (int i = 0; i < x.getNumSamples(); ++i)
            {
                const double t = i / rate, beat = std::fmod (t, 0.75);
                const double env = beat < 0.18 ? std::sin (juce::MathConstants<double>::pi * beat / 0.18) : 0.0;
                phase += 130.0 * (1.0 + 0.12 * (double) ((int) (t / 0.75) % 5)) / rate;
                double v = 0.0;
                for (int h = 1; h <= 24; ++h)
                    v += std::sin (juce::MathConstants<double>::twoPi * phase * h) / h;
                x.setSample (0, i, (float) (0.2 * env * v));
                x.setSample (1, i, (float) (0.1 * env * v));       // rechts halb so laut: das Bild muss stehen bleiben
            }
            return x;
        };

        const auto withTail = [] (const Buffer& dry, double rate, double rt60)
        {
            // diffuser Raum: Direktschall (im Eingang) und exponentielles Rauschen ab 10 ms, zusammen gleich laut
            const int length = (int) (1.1 * rt60 * rate), n = dry.getNumSamples();
            int order = 1;
            while ((1 << order) < n + length)
                ++order;
            const int size = 1 << order;
            std::vector<float> x ((size_t) size * 2, 0.0f), h ((size_t) size * 2, 0.0f);
            juce::Random random (3);
            double energy = 0.0;
            for (int i = (int) (0.01 * rate); i < length; ++i)
            {
                h[(size_t) i] = (random.nextFloat() - 0.5f) * (float) std::pow (10.0, -3.0 * i / (rate * rt60));
                energy += (double) h[(size_t) i] * h[(size_t) i];
            }
            for (auto& v : h)
                v /= (float) std::sqrt (energy);
            std::copy (dry.getReadPointer (0), dry.getReadPointer (0) + n, x.begin());
            juce::dsp::FFT fft (order);
            fft.performRealOnlyForwardTransform (x.data());
            fft.performRealOnlyForwardTransform (h.data());
            for (int i = 0; i < size; ++i)
            {
                const std::complex<float> product = std::complex<float> (x[(size_t) (2 * i)], x[(size_t) (2 * i + 1)])
                                                  * std::complex<float> (h[(size_t) (2 * i)], h[(size_t) (2 * i + 1)]);
                x[(size_t) (2 * i)] = product.real();
                x[(size_t) (2 * i + 1)] = product.imag();
            }
            fft.performRealOnlyInverseTransform (x.data());
            Buffer y (dry);
            y.addFrom (0, 0, x.data(), n);
            y.addFrom (1, 0, x.data(), n, 0.5f);
            return y;
        };

        const auto dereverbed = [] (Buffer x, double rate, float amount, int block)
        {
            fh::Dereverb d;
            d.prepare (rate, 2);
            const int latency = d.latencySamples(), n = x.getNumSamples();
            x.setSize (2, n + latency, true, true);
            for (int pos = 0; pos < x.getNumSamples(); pos += block)
            {
                float* data[] { x.getWritePointer (0, pos), x.getWritePointer (1, pos) };
                d.process (data, 2, juce::jmin (block, x.getNumSamples() - pos), amount);
            }
            Buffer y (2, n);
            for (int ch = 0; ch < 2; ++ch)
                y.copyFrom (ch, 0, x, ch, latency, n);
            return y;
        };

        // Pegel in den Pausen (0,40 .. 0,70 s nach jedem Silbenanfang) und auf den Silben, ab Sekunde 6
        const auto levelIn = [] (const Buffer& b, double rate, double from, double to)
        {
            double sum = 0.0;
            int n = 0;
            for (int i = (int) (6.0 * rate); i < b.getNumSamples(); ++i)
            {
                const double beat = std::fmod (i / rate, 0.75);
                if (beat >= from && beat < to) { sum += (double) b.getSample (0, i) * b.getSample (0, i); ++n; }
            }
            return (float) (10.0 * std::log10 (sum / juce::jmax (1, n) + 1.0e-15));
        };

        for (double rate : { 44100.0, 48000.0, 96000.0 })
        {
            const auto dry = syllables (rate);
            const auto room = withTail (dry, rate, 1.5);
            const auto off = dereverbed (room, rate, 0.0f, 512);
            float worst = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < room.getNumSamples(); ++i)
                    worst = juce::jmax (worst, std::abs (off.getSample (ch, i) - room.getSample (ch, i)));
            const auto kHz = " (" + pbtest::fmt ((float) rate / 1000.0f, 1) + " kHz)";
            r.check (worst < 1.0e-5f, "Enthallen 0 %: Klang unverändert, nur um die gemeldete Latenz später"_s + kHz);

            const auto on = dereverbed (room, rate, 1.0f, 512);
            const float tailDown = levelIn (room, rate, 0.40, 0.70) - levelIn (on, rate, 0.40, 0.70);
            const float soundDown = levelIn (room, rate, 0.02, 0.16) - levelIn (on, rate, 0.02, 0.16);
            // schwerer Fall: kurze Silben, kurze Pausen, Fahne so laut wie der Klang. Gemessen 7 .. 9 dB; die Grenze
            // schützt nur vor Rückschritten (Gesang mit längeren Pausen: 12 .. 17 dB).
            r.check (tailDown > 6.0f && soundDown < 3.0f && pbtest::allFinite (on),
                     "Enthallen 100 %: Hall in den Pausen "_s + pbtest::fmt (tailDown, 1) + " dB leiser, Klang "
                         + pbtest::fmt (soundDown, 1) + " dB" + kHz);
        }

        const auto dry = syllables (sr), room = withTail (dry, sr, 1.5);
        const auto dryOut = dereverbed (dry, sr, 1.0f, 512);
        r.check (std::abs (levelIn (dryOut, sr, 0.02, 0.16) - levelIn (dry, sr, 0.02, 0.16)) < 1.0f,
                 "Enthallen 100 % auf trockenem Klang: Pegel bleibt ("_s
                     + pbtest::fmt (levelIn (dryOut, sr, 0.02, 0.16) - levelIn (dry, sr, 0.02, 0.16), 2) + " dB)");

        const auto a = dereverbed (room, sr, 1.0f, 512), b = dereverbed (room, sr, 1.0f, 77);
        float blockError = 0.0f, imageError = 0.0f;
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            blockError = juce::jmax (blockError, std::abs (a.getSample (0, i) - b.getSample (0, i)));
            imageError = juce::jmax (imageError, std::abs (a.getSample (1, i) - 0.5f * a.getSample (0, i)));
        }
        r.check (blockError < 1.0e-5f, "Enthallen: Ergebnis hängt nicht von der Blockgröße ab"_s);
        r.check (imageError < 1.0e-4f, "Enthallen: Stereobild bleibt stehen (beide Kanäle gleich gedämpft)"_s);

        // Einschleifpunkt: aus = keine Latenz und Bit für Bit gleich, Einschalten ohne Knacks
        fh::DereverbInsert insert;
        insert.prepare (sr, 2, false);
        auto x = pbtest::sine (220.0, 2.0, sr, 0.5f);
        const auto original = x;
        const float normalStep = pbtest::maxStep (x);
        bool untouched = true, playingKeeps = false;
        int latencyOff = -1, latencyOn = -1;
        for (int pos = 0; pos + 256 <= x.getNumSamples(); pos += 256)
        {
            float* data[] { x.getWritePointer (0, pos), x.getWritePointer (1, pos) };
            const float amount = pos < 24000 ? 0.0f : pos < 60000 ? 0.01f : 0.0f;
            insert.process (data, 2, 256, amount, pos > 80000);
            if (pos + 256 < 24000)
            {
                latencyOff = insert.latencySamples();
                for (int i = pos; i < pos + 256; ++i)
                    untouched = untouched && x.getSample (0, i) == original.getSample (0, i);
            }
            if (pos > 30000 && pos < 60000) latencyOn = insert.latencySamples();
            if (pos > 61000 && pos < 80000) playingKeeps = insert.latencySamples() == latencyOn;
        }
        r.check (latencyOff == 0 && untouched, "Enthallen aus: keine Latenz, Klang Bit für Bit gleich"_s);
        r.check (latencyOn == fh::Dereverb::latencySamplesFor (sr) && playingKeeps && insert.latencySamples() == 0,
                 "Enthallen an: Latenz gemeldet; Regler auf 0 schaltet sie erst ab, wenn der Host steht"_s);
        r.check (pbtest::maxStep (x) < 1.5f * normalStep, "Enthallen an- und ausschalten knackst nicht"_s);
    }

    return r.finish();
}
