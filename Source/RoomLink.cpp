#include "RoomLink.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#ifdef _WIN32
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#elif defined (__linux__)
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <unistd.h>
#endif

namespace r3d
{
    namespace
    {
        constexpr uint32_t staleAfterMs = 4000;     // so lange ohne Lebenszeichen gilt eine Instanz als weg
        constexpr int roomSlots = 32;               // Platz für spätere Felder, ohne das Layout zu ändern

        uint64_t nowMs()
        {
           #ifdef _WIN32
            return GetTickCount64();
           #else
            using namespace std::chrono;
            return (uint64_t) duration_cast<milliseconds> (steady_clock::now().time_since_epoch()).count();
           #endif
        }

        void pause() noexcept
        {
           #ifdef _WIN32
            YieldProcessor();
           #endif
        }
    }

    // Layout des gemeinsamen Speichers. Frisch angelegt ist er mit Nullen gefüllt - das ist der gültige Anfang.
    struct RoomLink::Slot
    {
        std::atomic<uint32_t> owner;        // 0 = frei, sonst Kennung der Instanz
        std::atomic<uint32_t> seq;          // gerade = Daten stehen still
        std::atomic<uint64_t> beat;         // Lebenszeichen in ms
        std::atomic<uint32_t> moveSeq;      // Bitte von außen: Quelle verschieben
        float move[3];
        int32_t group, colour, listenerOnly, pattern;
        float pos[3], dirDeg, level;
        char name[48];
    };

    struct RoomLink::Block
    {
        struct Group
        {
            std::atomic<uint32_t> lock, seq;
            uint32_t valid, writer;
            float room[roomSlots];
        };

        Slot slots[maxInstances];
        Group groups[numGroups + 1];
    };

    static_assert (std::atomic<uint32_t>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free,
                   "atomics must be lock-free (they live in shared memory)");
    static_assert (numRoomFields <= roomSlots, "too many room fields");

