#pragma once

// FH Reverb 4D - Raum-Modell: Materialien, Raumarten mit Einrichtung, Geometrie und Raumakustik (RT60).
// Reines C++ ohne JUCE: wird von DSP, Editor und Messtest gemeinsam benutzt.

#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace r3d
{
    constexpr float speedOfSound = 343.0f;   // m/s bei 20 °C
    constexpr float pi = 3.14159265358979f;

    /** Drei Frequenzbänder: tief (unter ca. 300 Hz), mitte, hoch (über ca. 3 kHz). */
    constexpr int numBands = 3;
    using Bands = std::array<float, numBands>;
    constexpr float bandSplitLowHz = 300.0f, bandSplitHighHz = 3000.0f;

    struct Vec3
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        Vec3 operator+ (Vec3 o) const { return { x + o.x, y + o.y, z + o.z }; }
        Vec3 operator- (Vec3 o) const { return { x - o.x, y - o.y, z - o.z }; }
        Vec3 operator* (float s) const { return { x * s, y * s, z * s }; }
        float dot (Vec3 o) const { return x * o.x + y * o.y + z * o.z; }
        float length() const { return std::sqrt (x * x + y * y + z * z); }
    };

    //==============================================================================
    enum Shape { shapeRect = 0, shapeSquare, shapeRound, numShapes };

    enum Material
    {
        matConcrete = 0, matBrick, matPlaster, matWood, matParquet, matGlass, matTiles,
        matCarpet, matCurtain, matFoam, matGrass, numMaterials
    };

    struct MaterialInfo
    {
        const char* name;       // Wörterbuch-Schlüssel ("material.concrete")
        Bands absorption;       // Absorptionsgrad je Band (0..1)
        uint32_t colour;        // ARGB für die Ansicht
    };

    const MaterialInfo& material (int index);

    //==============================================================================
    enum SceneId
    {
        sceneStudio = 0, sceneBarStage, sceneLivingRoom, sceneChurch, sceneClub, sceneStairwell,
        sceneBathroom, sceneCar, sceneGarage, sceneMeadow, sceneCanyon, sceneForest,
        sceneCarPark, sceneAuditorium, sceneConcertHall,     // 1.5: hinten angehängt (gespeicherte Projekte merken sich die Nummer)
        numScenes
    };

    enum class SceneKind { room, meadow, canyon, forest };

    enum class ItemKind
    {
        couch, armchair, desk, console, speaker, bassTrap, panel, rack, keyboard, rug, table, tableRound, stool,
        bar, stage, curtain, sideboard, shelf, plant, pew, altar, pillar, djBooth, stairs, bathtub, sink, toilet,
        carSeat, carBench, dashboard, car, workbench, tyres, tree, bush,
        person, hayBale, door, stairBlock, landing,     // 1.2: Spezial-Regler der Raumarten
        concretePillar, bayLines, opening,              // 1.5: Parkhaus
        podium, seatRow, audience, riser, screen, lectern, balcony, organ, orchestraSeat     // 1.5: Auditorium, Orchesterhalle
    };

    /** Einrichtungsgegenstand einer Raumart. Lage als Anteil der Raumfläche, Größe in Metern (bei der
        Standardgröße der Raumart; wächst und schrumpft mit dem Raum). */
    struct Item
    {
        ItemKind kind;
        float cx, cy;           // Mitte, 0..1 von Breite/Tiefe
        float w, d, h;          // Meter
        float z0;               // Unterkante über dem Boden, Meter
        Bands absorption;       // Absorptionsgrad der Oberfläche
        float solidity;         // 0 = verdeckt nichts (Teppich), 1 = massiv (schluckt Schall, der hindurch müsste)
        int rank = 0;           // 0 = immer da; sonst erst da, wenn der Spezial-Regler mindestens so viele zeigt
    };

    struct SceneInfo
    {
        const char* name;
        SceneKind kind;
        float width, depth, height;      // Standardgröße in Metern
        int shape, wall, floor, ceiling;
        float furnish;
        float srcX, srcY, srcZ, srcDir;  // Standardplätze: X/Y 0..1, Höhe in Metern, Richtung in Grad
        float lisX, lisY, lisZ, lisDir;
        const Item* items;
        int numItems;
        const char* specialName;         // Spezial-Regler der Raumart: Wörterbuch-Schlüssel ("special.trees")
        int specialMax;                  // Zahl der Stufen (0 = stufenlos)
        float special;                   // Standardwert 0..1
    };

    const SceneInfo& scene (int index);

    //==============================================================================
    enum ListenerMode { modeHeadphones = 0, modeSpeakers, modeMicXY, modeMicAB, modeMicMono, numListenerModes };
    enum Pattern { patternOmni = 0, patternCardioid, patternGuitarAmp, numPatterns };

    /** Alles, was eine Sync-Gruppe teilt: Raum und Hörer. Reihenfolge = Reihenfolge im Shared Memory. */
    enum RoomField
    {
        fScene = 0, fShape, fWidth, fDepth, fHeight, fWall, fFloor, fCeiling, fFurnish,
        fLisX, fLisY, fLisZ, fLisDir, fLisMode,
        fSpecial,       // 1.2: Spezial-Regler der Raumart (hinten angehängt; im Shared Memory war der Platz reserviert)
        numRoomFields
    };

    struct RoomState
    {
        float v[numRoomFields] = { 0.0f, 0.0f, 5.5f, 7.0f, 2.8f, 2.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.36f, 1.2f, 0.0f, 0.0f, 1.0f };

        int sceneId() const   { return clampInt ((int) std::lround (v[fScene]), 0, numScenes - 1); }
        int shape() const     { return clampInt ((int) std::lround (v[fShape]), 0, numShapes - 1); }
        int mode() const      { return clampInt ((int) std::lround (v[fLisMode]), 0, numListenerModes - 1); }
        int wall() const      { return clampInt ((int) std::lround (v[fWall]), 0, numMaterials - 1); }
        int floor() const     { return clampInt ((int) std::lround (v[fFloor]), 0, numMaterials - 1); }
        int ceiling() const   { return clampInt ((int) std::lround (v[fCeiling]), 0, numMaterials - 1); }

        static int clampInt (int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }
    };

    /** Raumzustand einer Raumart mit ihren Standardwerten (Größe, Form, Material, Hörerplatz). */
    RoomState defaultRoom (int sceneId);

    //==============================================================================
    // Spezial-Regler: jede Raumart hat einen eigenen Regler, der die Szene sichtbar und hörbar ändert
    // (Wald: Bäume, Bar/Club: Möbel, Straßenschlucht: Autos, Garage: Auto, Treppenhaus: Etagen, Kirche: Dach ...).

    /** Zahl, die der Regler gerade zeigt (Bäume, Möbel, Autos, Etagen; beim Kirchendach die Dachform). */
    int specialCount (const RoomState&);

    /** Anzeige des Reglers als Wörterbuch-Schlüssel mit Zahl für {0}: "value.trees" + 14 -> "14 trees" / "14 Bäume".
        Das Raum-Modell kennt keine Sprache; übersetzt wird in der Oberfläche (Source/Strings.cpp). */
    struct SpecialValue { const char* key; int count; };
    SpecialValue specialValue (const RoomState&);

    /** Dach der Kirche (Spezial-Regler): Gewölbe (oval), Satteldach (eckig) oder flach. */
    enum Roof { roofVault = 0, roofGable, roofFlat, numRoofs };

    //==============================================================================
    /** Wirksame Maße: bei Quadrat und Rund zählt die Breite auch als Tiefe. */
    struct Geometry
    {
        SceneKind kind = SceneKind::room;
        bool round = false;
        float W = 5.0f, D = 5.0f, H = 2.5f;
        int roof = roofFlat;                 // nur die Kirche hat ein geformtes Dach; H ist dann die Firsthöhe
        // ansteigende Reihen (Auditorium): der Mittelgang steigt von tierFront nach vorn (kleineres Y) an
        int tiers = 0;
        float tierFront = 0.0f, tierPitch = 1.0f, tierStep = 0.0f;
        static constexpr float eaves = 0.6f; // Wandhöhe unter Gewölbe und Satteldach als Anteil von H

        /** Höhe der Decke über der Stelle x (quer zum Raum): flach überall H, sonst zu den Wänden hin niedriger. */
        float ceilingAt (float x) const;

        /** Platz in Meter: X/Y als Anteil (0..1) von Breite/Tiefe, Höhe in Metern; mit Abstand zu Wänden,
            im runden Raum in den Kreis geholt. */
        Vec3 place (float nx, float ny, float zMetres) const;
    };

    Geometry geometryOf (const RoomState&);

    /** Treppenhaus mit geraden Läufen: je Etage zwei Läufe nebeneinander mit Wendepodest dazwischen.
        Lauf A führt vom Etagenpodest (an der Rückwand, dort ist die Tür) nach vorn zum Zwischenpodest, Lauf B
        daneben zurück zum Etagenpodest der nächsten Etage. Die Stufen haben feste Maße (18 cm hoch); wird der
        Raum höher, kommen Stufen dazu - bis eine weitere Etage hineinpasst. Es gibt nur so viele Etagen, wie
        in die Raumhöhe passen (mindestens 2,30 m je Etage), und die Treppe endet am obersten Podest. */
    struct Stairs
    {
        static constexpr float rise = 0.18f;         // Stufenhöhe in Metern
        static constexpr float minStorey = 2.3f;     // so viel Höhe braucht eine Etage mindestens

        int floors = 1;                 // gezeigte Etagen
        int stepsPerFlight = 8;         // Stufen je Lauf (zwei Läufe je Etage)
        float storey = 2.88f;           // Geschosshöhe = 2 x Stufen x 18 cm
        float tread = 0.27f;            // Stufentiefe (nur in sehr kurzen Räumen kleiner)
        float flightWidth = 1.0f, gap = 0.1f, landingDepth = 1.1f;
        float x0 = 0.0f;                // linke Kante des Treppenkerns
        float yBack = 5.0f;             // Rückwand mit den Türen
        float yFloor = 4.0f;            // Kante der Etagenpodeste zur Treppe hin
        float yTurn = 2.0f;             // Kante der Zwischenpodeste zur Treppe hin

        int numSteps() const         { return 2 * stepsPerFlight * (floors - 1); }
        int numFlights() const       { return 2 * (floors - 1); }
        float coreWidth() const      { return 2.0f * flightWidth + gap; }
        float floorLevel (int k) const { return (float) k * storey; }
    };

    /** wantedFloors = Wunsch des Reglers; Stairs::floors sagt, wie viele in die Höhe passen. */
    Stairs stairsOf (const Geometry&, int wantedFloors);

    /** Gegenstand in Metern im Raum (Quader). */
    struct PlacedItem
    {
        ItemKind kind;
        Vec3 lo, hi;
        Bands absorption;
        float solidity;
    };

    // Sitzreihen (Auditorium, Orchesterhalle): feste Sitzbreite; ein Reihenstück reicht vom Mittelgang zur Seite,
    // nach je 12 Plätzen bleibt ein Platz als Seitengang frei. i zählt vom Mittelgang aus.
    constexpr float seatPitch = 0.95f;
    constexpr bool isSideAisle (int i) { return i % 13 == 12; }

    constexpr int maxItems = 680;     // das größte Parkhaus (100 x 100 m) braucht am meisten
    int placeItems (const RoomState&, PlacedItem* out);

    /** Länge des Stücks der Strecke a-b, das durch den Quader läuft (Meter). */
    float chordThroughBox (Vec3 a, Vec3 b, Vec3 lo, Vec3 hi);

    /** Dämpfung je Band für eine Strecke durch die Einrichtung (1 = frei). */
    Bands occlusion (Vec3 a, Vec3 b, const PlacedItem* items, int numItems, float furnish);

    //==============================================================================
    struct Acoustics
    {
        float volume = 0.0f, surface = 0.0f, meanFreePath = 1.0f;
        Bands absorptionArea { 1.0f, 1.0f, 1.0f };   // äquivalente Absorptionsfläche A (m²), nach Eyring, mit Luft
        Bands rt60 { 0.3f, 0.3f, 0.3f };             // Sekunden
        Bands tailEnergy { 0.0f, 0.0f, 0.0f };       // Energie der Hallfahne relativ zum Direktschall in 1 m
        bool hasTail = false;
    };

    Acoustics computeAcoustics (const RoomState&, const PlacedItem* items, int numItems);
    Acoustics computeAcoustics (const RoomState&);

    /** Luftdämpfung als Amplitudenfaktor je Band über die Strecke in Metern. */
    Bands airGain (float metres);

    /** Abstrahlung der Quelle je Band; cosAngle = Kosinus des Winkels zur Blickrichtung der Quelle. */
    Bands directivity (int pattern, float cosAngle);

    /** Abgestrahlte Leistung je Band relativ zur Kugel (bei gleichem Pegel auf der Achse). */
    Bands radiatedPower (int pattern);
}
