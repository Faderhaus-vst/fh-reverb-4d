#include "Scene.h"
#include <algorithm>

namespace r3d
{
    //==============================================================================
    // Materialien: Absorptionsgrade aus üblichen Tabellen der Raumakustik, je Band gemittelt
    // (tief = 125/250 Hz, mitte = 500/1000 Hz, hoch = 2000/4000 Hz).
    const MaterialInfo& material (int index)
    {
        static const MaterialInfo table[numMaterials] = {
            { "material.concrete", { 0.02f, 0.03f, 0.04f }, 0xff8d9299 },
            { "material.brick",    { 0.03f, 0.04f, 0.06f }, 0xffb0664f },
            { "material.plaster",  { 0.14f, 0.06f, 0.08f }, 0xffd9d4c8 },
            { "material.wood",     { 0.25f, 0.13f, 0.10f }, 0xffb98a56 },
            { "material.parquet",  { 0.05f, 0.07f, 0.07f }, 0xffc49a66 },
            { "material.glass",    { 0.12f, 0.04f, 0.02f }, 0xff9fd0de },
            { "material.tiles",    { 0.01f, 0.01f, 0.02f }, 0xffdfe7ea },
            { "material.carpet",   { 0.05f, 0.25f, 0.62f }, 0xff8a5a7a },
            { "material.curtain",  { 0.25f, 0.63f, 0.68f }, 0xff9c3f4c },
            { "material.foam",     { 0.16f, 0.75f, 0.92f }, 0xff4b4f58 },
            { "material.grass",    { 0.18f, 0.65f, 0.95f }, 0xff6fa858 },
        };
        return table[RoomState::clampInt (index, 0, numMaterials - 1)];
    }

    //==============================================================================
    // Einrichtung der Raumarten
    namespace
    {
        constexpr Bands hard        { 0.04f, 0.05f, 0.06f };
        constexpr Bands wood        { 0.18f, 0.12f, 0.10f };
        constexpr Bands upholstered { 0.35f, 0.70f, 0.80f };
        constexpr Bands absorber    { 0.45f, 0.90f, 0.95f };
        constexpr Bands bassTrapAbs { 0.85f, 0.80f, 0.70f };
        constexpr Bands carpet      { 0.05f, 0.25f, 0.62f };
        constexpr Bands fabric      { 0.25f, 0.63f, 0.68f };
        constexpr Bands foliage     { 0.08f, 0.25f, 0.55f };
        constexpr Bands bark        { 0.10f, 0.20f, 0.35f };

        using K = ItemKind;

        // Letzte Zahl = Rang: 0 = immer da, sonst erscheint der Gegenstand, sobald der Spezial-Regler der Raumart
        // mindestens so viele zeigt (Studio: Akustikmodule, Bar/Club/Wohnzimmer: Möbel, Wald: Bäume ...).
        const Item studioItems[] = {
            { K::rug,      0.50f, 0.45f, 2.6f, 3.0f, 0.02f, 0.0f, carpet, 0.0f },
            { K::console,  0.50f, 0.80f, 2.2f, 0.95f, 0.85f, 0.0f, wood, 0.6f },
            { K::speaker,  0.27f, 0.91f, 0.36f, 0.42f, 1.45f, 0.0f, hard, 0.8f },
            { K::speaker,  0.73f, 0.91f, 0.36f, 0.42f, 1.45f, 0.0f, hard, 0.8f },
            { K::couch,    0.50f, 0.075f, 2.3f, 0.95f, 0.8f, 0.0f, upholstered, 1.0f },
            { K::bassTrap, 0.055f, 0.955f, 0.6f, 0.6f, 2.8f, 0.0f, bassTrapAbs, 1.0f, 1 },
            { K::bassTrap, 0.945f, 0.955f, 0.6f, 0.6f, 2.8f, 0.0f, bassTrapAbs, 1.0f, 2 },
            { K::panel,    0.012f, 0.62f, 0.12f, 1.9f, 1.3f, 0.7f, absorber, 0.0f, 3 },
            { K::panel,    0.988f, 0.62f, 0.12f, 1.9f, 1.3f, 0.7f, absorber, 0.0f, 4 },
            { K::panel,    0.50f, 0.99f, 2.4f, 0.14f, 1.3f, 0.9f, absorber, 0.0f, 5 },
            { K::bassTrap, 0.055f, 0.045f, 0.6f, 0.6f, 2.8f, 0.0f, bassTrapAbs, 1.0f, 6 },
            { K::bassTrap, 0.945f, 0.045f, 0.6f, 0.6f, 2.8f, 0.0f, bassTrapAbs, 1.0f, 7 },
            { K::panel,    0.012f, 0.30f, 0.12f, 1.3f, 1.3f, 0.7f, absorber, 0.0f, 8 },
            { K::panel,    0.988f, 0.30f, 0.12f, 1.3f, 1.3f, 0.7f, absorber, 0.0f, 9 },
            { K::rack,     0.90f, 0.47f, 0.6f, 0.9f, 1.1f, 0.0f, hard, 0.9f },
            { K::keyboard, 0.11f, 0.46f, 0.5f, 1.4f, 0.95f, 0.0f, hard, 0.4f },
        };

