#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>
#include "Scene.h"

/** DSP von FH Reverb 4D - ohne JUCE-Processor, damit der Test ihn direkt messen kann.

    Aufbau (alles ohne Latenz, nichts wird gefaltet):
      Eingang (Mono-Summe) -> eine Verzögerungsleitung
        - Direktschall: Abgriff bei Abstand/Schallgeschwindigkeit, Pegel 1/Abstand, Richtwirkung, Luft, Möbel
        - frühe Reflexionen: Spiegelquellen 1. und 2. Ordnung aus Raum und Material (runder Raum: Achteck genähert)
        - Hallfahne: FDN mit 16 Leitungen, Abklingzeit je Band aus Volumen und Absorption (Eyring)
      Hörer: Kopfhörer (Laufzeit- und Pegelunterschied der Ohren, Kopfschatten, Ohrmuschel-Filter für oben/unten/
      hinten), Lautsprecher (Stereo-Panorama) oder Mikrofone im Raum (XY, AB, Mono). */
class Reverb3DDsp
{
public:
    struct Settings
    {
        r3d::RoomState room;                 // Raum und Hörer (in einer Sync-Gruppe: der gemeinsame Stand)
        float srcX = 0.5f, srcY = 0.66f;      // Quelle: Anteil (0..1) von Breite und Tiefe
        float srcZ = 1.25f;                  // Höhe der Quelle in Metern
        float srcDirDeg = 180.0f;            // Richtung der Quelle, 0 = nach hinten (+Y), im Uhrzeigersinn
        int pattern = r3d::patternOmni;
        float earlyDb = 0.0f;                // Pegel der frühen Reflexionen (<= -60: aus)
        float lateDb = 0.0f;                 // Pegel der Hallfahne (<= -60: aus)
        float mix = 1.0f;                    // 0..1
        float outputDb = 0.0f;
        bool listenerOnly = false;           // "Nur Hörer": Ton unverändert durchreichen

        // 1.1: Mischpult-Funktionen. Sie wirken auf den Raumanteil (frühe Reflexionen und Hallfahne),
        // der Direktschall bleibt physikalisch.
        float preDelayMs = 0.0f;             // zusätzlich zur Laufzeit aus dem Raum, 0 .. maxPreDelayMs
        float decayMul = 1.0f;               // Hall-Länge: Faktor auf die berechnete RT60 (0,5 .. 2)
        float decayLowMul = 1.0f;            // zusätzlich für die Tiefen (unter ~300 Hz)
        float decayHighMul = 1.0f;           // zusätzlich für die Höhen (über ~3 kHz)
        float lowCutHz = 20.0f;              // EQ auf dem Hall: Low Cut (<= 20 Hz: aus)
        float highCutHz = 20000.0f;          // High Cut (>= 20 kHz: aus)
        float eqLowDb = 0.0f;                // Low Shelf bei eqLowHz
        float eqMidHz = 1000.0f, eqMidDb = 0.0f;
        float eqHighDb = 0.0f;               // High Shelf bei eqHighHz
        float ducking = 0.0f;                // 0..1: der Hall weicht, solange die Quelle spielt
        float width = 1.0f;                  // Breite der Hallfahne, 0 .. 1,5 (Mitte/Seite)
        float modulation = 0.0f;             // 0..1: leichte Bewegung der Leitungslängen gegen metallischen Klang
        bool freeze = false;                 // Fahne steht, nichts Neues kommt hinein
    };

    static constexpr float maxPreDelayMs = 500.0f;          // frei einstellbar
    static constexpr float maxSyncedPreDelayMs = 1000.0f;   // im Takt (Obergrenze)
    static constexpr float minDecayMul = 0.5f, maxDecayMul = 2.0f;
    static constexpr float eqLowHz = 200.0f, eqHighHz = 6000.0f;
    static constexpr float freezeSec = 600.0f;              // Freeze = RT60 von 10 Minuten (praktisch stehend)
    static constexpr float maxModulationMs = 0.45f;         // Hub der Leitungslängen bei Modulation 100 %

    /** Pre-Delay als Notenwert: Index in syncNames (0 = frei), Ergebnis in ms. */
    static juce::StringArray syncNames();
    static float syncedPreDelayMs (int syncIndex, double bpm);

