#include "PbPlugin.h"
#include "Reverb3DDsp.h"
#include "RoomLink.h"
#include "RoomView.h"
#include "FhPro.h"
#include "FhDereverb.h"

using namespace juce;
using namespace r3d;

namespace
{
    std::unique_ptr<AudioParameterFloat> levelParam (const String& id, const String& name)
    {
        NormalisableRange<float> range (-60.0f, 12.0f);
        range.setSkewForCentre (-9.0f);
        return std::make_unique<pb::Translated<AudioParameterFloat>> (
            ParameterID { id, 1 }, name, range, 0.0f,
            AudioParameterFloatAttributes()
                .withLabel ("dB")
                .withStringFromValueFunction ([] (float v, int) { return v <= -59.9f ? pb::tr ("value.off") : String (v, 1) + " dB"; }));
    }

    StringArray sceneNames()
    {
        StringArray names;
        for (int i = 0; i < numScenes; ++i)
            names.add (String::fromUTF8 (scene (i).name));
        return names;
    }

    StringArray materialNames()
    {
        StringArray names;
        for (int i = 0; i < numMaterials; ++i)
            names.add (String::fromUTF8 (material (i).name));
        return names;
    }
}

/** FH Reverb 4D: räumlicher Hall - Quelle und Hörer frei im Raum, Instanzen sehen und synchronisieren sich. */
class Reverb3DProcessor : public pb::Processor,
                          public RoomViewHost,
                          private AudioProcessorValueTreeState::Listener,
                          private Timer
{
public:
    Reverb3DProcessor() : pb::Processor (createLayout())
    {
        for (int i = 0; i < numRoomFields; ++i)
        {
            roomValues[i] = params.getRawParameterValue (roomParamIds[i]);
            params.addParameterListener (roomParamIds[i], this);
        }

        srcX = params.getRawParameterValue ("srcx");
        srcY = params.getRawParameterValue ("srcy");
        srcZ = params.getRawParameterValue ("srcz");
        srcDir = params.getRawParameterValue ("srcdir");
        pattern = params.getRawParameterValue ("pattern");
        early = params.getRawParameterValue ("early");
        late = params.getRawParameterValue ("late");
        mix = params.getRawParameterValue ("mix");
        output = params.getRawParameterValue ("output");
        group = params.getRawParameterValue ("group");
        master = params.getRawParameterValue ("master");
        dereverbAmount = params.getRawParameterValue ("dereverb");

        // Was zur Aufnahme gehört und nicht zum Raum, bleibt beim Wechsel des Werks-Presets stehen; gesperrter Mix immer
        presets().keeps = [this] (const String& id, bool factory)
        {
            if (id == "dereverb")
                return factory;
            return (id == "mix" || id == "mixlock") && param ("mixlock") > 0.5f;
        };

        startTimerHz (30);
    }

    ~Reverb3DProcessor() override
    {
        stopTimer();
        for (auto* id : roomParamIds)
            params.removeParameterListener (id, this);
    }

    static pb::Layout createLayout()
    {
        // Standard 1.1: Bar-Bühne (RT60 knapp 0,9 s) - lebendiger zum ersten Ausprobieren als das trockene Studio
        const auto studio = defaultRoom (sceneBarStage);
        const auto& s = scene (sceneBarStage);
        const auto materials = materialNames();

        pb::Layout layout;

        // Raum
        layout.add (pb::choiceParam ("scene", "param.scene", sceneNames(), sceneBarStage));
        layout.add (pb::choiceParam ("shape", "param.shape", { "choice.shape.rect", "choice.shape.square", "choice.shape.round" }, shapeRect));
        layout.add (pb::floatParam ("width", "param.width", 1.0f, 100.0f, studio.v[fWidth], "m", 10.0f, 2));
        layout.add (pb::floatParam ("depth", "param.depth", 1.0f, 100.0f, studio.v[fDepth], "m", 10.0f, 2));
        layout.add (pb::floatParam ("height", "param.height", 1.0f, 40.0f, studio.v[fHeight], "m", 5.0f, 2));
        layout.add (pb::choiceParam ("wall", "param.wall", materials, s.wall));
        layout.add (pb::choiceParam ("floor", "param.floor", materials, s.floor));
        layout.add (pb::choiceParam ("ceiling", "param.ceiling", materials, s.ceiling));
        layout.add (pb::percentParam ("furnish", "param.furnish", 1.0f));

        // Hörer
        layout.add (pb::percentParam ("lisx", "param.lisx", s.lisX));
        layout.add (pb::percentParam ("lisy", "param.lisy", s.lisY));
        layout.add (pb::floatParam ("lisz", "param.lisz", 0.1f, 40.0f, s.lisZ, "m", 3.0f, 2));
        layout.add (pb::floatParam ("lisdir", "param.lisdir", -180.0f, 180.0f, s.lisDir, "unit.degrees", 0.0f, 0));
        layout.add (pb::choiceParam ("mode", "param.mode",
                                     // 1.2: "Kopfhörer" heißt jetzt, was es ist: binaural, mit den Ohren eines Menschen im Raum
                                     { "choice.mode.human", "choice.mode.speakers", "choice.mode.micXY", "choice.mode.micAB", "choice.mode.micMono" }, modeHeadphones));

        // Quelle
        layout.add (pb::percentParam ("srcx", "param.srcx", s.srcX));
        layout.add (pb::percentParam ("srcy", "param.srcy", s.srcY));
        layout.add (pb::floatParam ("srcz", "param.srcz", 0.1f, 40.0f, s.srcZ, "m", 3.0f, 2));
        layout.add (pb::floatParam ("srcdir", "param.srcdir", -180.0f, 180.0f, s.srcDir, "unit.degrees", 0.0f, 0));
        layout.add (pb::choiceParam ("pattern", "param.pattern", { "choice.pattern.omni", "choice.pattern.cardioid", "choice.pattern.guitarAmp" }, patternOmni));

        // Pegel
        layout.add (levelParam ("early", "param.early"));
        layout.add (levelParam ("late", "param.late"));
        layout.add (pb::percentParam ("mix", "param.mix", 1.0f));
        layout.add (pb::dbParam ("output", "param.output", -24.0f, 24.0f, 0.0f));

        // Instanzen
        layout.add (pb::choiceParam ("group", "param.group", { "choice.group.off", "A", "B", "C", "D", "E", "F", "G", "H" }, 0));
        layout.add (pb::boolParam ("master", "param.master", false));

        // 1.1: Mischpult-Funktionen (hinten angehängt, damit bestehende Projekte und Automationen passen)
        layout.add (pb::floatParam ("predelay", "param.predelay", 0.0f, Reverb3DDsp::maxPreDelayMs, 0.0f, "ms", 60.0f, 0));
        layout.add (pb::choiceParam ("presync", "param.presync", Reverb3DDsp::syncNames(), 0));
        layout.add (mulParam ("decaymul", "param.decaymul"));
        layout.add (mulParam ("dlowmul", "param.dlowmul"));
        layout.add (mulParam ("dhighmul", "param.dhighmul"));
        layout.add (pb::hzParam ("lowcut", "param.lowcut", 20.0f, 1000.0f, 20.0f));
        layout.add (pb::hzParam ("highcut", "param.highcut", 1000.0f, 20000.0f, 20000.0f));
        layout.add (pb::dbParam ("eqlow", "param.eqlow", -12.0f, 12.0f, 0.0f));
        layout.add (pb::hzParam ("eqmidfreq", "param.eqmidfreq", 150.0f, 8000.0f, 1000.0f));
        layout.add (pb::dbParam ("eqmid", "param.eqmid", -12.0f, 12.0f, 0.0f));
        layout.add (pb::dbParam ("eqhigh", "param.eqhigh", -12.0f, 12.0f, 0.0f));
        layout.add (pb::percentParam ("ducking", "param.ducking", 0.0f));
        layout.add (pb::floatParam ("tailwidth", "param.tailwidth", 0.0f, 150.0f, 100.0f, "%", 0.0f, 0));
        layout.add (pb::percentParam ("modulation", "param.modulation", 0.25f));
        layout.add (pb::boolParam ("freeze", "param.freeze", false));
        layout.add (pb::boolParam ("mixlock", "param.mixlock", false));

        // 1.2: Spezial-Regler der Raumart (Bäume, Möbel, Autos, Etagen, Dach ...) - hinten angehängt
        layout.add (pb::percentParam ("special", "param.special", s.special));

        // 1.6: Enthallen am Eingang (kit/FhDereverb.h) - hinten angehängt
        layout.add (pb::percentParam ("dereverb", "param.dereverb", 0.0f));
        return layout;
    }

    /** Faktor ×0,5 … ×2 mit der Mitte bei ×1. */
    static std::unique_ptr<AudioParameterFloat> mulParam (const String& id, const String& name)
    {
        NormalisableRange<float> range (Reverb3DDsp::minDecayMul, Reverb3DDsp::maxDecayMul);
        range.setSkewForCentre (1.0f);
        return std::make_unique<pb::Translated<AudioParameterFloat>> (
            ParameterID { id, 1 }, name, range, 1.0f,
            AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int)
            {
                return pb::tr ("value.times", pb::i18n::current() == pb::Language::german ? String (v, 2).replaceCharacter ('.', ',') : String (v, 2));
            }));
    }

    /** Mix sperren: beim Laden eines Zustands (Preset, Projekt) bleiben Mix und die Sperre selbst, wie sie sind. */
    void setStateInformation (const void* data, int sizeInBytes) override
    {
        const bool locked = param ("mixlock") > 0.5f;
        const float mixValue = param ("mix");
        pb::Processor::setStateInformation (data, sizeInBytes);
        if (locked)
        {
            r3dui::setParameter (*this, "mix", mixValue);
            r3dui::setParameter (*this, "mixlock", 1.0f);
        }
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)

    /** Regler, die in der aktuellen Raumart nichts bewirken, sind inaktiv (der Editor blendet sie über die
        Parameter-ID ab): Form/Decke nur im Raum, Tiefe nicht bei Quadrat/Rund, Wände nur im Raum und in der
        Straßenschlucht, Abstrahlung nicht im Modus "Nur Hörer", Pre-Delay nur ohne Sync. */
    bool isControlActive (const String& id) const override
    {
        const auto room = ownRoom();
        const auto kind = scene (room.sceneId()).kind;
        if (id == "shape" || id == "ceiling") return kind == SceneKind::room;
        if (id == "depth")                    return kind != SceneKind::room || room.shape() == shapeRect;
        if (id == "wall")                     return kind == SceneKind::room || kind == SceneKind::canyon;
        if (id == "dereverb")                 return master->load() <= 0.5f;
        if (id == "pattern")                  return master->load() <= 0.5f;
        if (id == "predelay")                 return roundToInt (params.getRawParameterValue ("presync")->load()) == 0;
        return true;
    }
    // Akzent der Profi-Linie (palette.json): FH Reverb 4D
    Colour getPluginColour() const override { return pb::pro::accentFor ("Reverb 4D").dark; }

    // Werks-Presets: je Kategorie von zurückhaltend bis extrem. Jedes Preset bringt Größe, Material und
    // Standardplätze seiner Raumart mit (wie "Raumart" im Panel), danach folgen die eigenen Abweichungen.
    // Abstrahlung: 1 = Niere, 2 = Gitarrenamp. Hörer: 1 = Lautsprecher, 3 = Mikrofon AB, 4 = Mikrofon Mono.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        const auto room = [] (int sceneId, std::initializer_list<pb::Preset::Value> extra)
        {
            const auto& s = scene (sceneId);
            std::vector<pb::Preset::Value> v {
                { "scene", (float) sceneId }, { "shape", (float) s.shape }, { "width", s.width }, { "depth", s.depth },
                { "height", s.height }, { "wall", (float) s.wall }, { "floor", (float) s.floor }, { "ceiling", (float) s.ceiling },
                { "furnish", s.furnish * 100.0f }, { "special", s.special * 100.0f },
                { "lisx", s.lisX * 100.0f }, { "lisy", s.lisY * 100.0f }, { "lisz", s.lisZ }, { "lisdir", s.lisDir },
                { "srcx", s.srcX * 100.0f }, { "srcy", s.srcY * 100.0f }, { "srcz", s.srcZ }, { "srcdir", s.srcDir } };
            v.insert (v.end(), extra);   // spätere Einträge gewinnen
            return v;
        };

        return {
            { "Gesang", "Gesang im Studio",         room (sceneStudio,     { { "pattern", 1 } }) },
            { "Gesang", "Gesang im Wohnzimmer",     room (sceneLivingRoom, { { "pattern", 1 }, { "late", -3 } }) },
            { "Gesang", "Gesang im Badezimmer",     room (sceneBathroom,   { { "output", -9 } }) },
            { "Gesang", "Chor in der Kirche",       room (sceneChurch,     { { "lowcut", 120 }, { "late", -2 }, { "predelay", 15 }, { "output", 14 } }) },

            { "Drums", "Drums auf der Bar-Bühne",   room (sceneBarStage,   { { "mode", 3 }, { "output", 4 } }) },
            { "Drums", "Drums im Club",             room (sceneClub,       { { "mode", 3 }, { "lowcut", 60 }, { "output", 3 } }) },
            { "Drums", "Drums in der Garage",       room (sceneGarage,     { { "early", 2 }, { "output", -7 } }) },
            { "Drums", "Drums im Treppenhaus",      room (sceneStairwell,  { { "late", 2 }, { "mode", 3 }, { "output", -4 } }) },

            { "Gitarre", "Gitarrenamp auf der Bühne", room (sceneBarStage, { { "pattern", 2 }, { "output", 6 } }) },
            { "Gitarre", "Gitarrenamp in der Garage", room (sceneGarage,   { { "pattern", 2 }, { "mode", 4 }, { "output", -6 } }) },

            { "Draußen", "Wiese",               room (sceneMeadow,     { { "output", 14 } }) },
            { "Draußen", "Wald",                room (sceneForest,     { { "output", 14 } }) },
            { "Draußen", "Straßenschlucht", room (sceneCanyon,     { { "late", 2 }, { "output", 11 } }) },

            { "Kreativ", "Autoradio",               room (sceneCar,        { { "mode", 4 }, { "highcut", 6000 }, { "lowcut", 150 }, { "output", -2 } }) },
            { "Kreativ", "Kathedrale ohne Ende",    room (sceneChurch,     { { "decaymul", 3 }, { "modulation", 60 }, { "tailwidth", 140 }, { "late", 3 }, { "output", 9 } }) },
        };
    }
    // Editor der FH Profi-Linie (Source/RoomView.cpp, ProEditor)
    AudioProcessorEditor* createEditor() override { return r3dui::createEditor (*this, *this); }

    double getTailLengthSeconds() const override
    {
        if (param ("freeze") > 0.5f)
            return std::numeric_limits<double>::infinity();
        const double input = getProcessingSampleRate() > 0.0 ? dereverb.latencySamples() / getProcessingSampleRate() : 0.0;
        Reverb3DDsp::Settings s;
        s.room = ownRoom();
        s.decayMul = param ("decaymul");
        s.decayLowMul = param ("dlowmul");
        s.decayHighMul = param ("dhighmul");
        const auto rt = Reverb3DDsp::effectiveRt60 (s);
        const double pre = Reverb3DDsp::maxSyncedPreDelayMs / 1000.0 + input;
        return computeAcoustics (s.room).hasTail ? 1.5 + pre + (double) jmax (rt[0], rt[1], rt[2]) : 1.5 + pre;
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        dereverb.prepare (newSampleRate, numChannels, wantsDereverb());
        setDspLatency (dereverb.latencySamples());
    }

    void resetDsp() override
    {
        dereverb.reset();
        dsp.reset();
    }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        float peak = 0.0f;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            peak = jmax (peak, buffer.getMagnitude (ch, 0, buffer.getNumSamples()));
        if (peak > level.load())
            level.store (peak);

        double hostBpm = 120.0;
        bool playing = false;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
            {
                hostBpm = pos->getBpm().orFallback (120.0);
                playing = pos->getIsPlaying();
            }

        // Enthallen: der alte Hall geht raus, bevor der Klang in den Raum kommt (und in den trockenen Anteil von Mix)
        const bool overview = master->load() > 0.5f;    // "Nur Hörer" lässt den Ton unverändert durch
        dereverb.process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples(),
                          overview ? 0.0f : dereverbAmount->load(), overview || ! playing);
        setDspLatency (dereverb.latencySamples());

        Reverb3DDsp::Settings s;
        if (! link.groupRoom (s.room))      // in einer Sync-Gruppe gilt deren Raum und Hörer, sofort
            s.room = ownRoom();

        s.srcX = srcX->load();
        s.srcY = srcY->load();
        s.srcZ = srcZ->load();
        s.srcDirDeg = srcDir->load();
        s.pattern = roundToInt (pattern->load());
        s.earlyDb = early->load();
        s.lateDb = late->load();
        s.mix = mix->load();
        s.outputDb = output->load();
        s.listenerOnly = master->load() > 0.5f;

        const int sync = roundToInt (param ("presync"));
        if (sync > 0)
        {
            s.preDelayMs = Reverb3DDsp::syncedPreDelayMs (sync, hostBpm);
        }
        else
        {
            s.preDelayMs = param ("predelay");
        }
        s.decayMul = param ("decaymul");
        s.decayLowMul = param ("dlowmul");
        s.decayHighMul = param ("dhighmul");
        s.lowCutHz = param ("lowcut");
        s.highCutHz = param ("highcut");
        s.eqLowDb = param ("eqlow");
        s.eqMidHz = param ("eqmidfreq");
        s.eqMidDb = param ("eqmid");
        s.eqHighDb = param ("eqhigh");
        s.ducking = param ("ducking");
        s.width = param ("tailwidth") / 100.0f;
        s.modulation = param ("modulation");
        s.freeze = param ("freeze") > 0.5f;
        dsp.process (buffer, s);
    }

    //--- Kanalname vom Host --------------------------------------------------------
    void updateTrackProperties (const TrackProperties& properties) override
    {
        const SpinLock::ScopedLockType lock (trackLock);
        if (properties.name.has_value())
            trackName = *properties.name;
    }

    //--- RoomViewHost ----------------------------------------------------------------
    RoomLink& roomLink() override { return link; }

    String sourceName() const override
    {
        const auto own = customName();
        if (own.isNotEmpty())
            return own;

        const SpinLock::ScopedLockType lock (trackLock);
        return trackName.isNotEmpty() ? trackName : pb::tr ("label.source");
    }

    String customName() const override               { return params.state.getProperty ("sourceName").toString(); }
    void setCustomName (const String& name) override { params.state.setProperty ("sourceName", name.trim(), nullptr); }

    int sourceColour() const override
    {
        const int stored = params.state.getProperty ("sourceColour", -1);
        return stored >= 0 ? stored % RoomLink::numColours : 0;
    }

    void setSourceColour (int index) override { params.state.setProperty ("sourceColour", index, nullptr); }

    float sourceLevel() const override { return shownLevel; }

    bool showRays() const override       { return params.state.getProperty ("showRays", true); }
    void setShowRays (bool on) override  { params.state.setProperty ("showRays", on, nullptr); }