        const Item barItems[] = {
            { K::stage,      0.50f, 0.875f, 6.2f, 2.8f, 0.4f, 0.0f, wood, 0.0f },
            { K::curtain,    0.50f, 0.99f, 6.4f, 0.18f, 3.0f, 0.0f, fabric, 0.0f },
            { K::speaker,    0.12f, 0.80f, 0.5f, 0.5f, 1.9f, 0.0f, hard, 0.8f },
            { K::speaker,    0.88f, 0.80f, 0.5f, 0.5f, 1.9f, 0.0f, hard, 0.8f },
            { K::bar,        0.92f, 0.30f, 0.75f, 4.4f, 1.1f, 0.0f, wood, 0.9f },
            { K::stool,      0.82f, 0.17f, 0.36f, 0.36f, 0.75f, 0.0f, wood, 0.3f, 1 },
            { K::tableRound, 0.28f, 0.52f, 1.0f, 1.0f, 0.75f, 0.0f, wood, 0.4f, 2 },
            { K::stool,      0.82f, 0.28f, 0.36f, 0.36f, 0.75f, 0.0f, wood, 0.3f, 3 },
            { K::tableRound, 0.50f, 0.30f, 1.0f, 1.0f, 0.75f, 0.0f, wood, 0.4f, 4 },
            { K::stool,      0.82f, 0.39f, 0.36f, 0.36f, 0.75f, 0.0f, wood, 0.3f, 5 },
            { K::tableRound, 0.22f, 0.18f, 1.0f, 1.0f, 0.75f, 0.0f, wood, 0.4f, 6 },
            { K::couch,      0.035f, 0.40f, 0.8f, 2.4f, 0.8f, 0.0f, upholstered, 1.0f, 7 },
            { K::tableRound, 0.64f, 0.56f, 1.0f, 1.0f, 0.75f, 0.0f, wood, 0.4f, 8 },
            { K::tableRound, 0.36f, 0.68f, 1.0f, 1.0f, 0.75f, 0.0f, wood, 0.4f, 9 },
            { K::stool,      0.82f, 0.50f, 0.36f, 0.36f, 0.75f, 0.0f, wood, 0.3f, 10 },
            { K::tableRound, 0.64f, 0.12f, 1.0f, 1.0f, 0.75f, 0.0f, wood, 0.4f, 11 },
            { K::couch,      0.035f, 0.14f, 0.8f, 2.0f, 0.8f, 0.0f, upholstered, 1.0f, 12 },
        };

        const Item livingItems[] = {
            { K::rug,       0.50f, 0.42f, 2.5f, 1.8f, 0.02f, 0.0f, carpet, 0.0f, 5 },
            { K::couch,     0.50f, 0.115f, 2.2f, 0.95f, 0.8f, 0.0f, upholstered, 1.0f, 1 },
            { K::armchair,  0.12f, 0.42f, 0.9f, 0.9f, 0.8f, 0.0f, upholstered, 1.0f, 3 },
            { K::table,     0.50f, 0.42f, 1.1f, 0.6f, 0.45f, 0.0f, wood, 0.4f, 2 },
            { K::sideboard, 0.50f, 0.945f, 1.9f, 0.45f, 0.55f, 0.0f, wood, 0.8f, 4 },
            { K::shelf,     0.955f, 0.60f, 0.4f, 1.7f, 2.0f, 0.0f, wood, 1.0f, 6 },
            { K::plant,     0.07f, 0.92f, 0.55f, 0.55f, 1.4f, 0.0f, foliage, 0.3f, 7 },
            { K::curtain,   0.015f, 0.72f, 0.14f, 1.7f, 2.3f, 0.1f, fabric, 0.0f, 8 },
            { K::armchair,  0.88f, 0.26f, 0.9f, 0.9f, 0.8f, 0.0f, upholstered, 1.0f, 9 },
            { K::plant,     0.93f, 0.07f, 0.55f, 0.55f, 1.4f, 0.0f, foliage, 0.3f, 10 },
        };

        const Item churchItems[] = {
            { K::pew, 0.30f, 0.14f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f }, { K::pew, 0.70f, 0.14f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f },
            { K::pew, 0.30f, 0.23f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f }, { K::pew, 0.70f, 0.23f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f },
            { K::pew, 0.30f, 0.32f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f }, { K::pew, 0.70f, 0.32f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f },
            { K::pew, 0.30f, 0.41f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f }, { K::pew, 0.70f, 0.41f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f },
            { K::pew, 0.30f, 0.50f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f }, { K::pew, 0.70f, 0.50f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f },
            { K::pew, 0.30f, 0.59f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f }, { K::pew, 0.70f, 0.59f, 5.6f, 1.0f, 0.95f, 0.0f, wood, 0.7f },
            { K::altar,  0.50f, 0.90f, 2.6f, 1.2f, 1.0f, 0.0f, hard, 1.0f },
            { K::rug,    0.50f, 0.86f, 5.0f, 5.0f, 0.02f, 0.0f, carpet, 0.0f },
            { K::pillar, 0.085f, 0.16f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f }, { K::pillar, 0.915f, 0.16f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f },
            { K::pillar, 0.085f, 0.37f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f }, { K::pillar, 0.915f, 0.37f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f },
            { K::pillar, 0.085f, 0.58f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f }, { K::pillar, 0.915f, 0.58f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f },
            { K::pillar, 0.085f, 0.79f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f }, { K::pillar, 0.915f, 0.79f, 1.0f, 1.0f, 16.0f, 0.0f, hard, 1.0f },
        };

