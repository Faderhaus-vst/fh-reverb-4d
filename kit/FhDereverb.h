#pragma once

#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

/** Enthaller: nimmt den Hall aus einem Klang, bevor er weiterverarbeitet wird (z.B. vor einem neuen Raum).

    Blind, also ohne den Raum der Aufnahme zu kennen: Das Signal wird in kurze, überlappende Stücke zerlegt (STFT,
    75 % Überlappung, sqrt-Hann). Je Frequenzbereich läuft ein Modell des Halls mit - jeder trockene Klang speist eine
    Fahne, die exponentiell ausklingt. Nachhallzeit und Hallanteil lernt der Enthaller dort, wo der Klang frei
    ausklingt; das geht von selbst und passt sich nach. Was das Modell als Fahne erkennt, wird leiser gestellt, der
    neue Klang selbst nicht. Alle Kanäle bekommen dieselbe Dämpfung, das Stereobild bleibt also stehen.

    Grenze des Verfahrens: Ein Instrument, das selbst lange frei ausklingt (Klavier, Becken), sieht für das Modell
    ähnlich aus wie Hall und wird dadurch kürzer.

    Bei amount = 0 kommt das Eingangssignal unverändert heraus, um latencySamples() verzögert.

    Threading: prepare() vom Message-Thread, reset() und process() vom Audio-Thread (allozieren nicht).
    Der Baustein hängt nur an juce_dsp und wird unverändert von mehreren Plugins benutzt. */
namespace fh
{
    class Dereverb
    {
    public:
        static constexpr float maxReductionDb = 36.0f;      // so weit wird die Fahne bei amount = 1 höchstens gesenkt

        void prepare (double newSampleRate, int numChannels)
        {
            sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
            channels = std::max (1, numChannels);
            const int order = orderFor (sampleRate);
            size = 1 << order;
            hop = size / 4;
            bins = size / 2 + 1;
            fft = std::make_unique<juce::dsp::FFT> (order);

            window.resize ((size_t) size);
            for (int i = 0; i < size; ++i)       // sqrt-Hann, auf Summe 1 bei 75 % Überlappung
                window[(size_t) i] = (float) (std::sin (3.14159265358979 * i / size) * std::sqrt (0.5));

            const auto n = (size_t) size, b = (size_t) bins, c = (size_t) channels;
            in.assign (c * n, 0.0f);
            out.assign (c * n, 0.0f);
            spec.assign (c * n * 2, 0.0f);
            power.assign (b, 0.0f);
            late.assign (b, 0.0f);
            clean.assign (b, 0.0f);
            gain.assign (b, 1.0f);
            smooth.assign (b, 1.0f);
            feed.assign (b * (size_t) feedDelay, 0.0f);

            // Frequenzbereiche: unten gleich breit, oben in gleichen Tonhöhen-Schritten
            binBand.resize (b);
            binPos.resize (b);
            const double hzPerBin = sampleRate / size;
            for (int k = 0; k < bins; ++k)
            {
                const double at = std::max (0.0, std::min ((double) numBands - 1.001, bandOf (k * hzPerBin)));
                binBand[(size_t) k] = (int) at;
                binPos[(size_t) k] = (float) (at - std::floor (at));
            }
            frameSeconds = hop / sampleRate;
            shortFrames = std::max (6, std::min (maxHistory, (int) std::lround (0.13 / frameSeconds)));
            longFrames = std::max (shortFrames + 4, std::min (maxHistory, (int) std::lround (0.36 / frameSeconds)));
            reset();
        }

        void reset()
        {
            for (auto* v : { &in, &out, &late, &clean, &feed })
                std::fill (v->begin(), v->end(), 0.0f);
            std::fill (gain.begin(), gain.end(), 1.0f);
            std::fill (smooth.begin(), smooth.end(), 1.0f);
            pos = 0;
            fill = 0;
            silent = 0;
            blockPeak = 0.0f;
            feedPos = 0;
            historyPos = historyCount = 0;
            for (auto& r : regions) r = {};
            for (auto& b : bands)   b = {};
            shownSeconds.store (0.0f);
        }

        /** Verzögerung durch den Enthaller; sie gilt auch bei amount = 0. */
        int latencySamples() const noexcept     { return size; }

        static int latencySamplesFor (double rate) noexcept   { return 1 << orderFor (rate); }

        /** Gelernte Nachhallzeit der Aufnahme in Sekunden (mittlerer Bereich), 0 = noch nichts gelernt. Für Anzeigen. */
        float learnedSeconds() const noexcept   { return shownSeconds.load(); }