    /** Nachhallzeit je Band (tief, mitte, hoch), wie die Fahne sie einstellt: Raum × Faktoren. */
    static r3d::Bands effectiveRt60 (const Settings&);

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    /** Verarbeitet den Block an Ort und Stelle. Einstellungen werden geglättet übernommen. */
    void process (juce::AudioBuffer<float>&, const Settings&);

    //==============================================================================
    // Geometrie - auch für die Ansicht (Strahlen-Vorschau) und den Test

    static constexpr int maxPaths = 41;      // Straßenschlucht: 29 Spiegelwege + 10 Autos

    /** Ein Schallweg von der Quelle zum Hörer über Wände oder Bäume. */
    struct SoundPath
    {
        r3d::Vec3 from;              // scheinbarer Ort, von dem der Schall beim Hörer ankommt (Spiegelquelle)
        r3d::Vec3 emit;              // Richtung, in die die Quelle für diesen Weg abstrahlt (Einheitsvektor)
        float length = 1.0f;         // Laufweg in Metern
        float spreading = 1.0f;      // Pegel durch Ausbreitung (1/Weg)
        r3d::Bands gain { 1.0f, 1.0f, 1.0f };   // Verluste an Wänden und Möbeln je Band
        int order = 1;
        r3d::Vec3 bounce;            // Reflexionspunkt (nur 1. Ordnung, für die Vorschau)
        bool hasBounce = false;
    };

    struct Scene
    {
        r3d::Geometry geometry;
        r3d::PlacedItem items[r3d::maxItems];
        int numItems = 0;
        r3d::Vec3 source, listener;
        r3d::Vec3 sourceFacing, listenerFront, listenerRight;
    };

    /** Raum, Einrichtung und Plätze in Metern aus den Einstellungen. */
    static Scene buildScene (const Settings&);

    /** Direktschall: Weg von der Quelle zum Hörer (Möbel dazwischen eingerechnet). */
    static SoundPath directPath (const Scene&, float furnish);

    /** Reflexionswege; die Anzahl hängt nur von Raumart und Form ab (feste Plätze, damit nichts springt). */
    static int reflectionPaths (const Settings&, const Scene&, SoundPath* out);

    /** Art der Wege: wechselt sie, wird kurz ausgeblendet statt gezogen. */
    static int topologyOf (const Settings&, int numChannels);

    /** Abstand Quelle-Hörer in Metern (wie im DSP benutzt). */
    static float distance (const Settings&);

private:
    static constexpr int maxTaps = maxPaths + 1;     // 0 = Direktschall
    static constexpr int controlInterval = 64;
    static constexpr int numLines = 16;

    struct Tap
    {
        double delay[2] {}, delayInc[2] {};           // Samples
        float gain[2][r3d::numBands] {}, gainInc[2][r3d::numBands] {};
        float pan[2] {}, panInc[2] {};
        float lp[2][2] {};
        bool audible = false;
    };

