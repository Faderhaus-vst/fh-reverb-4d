#pragma once

// FH Reverb 4D - Verbindung der Instanzen über Shared Memory.
//
// Alle Instanzen auf diesem Rechner (auch in getrennten Prozessen, etwa wenn die DAW Plugins einzeln
// auslagert) teilen sich einen benannten Speicherbereich:
//   - je Instanz ein Platz: Name, Farbe, Ort der Quelle, Gruppe, Lebenszeichen
//   - je Sync-Gruppe der gemeinsame Stand von Raum und Hörer
// Alles ohne Sperren, die den Audio-Thread aufhalten könnten (Seqlock zum Lesen, kurzer Spinlock zum Schreiben).
// Reines C++ ohne JUCE, damit der Messtest es direkt prüfen kann.

#include "Scene.h"
#include <atomic>
#include <cstdint>

namespace r3d
{
    class RoomLink
    {
    public:
        static constexpr int maxInstances = 64;
        static constexpr int numGroups = 8;        // Gruppen 1..8 (A..H); 0 = kein Sync
        static constexpr int numColours = 8;

        struct Source
        {
            uint32_t id = 0;
            int group = 0, colour = 0, pattern = 0;
            bool listenerOnly = false, self = false;
            float x = 0.5f, y = 0.5f, z = 0.5f, dirDeg = 0.0f, level = 0.0f;
            char name[48] = {};
        };

        /** name = Name des Speicherbereichs (nullptr: der gemeinsame aller PB-Reverb-3D-Instanzen). */
        explicit RoomLink (const char* name = nullptr);
        ~RoomLink();

        /** true: echter gemeinsamer Speicher; false: Notlösung nur innerhalb dieses Prozesses. */
        bool isShared() const noexcept { return shared; }
        uint32_t id() const noexcept { return instanceId; }

        //--- eigene Instanz -----------------------------------------------------------
        /** Eigene Daten veröffentlichen und Lebenszeichen setzen (regelmäßig aufrufen). */
        void publish (const Source&);

        /** Alle lebenden Instanzen, die eigene eingeschlossen (self = true). */
        int list (Source* out, int max) const;

        /** Erste Farbe, die noch keine andere lebende Instanz benutzt. */
        int freeColour() const;

        //--- Sync-Gruppe ---------------------------------------------------------------
        int group() const noexcept;

        /** Gruppe wechseln. Gibt es dort schon lebende Instanzen, wird deren Stand übernommen (own wird
            überschrieben, Rückgabe true); sonst wird der eigene Stand zum Stand der Gruppe. */
        bool setGroup (int newGroup, RoomState& own);

        /** Ein Wert von Raum oder Hörer wurde hier geändert: an die Gruppe weitergeben. Jeder Thread. */
        void localChange (int field, float value);

        /** Stand der eigenen Gruppe; false ohne Gruppe. Für den Audio-Thread geeignet. */
        bool groupRoom (RoomState& out) const;

        //--- fremde Quelle verschieben --------------------------------------------------
        void requestMove (uint32_t targetId, float x, float y, float z);
        bool takeMoveRequest (float& x, float& y, float& z);

    private:
        struct Block;
        struct Slot;

        Slot* mySlot() const;
        void claimSlot();

        Block* block = nullptr;
        void* mapping = nullptr;
        bool shared = false;
        uint32_t instanceId = 0;
        int slotIndex = -1;
        std::atomic<int> currentGroup { 0 };
        uint32_t handledMove = 0;
        Source mine;

        RoomLink (const RoomLink&) = delete;
        RoomLink& operator= (const RoomLink&) = delete;
    };
}