        /** An Ort und Stelle; amount 0 (nichts) .. 1 (so viel Hall wie möglich weg). Beliebige Blockgröße. */
        void process (float* const* data, int numChannels, int numSamples, float amount) noexcept
        {
            const int nch = std::min (channels, numChannels);
            for (int done = 0; done < numSamples;)
            {
                const int count = std::min (numSamples - done, hop - fill);
                for (int ch = 0; ch < nch; ++ch)
                {
                    float* x = data[ch] + done;
                    float* i = in.data() + (size_t) ch * (size_t) size + pos + fill;
                    float* o = out.data() + (size_t) ch * (size_t) size + pos + fill;
                    for (int s = 0; s < count; ++s)
                    {
                        blockPeak = std::max (blockPeak, std::abs (x[s]));
                        i[s] = x[s];
                        x[s] = o[s];
                        o[s] = 0.0f;
                    }
                }
                fill += count;
                done += count;
                if (fill == hop)
                {
                    fill = 0;
                    pos = (pos + hop) % size;
                    silent = blockPeak > 1.0e-7f ? 0 : std::min (silent + hop, 1 << 28);
                    blockPeak = 0.0f;
                    if (silent <= 2 * size)
                        frame (nch, std::max (0.0f, std::min (1.0f, amount)));
                    else if (silent <= 2 * size + hop)      // länger still: nicht mehr rechnen, die Fahne ist weg
                        for (auto* v : { &late, &clean, &feed })
                            std::fill (v->begin(), v->end(), 0.0f);
                }
            }
        }

    private:
        static constexpr int numBands = 24, feedDelay = 3, maxHistory = 64, numRegions = 3, numSlots = 28;

        static int orderFor (double rate) noexcept   { return rate > 100000.0 ? 13 : rate > 50000.0 ? 12 : 11; }

        /** Lage einer Frequenz auf der Band-Achse (100 Hz .. 16 kHz, etwa Terzen). */
        static double bandOf (double hz) noexcept    { return (numBands - 1) * std::log ((hz + 100.0) / 200.0) / std::log (16100.0 / 200.0); }

        static float db (float p) noexcept           { return 10.0f * std::log10 (p + 1.0e-14f); }

        /** Lernt die Nachhallzeit: Häufigkeit der beobachteten Ausklingzeiten (0,12 .. 8 s, logarithmisch). */
        struct Region
        {
            float votes[numSlots] {};
            float seconds = 0.7f;
            float weight = 0.0f;

            static float slotOf (float s) noexcept      { return (float) (numSlots - 1) * std::log (s / 0.12f) / std::log (8.0f / 0.12f); }
            static float secondsAt (float slot) noexcept { return 0.12f * std::pow (8.0f / 0.12f, slot / (float) (numSlots - 1)); }

            void vote (float s, float w) noexcept
            {
                const float at = std::max (0.0f, std::min ((float) numSlots - 1.001f, slotOf (s)));
                const int i = (int) at;
                votes[i] += w * (1.0f - (at - (float) i));
                votes[i + 1] += w * (at - (float) i);
            }

            void update (float keep, float speed) noexcept
            {
                float sum = 0.0f;
                for (auto& v : votes) { v *= keep; sum += v; }
                weight = sum;
                if (sum < 1.0f)
                    return;
                float best = -1.0f;
                int at = 0;
                for (int i = 0; i < numSlots; ++i)
                {
                    const float v = votes[i] + 0.7f * ((i > 0 ? votes[i - 1] : 0.0f) + (i + 1 < numSlots ? votes[i + 1] : 0.0f));
                    if (v > best) { best = v; at = i; }
                }
                float num = 0.0f, den = 0.0f;
                for (int i = std::max (0, at - 2); i <= std::min (numSlots - 1, at + 2); ++i)
                {
                    num += votes[i] * (float) i;
                    den += votes[i];
                }
                const float goal = secondsAt (num / den);
                seconds *= std::pow (goal / seconds, speed);
            }
        };

        struct Band
        {
            float energy = 0.0f;                // Leistung im letzten Stück
            float ratio = 0.25f;                // Hallanteil: Leistung der Fahne je Leistung des trockenen Klangs (stehender Ton)
            float peakDb = -140.0f;
            float keep = 0.9f, couple = 0.02f;  // Fahne je Stück: bleibt, kommt dazu
        };

        static int regionOf (int band) noexcept   { return band < 6 ? 0 : band < 15 ? 1 : 2; }