        const Item clubItems[] = {
            { K::djBooth, 0.50f, 0.93f, 3.2f, 1.1f, 1.15f, 0.0f, hard, 0.9f },
            { K::speaker, 0.14f, 0.91f, 1.3f, 1.3f, 2.3f, 0.0f, hard, 1.0f },
            { K::speaker, 0.86f, 0.91f, 1.3f, 1.3f, 2.3f, 0.0f, hard, 1.0f },
            { K::bar,     0.055f, 0.42f, 1.0f, 6.5f, 1.1f, 0.0f, wood, 0.9f },
            { K::curtain, 0.50f, 0.008f, 9.0f, 0.2f, 4.0f, 0.0f, fabric, 0.0f },
            { K::stool,   0.14f, 0.30f, 0.38f, 0.38f, 0.75f, 0.0f, wood, 0.3f, 1 },
            { K::couch,   0.955f, 0.20f, 1.0f, 3.2f, 0.8f, 0.0f, upholstered, 1.0f, 2 },
            { K::stool,   0.14f, 0.38f, 0.38f, 0.38f, 0.75f, 0.0f, wood, 0.3f, 3 },
            { K::tableRound, 0.86f, 0.31f, 0.8f, 0.8f, 0.6f, 0.0f, hard, 0.4f, 4 },
            { K::couch,   0.955f, 0.42f, 1.0f, 3.2f, 0.8f, 0.0f, upholstered, 1.0f, 5 },
            { K::stool,   0.14f, 0.46f, 0.38f, 0.38f, 0.75f, 0.0f, wood, 0.3f, 6 },
            { K::stool,   0.14f, 0.54f, 0.38f, 0.38f, 0.75f, 0.0f, wood, 0.3f, 7 },
            { K::tableRound, 0.30f, 0.16f, 0.8f, 0.8f, 1.1f, 0.0f, hard, 0.4f, 8 },
            { K::tableRound, 0.62f, 0.13f, 0.8f, 0.8f, 1.1f, 0.0f, hard, 0.4f, 9 },
            { K::couch,   0.955f, 0.64f, 1.0f, 3.2f, 0.8f, 0.0f, upholstered, 1.0f, 10 },
            { K::tableRound, 0.86f, 0.53f, 0.8f, 0.8f, 0.6f, 0.0f, hard, 0.4f, 11 },
            { K::tableRound, 0.46f, 0.22f, 0.8f, 0.8f, 1.1f, 0.0f, hard, 0.4f, 12 },
        };

        // Treppenhaus: Wendeltreppe, Podeste und Türen entstehen aus Raumhöhe und Etagen (placeItems)
        constexpr Bands doorAbs { 0.30f, 0.20f, 0.15f };

        const Item bathItems[] = {
            { K::rug,     0.55f, 0.45f, 0.6f, 0.95f, 0.02f, 0.0f, carpet, 0.0f },
            { K::bathtub, 0.17f, 0.69f, 0.78f, 1.75f, 0.58f, 0.0f, hard, 0.9f },
            { K::sink,    0.87f, 0.76f, 0.5f, 0.62f, 0.86f, 0.0f, hard, 0.8f },
            { K::toilet,  0.86f, 0.28f, 0.4f, 0.68f, 0.45f, 0.0f, hard, 0.8f },
            { K::curtain, 0.345f, 0.69f, 0.06f, 1.75f, 1.9f, 0.1f, fabric, 0.0f },     // Duschvorhang: Länge = Spezial-Regler
        };

        constexpr Bands people { 0.25f, 0.55f, 0.70f };

        const Item carItems[] = {
            { K::dashboard, 0.50f, 0.925f, 1.42f, 0.36f, 0.82f, 0.0f, hard, 0.9f },
            { K::carSeat,   0.27f, 0.60f, 0.52f, 0.58f, 0.95f, 0.0f, upholstered, 1.0f },
            { K::carSeat,   0.73f, 0.60f, 0.52f, 0.58f, 0.95f, 0.0f, upholstered, 1.0f },
            { K::carBench,  0.50f, 0.15f, 1.36f, 0.58f, 0.9f, 0.0f, upholstered, 1.0f },
            { K::person,    0.73f, 0.585f, 0.42f, 0.36f, 0.72f, 0.33f, people, 0.8f, 1 },
            { K::person,    0.22f, 0.165f, 0.42f, 0.36f, 0.72f, 0.33f, people, 0.8f, 2 },
            { K::person,    0.78f, 0.165f, 0.42f, 0.36f, 0.72f, 0.33f, people, 0.8f, 3 },
            { K::person,    0.50f, 0.165f, 0.42f, 0.36f, 0.72f, 0.33f, people, 0.8f, 4 },
        };

        const Item garageItems[] = {
            { K::car,       0.40f, 0.50f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 1 },
            { K::shelf,     0.93f, 0.76f, 0.45f, 1.9f, 2.0f, 0.0f, wood, 1.0f },
            { K::workbench, 0.905f, 0.30f, 0.62f, 1.6f, 0.9f, 0.0f, wood, 0.9f },
            { K::tyres,     0.90f, 0.06f, 0.66f, 0.66f, 0.85f, 0.0f, upholstered, 1.0f },
        };

        constexpr Bands hay { 0.20f, 0.50f, 0.70f };

        const Item meadowItems[] = {
            { K::hayBale, 0.30f, 0.55f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 1 }, { K::hayBale, 0.68f, 0.50f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 2 },
            { K::hayBale, 0.42f, 0.20f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 3 }, { K::hayBale, 0.80f, 0.80f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 4 },
            { K::hayBale, 0.15f, 0.80f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 5 }, { K::hayBale, 0.60f, 0.88f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 6 },
            { K::hayBale, 0.85f, 0.25f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 7 }, { K::hayBale, 0.20f, 0.25f, 1.5f, 1.2f, 1.5f, 0.0f, hay, 0.9f, 8 },
        };

        const Item canyonItems[] = {
            { K::car, 0.13f, 0.28f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 1 }, { K::car, 0.87f, 0.70f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 2 },
            { K::car, 0.13f, 0.52f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 3 }, { K::car, 0.87f, 0.18f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 4 },
            { K::car, 0.13f, 0.76f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 5 }, { K::car, 0.87f, 0.44f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 6 },
            { K::car, 0.13f, 0.06f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 7 }, { K::car, 0.87f, 0.92f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 8 },
            { K::car, 0.13f, 0.945f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 9 }, { K::car, 0.87f, 0.055f, 1.8f, 4.3f, 1.45f, 0.0f, hard, 1.0f, 10 },
        };

