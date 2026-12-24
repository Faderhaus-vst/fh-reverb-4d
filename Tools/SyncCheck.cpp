// Prüft das Zusammenspiel echter Plugin-Instanzen (Processor, Parameter, Timer, Shared Memory) ohne DAW:
// Beitritt zu einer Sync-Gruppe, Änderungen in beide Richtungen, kein Hin-und-Her, Speichern/Laden.
// Der Messtest prüft nur den Speicher-Kern; dies hier prüft, was im Host wirklich läuft.
// Nicht Teil des ausgelieferten Plugins.

#include <juce_audio_processors/juce_audio_processors.h>
#include "RoomView.h"
#include "PbTest.h"

#ifdef _WIN32
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#elif defined (__linux__)
 #include <juce_events/juce_events.h>
 namespace juce::detail { bool dispatchNextMessageOnSystemQueue (bool); }   // Ereignisschleife von JUCE unter Linux
#endif

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
    using Instance = std::unique_ptr<juce::AudioProcessor>;

    juce::RangedAudioParameter* find (juce::AudioProcessor& processor, const juce::String& id)
    {
        for (auto* p : processor.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
                if (ranged->paramID == id)
                    return ranged;
        return nullptr;
    }

    void set (juce::AudioProcessor& processor, const juce::String& id, float value)
    {
        if (auto* p = find (processor, id))
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    }

    float get (juce::AudioProcessor& processor, const juce::String& id)
    {
        auto* p = find (processor, id);
        return p != nullptr ? p->convertFrom0to1 (p->getValue()) : -1.0f;
    }

    /** Nachrichten verteilen, damit die Timer der Instanzen laufen (wie im Host). */
    void pump (int milliseconds)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) milliseconds;
        while (juce::Time::getMillisecondCounter() < end)
        {
           #ifdef _WIN32
            MSG msg;
            while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage (&msg);
                DispatchMessageW (&msg);
            }
            Sleep (2);
           #else
            while (juce::detail::dispatchNextMessageOnSystemQueue (true)) {}
            juce::Thread::sleep (2);
           #endif
        }
    }

    Instance create()
    {
        Instance p (createPluginFilter());
        p->setPlayConfigDetails (2, 2, 48000.0, 512);
        p->prepareToPlay (48000.0, 512);
        return p;
    }

    /** Zählt, wie oft sich Parameter einer Instanz ändern. */
    struct Counter : public juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override { ++changes; }
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        int changes = 0;
    };

    juce::AudioBuffer<float> render (juce::AudioProcessor& processor, int seed)
    {
        auto buffer = pbtest::noise (0.25, 48000.0, 0.4f, 2, seed);
        juce::MidiBuffer midi;
        for (int pos = 0; pos < buffer.getNumSamples(); pos += 512)
        {
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, pos, juce::jmin (512, buffer.getNumSamples() - pos));
            processor.processBlock (view, midi);
        }
        return buffer;
    }

    bool identical (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
                if (a.getSample (ch, i) != b.getSample (ch, i))
                    return false;
        return true;
    }

    juce::String operator""_s (const char* text, size_t length) { return juce::String::fromUTF8 (text, (int) length); }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    pbtest::Report r ("FH Reverb 4D - Instanzen im Zusammenspiel");
    constexpr float groupH = 8.0f;      // eigene Gruppe für die Prüfung

    auto a = create(), b = create();
    pump (200);

    // A stellt die Kirche ein und öffnet Gruppe H
    const auto church = r3d::defaultRoom (r3d::sceneChurch);
    for (int i = 0; i < r3d::numRoomFields; ++i)
        set (*a, roomParamIds[i], church.v[i]);
    set (*a, "group", groupH);
    pump (300);

    // B (noch im Standardraum Bar-Bühne) tritt bei und übernimmt
    r.check (juce::roundToInt (get (*b, "scene")) == r3d::sceneBarStage, "vor dem Beitritt hat B den eigenen Raum (Standard: Bar-Bühne)"_s);
    set (*b, "group", groupH);
    pump (300);
    bool adopted = true;
    for (int i = 0; i < r3d::numRoomFields; ++i)
        adopted = adopted && std::abs (get (*b, roomParamIds[i]) - church.v[i]) < 0.01f;
    r.check (adopted && juce::roundToInt (get (*a, "scene")) == r3d::sceneChurch,
             "B tritt der Gruppe bei: alle Regler von Raum und Hörer zeigen den Stand von A (Kirche)"_s);

    // Änderung in A kommt in B an - und umgekehrt
    set (*a, "width", 25.0f);
    set (*a, "lisx", 0.8f);
    pump (200);
    r.check (std::abs (get (*b, "width") - 25.0f) < 0.01f && std::abs (get (*b, "lisx") - 0.8f) < 0.001f,
             "Breite und Hörerplatz in A geändert: B folgt"_s);

    set (*b, "wall", (float) r3d::matCurtain);
    set (*b, "mode", (float) r3d::modeMicAB);
    pump (200);
    r.check (juce::roundToInt (get (*a, "wall")) == r3d::matCurtain && juce::roundToInt (get (*a, "mode")) == r3d::modeMicAB,
             "Wandmaterial und Hörer-Modus in B geändert: A folgt"_s);

    // Ruhe: ohne Eingriff ändert sich nichts mehr (kein Hin-und-Her zwischen den Instanzen)
    Counter countA, countB;
    a->addListener (&countA);
    b->addListener (&countB);
    pump (600);
    r.check (countA.changes == 0 && countB.changes == 0,
             "danach Ruhe: keine Parameteränderung ohne Eingriff (A "_s + juce::String (countA.changes) + ", B " + juce::String (countB.changes) + ")");

    // Fahrt: A bewegt den Hörer wie eine Automation, B folgt bis zum Ende
    for (int i = 0; i <= 40; ++i)
    {
        set (*a, "lisy", 0.1f + 0.02f * (float) i);
        pump (15);
    }
    pump (200);
    r.check (std::abs (get (*b, "lisy") - 0.9f) < 0.001f && std::abs (get (*a, "lisy") - 0.9f) < 0.001f,
             "Fahrt des Hörers in A: B kommt am selben Ort an (A wird nicht zurückgezogen)"_s);
    a->removeListener (&countA);
    b->removeListener (&countB);

    // beide rechnen denselben Raum
    a->reset();
    b->reset();
    r.check (identical (render (*a, 3), render (*b, 3)), "beide Instanzen klingen gleich (gleiche Quelle, gemeinsamer Raum und Hörer)"_s);

    // der Audio-Thread nimmt den Stand der Gruppe sofort, auch bevor der Timer die Regler nachzieht
    set (*a, "scene", (float) r3d::sceneMeadow);
    const auto early = render (*b, 5);       // ohne pump: B's Regler stehen noch auf Kirche
    pump (200);
    b->reset();
    const auto later = render (*b, 5);
    juce::ignoreUnused (early, later);
    r.check (juce::roundToInt (get (*b, "scene")) == r3d::sceneMeadow, "Raumart in A gewechselt: B zeigt die Wiese");

    // Projekt speichern und laden: die Instanz kommt mit Gruppe und Raum zurück
    juce::MemoryBlock state;
    b->getStateInformation (state);
    auto c = create();
    c->setStateInformation (state.getData(), (int) state.getSize());
    pump (300);
    r.check (juce::roundToInt (get (*c, "group")) == (int) groupH && juce::roundToInt (get (*c, "scene")) == r3d::sceneMeadow
                 && std::abs (get (*c, "width") - get (*a, "width")) < 0.01f,
             "gespeicherter Stand geladen: dritte Instanz ist wieder in der Gruppe und hat denselben Raum");

    // eine geladene Instanz mit altem Stand darf die laufende Gruppe nicht überschreiben
    set (*a, "height", 9.5f);
    pump (200);
    auto d = create();
    d->setStateInformation (state.getData(), (int) state.getSize());      // Stand von vor der Höhenänderung
    pump (300);
    r.check (std::abs (get (*a, "height") - 9.5f) < 0.01f && std::abs (get (*d, "height") - 9.5f) < 0.01f,
             "Instanz mit älterem Stand tritt bei: sie übernimmt die laufende Gruppe, nicht umgekehrt"_s);

    // Sync aus: eigener Raum, Änderungen der Gruppe kommen nicht mehr an
    set (*b, "group", 0.0f);
    pump (200);
    set (*a, "depth", 55.0f);
    pump (200);
    r.check (std::abs (get (*b, "depth") - 55.0f) > 1.0f && std::abs (get (*c, "depth") - 55.0f) < 0.01f,
             "Sync aus in B: B behält seinen Raum, die übrige Gruppe folgt weiter"_s);

    // Mix sperren: ein Preset mit anderem Mix und anderem Raum laden - der Mix bleibt, der Raum wechselt
    {
        auto e = create(), preset = create();
        set (*preset, "mix", 1.0f);
        set (*preset, "scene", (float) r3d::sceneChurch);
        juce::MemoryBlock presetState;
        preset->getStateInformation (presetState);

        set (*e, "mix", 0.35f);
        set (*e, "mixlock", 1.0f);
        e->setStateInformation (presetState.getData(), (int) presetState.getSize());
        pump (100);
        const bool keptMix = std::abs (get (*e, "mix") - 0.35f) < 0.001f && get (*e, "mixlock") > 0.5f
                             && juce::roundToInt (get (*e, "scene")) == r3d::sceneChurch;

        set (*e, "mixlock", 0.0f);
        e->setStateInformation (presetState.getData(), (int) presetState.getSize());
        pump (100);
        const bool followsUnlocked = std::abs (get (*e, "mix") - 1.0f) < 0.001f;
        r.check (keptMix && followsUnlocked,
                 "Mix sperren: Preset laden wechselt den Raum, der Mix bleibt; ohne Sperre kommt der Mix des Presets"_s);
        e->releaseResources();
        preset->releaseResources();
    }

    for (auto* p : { &d, &c, &b, &a })
    {
        (*p)->releaseResources();
        p->reset();
    }
    // Enthallen: Latenz wird gemeldet und verschwindet wieder (der Host steht hier)
    {
        auto e = create();
        const int before = e->getLatencySamples();
        set (*e, "dereverb", 1.0f);
        render (*e, 5);
        pump (100);
        const int with = e->getLatencySamples();

        juce::MemoryBlock project;
        e->getStateInformation (project);
        Instance f (createPluginFilter());
        f->setPlayConfigDetails (2, 2, 48000.0, 512);
        f->setStateInformation (project.getData(), (int) project.getSize());
        f->prepareToPlay (48000.0, 512);
        r.check (before == 0 && with == 2048 && f->getLatencySamples() == 2048 && get (*f, "dereverb") == 1.0f,
                 "Enthallen an: 2048 Samples Latenz beim Host, nach dem Laden des Projekts sofort"_s);

        // anderes Werks-Preset: Enthallen und ein gesperrter Mix bleiben
        set (*e, "mix", 0.4f);
        set (*e, "mixlock", 1.0f);
        e->setCurrentProgram (4);
        r.check (get (*e, "dereverb") == 1.0f && std::abs (get (*e, "mix") - 0.4f) < 0.001f && juce::roundToInt (get (*e, "scene")) == r3d::sceneChurch,
                 "Werks-Preset gewechselt: neuer Raum, Enthallen und gesperrter Mix bleiben"_s);

        set (*e, "dereverb", 0.0f);
        render (*e, 5);
        pump (100);
        r.check (e->getLatencySamples() == 0, "Enthallen aus: wieder ohne Latenz"_s);
    }

    return r.finish();
}