        /** Gerade durch die letzten n Pegel; true = klingt gleichmäßig aus. */
        bool freeDecay (int band, int n, float minDropDb, float maxErrorDb, float& dbPerFrame) const noexcept
        {
            if (historyCount < n)
                return false;
            float sy = 0.0f, sxy = 0.0f;
            const float mid = 0.5f * (float) (n - 1);
            for (int i = 0; i < n; ++i)
            {
                const float y = level (band, n - 1 - i);
                sy += y;
                sxy += ((float) i - mid) * y;
            }
            const float sxx = (float) n * ((float) n * (float) n - 1.0f) / 12.0f;
            const float slope = sxy / sxx, mean = sy / (float) n;
            if (-slope * (float) (n - 1) < minDropDb)
                return false;
            float error = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float e = level (band, n - 1 - i) - (mean + slope * ((float) i - mid));
                error += e * e;
            }
            dbPerFrame = slope;
            return error < maxErrorDb * maxErrorDb * (float) n;
        }

        float level (int band, int framesAgo) const noexcept
        {
            return history[(historyPos - 1 - framesAgo + 2 * maxHistory) % maxHistory][band];
        }

        /** Aufnahme gegen Fahne im Modell, in dB. */
        float levelOver (int band, int framesAgo) const noexcept
        {
            const int i = (historyPos - 1 - framesAgo + 2 * maxHistory) % maxHistory;
            return history[i][band] - lateHistory[i][band];
        }

        void learn() noexcept
        {
            float lateBand[numBands] {};
            for (auto& b : bands) b.energy = 0.0f;
            for (int k = 1; k < bins; ++k)
            {
                const int b = binBand[(size_t) k];
                bands[b].energy += power[(size_t) k];
                lateBand[b] += late[(size_t) k];
            }

            auto& now = history[historyPos];
            for (int b = 0; b < numBands; ++b)
            {
                now[b] = db (bands[b].energy);
                lateHistory[historyPos][b] = db (lateBand[b]);
            }
            historyPos = (historyPos + 1) % maxHistory;
            historyCount = std::min (historyCount + 1, maxHistory);

            const float fs = (float) frameSeconds;
            for (int b = 0; b < numBands; ++b)
            {
                auto& band = bands[b];
                auto& region = regions[regionOf (b)];
                const float lv = level (b, 0);
                band.peakDb = std::max (lv, band.peakDb - 12.0f * fs);
                if (lv < -95.0f)
                    continue;           // Rauschboden und Stille sagen nichts über den Raum

                float slope = 0.0f;
                bool decaying = freeDecay (b, longFrames, 4.0f, errLong, slope);
                float w = 1.5f;
                int length = longFrames;
                if (! decaying)
                {
                    decaying = freeDecay (b, shortFrames, 6.0f, errShort, slope);
                    w = 1.0f;
                    length = shortFrames;
                }

                const float seconds = decaying ? -60.0f * fs / slope : 0.0f;
                if (decaying && lv < band.peakDb - 4.0f)
                    region.vote (seconds, w);

                // Hallanteil: im freien Ausklingen ist alles Fahne - dort muss das Modell den Pegel treffen, und zwar
                // schon am Anfang des Ausklingens (später hat es sich an den Rest längst angepasst). Ist die Aufnahme
                // leiser als die vorhergesagte Fahne, war der Anteil in jedem Fall zu hoch.
                const bool tailOnly = decaying && seconds > 0.6f * region.seconds && lv < band.peakDb - peakGap;
                float off = lv - db (lateBand[b]);
                if (tailOnly)
                {
                    off = 0.0f;
                    const int first = (int) (learnFrom * (float) length);
                    for (int i = first; i < length; ++i)
                        off += levelOver (b, i);
                    off /= (float) (length - first);
                    band.ratio *= std::pow (10.0f, 0.1f * learnUp * std::max (-10.0f, std::min (10.0f, off)));
                }
                else if (off < -3.0f)
                    band.ratio *= std::pow (10.0f, 0.1f * learnDown * std::max (off + 3.0f, -12.0f));
                band.ratio = std::max (0.0005f, std::min (maxRatio, band.ratio));
            }

            for (auto& r : regions)
                r.update (std::exp (-fs / 12.0f), 0.05f);
            if (regions[1].weight >= 1.0f)
                shownSeconds.store (regions[1].seconds);

            for (int b = 0; b < numBands; ++b)
            {
                auto& band = bands[b];
                band.keep = std::pow (10.0f, -6.0f * fs / regions[regionOf (b)].seconds);
                // Hallanteil über die Nachbarn mitteln: einzelne Töne schweben in der Fahne stark
                float sum = 0.0f, weights = 0.0f;
                for (int i = std::max (0, b - 3); i <= std::min (numBands - 1, b + 3); ++i)
                {
                    const float w = 4.0f - (float) std::abs (i - b);
                    sum += w * std::log (bands[i].ratio);
                    weights += w;
                }
                band.couple = std::exp (sum / weights) * (1.0f - band.keep);
            }
        }

