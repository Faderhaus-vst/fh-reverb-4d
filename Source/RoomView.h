#pragma once

#include "PbPlugin.h"
#include "Reverb3DDsp.h"
#include "RoomLink.h"

/** Parameter-IDs von Raum und Hörer, in der Reihenfolge von r3d::RoomField (das teilt eine Sync-Gruppe). */
inline const char* const roomParamIds[r3d::numRoomFields] = {
    "scene", "shape", "width", "depth", "height", "wall", "floor", "ceiling", "furnish",
    "lisx", "lisy", "lisz", "lisdir", "mode", "special"
};

/** Was die Ansicht vom Processor braucht. */
struct RoomViewHost
{
    virtual ~RoomViewHost() = default;

    virtual r3d::RoomLink& roomLink() = 0;

    /** Angezeigter Name der Quelle: selbst vergeben, sonst der Kanalname vom Host, sonst "Quelle". */
    virtual juce::String sourceName() const = 0;
    virtual juce::String customName() const = 0;
    virtual void setCustomName (const juce::String&) = 0;

    virtual int sourceColour() const = 0;
    virtual void setSourceColour (int) = 0;

    /** Eingangspegel 0..1 für das Leuchten der Quelle. */
    virtual float sourceLevel() const = 0;

    virtual bool showRays() const = 0;
    virtual void setShowRays (bool) = 0;
};

namespace r3dui
{
    /** Farben, an denen man die Instanzen auseinanderhält. */
    juce::Colour instanceColour (int index);

    /** Parameter setzen wie von Hand: Wert wie angezeigt (Meter, Grad, 0..1, Index). */
    void setParameter (pb::Processor&, const juce::String& id, float value, bool withGesture = true);

    /** Editor der FH Profi-Linie: Draufsicht/3D, Seitenansicht, Box mit den Reitern Room / Reverb, Konsole.
        Editor-Bild: PB_DEMO_VIEW=3d und/oder reverb. */
    juce::AudioProcessorEditor* createEditor (pb::Processor&, RoomViewHost&);
}