        const Item forestItems[] = {
            { K::tree, 0.14f, 0.18f, 0.55f, 0.55f, 14.0f, 0.0f, bark, 1.0f, 1 }, { K::tree, 0.62f, 0.13f, 0.60f, 0.60f, 15.0f, 0.0f, bark, 1.0f, 2 },
            { K::tree, 0.27f, 0.36f, 0.65f, 0.65f, 16.0f, 0.0f, bark, 1.0f, 3 }, { K::tree, 0.74f, 0.41f, 0.50f, 0.50f, 12.0f, 0.0f, bark, 1.0f, 4 },
            { K::tree, 0.41f, 0.66f, 0.45f, 0.45f, 11.0f, 0.0f, bark, 1.0f, 5 }, { K::tree, 0.81f, 0.78f, 0.65f, 0.65f, 16.0f, 0.0f, bark, 1.0f, 6 },
            { K::tree, 0.52f, 0.52f, 0.50f, 0.50f, 12.0f, 0.0f, bark, 1.0f, 7 }, { K::tree, 0.08f, 0.47f, 0.50f, 0.50f, 13.0f, 0.0f, bark, 1.0f, 8 },
            { K::tree, 0.33f, 0.09f, 0.45f, 0.45f, 12.0f, 0.0f, bark, 1.0f, 9 }, { K::tree, 0.88f, 0.22f, 0.50f, 0.50f, 13.0f, 0.0f, bark, 1.0f, 10 },
            { K::tree, 0.93f, 0.55f, 0.60f, 0.60f, 14.0f, 0.0f, bark, 1.0f, 11 }, { K::tree, 0.17f, 0.73f, 0.60f, 0.60f, 15.0f, 0.0f, bark, 1.0f, 12 },
            { K::tree, 0.58f, 0.83f, 0.55f, 0.55f, 14.0f, 0.0f, bark, 1.0f, 13 }, { K::tree, 0.33f, 0.92f, 0.50f, 0.50f, 13.0f, 0.0f, bark, 1.0f, 14 },
            { K::tree, 0.70f, 0.26f, 0.50f, 0.50f, 13.0f, 0.0f, bark, 1.0f, 15 }, { K::tree, 0.36f, 0.50f, 0.45f, 0.45f, 11.0f, 0.0f, bark, 1.0f, 16 },
            { K::tree, 0.64f, 0.66f, 0.55f, 0.55f, 14.0f, 0.0f, bark, 1.0f, 17 }, { K::tree, 0.22f, 0.56f, 0.50f, 0.50f, 12.0f, 0.0f, bark, 1.0f, 18 },
            { K::tree, 0.92f, 0.38f, 0.60f, 0.60f, 15.0f, 0.0f, bark, 1.0f, 19 }, { K::tree, 0.06f, 0.30f, 0.50f, 0.50f, 13.0f, 0.0f, bark, 1.0f, 20 },
            { K::tree, 0.86f, 0.93f, 0.55f, 0.55f, 14.0f, 0.0f, bark, 1.0f, 21 }, { K::tree, 0.72f, 0.95f, 0.45f, 0.45f, 12.0f, 0.0f, bark, 1.0f, 22 },
            { K::tree, 0.48f, 0.05f, 0.60f, 0.60f, 15.0f, 0.0f, bark, 1.0f, 23 }, { K::tree, 0.40f, 0.80f, 0.50f, 0.50f, 13.0f, 0.0f, bark, 1.0f, 24 },
            { K::bush, 0.45f, 0.22f, 1.6f, 1.4f, 1.2f, 0.0f, foliage, 0.5f }, { K::bush, 0.70f, 0.62f, 1.8f, 1.5f, 1.3f, 0.0f, foliage, 0.5f },
            { K::bush, 0.10f, 0.90f, 1.5f, 1.5f, 1.1f, 0.0f, foliage, 0.5f },
        };

        template <size_t n> constexpr int count (const Item (&) [n]) { return (int) n; }
    }