        void frame (int nch, float amount) noexcept
        {
            std::fill (power.begin(), power.end(), 0.0f);
            for (int ch = 0; ch < nch; ++ch)
            {
                const float* x = in.data() + (size_t) ch * (size_t) size;
                float* X = spec.data() + (size_t) ch * (size_t) size * 2;
                for (int i = 0; i < size; ++i)
                    X[i] = x[(pos + i) % size] * window[(size_t) i];
                std::fill (X + size, X + 2 * size, 0.0f);
                fft->performRealOnlyForwardTransform (X, true);
                for (int k = 0; k < bins; ++k)
                    power[(size_t) k] += (X[2 * k] * X[2 * k] + X[2 * k + 1] * X[2 * k + 1]) * norm();
            }

            // Fahne fortschreiben: sie klingt aus und bekommt den trockenen Klang von vor feedDelay Stücken dazu
            float* old = feed.data() + (size_t) feedPos * (size_t) bins;
            for (int k = 0; k < bins; ++k)
            {
                const auto i = (size_t) k;
                const auto& a = bands[binBand[i]];
                const auto& b = bands[std::min (numBands - 1, binBand[i] + 1)];
                const float t = binPos[i];
                late[i] = (a.keep + t * (b.keep - a.keep)) * late[i] + (a.couple + t * (b.couple - a.couple)) * old[k];
            }
            learn();

            // Trockener Anteil und Dämpfung je Frequenz. Die Fahne schwankt von Bin zu Bin stark; ob gerade nur Fahne
            // da ist, sagt deshalb der Vergleich über Nachbarfrequenzen. Dann wird kräftiger abgezogen.
            const float least = std::pow (10.0f, -0.05f * maxReductionDb * amount);
            float sumP = 0.0f, sumR = 0.0f;
            int from = 0, to = -1;
            for (int k = 0; k < bins; ++k)
            {
                const auto i = (size_t) k;
                const int w = std::min (16, 3 + k / 32);
                while (to < std::min (bins - 1, k + w)) { ++to; sumP += power[(size_t) to]; sumR += late[(size_t) to]; }
                while (from < k - w)                    { sumP -= power[(size_t) from]; sumR -= late[(size_t) from]; ++from; }
                const float around = std::max (0.0f, sumP) / (std::max (0.0f, sumR) + 1.0e-14f);
                const float tail = std::max (0.0f, std::min (1.0f, (overTop - around) / (overTop - 1.0f)));

                const float p = power[i] + 1.0e-14f, r = late[i];
                old[k] = std::max (0.0f, p - r);
                const float rr = amount * (overDry + (overTail - overDry) * tail) * r + 1.0e-15f;
                const float now = std::max (0.0f, p / rr - 1.0f);
                const float prior = memory * clean[i] / rr + (1.0f - memory) * now;
                const float g = std::sqrt (prior / (1.0f + prior));
                clean[i] = g * g * p;
                gain[i] = g;
            }
            feedPos = (feedPos + 1) % feedDelay;

            // über Nachbarfrequenzen glätten (oben breiter), dann begrenzen
            for (int k = 0; k < bins; ++k)
            {
                const int w = std::min (6, 1 + k / 96);
                float s = 0.0f;
                int n = 0;
                for (int j = std::max (0, k - w); j <= std::min (bins - 1, k + w); ++j, ++n)
                    s += gain[(size_t) j];
                const float g = std::max (least, s / (float) n);
                auto& last = smooth[(size_t) k];
                last = g > last ? g : last + 0.6f * (g - last);
            }

            for (int ch = 0; ch < nch; ++ch)
            {
                float* X = spec.data() + (size_t) ch * (size_t) size * 2;
                for (int k = 0; k < bins; ++k)
                {
                    const float g = std::max (least, smooth[(size_t) k]);
                    X[2 * k] *= g;
                    X[2 * k + 1] *= g;
                }
                fft->performRealOnlyInverseTransform (X);
                float* o = out.data() + (size_t) ch * (size_t) size;
                for (int i = 0; i < size; ++i)
                    o[(pos + i) % size] += X[i] * window[(size_t) i];
            }
        }

        float norm() const noexcept   { return 4.0f / ((float) size * (float) size); }

