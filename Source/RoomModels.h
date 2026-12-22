#pragma once

// FH Reverb 4D - Low-Poly-Modelle der Einrichtung für die 3D-Ansicht.
// Jeder Gegenstand wird aus wenigen ebenen Flächen gebaut (Quader, Prismen, Kegel); die Ansicht sortiert
// und schattiert sie. Bewusst kantig: wenige Flächen, klare Formen.

#include <juce_gui_basics/juce_gui_basics.h>
#include <vector>
#include "Scene.h"

namespace r3dui
{
    /** Farben der Einrichtung (in beiden Themes gleich: der Raum ist ein Bild, kein Bedienelement). */
    namespace col
    {
        const juce::Colour wood (0xffab7b4e), woodLight (0xffc79b6b), woodDark (0xff7a5533);
        const juce::Colour fabric (0xff4b6a8c), fabricDark (0xff395270), cushion (0xff6787ab);
        const juce::Colour metal (0xff8b929c), dark (0xff2a2d33), darker (0xff1b1d21);
        const juce::Colour foam (0xff3b3e46), foamLight (0xff565a65);
        const juce::Colour porcelain (0xfff1f4f6), water (0xffbfe3ee);
        const juce::Colour leaf (0xff4f9a54), leafDark (0xff37753f), bark (0xff6d4c33);
        const juce::Colour stone (0xffbcb6a8), stoneDark (0xff9a9486);
        const juce::Colour curtain (0xff9c3f4c), curtainDark (0xff7d2f3b);
        const juce::Colour rug (0xff7d4f6f), rugLight (0xffa9809c);
        const juce::Colour car (0xff7f8fa6), carGlass (0xff26323f);
        const juce::Colour gold (0xffd9b65a), straw (0xffd9b860), strawDark (0xffb8963f);
        const juce::Colour concrete (0xffa3a7ac), sky (0xffa9cbe6);
        const juce::Colour skin (0xffe2b999), terracotta (0xffb5683f);
    }

    /** Eine ebene Fläche (3 bis 8 Ecken) mit Außen-Normale. */
    struct Face
    {
        r3d::Vec3 v[8];
        int n = 0;
        r3d::Vec3 normal;
        juce::Colour colour;
        bool twoSided = false;   // von beiden Seiten sichtbar (Geländer)
    };

    /** Ein Körper: wird als Ganzes nach Entfernung sortiert, seine Flächen untereinander ebenso. */
    struct Mesh
    {
        std::vector<Face> faces;
        r3d::Vec3 lo { 1.0e9f, 1.0e9f, 1.0e9f }, hi { -1.0e9f, -1.0e9f, -1.0e9f };
        bool flat = false;       // liegt auf dem Boden (Teppich): zuerst zeichnen
        float sortZ = -1.0f;     // Höhe, nach der beim Zeichnen sortiert wird (< 0: Unterkante)
        bool fades = true;       // darf durchscheinend werden, wenn es hoch ist und vor dem Raum steht
    };

    /** Wohin die Rückseite eines Möbels zeigt: 0 = hinten (+Y), 1 = vorn, 2 = links, 3 = rechts - zur nächsten Wand. */
    int facingOf (const r3d::PlacedItem&, const r3d::Geometry&);

    /** Grundfarbe eines Gegenstands (Seitenansicht, einfache Körper). */
    juce::Colour itemColour (r3d::ItemKind);

    /** Modell eines Gegenstands; index unterscheidet gleiche Gegenstände (Baumarten, Autofarben). */
    void buildItemMeshes (const r3d::PlacedItem&, const r3d::Geometry&, int index, std::vector<Mesh>& out);

    /** Treppenhaus: gerade Läufe, jede Stufe einzeln, Handläufe und Geländer. */
    void buildStairMeshes (const r3d::Stairs&, std::vector<Mesh>& out);
}