    const SceneInfo& scene (int index)
    {
        using SK = SceneKind;
        static const SceneInfo table[numScenes] = {
            //  Name               Art        B      T      H     Form       Wand         Boden        Decke        Einr.  Quelle x,y,z,Richtung      Hörer x,y,z,Richtung     Einrichtung   Spezial-Regler: Name, Stufen, Standard
            { "scene.studio",      SK::room,  5.5f,  7.0f,  2.8f, shapeRect, matPlaster,  matParquet,  matPlaster,  1.0f,  0.50f, 0.66f, 1.25f, 180.0f,  0.50f, 0.36f, 1.20f, 0.0f, studioItems, count (studioItems), "special.acoustics", 9, 1.0f },
            { "scene.barStage",    SK::room,  9.0f, 12.0f,  3.2f, shapeRect, matBrick,    matParquet,  matPlaster,  1.0f,  0.50f, 0.86f, 1.75f, 180.0f,  0.45f, 0.42f, 1.60f, 0.0f, barItems, count (barItems), "special.furniture", 12, 7.0f / 12.0f },
            { "scene.livingRoom",  SK::room,  5.0f,  4.2f,  2.5f, shapeRect, matPlaster,  matParquet,  matPlaster,  1.0f,  0.50f, 0.78f, 1.10f, 180.0f,  0.50f, 0.30f, 1.10f, 0.0f, livingItems, count (livingItems), "special.furniture", 10, 0.8f },
            { "scene.church",      SK::room, 18.0f, 40.0f, 16.0f, shapeRect, matPlaster,  matTiles,    matPlaster,  1.0f,  0.50f, 0.80f, 1.70f, 180.0f,  0.50f, 0.30f, 1.60f, 0.0f, churchItems, count (churchItems), "special.roof", 2, 0.0f },
            { "scene.club",        SK::room, 14.0f, 20.0f,  4.5f, shapeRect, matConcrete, matConcrete, matConcrete, 1.0f,  0.50f, 0.84f, 1.90f, 180.0f,  0.50f, 0.40f, 1.70f, 0.0f, clubItems, count (clubItems), "special.furniture", 12, 7.0f / 12.0f },
            { "scene.stairwell",   SK::room,  2.6f,  5.5f,  9.0f, shapeRect, matConcrete, matConcrete, matConcrete, 1.0f,  0.50f, 0.85f, 1.60f, 180.0f,  0.50f, 0.12f, 1.70f, 0.0f, nullptr, 0, "special.floors", 9, 2.0f / 9.0f },
            { "scene.bathroom",    SK::room,  2.4f,  3.0f,  2.5f, shapeRect, matTiles,    matTiles,    matPlaster,  1.0f,  0.45f, 0.80f, 1.40f, 180.0f,  0.50f, 0.25f, 1.65f, 0.0f, bathItems, count (bathItems), "special.curtain", 0, 0.5f },
            { "scene.car",         SK::room,  1.5f,  2.6f,  1.2f, shapeRect, matGlass,    matCarpet,   matCurtain,  1.0f,  0.50f, 0.80f, 0.85f, 180.0f,  0.27f, 0.52f, 1.00f, 0.0f, carItems, count (carItems), "special.passengers", 4, 0.0f },
            { "scene.garage",      SK::room,  3.2f,  6.0f,  2.5f, shapeRect, matConcrete, matConcrete, matConcrete, 1.0f,  0.72f, 0.90f, 1.40f, 180.0f,  0.72f, 0.12f, 1.65f, 0.0f, garageItems, count (garageItems), "special.car", 1, 1.0f },
            { "scene.meadow",      SK::meadow, 20.0f, 20.0f, 6.0f, shapeRect, matBrick,   matGrass,    matPlaster,  1.0f,  0.50f, 0.70f, 1.50f, 180.0f,  0.50f, 0.35f, 1.70f, 0.0f, meadowItems, count (meadowItems), "special.hayBales", 8, 0.0f },
            { "scene.canyon", SK::canyon, 12.0f, 40.0f, 15.0f, shapeRect, matBrick, matConcrete, matPlaster, 1.0f, 0.50f, 0.70f, 1.50f, 180.0f, 0.50f, 0.30f, 1.70f, 0.0f, canyonItems, count (canyonItems), "special.cars", 10, 0.4f },
            { "scene.forest",      SK::forest, 30.0f, 30.0f, 12.0f, shapeRect, matBrick,  matGrass,    matPlaster,  1.0f,  0.50f, 0.74f, 1.50f, 180.0f,  0.47f, 0.34f, 1.70f, 0.0f, forestItems, count (forestItems), "special.trees", 24, 14.0f / 24.0f },
        };
        return table[RoomState::clampInt (index, 0, numScenes - 1)];
    }

    RoomState defaultRoom (int sceneId)
    {
        const auto& s = scene (sceneId);
        RoomState r;
        r.v[fScene] = (float) RoomState::clampInt (sceneId, 0, numScenes - 1);
        r.v[fShape] = (float) s.shape;
        r.v[fWidth] = s.width;
        r.v[fDepth] = s.depth;
        r.v[fHeight] = s.height;
        r.v[fWall] = (float) s.wall;
        r.v[fFloor] = (float) s.floor;
        r.v[fCeiling] = (float) s.ceiling;
        r.v[fFurnish] = s.furnish;
        r.v[fLisX] = s.lisX;
        r.v[fLisY] = s.lisY;
        r.v[fLisZ] = s.lisZ;
        r.v[fLisDir] = s.lisDir;
        r.v[fLisMode] = (float) modeHeadphones;
        r.v[fSpecial] = s.special;
        return r;
    }

    //==============================================================================
    // Spezial-Regler
    int specialCount (const RoomState& r)
    {
        const int id = r.sceneId();
        const auto& s = scene (id);
        const float v = std::min (1.0f, std::max (0.0f, r.v[fSpecial]));
        const int steps = (int) std::lround (v * (float) s.specialMax);
        if (id == sceneStairwell)       // Etagen zählen ab 1 - und es gibt nur so viele, wie in die Höhe passen
            return stairsOf (geometryOf (r), steps + 1).floors;
        return steps;
    }

    SpecialValue specialValue (const RoomState& r)
    {
        const int id = r.sceneId();
        const int n = specialCount (r);

        switch (id)
        {
            case sceneStudio:    return { n == 0 ? "value.bare" : n == 1 ? "value.module" : "value.modules", n };
            case sceneBarStage:
            case sceneLivingRoom:
            case sceneClub:      return { n == 0 ? "value.empty" : n == 1 ? "value.piece" : "value.pieces", n };
            case sceneChurch:    return { n == roofVault ? "value.roofVault" : n == roofGable ? "value.roofGable" : "value.roofFlat", n };
            case sceneStairwell: return { n == 1 ? "value.floor" : "value.floors", n };
            case sceneBathroom:  return { "value.curtain", (int) std::lround (100.0f * std::min (1.0f, std::max (0.0f, r.v[fSpecial]))) };
            case sceneCar:       return { n == 0 ? "value.alone" : n == 1 ? "value.passenger" : "value.passengers", n };
            case sceneGarage:    return { n > 0 ? "value.carPresent" : "value.carAbsent", n };
            case sceneMeadow:    return { n == 0 ? "value.none" : n == 1 ? "value.bale" : "value.bales", n };
            case sceneCanyon:    return { n == 0 ? "value.none" : n == 1 ? "value.car" : "value.cars", n };
            case sceneForest:    return { n == 0 ? "value.none" : n == 1 ? "value.tree" : "value.trees", n };
            default:             return { "value.count", n };
        }
    }