    //==============================================================================
    RoomLink::RoomLink (const char* name)
    {
        const std::string key = name != nullptr ? name : "Faderhaus.FHReverb4D.v1";

       #ifdef _WIN32
        const std::string full = "Local\\" + key;
        const std::wstring wide (full.begin(), full.end());
        HANDLE handle = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD) sizeof (Block), wide.c_str());
        if (handle != nullptr)
        {
            if (void* view = MapViewOfFile (handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (Block)))
            {
                block = static_cast<Block*> (view);
                mapping = handle;
                shared = true;
            }
            else
            {
                CloseHandle (handle);
            }
        }
       #elif defined (__linux__)
        // gemeinsamer Speicher dieses Benutzers (/dev/shm), neu angelegt mit Nullen gefüllt
        const int fd = shm_open (("/" + key + "-" + std::to_string (getuid())).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd >= 0)
        {
            if (ftruncate (fd, (off_t) sizeof (Block)) == 0)
                if (void* view = mmap (nullptr, sizeof (Block), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); view != MAP_FAILED)
                {
                    block = static_cast<Block*> (view);
                    shared = true;
                }
            close (fd);
        }
       #endif

        if (block == nullptr)
        {
            // Notlösung: Speicher nur in diesem Prozess (Instanzen im selben Prozess finden sich trotzdem)
            static std::mutex mutex;
            static std::map<std::string, std::unique_ptr<char[]>> blocks;
            const std::lock_guard<std::mutex> lock (mutex);
            auto& mem = blocks[key];
            if (mem == nullptr)
            {
                mem.reset (new char[sizeof (Block)]);
                std::memset (mem.get(), 0, sizeof (Block));
            }
            block = reinterpret_cast<Block*> (mem.get());
        }

        static std::atomic<uint32_t> counter { 1 };
        const auto seed = (uint64_t) nowMs() * 2654435761u ^ (uint64_t) (uintptr_t) this ^ ((uint64_t) counter.fetch_add (7919) << 20);
       #ifdef _WIN32
        instanceId = (uint32_t) (seed ^ ((uint64_t) GetCurrentProcessId() << 12) ^ (seed >> 29));
       #elif defined (__linux__)
        instanceId = (uint32_t) (seed ^ ((uint64_t) getpid() << 12) ^ (seed >> 29));
       #else
        instanceId = (uint32_t) (seed ^ (seed >> 29));
       #endif
        if (instanceId == 0)
            instanceId = 1;

        mine.id = instanceId;
        claimSlot();
    }

    RoomLink::~RoomLink()
    {
        if (auto* s = mySlot())
        {
            s->beat.store (0);
            s->owner.store (0);
        }

       #ifdef _WIN32
        if (shared)
        {
            UnmapViewOfFile (block);
            CloseHandle (static_cast<HANDLE> (mapping));
        }
       #elif defined (__linux__)
        if (shared)
            munmap (block, sizeof (Block));
       #endif
    }

    RoomLink::Slot* RoomLink::mySlot() const
    {
        if (slotIndex < 0)
            return nullptr;
        auto& s = block->slots[slotIndex];
        return s.owner.load() == instanceId ? &s : nullptr;
    }

    void RoomLink::claimSlot()
    {
        const auto now = nowMs();
        slotIndex = -1;

        for (int i = 0; i < maxInstances; ++i)
        {
            auto& s = block->slots[i];
            uint32_t owner = s.owner.load();
            const bool stale = owner != 0 && now - s.beat.load() > staleAfterMs;
            if (owner != 0 && ! stale)
                continue;

            if (s.owner.compare_exchange_strong (owner, instanceId))
            {
                s.beat.store (now);
                s.seq.fetch_add (1);
                s.group = 0;
                s.colour = 0;
                s.listenerOnly = 0;
                s.pattern = 0;
                s.pos[0] = s.pos[1] = s.pos[2] = 0.5f;
                s.dirDeg = s.level = 0.0f;
                std::memset (s.name, 0, sizeof (s.name));
                s.seq.fetch_add (1);
                handledMove = s.moveSeq.load();
                slotIndex = i;
                return;
            }
        }
    }

    //==============================================================================
    void RoomLink::publish (const Source& src)
    {
        const int keepGroup = currentGroup.load();
        mine = src;
        mine.id = instanceId;
        mine.group = keepGroup;         // die Gruppe ändert nur setGroup

        auto* s = mySlot();
        if (s == nullptr)
        {
            claimSlot();                // Platz verloren (lange ohne Lebenszeichen): neuen holen
            s = mySlot();
            if (s == nullptr)
                return;
        }

        s->seq.fetch_add (1);
        s->group = mine.group;
        s->colour = mine.colour;
        s->listenerOnly = mine.listenerOnly ? 1 : 0;
        s->pattern = mine.pattern;
        s->pos[0] = mine.x;
        s->pos[1] = mine.y;
        s->pos[2] = mine.z;
        s->dirDeg = mine.dirDeg;
        s->level = mine.level;
        std::memcpy (s->name, mine.name, sizeof (s->name));
        s->name[sizeof (s->name) - 1] = 0;
        s->seq.fetch_add (1);
        s->beat.store (nowMs());
    }

    int RoomLink::list (Source* out, int max) const
    {
        const auto now = nowMs();
        int n = 0;

        for (int i = 0; i < maxInstances && n < max; ++i)
        {
            auto& s = block->slots[i];
            const uint32_t owner = s.owner.load();
            if (owner == 0 || now - s.beat.load() > staleAfterMs)
                continue;

            Source src;
            bool ok = false;
            for (int attempt = 0; attempt < 16 && ! ok; ++attempt)
            {
                const uint32_t before = s.seq.load();
                if ((before & 1u) != 0)
                {
                    pause();
                    continue;
                }
                src.id = owner;
                src.group = s.group;
                src.colour = s.colour;
                src.listenerOnly = s.listenerOnly != 0;
                src.pattern = s.pattern;
                src.x = s.pos[0];
                src.y = s.pos[1];
                src.z = s.pos[2];
                src.dirDeg = s.dirDeg;
                src.level = s.level;
                std::memcpy (src.name, s.name, sizeof (src.name));
                src.name[sizeof (src.name) - 1] = 0;
                ok = s.seq.load() == before;
            }

            if (ok)
            {
                src.self = owner == instanceId;
                out[n++] = src;
            }
        }
        return n;
    }

    int RoomLink::freeColour() const
    {
        Source all[maxInstances];
        const int n = list (all, maxInstances);
        for (int c = 0; c < numColours; ++c)
        {
            bool used = false;
            for (int i = 0; i < n; ++i)
                used = used || (! all[i].self && all[i].colour == c);
            if (! used)
                return c;
        }
        return (int) (instanceId % (uint32_t) numColours);
    }

    //==============================================================================
    int RoomLink::group() const noexcept
    {
        return currentGroup.load();
    }

    namespace
    {
        template <typename Group>
        void lockGroup (Group& g) noexcept
        {
            // kurzer Spinlock; hängt der Halter (abgestürzter Prozess), wird er nach kurzer Zeit übergangen
            for (int i = 0; i < 20000; ++i)
            {
                if (g.lock.exchange (1) == 0)
                    return;
                pause();
            }
        }
    }

    bool RoomLink::setGroup (int newGroup, RoomState& own)
    {
        newGroup = newGroup < 0 ? 0 : (newGroup > numGroups ? numGroups : newGroup);

        bool adopted = false;
        if (newGroup > 0)
        {
            // gibt es dort schon jemanden?
            Source all[maxInstances];
            const int n = list (all, maxInstances);
            bool others = false;
            for (int i = 0; i < n; ++i)
                others = others || (! all[i].self && all[i].group == newGroup);

            auto& g = block->groups[newGroup];
            lockGroup (g);
            if (others && g.valid != 0)
            {
                for (int i = 0; i < numRoomFields; ++i)
                    own.v[i] = g.room[i];
                adopted = true;
            }
            else
            {
                g.seq.fetch_add (1);
                for (int i = 0; i < numRoomFields; ++i)
                    g.room[i] = own.v[i];
                g.valid = 1;
                g.writer = instanceId;
                g.seq.fetch_add (1);
            }
            g.lock.store (0);
        }

        currentGroup.store (newGroup);
        mine.group = newGroup;
        publish (mine);
        return adopted;
    }

    void RoomLink::localChange (int field, float value)
    {
        const int current = currentGroup.load();
        if (current <= 0 || field < 0 || field >= numRoomFields)
            return;

        auto& g = block->groups[current];
        lockGroup (g);
        if (g.room[field] != value || g.valid == 0)
        {
            g.seq.fetch_add (1);
            g.room[field] = value;
            g.writer = instanceId;
            g.seq.fetch_add (1);
        }
        g.lock.store (0);
    }

    bool RoomLink::groupRoom (RoomState& out) const
    {
        const int current = currentGroup.load();
        if (current <= 0)
            return false;

        // Lebenszeichen auch von hier: der Audio-Thread läuft weiter, wenn die Oberfläche einmal hängt
        if (auto* s = mySlot())
            s->beat.store (nowMs());

        auto& g = block->groups[current];
        for (int attempt = 0; attempt < 32; ++attempt)
        {
            const uint32_t before = g.seq.load();
            if ((before & 1u) == 0 && g.valid != 0)
            {
                RoomState copy;
                for (int i = 0; i < numRoomFields; ++i)
                    copy.v[i] = g.room[i];
                if (g.seq.load() == before)
                {
                    out = copy;
                    return true;
                }
            }
            else if (g.valid == 0)
            {
                return false;
            }
            pause();
        }
        return false;
    }

    //==============================================================================
    void RoomLink::requestMove (uint32_t targetId, float x, float y, float z)
    {
        for (int i = 0; i < maxInstances; ++i)
        {
            auto& s = block->slots[i];
            if (s.owner.load() != targetId)
                continue;
            s.move[0] = x;
            s.move[1] = y;
            s.move[2] = z;
            s.moveSeq.fetch_add (1);
            return;
        }
    }

    bool RoomLink::takeMoveRequest (float& x, float& y, float& z)
    {
        auto* s = mySlot();
        if (s == nullptr)
            return false;
        const uint32_t seq = s->moveSeq.load();
        if (seq == handledMove)
            return false;
        handledMove = seq;
        x = s->move[0];
        y = s->move[1];
        z = s->move[2];
        return true;
    }
}