        // Abstimmung (gemessen an Gesang, Drums, Gitarre, Klavier und Streichern in künstlichen Räumen, RT60 0,5 .. 2,5 s)
        static constexpr float errLong = 4.0f, errShort = 3.0f;     // so weit darf ein Ausklingen von der Geraden abweichen (dB)
        static constexpr float peakGap = 5.0f;                      // so weit unter der letzten Spitze gilt es als Fahne (dB)
        static constexpr float memory = 0.8f;                       // ruhige Dämpfung gegen Blubbern
        static constexpr float overDry = 0.8f, overTail = 8.0f;     // wie kräftig die Fahne abgezogen wird: unter Klang / allein
        static constexpr float overTop = 2.0f;                      // ab diesem Verhältnis Klang : Fahne gilt "unter Klang"
        static constexpr float learnUp = 0.02f, learnDown = 0.02f;  // Tempo des Lernens je Stück
        static constexpr float maxRatio = 1.5f, learnFrom = 0.5f;

        float blockPeak = 0.0f;
        double sampleRate = 48000.0, frameSeconds = 0.0107;
        int channels = 2, size = 2048, hop = 512, bins = 1025, pos = 0, fill = 0, feedPos = 0, silent = 0;
        int shortFrames = 12, longFrames = 32, historyPos = 0, historyCount = 0;
        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<float> window, in, out, spec, power, late, clean, gain, smooth, feed, binPos;
        std::vector<int> binBand;
        float history[maxHistory][numBands] {}, lateHistory[maxHistory][numBands] {};
        Region regions[numRegions];
        Band bands[numBands];
        std::atomic<float> shownSeconds { 0.0f };
    };

    /** Der Enthaller als Einschleifpunkt vor einem Effekt: ganz aus kostet er weder Rechenzeit noch Latenz, das
        Ein- und Ausschalten wird überblendet. Nach process() steht in latencySamples() die Latenz, die das Plugin
        dem Host melden muss (0 oder die des Enthallers).

        Steht der Regler auf 0, geht er erst aus, wenn mayStop wahr ist (Host steht) - sonst würde eine Automation
        bis 0 mitten im Lied die Latenz ändern. */
    class DereverbInsert
    {
    public:
        void prepare (double sampleRate, int numChannels, bool startOn)
        {
            dereverb.prepare (sampleRate, numChannels);
            step = (float) (1.0 / (0.01 * (sampleRate > 0.0 ? sampleRate : 48000.0)));
            on = startOn;
            wait = 0;
            blend = on ? 1.0f : 0.0f;
        }

        void reset() noexcept
        {
            dereverb.reset();
            wait = 0;
            blend = on ? 1.0f : 0.0f;
        }

        int latencySamples() const noexcept     { return on ? dereverb.latencySamples() : 0; }
        const Dereverb& engine() const noexcept { return dereverb; }

        void process (float* const* data, int numChannels, int numSamples, float amount, bool mayStop) noexcept
        {
            if (amount > 0.0f && ! on)
            {
                on = true;
                if (blend <= 0.0f)
                {
                    dereverb.reset();
                    wait = dereverb.latencySamples();       // bis der Enthaller etwas liefert, läuft der alte Klang weiter
                }
            }
            else if (amount <= 0.0f && on && mayStop)
                on = false;

            if (! on && blend <= 0.0f)
                return;

            const int nch = std::min (numChannels, 2);
            for (int done = 0; done < numSamples;)
            {
                const int count = std::min (numSamples - done, chunk);
                float* x[2] { data[0] + done, nch > 1 ? data[1] + done : nullptr };
                const float goal = on ? 1.0f : 0.0f;
                const bool fading = blend != goal;
                if (fading)
                    for (int ch = 0; ch < nch; ++ch)
                        std::copy (x[ch], x[ch] + count, plain[ch]);

                dereverb.process (x, nch, count, amount);

                if (fading)
                    for (int i = 0; i < count; ++i)
                    {
                        if (on && wait > 0)
                            --wait;
                        else
                            blend = on ? std::min (1.0f, blend + step) : std::max (0.0f, blend - step);
                        for (int ch = 0; ch < nch; ++ch)
                            x[ch][i] = plain[ch][i] + blend * (x[ch][i] - plain[ch][i]);
                    }
                done += count;
            }
        }

    private:
        static constexpr int chunk = 256;
        Dereverb dereverb;
        float plain[2][chunk] {};
        float blend = 0.0f, step = 0.002f;
        int wait = 0;
        bool on = false;
    };
}