    //==============================================================================
    Geometry geometryOf (const RoomState& r)
    {
        Geometry g;
        g.kind = scene (r.sceneId()).kind;
        g.W = std::max (0.5f, r.v[fWidth]);
        g.D = std::max (0.5f, r.v[fDepth]);
        g.H = std::max (0.5f, r.v[fHeight]);

        if (g.kind == SceneKind::room)
        {
            g.round = r.shape() == shapeRound;
            if (r.shape() != shapeRect)
                g.D = g.W;
            if (r.sceneId() == sceneChurch)
                g.roof = RoomState::clampInt (specialCount (r), 0, numRoofs - 1);
        }
        return g;
    }

    float Geometry::ceilingAt (float x) const
    {
        if (roof == roofFlat)
            return H;
        const float t = std::min (1.0f, std::abs (2.0f * x / W - 1.0f));     // 0 = Raummitte, 1 = an der Wand
        const float wall = eaves * H;
        return roof == roofGable ? H - (H - wall) * t : wall + (H - wall) * std::sqrt (1.0f - t * t);
    }

    Vec3 Geometry::place (float nx, float ny, float zMetres) const
    {
        const float margin = std::min (0.12f, 0.2f * std::min (W, std::min (D, H)));
        auto clampTo = [margin] (float n, float size) { return std::min (size - margin, std::max (margin, n * size)); };
        Vec3 p { clampTo (nx, W), clampTo (ny, D), 0.0f };

        if (round)
        {
            const float radius = 0.5f * W - margin;
            const float dx = p.x - 0.5f * W, dy = p.y - 0.5f * D;
            const float dist = std::sqrt (dx * dx + dy * dy);
            if (dist > radius && dist > 0.0f)
            {
                p.x = 0.5f * W + dx * radius / dist;
                p.y = 0.5f * D + dy * radius / dist;
            }
        }

        p.z = std::min (ceilingAt (p.x) - margin, std::max (margin, zMetres));     // unter dem Dach bleiben
        return p;
    }

    Stairs stairsOf (const Geometry& g, int wantedFloors)
    {
        Stairs s;
        s.floors = std::max (1, std::min (wantedFloors, std::max (1, (int) (g.H / Stairs::minStorey))));

        // Stufen je Lauf aus der Höhe, die jede Etage bekommt: ganze Stufen von genau 18 cm
        const float share = g.H / (float) s.floors;
        s.stepsPerFlight = std::max (6, std::min (10, (int) (share / (2.0f * Stairs::rise))));
        s.storey = 2.0f * (float) s.stepsPerFlight * Stairs::rise;

        s.landingDepth = std::max (0.6f, std::min (1.2f, 0.2f * g.D));
        s.tread = std::max (0.12f, std::min (0.27f, (g.D - 2.0f * s.landingDepth - 0.2f) / (float) s.stepsPerFlight));
        s.flightWidth = std::max (0.3f, std::min (1.1f, 0.5f * (g.W - 0.2f - s.gap)));
        s.x0 = 0.5f * (g.W - s.coreWidth());
        s.yBack = g.D;
        s.yFloor = g.D - s.landingDepth;
        s.yTurn = s.yFloor - (float) s.stepsPerFlight * s.tread;
        return s;
    }