private:
    bool wantsDereverb() const   { return dereverbAmount->load() > 0.0f && master->load() <= 0.5f; }

    RoomState ownRoom() const
    {
        RoomState r;
        for (int i = 0; i < numRoomFields; ++i)
            r.v[i] = roomValues[i]->load();
        return r;
    }

    /** Raum oder Hörer hier geändert (von Hand, per Automation, beim Laden): an die Gruppe weitergeben. */
    void parameterChanged (const String& id, float newValue) override
    {
        if (adopting)
            return;     // das war die Übernahme aus der Gruppe selbst

        for (int i = 0; i < numRoomFields; ++i)
            if (id == roomParamIds[i])
            {
                link.localChange (i, newValue);
                return;
            }
    }

    /** Stand der Gruppe in die eigenen Parameter übernehmen, damit Anzeige, Host und Projekt ihn kennen. */
    void adopt (const RoomState& target)
    {
        for (int i = 0; i < numRoomFields; ++i)
        {
            auto* p = params.getParameter (roomParamIds[i]);
            const float wanted = p->convertTo0to1 (target.v[i]);
            if (std::abs (wanted - p->getValue()) < 1.0e-5f)
                continue;

            adopting = true;
            p->beginChangeGesture();
            p->setValueNotifyingHost (wanted);
            p->endChangeGesture();
            adopting = false;
        }
    }

    void timerCallback() override
    {
        // Sync-Gruppe gewechselt?
        const int wanted = roundToInt (group->load());
        if (wanted != link.group())
        {
            auto own = ownRoom();
            if (link.setGroup (wanted, own))
                adopt (own);
        }

        RoomState shared;
        if (link.groupRoom (shared))
            adopt (shared);

        // eigene Quelle für die anderen Instanzen
        // Farbe einmal wählen (die erste, die noch keine andere Instanz hat) und mit dem Projekt speichern
        if ((int) params.state.getProperty ("sourceColour", -1) < 0)
            setSourceColour (link.freeColour());

        shownLevel = jmax (level.exchange (0.0f), shownLevel * 0.8f);

        RoomLink::Source src;
        src.colour = sourceColour();
        src.pattern = roundToInt (pattern->load());
        src.listenerOnly = master->load() > 0.5f;
        src.x = srcX->load();
        src.y = srcY->load();
        src.z = srcZ->load();
        src.dirDeg = srcDir->load();
        src.level = shownLevel;
        sourceName().copyToUTF8 (src.name, sizeof (src.name) - 1);
        link.publish (src);

        // eine andere Instanz (Übersicht) hat unsere Quelle verschoben
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (link.takeMoveRequest (x, y, z))
        {
            r3dui::setParameter (*this, "srcx", x);
            r3dui::setParameter (*this, "srcy", y);
            r3dui::setParameter (*this, "srcz", z);
        }
    }

    fh::DereverbInsert dereverb;
    Reverb3DDsp dsp;
    RoomLink link;

    std::atomic<float>* roomValues[numRoomFields] {};
    std::atomic<float>* srcX = nullptr;
    std::atomic<float>* srcY = nullptr;
    std::atomic<float>* srcZ = nullptr;
    std::atomic<float>* srcDir = nullptr;
    std::atomic<float>* pattern = nullptr;
    std::atomic<float>* early = nullptr;
    std::atomic<float>* late = nullptr;
    std::atomic<float>* mix = nullptr;
    std::atomic<float>* output = nullptr;
    std::atomic<float>* group = nullptr;
    std::atomic<float>* master = nullptr;
    std::atomic<float>* dereverbAmount = nullptr;

    std::atomic<float> level { 0.0f };
    float shownLevel = 0.0f;

    mutable SpinLock trackLock;
    String trackName;

    static thread_local bool adopting;
};

thread_local bool Reverb3DProcessor::adopting = false;

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Reverb3DProcessor(); }
