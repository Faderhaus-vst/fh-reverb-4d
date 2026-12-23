// Rendert den Editor für jede Raumart in ein PNG (Draufsicht und 3D) - zur Prüfung der Bilder ohne DAW.
// Nicht Teil des ausgelieferten Plugins.
//
//   PbReverb3DScenes.exe <ordner> [light|dark]

#include <juce_audio_processors/juce_audio_processors.h>
#include "DesignSystem.h"
#include "RoomView.h"
#include <cstdlib>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
    void setParam (juce::AudioProcessor& processor, const juce::String& id, float value)
    {
        for (auto* p : processor.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
                if (ranged->paramID == id)
                    ranged->setValueNotifyingHost (ranged->convertTo0to1 (value));
    }

    void render (juce::AudioProcessor& processor, const juce::File& target, bool perspective, bool hallPage = false)
    {
        // Ansicht und Reiter wählt der Editor beim Öffnen (PB_DEMO_VIEW=3d / reverb, siehe RoomView.h)
        juce::String view;
        if (perspective) view << "3d ";
        if (hallPage)    view << "reverb";
       #ifdef _WIN32
        _putenv_s ("PB_DEMO_VIEW", view.isEmpty() ? "top" : view.toRawUTF8());
       #else
        setenv ("PB_DEMO_VIEW", view.isEmpty() ? "top" : view.toRawUTF8(), 1);
       #endif
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
        if (editor == nullptr)
            return;

        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.5f);
        target.deleteFile();
        {
            juce::FileOutputStream out (target);
            juce::PNGImageFormat().writeImageToStream (image, out);
        }
        processor.editorBeingDeleted (editor.get());
        std::printf ("%s\n", target.getFullPathName().toRawUTF8());
    }
}

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("Aufruf: PbReverb3DScenes <ordner> [light|dark]\n");
        return 2;
    }

    juce::ScopedJuceInitialiser_GUI gui;
    if (argc > 2)
        ds::Theme::get().setMode (ds::Theme::modeFromString (argv[2]));

    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1]));
    folder.createDirectory();

    std::unique_ptr<juce::AudioProcessor> processor (createPluginFilter());
    processor->setPlayConfigDetails (2, 2, 48000.0, 512);
    processor->prepareToPlay (48000.0, 512);

    for (int id = 0; id < r3d::numScenes; ++id)
    {
        const auto room = r3d::defaultRoom (id);
        const auto& s = r3d::scene (id);
        for (int field = 0; field < r3d::numRoomFields; ++field)
            setParam (*processor, roomParamIds[field], room.v[field]);
        setParam (*processor, "srcx", s.srcX);
        setParam (*processor, "srcy", s.srcY);
        setParam (*processor, "srcz", s.srcZ);
        setParam (*processor, "srcdir", s.srcDir);
        setParam (*processor, "pattern", (float) (id % r3d::numPatterns));
        setParam (*processor, "mode", (float) (id % r3d::numListenerModes));

        const auto name = juce::String (id + 1).paddedLeft ('0', 2);
        render (*processor, folder.getChildFile (name + "-oben.png"), false);
        render (*processor, folder.getChildFile (name + "-3d.png"), true);
    }

    // runder Raum
    const auto room = r3d::defaultRoom (r3d::sceneLivingRoom);
    for (int field = 0; field < r3d::numRoomFields; ++field)
        setParam (*processor, roomParamIds[field], room.v[field]);
    setParam (*processor, "shape", (float) r3d::shapeRound);
    setParam (*processor, "mode", 0.0f);
    render (*processor, folder.getChildFile ("99-rund-oben.png"), false);
    render (*processor, folder.getChildFile ("99-rund-3d.png"), true);

    // Spezial-Regler (1.2): dieselbe Raumart mit anderem Regler - Dachformen, Etagen, Bäume, Autos, Möbel
    const auto special = [&] (int id, float value, const char* file, bool perspective)
    {
        const auto r = r3d::defaultRoom (id);
        const auto& s = r3d::scene (id);
        for (int field = 0; field < r3d::numRoomFields; ++field)
            setParam (*processor, roomParamIds[field], r.v[field]);
        setParam (*processor, "special", value);
        setParam (*processor, "srcx", s.srcX);
        setParam (*processor, "srcy", s.srcY);
        setParam (*processor, "srcz", s.srcZ);
        setParam (*processor, "mode", 0.0f);
        render (*processor, folder.getChildFile (file), perspective);
    };
    special (r3d::sceneChurch, 0.5f, "16-kirche-satteldach-3d.png", true);
    special (r3d::sceneChurch, 1.0f, "16-kirche-flach-3d.png", true);
    special (r3d::sceneStairwell, 1.0f, "16-treppenhaus-10-etagen-3d.png", true);
    special (r3d::sceneStairwell, 0.0f, "16-treppenhaus-1-etage-oben.png", false);
    special (r3d::sceneForest, 1.0f, "17-wald-24-baeume-3d.png", true);
    special (r3d::sceneForest, 0.2f, "17-wald-5-baeume-oben.png", false);
    special (r3d::sceneCanyon, 1.0f, "18-strasse-10-autos-3d.png", true);
    special (r3d::sceneGarage, 0.0f, "19-garage-ohne-auto-3d.png", true);
    special (r3d::sceneBarStage, 1.0f, "20-bar-voll-3d.png", true);
    special (r3d::sceneBarStage, 0.0f, "20-bar-leer-oben.png", false);
    special (r3d::sceneCar, 1.0f, "21-auto-4-mitfahrer-3d.png", true);
    special (r3d::sceneMeadow, 1.0f, "22-wiese-heuballen-3d.png", true);

    // 1.5: Parkhaus, Auditorium, Orchesterhalle - leer und voll
    special (r3d::sceneCarPark, 0.0f, "23-parkhaus-leer-3d.png", true);
    special (r3d::sceneCarPark, 1.0f, "23-parkhaus-voll-3d.png", true);
    const auto carPark = [&] (float w, float d, int shape, const char* file, bool perspective)
    {
        special (r3d::sceneCarPark, 0.7f, file, perspective);
        setParam (*processor, "width", w);
        setParam (*processor, "depth", d);
        setParam (*processor, "shape", (float) shape);
        render (*processor, folder.getChildFile (file), perspective);
        setParam (*processor, "shape", 0.0f);
    };
    carPark (16.0f, 17.0f, 0, "23-parkhaus-klein-3d.png", true);
    carPark (64.0f, 68.0f, 0, "23-parkhaus-gross-3d.png", true);
    carPark (64.0f, 68.0f, 0, "23-parkhaus-gross-oben.png", false);
    carPark (100.0f, 100.0f, 0, "23-parkhaus-riesig-3d.png", true);
    carPark (40.0f, 40.0f, 2, "23-parkhaus-rund-3d.png", true);
    special (r3d::sceneAuditorium, 0.0f, "24-auditorium-leer-3d.png", true);
    special (r3d::sceneAuditorium, 1.0f, "24-auditorium-voll-3d.png", true);
    special (r3d::sceneConcertHall, 0.0f, "25-orchesterhalle-leer-3d.png", true);
    special (r3d::sceneConcertHall, 1.0f, "25-orchesterhalle-voll-3d.png", true);

    // Säle in anderen Größen (Regler wie im Standard)
    const auto hall = [&] (int id, float w, float d, float h, int shape, const char* file, bool perspective)
    {
        special (id, 0.75f, file, perspective);
        setParam (*processor, "width", w);
        setParam (*processor, "depth", d);
        setParam (*processor, "height", h);
        setParam (*processor, "shape", (float) shape);
        render (*processor, folder.getChildFile (file), perspective);
        setParam (*processor, "shape", 0.0f);
    };
    hall (r3d::sceneAuditorium, 9.0f, 10.0f, 5.0f, 0, "26-auditorium-klein-3d.png", true);
    hall (r3d::sceneAuditorium, 36.0f, 40.0f, 14.0f, 0, "26-auditorium-gross-3d.png", true);
    hall (r3d::sceneAuditorium, 36.0f, 40.0f, 14.0f, 0, "26-auditorium-gross-oben.png", false);
    hall (r3d::sceneAuditorium, 100.0f, 100.0f, 25.0f, 0, "26-auditorium-riesig-3d.png", true);
    hall (r3d::sceneAuditorium, 26.0f, 26.0f, 9.0f, 2, "26-auditorium-rund-3d.png", true);
    hall (r3d::sceneConcertHall, 11.0f, 22.0f, 9.0f, 0, "27-orchesterhalle-klein-3d.png", true);
    hall (r3d::sceneConcertHall, 38.0f, 66.0f, 25.0f, 0, "27-orchesterhalle-gross-3d.png", true);
    hall (r3d::sceneConcertHall, 38.0f, 66.0f, 25.0f, 0, "27-orchesterhalle-gross-oben.png", false);
    hall (r3d::sceneConcertHall, 100.0f, 100.0f, 30.0f, 0, "27-orchesterhalle-riesig-3d.png", true);
    hall (r3d::sceneConcertHall, 34.0f, 34.0f, 17.0f, 2, "27-orchesterhalle-rund-3d.png", true);

    // Seite "Hall" (1.1) mit einigen Einstellungen und Freeze an
    setParam (*processor, "predelay", 35.0f);
    setParam (*processor, "decaymul", 1.4f);
    setParam (*processor, "lowcut", 120.0f);
    setParam (*processor, "eqhigh", -3.0f);
    setParam (*processor, "ducking", 0.3f);
    setParam (*processor, "freeze", 1.0f);
    setParam (*processor, "mixlock", 1.0f);
    render (*processor, folder.getChildFile ("99-hall.png"), false, true);

    processor->releaseResources();
    processor = nullptr;
    return 0;
}