    int placeItems (const RoomState& r, PlacedItem* out)
    {
        const int sceneId = r.sceneId();
        const auto& s = scene (sceneId);
        const auto g = geometryOf (r);
        const int shown = specialCount (r);
        int n = 0;

        if (sceneId == sceneStairwell)
        {
            // Treppenhaus mit geraden Läufen. Für den Klang: je Lauf zwei Quader (untere und obere Hälfte), je
            // Etage ein Etagenpodest mit Tür und ein Zwischenpodest. 'shown' ist schon auf die Höhe begrenzt.
            const auto st = stairsOf (g, shown);
            const float slab = 0.18f;
            const float doorW = std::min (0.95f, 0.4f * g.W), doorH = std::min (2.0f, st.storey - 0.25f);

            // ein Lauf: from/to = Kanten in Y (Anfang unten, Ende oben), zBase = Höhe am Anfang
            auto flight = [&] (float xLeft, float yStart, float direction, float zBase)
            {
                for (int half = 0; half < 2; ++half)
                {
                    const int first = half * st.stepsPerFlight / 2, last = half == 0 ? st.stepsPerFlight / 2 : st.stepsPerFlight;
                    const float ya = yStart + direction * (float) first * st.tread, yb = yStart + direction * (float) last * st.tread;
                    out[n++] = { ItemKind::stairBlock,
                                 { xLeft, std::min (ya, yb), std::max (0.0f, zBase + (float) first * Stairs::rise - 0.15f) },
                                 { xLeft + st.flightWidth, std::max (ya, yb), zBase + (float) last * Stairs::rise }, hard, 0.75f };
                }
            };

            for (int k = 0; k < st.floors; ++k)
            {
                const float z = st.floorLevel (k);
                if (k > 0)      // Etagenpodest über die ganze Breite: von der Treppe zur Tür
                    out[n++] = { ItemKind::landing, { 0.0f, st.yFloor, z - slab }, { g.W, st.yBack, z }, hard, 1.0f };

                out[n++] = { ItemKind::door, { 0.5f * g.W - 0.5f * doorW, g.D - 0.07f, z }, { 0.5f * g.W + 0.5f * doorW, g.D, z + doorH },
                             doorAbs, 0.0f };

                if (k < st.floors - 1)
                {
                    const float zMid = z + 0.5f * st.storey;
                    flight (st.x0, st.yFloor, -1.0f, z);                                       // Lauf A nach vorn
                    out[n++] = { ItemKind::landing, { st.x0, st.yTurn - st.landingDepth, zMid - slab },
                                 { st.x0 + st.coreWidth(), st.yTurn, zMid }, hard, 1.0f };     // Wendepodest
                    flight (st.x0 + st.flightWidth + st.gap, st.yTurn, 1.0f, zMid);           // Lauf B zurück
                }
            }
            return n;
        }

        // Gegenstände wachsen mit dem Raum, aber gebremst (ein Sofa wird in der Halle nicht zum Haus)
        const float areaRatio = (g.W * g.D) / (s.width * s.depth);
        const float scale = std::min (1.8f, std::max (0.45f, std::sqrt (areaRatio)));
        const float heightScale = std::min (1.25f, std::max (0.6f, scale));

        for (int i = 0; i < s.numItems && n < maxItems; ++i)
        {
            const auto& it = s.items[i];
            if (it.rank > shown)
                continue;       // der Spezial-Regler zeigt (noch) nicht so viele

            float cx = it.cx, cy = it.cy, depth = it.d;
            if (g.round)   // in den Kreis holen
            {
                cx = 0.5f + (cx - 0.5f) * 0.68f;
                cy = 0.5f + (cy - 0.5f) * 0.68f;
            }

            if (sceneId == sceneBathroom && it.kind == ItemKind::curtain)
            {
                // Duschvorhang: der Regler zieht ihn von der Rückwand her zu
                const float closed = std::min (1.0f, std::max (0.0f, r.v[fSpecial]));
                if (closed < 0.03f)
                    continue;
                depth = it.d * closed;
                cy = it.cy + 0.5f * (it.d - depth) / s.depth;
            }

            const bool tall = it.kind == ItemKind::pillar || it.kind == ItemKind::bassTrap;
            const float w = std::min (it.w * scale, g.W * 0.9f), d = std::min (depth * scale, g.D * 0.9f);
            const float top = g.ceilingAt (cx * g.W);
            const float h = tall ? top : std::min (it.h * heightScale, top);
            const float z0 = std::min (it.z0 * heightScale, std::max (0.0f, top - h));

            // am Wandanteil verankern: 0 = linke/vordere Wand, 1 = rechte/hintere Wand
            const float x0 = std::min (g.W - w, std::max (0.0f, cx * g.W - 0.5f * w));
            const float y0 = std::min (g.D - d, std::max (0.0f, cy * g.D - 0.5f * d));

            auto& p = out[n++];
            p.kind = it.kind;
            p.lo = { x0, y0, z0 };
            p.hi = { x0 + w, y0 + d, z0 + h };
            p.absorption = it.absorption;
            p.solidity = it.solidity;
        }
        return n;
    }

    float chordThroughBox (Vec3 a, Vec3 b, Vec3 lo, Vec3 hi)
    {
        const Vec3 dir = b - a;
        float t0 = 0.0f, t1 = 1.0f;
        const float av[3] = { a.x, a.y, a.z }, dv[3] = { dir.x, dir.y, dir.z };
        const float lv[3] = { lo.x, lo.y, lo.z }, hv[3] = { hi.x, hi.y, hi.z };

        for (int i = 0; i < 3; ++i)
        {
            if (std::abs (dv[i]) < 1.0e-9f)
            {
                if (av[i] < lv[i] || av[i] > hv[i])
                    return 0.0f;
                continue;
            }
            float ta = (lv[i] - av[i]) / dv[i], tb = (hv[i] - av[i]) / dv[i];
            if (ta > tb) std::swap (ta, tb);
            t0 = std::max (t0, ta);
            t1 = std::min (t1, tb);
            if (t1 <= t0)
                return 0.0f;
        }
        return (t1 - t0) * dir.length();
    }

    Bands occlusion (Vec3 a, Vec3 b, const PlacedItem* items, int numItems, float furnish)
    {
        // Schall beugt sich um Hindernisse: Tiefen kommen fast ganz durch, Höhen werden deutlich geschluckt.
        // Der Verlust wächst weich mit der Strecke durch den Gegenstand - kein Sprung beim Vorbeifahren.
        static constexpr Bands maxLoss { 0.25f, 0.60f, 0.86f };
        Bands gain { 1.0f, 1.0f, 1.0f };
        if (furnish <= 0.0f)
            return gain;

        for (int i = 0; i < numItems; ++i)
        {
            const auto& it = items[i];
            if (it.solidity <= 0.0f)
                continue;
            const float chord = chordThroughBox (a, b, it.lo, it.hi);
            if (chord <= 0.0f)
                continue;
            const float amount = furnish * it.solidity * (1.0f - std::exp (-chord / 0.3f));
            for (int k = 0; k < numBands; ++k)
                gain[(size_t) k] *= 1.0f - maxLoss[(size_t) k] * amount;
        }
        return gain;
    }

    //==============================================================================
    Bands airGain (float metres)
    {
        // Luftdämpfung (20 °C, 50 % Feuchte), dB je Kilometer: kaum in den Tiefen, deutlich in den Höhen
        static constexpr Bands dbPerKm { 0.5f, 5.0f, 60.0f };
        Bands g;
        for (int k = 0; k < numBands; ++k)
            g[(size_t) k] = std::pow (10.0f, -dbPerKm[(size_t) k] * metres / 20000.0f);
        return g;
    }

    Bands directivity (int pattern, float c)
    {
        c = std::min (1.0f, std::max (-1.0f, c));
        const float card = 0.5f * (1.0f + c);

        switch (pattern)
        {
            case patternCardioid:
                // Tiefen strahlen fast rundum, Höhen als Niere
                return { 0.65f + 0.35f * card, 0.15f + 0.85f * card, card };

            case patternGuitarAmp:
            {
                // Box: Bässe rundum, Mitten nach vorn, Höhen als enger Strahl
                const float c2 = card * card;
                return { 0.75f + 0.25f * card, 0.15f + 0.85f * card * std::sqrt (card), 0.03f + 0.97f * c2 * c2 };
            }

            default:
                return { 1.0f, 1.0f, 1.0f };
        }
    }