    struct TapTarget
    {
        double delay[2] {};
        float gain[2][r3d::numBands] {};
        float pan[2] { 1.0f, 1.0f };
    };

    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
        void setPeak (float hz, float q, float gainDb, float sampleRate);
        void setHighShelf (float hz, float gainDb, float sampleRate);
        float tick (float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    struct Ear
    {
        float shadow = 1.0f, shadowInc = 0.0f, lp = 0.0f;
        Biquad notch, shelf;
    };

    struct EarTarget
    {
        float shadow = 1.0f, notchHz = 8000.0f, notchDb = 0.0f, shelfDb = 0.0f;
    };

    struct Smoothed
    {
        float target = 0.0f, s1 = 0.0f, s2 = 0.0f;
        void snap (float v) { target = s1 = s2 = v; }
        void step (float k) { s1 += k * (target - s1); s2 += k * (s1 - s2); }
    };

    void updateControl (const Settings&);
    int computeTargets (const Settings& smoothed, TapTarget* targets, EarTarget* earTargets) const;
    void updateTail (const Settings& smoothed, bool snapNow);
    void renderTaps (int count);
    void renderTail (int count);
    void updateRoomEq();
    void clearState();

    /** Zustandsvariablenfilter (TPT, nach A. Simper), 12 dB/Oktave; y = m0 x + m1 bp + m2 lp. */
    struct Svf
    {
        float s1 = 0.0f, s2 = 0.0f;
        float tick (float x, float g, float k, float m0, float m1, float m2) noexcept
        {
            const float hp = (x - (k + g) * s1 - s2) / (1.0f + g * (g + k));
            const float bp = g * hp + s1;
            s1 = g * hp + bp;
            const float lp = g * bp + s2;
            s2 = g * bp + lp;
            return m0 * x + m1 * bp + m2 * lp;     // Hochpass: m0 = 1, m1 = -k, m2 = -1; Tiefpass: 0, 0, 1
        }
        void clear() { s1 = s2 = 0.0f; }
    };

    struct SvfCoefs { float g = 0.0f, k = 1.41421356f, m0 = 1.0f, m1 = 0.0f, m2 = 0.0f; };

    double sampleRate = 48000.0;
    int channels = 2;

    // Verzögerungsleitung der Quelle
    std::vector<float> ring;
    int ringMask = 0, writePos = 0;
    double maxDelay = 1.0;
    float splitLow = 0.0f, splitHigh = 0.0f, shadowCoef = 0.0f;

    // Abgriffe
    Tap taps[maxTaps];
    int numTaps = 1;
    bool splitEars = false;      // jeder Kanal mit eigener Laufzeit (Kopfhörer, AB)
    bool binaural = false;
    Ear ears[2];
    int topology = -1;
    float fade = 1.0f, fadeInc = 0.0f, monoBlend = 0.0f, monoBlendInc = 0.0f;
    bool fadingOut = false;

    // geglättete Einstellungen
    Smoothed src[3], lis[3], dims[3], srcDir[2], lisDir[2], furnish;
    Settings lastSettings;
    bool haveLast = false, snap = true, isStatic = false, frozen = false;
    int controlCountdown = 0, ticksSinceChange = 0, staticAfterTicks = 400;
    float positionCoef = 0.05f, gainCoef = 0.1f, preDelayCoef = 0.02f;

    // Hallfahne (FDN)
    std::vector<float> lineData;
    int lineSize = 0, lineMask = 0, linePos = 0;
    double lineLength[numLines] {}, lineLengthInc[numLines] {};
    int lineTarget[numLines] {};
    bool lineGliding = false;
    float lineGain[numLines][r3d::numBands] {}, lineGainInc[numLines][r3d::numBands] {};
    float lineLp[numLines][2] {};
    float bandFix[r3d::numBands][r3d::numBands] {};
    float feedGain[r3d::numBands] {}, feedGainInc[r3d::numBands] {};
    float feedLp[2] {};
    double feedDelay = 0.0, feedDelayInc = 0.0;
    bool tailActive = false, tailCleared = false;
    juce::int64 tailQuietSamples = 0;

    // 1.1: Pre-Delay, Freeze, Modulation, EQ, Ducking, Breite
    Smoothed preDelay, hold, modDepth, eqS[6];      // eqS: Low Cut, High Cut, Low, Mid Freq, Mid, High
    bool holding = false;                            // Freeze an oder noch nicht ganz aus: nicht schlafen
    float lfoPhase[numLines] {}, modOffset[numLines] {}, thiran[numLines] {};
    bool fractionalLines = false;
    Svf eqFilters[2][5];                             // je Kanal: Low Cut, High Cut, Low, Mid, High
    SvfCoefs eqCoefs[5], eqCoefInc[5];
    float eqBlend[5] {}, eqBlendInc[5] {};
    bool eqRun[5] {};
    bool eqActive = false, eqOn[5] {};
    float duckEnv = 0.0f, duckAttack = 0.0f, duckRelease = 0.0f;
    float duckAmount = 0.0f, duckInc = 0.0f, widthGain = 1.0f, widthInc = 0.0f;

    // Pegel
    float earlyGain = 1.0f, earlyInc = 0.0f, lateGain = 1.0f, lateInc = 0.0f;
    float mixGain = 1.0f, mixInc = 0.0f, outGain = 1.0f, outInc = 0.0f;

    // Arbeitspuffer
    std::vector<float> work;
    float* directBuf[2] {};
    float* earlyBuf[2] {};
    float* lateBuf[2] {};
    float* feedBuf = nullptr;

    // Stille: nach dem Ausklingen wird nichts mehr gerechnet
    juce::int64 quietSamples = 0, sleepAfterSamples = 0;
    bool asleep = true, wasListenerOnly = false;
};