    Bands radiatedPower (int pattern)
    {
        // Mittel des quadrierten Musters über die Kugel
        Bands sum { 0.0f, 0.0f, 0.0f };
        constexpr int steps = 256;
        for (int i = 0; i < steps; ++i)
        {
            const float c = -1.0f + 2.0f * ((float) i + 0.5f) / (float) steps;
            const auto d = directivity (pattern, c);
            for (int k = 0; k < numBands; ++k)
                sum[(size_t) k] += d[(size_t) k] * d[(size_t) k];
        }
        for (auto& s : sum)
            s /= (float) steps;
        return sum;
    }

    //==============================================================================
    Acoustics computeAcoustics (const RoomState& r)
    {
        PlacedItem items[maxItems];
        const int n = placeItems (r, items);
        return computeAcoustics (r, items, n);
    }

    Acoustics computeAcoustics (const RoomState& r, const PlacedItem* items, int numItems)
    {
        Acoustics a;
        const auto g = geometryOf (r);
        const float furnish = std::min (1.0f, std::max (0.0f, r.v[fFurnish]));

        if (g.kind != SceneKind::room)
        {
            // Draußen gibt es keinen Raum und keine Hallfahne. Im Wald streuen Stämme und Laub: kurzer, diffuser Rest.
            a.volume = a.surface = 0.0f;
            a.meanFreePath = 10.0f;
            a.rt60 = { 0.3f, 0.3f, 0.3f };
            if (g.kind == SceneKind::forest)
            {
                // Mehr Bäume streuen mehr: der diffuse Rest wird lauter und hält etwas länger (14 Bäume = Bezug)
                int trees = 0;
                for (int i = 0; i < numItems; ++i)
                    trees += items[i].kind == ItemKind::tree ? 1 : 0;
                const float density = (float) trees / 14.0f;
                const float amount = furnish * density;
                const float longer = 0.7f + 0.3f * std::min (2.0f, density);
                a.hasTail = amount > 0.0f;
                a.rt60 = { 0.9f * longer, 1.1f * longer, 0.55f * longer };
                a.tailEnergy = { 0.012f * amount, 0.03f * amount, 0.02f * amount };
            }
            return a;
        }

        // Dach (Kirche): Gewölbe und Satteldach haben weniger Volumen als der Quader bis zum First und eine
        // größere, geneigte Deckenfläche. Flach: Faktoren 1.
        const float rise = (1.0f - Geometry::eaves) * g.H, half = 0.5f * g.W;
        float volumeFactor = 1.0f, ceilingFactor = 1.0f, sideWall = g.H;
        if (g.roof == roofGable)
        {
            volumeFactor = Geometry::eaves + 0.5f * (1.0f - Geometry::eaves);
            ceilingFactor = 2.0f * std::sqrt (half * half + rise * rise) / g.W;
            sideWall = Geometry::eaves * g.H;
        }
        else if (g.roof == roofVault)
        {
            volumeFactor = Geometry::eaves + 0.25f * pi * (1.0f - Geometry::eaves);
            ceilingFactor = pi * std::sqrt (0.5f * (half * half + rise * rise)) / g.W;
            sideWall = Geometry::eaves * g.H;
        }

        float floorArea, wallArea;
        if (g.round)
        {
            const float radius = 0.5f * g.W;
            floorArea = pi * radius * radius;
            wallArea = 2.0f * pi * radius * g.H * volumeFactor;
        }
        else
        {
            floorArea = g.W * g.D;
            wallArea = 2.0f * g.D * sideWall + 2.0f * g.W * g.H * volumeFactor;     // Längswände, Giebelwände
        }

        const float ceilingArea = floorArea * ceilingFactor;
        a.volume = floorArea * g.H * volumeFactor;
        a.surface = floorArea + ceilingArea + wallArea;
        a.meanFreePath = 4.0f * a.volume / a.surface;
        a.hasTail = true;

        const auto& wall = material (r.wall()).absorption;
        const auto& floor = material (r.floor()).absorption;
        const auto& ceiling = material (r.ceiling()).absorption;

        // Luft: Energie-Dämpfung m je Meter (aus den dB/km der Luftdämpfung)
        static constexpr Bands airM { 0.00012f, 0.0012f, 0.0138f };
        const float mixTime = 2.0f * a.meanFreePath / speedOfSound;   // bis hier tragen die berechneten Reflexionen

        for (int k = 0; k < numBands; ++k)
        {
            const auto b = (size_t) k;
            float area = floorArea * floor[b] + ceilingArea * ceiling[b] + wallArea * wall[b];

            for (int i = 0; i < numItems; ++i)
            {
                const auto& it = items[i];
                const float w = it.hi.x - it.lo.x, d = it.hi.y - it.lo.y, h = it.hi.z - it.lo.z;
                area += furnish * it.absorption[b] * (w * d + 2.0f * (w + d) * h);
            }

            const float mean = std::min (0.95f, std::max (0.005f, area / a.surface));
            const float eyring = -a.surface * std::log (1.0f - mean) + 4.0f * airM[b] * a.volume;
            a.absorptionArea[b] = eyring;
            a.rt60[b] = std::min (30.0f, std::max (0.05f, 0.161f * a.volume / eyring));
            a.tailEnergy[b] = 16.0f * pi / eyring * std::exp (-13.8155f * mixTime / a.rt60[b]);
        }
        return a;
    }
}
