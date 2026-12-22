#include "RoomModels.h"

using namespace juce;
using namespace r3d;

namespace r3dui
{
    namespace
    {
        constexpr float twoPi = 6.283185307f;

        Vec3 cross (Vec3 a, Vec3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

        /** Baut Flächen in einen Körper. Die Normale zeigt immer vom angegebenen Inneren weg. */
        struct Builder
        {
            explicit Builder (Mesh& target) : m (target) {}

            void poly (std::initializer_list<Vec3> points, Colour colour, Vec3 inside)
            {
                Face f;
                Vec3 centre;
                for (const auto& p : points)
                {
                    if (f.n >= 8)
                        break;
                    f.v[f.n++] = p;
                    centre = centre + p;
                    m.lo = { jmin (m.lo.x, p.x), jmin (m.lo.y, p.y), jmin (m.lo.z, p.z) };
                    m.hi = { jmax (m.hi.x, p.x), jmax (m.hi.y, p.y), jmax (m.hi.z, p.z) };
                }
                if (f.n < 3)
                    return;

                centre = centre * (1.0f / (float) f.n);
                Vec3 normal = cross (f.v[1] - f.v[0], f.v[2] - f.v[0]);
                const float len = normal.length();
                if (len < 1.0e-9f)
                    return;
                normal = normal * (1.0f / len);
                if (normal.dot (centre - inside) < 0.0f)
                    normal = normal * -1.0f;
                f.normal = normal;
                f.colour = colour;
                m.faces.push_back (f);
            }

            /** Quader; Deckfläche auf Wunsch in anderer Farbe. */
            void box (Vec3 lo, Vec3 hi, Colour side, Colour top)
            {
                const Vec3 c = (lo + hi) * 0.5f;
                poly ({ { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { lo.x, lo.y, hi.z } }, side, c);
                poly ({ { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { hi.x, lo.y, hi.z } }, side, c);
                poly ({ { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z } }, side, c);
                poly ({ { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } }, side, c);
                poly ({ { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } }, top, c);
            }

            void box (Vec3 lo, Vec3 hi, Colour colour) { box (lo, hi, colour, colour); }

            /** Quader, der sich nach oben verjüngt (Fahrzeugkabine): Einzug je Seite in Metern. */
            void taperedBox (Vec3 lo, Vec3 hi, float insetX, float insetY0, float insetY1, Colour side, Colour top)
            {
                const Vec3 c = (lo + hi) * 0.5f;
                const Vec3 b0 { lo.x, lo.y, lo.z }, b1 { hi.x, lo.y, lo.z }, b2 { hi.x, hi.y, lo.z }, b3 { lo.x, hi.y, lo.z };
                const Vec3 t0 { lo.x + insetX, lo.y + insetY0, hi.z }, t1 { hi.x - insetX, lo.y + insetY0, hi.z },
                           t2 { hi.x - insetX, hi.y - insetY1, hi.z }, t3 { lo.x + insetX, hi.y - insetY1, hi.z };
                poly ({ b0, b1, t1, t0 }, side, c);
                poly ({ b1, b2, t2, t1 }, side, c);
                poly ({ b2, b3, t3, t2 }, side, c);
                poly ({ b3, b0, t0, t3 }, side, c);
                poly ({ t0, t1, t2, t3 }, top, c);
            }

            /** Prisma, Kegelstumpf oder Kegel (r1 = 0) entlang einer Achse (0 = X, 1 = Y, 2 = Z). */
            void prism (int axis, Vec3 base, float r0, float r1, float length, int sides, Colour side, Colour cap, float phase = 0.0f)
            {
                sides = jlimit (3, 8, sides);
                auto ring = [&] (float along, float radius, int k)
                {
                    const float a = phase + twoPi * (float) k / (float) sides;
                    const float u = radius * std::cos (a), v = radius * std::sin (a);
                    Vec3 p = base;
                    if (axis == 0)      { p.x += along; p.y += u; p.z += v; }
                    else if (axis == 1) { p.y += along; p.x += u; p.z += v; }
                    else                { p.z += along; p.x += u; p.y += v; }
                    return p;
                };

                Vec3 inside = base;
                if (axis == 0) inside.x += 0.5f * length; else if (axis == 1) inside.y += 0.5f * length; else inside.z += 0.5f * length;

                for (int k = 0; k < sides; ++k)
                {
                    if (r1 <= 1.0e-4f)      poly ({ ring (0.0f, r0, k), ring (0.0f, r0, k + 1), ring (length, 0.0f, k) }, side, inside);
                    else if (r0 <= 1.0e-4f) poly ({ ring (0.0f, 0.0f, k), ring (length, r1, k + 1), ring (length, r1, k) }, side, inside);
                    else                    poly ({ ring (0.0f, r0, k), ring (0.0f, r0, k + 1), ring (length, r1, k + 1), ring (length, r1, k) }, side, inside);
                }

                for (int end = 0; end < 2; ++end)
                {
                    const float radius = end == 0 ? r0 : r1;
                    if (radius <= 1.0e-4f)
                        continue;
                    Face f;
                    Vec3 centre;
                    for (int k = 0; k < sides; ++k)
                    {
                        f.v[f.n++] = ring (end == 0 ? 0.0f : length, radius, k);
                        centre = centre + f.v[k];
                    }
                    centre = centre * (1.0f / (float) sides);
                    Vec3 normal = centre - inside;
                    const float len = normal.length();
                    f.normal = len > 1.0e-9f ? normal * (1.0f / len) : Vec3 { 0.0f, 0.0f, 1.0f };
                    f.colour = cap;
                    for (int k = 0; k < f.n; ++k)
                    {
                        m.lo = { jmin (m.lo.x, f.v[k].x), jmin (m.lo.y, f.v[k].y), jmin (m.lo.z, f.v[k].z) };
                        m.hi = { jmax (m.hi.x, f.v[k].x), jmax (m.hi.y, f.v[k].y), jmax (m.hi.z, f.v[k].z) };
                    }
                    m.faces.push_back (f);
                }
            }

            Mesh& m;
        };

        /** Lage im Gegenstand: u quer (0..1), v von der Rückseite (0) nach vorn (1), z absolut. */
        struct Frame
        {
            Frame (const PlacedItem& item, int facingIn) : it (item), facing (facingIn),
                w (item.hi.x - item.lo.x), d (item.hi.y - item.lo.y) {}

            Vec3 at (float u, float v, float z) const
            {
                switch (facing)
                {
                    case 0:  return { it.lo.x + u * w, it.hi.y - v * d, z };
                    case 1:  return { it.hi.x - u * w, it.lo.y + v * d, z };
                    case 2:  return { it.lo.x + v * w, it.lo.y + u * d, z };
                    default: return { it.hi.x - v * w, it.hi.y - u * d, z };
                }
            }

            /** Breite quer (entlang u) und Tiefe (entlang v) in Metern. */
            float across() const { return facing < 2 ? w : d; }
            float along() const  { return facing < 2 ? d : w; }

            /** Achse (0 = X, 1 = Y), die nach vorn zeigt, und ihr Vorzeichen. */
            int frontAxis() const    { return facing < 2 ? 1 : 0; }
            float frontSign() const  { return facing == 0 || facing == 3 ? -1.0f : 1.0f; }

            const PlacedItem& it;
            int facing;
            float w, d;
        };

        struct Maker
        {
            Maker (Mesh& mesh, const Frame& frame) : b (mesh), f (frame) {}

            void box (float u0, float v0, float z0, float u1, float v1, float z1, Colour side, Colour top)
            {
                const Vec3 p = f.at (u0, v0, z0), q = f.at (u1, v1, z1);
                b.box ({ jmin (p.x, q.x), jmin (p.y, q.y), jmin (p.z, q.z) }, { jmax (p.x, q.x), jmax (p.y, q.y), jmax (p.z, q.z) }, side, top);
            }

            void box (float u0, float v0, float z0, float u1, float v1, float z1, Colour colour) { box (u0, v0, z0, u1, v1, z1, colour, colour); }

            /** Scheibe auf der Vorderseite (Lautsprecher-Membran, Lenkrad). */
            void disc (float u, float v, float z, float radius, float thickness, Colour colour)
            {
                Vec3 base = f.at (u, v, z);
                const float sign = f.frontSign();
                if (sign < 0.0f)
                {
                    if (f.frontAxis() == 1) base.y -= thickness; else base.x -= thickness;
                }
                b.prism (f.frontAxis(), base, radius, radius, thickness, 8, colour, colour, 0.39f);
            }

            /** Vier Beine unter einer Platte. */
            void legs (float z0, float z1, float inset, float thickness, Colour colour)
            {
                const float tu = thickness / jmax (0.05f, f.across()), tv = thickness / jmax (0.05f, f.along());
                for (float u : { inset, 1.0f - inset - tu })
                    for (float v : { inset, 1.0f - inset - tv })
                        box (u, v, z0, u + tu, v + tv, z1, colour);
            }

            Builder b;
            const Frame& f;
        };
    }

    //==============================================================================
    int facingOf (const PlacedItem& it, const Geometry& g)
    {
        if (it.kind == ItemKind::carSeat || it.kind == ItemKind::carBench || it.kind == ItemKind::person
            || it.kind == ItemKind::seatRow || it.kind == ItemKind::audience)
            return 1;
        if (it.kind == ItemKind::dashboard || it.kind == ItemKind::car || it.kind == ItemKind::orchestraSeat || it.kind == ItemKind::lectern)
            return 0;

        const float w = it.hi.x - it.lo.x, d = it.hi.y - it.lo.y;
        const float cx = 0.5f * (it.lo.x + it.hi.x), cy = 0.5f * (it.lo.y + it.hi.y);
        if (w >= d)
            return cy >= 0.5f * g.D ? 0 : 1;
        return cx < 0.5f * g.W ? 2 : 3;
    }

    Colour itemColour (ItemKind kind)
    {
        switch (kind)
        {
            case ItemKind::couch: case ItemKind::armchair: case ItemKind::carSeat: case ItemKind::carBench: return col::fabric;
            case ItemKind::rug:       return col::rug;
            case ItemKind::bassTrap: case ItemKind::panel: return col::foamLight;
            case ItemKind::speaker: case ItemKind::rack: case ItemKind::keyboard: case ItemKind::djBooth: case ItemKind::dashboard: return col::dark.brighter (0.25f);
            case ItemKind::curtain:   return col::curtain;
            case ItemKind::plant: case ItemKind::bush: return col::leaf;
            case ItemKind::tree:      return col::bark;
            case ItemKind::pillar: case ItemKind::altar: case ItemKind::stairs:
            case ItemKind::stairBlock: case ItemKind::landing: return col::stone;
            case ItemKind::bathtub: case ItemKind::sink: case ItemKind::toilet: return col::porcelain;
            case ItemKind::car:       return col::car;
            case ItemKind::tyres:     return col::darker.brighter (0.2f);
            case ItemKind::stage:     return col::woodLight;
            case ItemKind::bar: case ItemKind::shelf: case ItemKind::console: case ItemKind::door: return col::woodDark;
            case ItemKind::person:    return col::fabricDark.brighter (0.3f);
            case ItemKind::hayBale:   return col::straw;
            case ItemKind::concretePillar: return col::concrete;
            case ItemKind::opening:   return col::sky;
            case ItemKind::podium: case ItemKind::balcony: return col::woodLight;
            case ItemKind::seatRow:   return col::curtain;
            case ItemKind::audience:  return col::fabricDark.brighter (0.3f);
            case ItemKind::riser:     return col::curtainDark;
            case ItemKind::screen:    return col::porcelain;
            case ItemKind::orchestraSeat: return col::dark.brighter (0.25f);
            default:                  return col::wood;
        }
    }

    //==============================================================================
    void buildItemMeshes (const PlacedItem& it, const Geometry& geo, int index, std::vector<Mesh>& out)
    {
        if (it.kind == ItemKind::stairBlock)
            return;     // nur für den Klang; gezeichnet wird die Treppe Stufe für Stufe

        Mesh mesh;
        const Frame frame (it, facingOf (it, geo));
        Maker k (mesh, frame);
        auto& b = k.b;

        const Vec3 lo = it.lo, hi = it.hi;
        const float w = hi.x - lo.x, d = hi.y - lo.y, h = hi.z - lo.z;
        const float cx = 0.5f * (lo.x + hi.x), cy = 0.5f * (lo.y + hi.y), z0 = lo.z;
        const float across = frame.across(), along = frame.along();
        const Colour c = itemColour (it.kind);

        switch (it.kind)
        {
            case ItemKind::couch:
            case ItemKind::armchair:
            case ItemKind::carSeat:
            case ItemKind::carBench:
            {
                // Die Teile stehen als Säulen nebeneinander und überlappen sich im Grundriss nicht: Lehne, Armlehnen,
                // jedes Sitzkissen. Jede Säule ist ein eigener Körper - so stimmt die Reihenfolge beim Zeichnen aus
                // jedem Blickwinkel (Kissen, die in einem Körper auf dem Sitz lagen, sprangen beim Drehen durch).
                const bool arms = it.kind == ItemKind::couch || it.kind == ItemKind::armchair;
                const float arm = arms ? jmin (0.2f, 0.16f / jmax (0.3f, across)) : 0.0f;
                const float back = 0.26f;
                auto column = [&] (float u0, float v0, float u1, float v1, float top, Colour side, Colour topColour, float seatAt)
                {
                    Mesh part;
                    Maker m (part, frame);
                    if (seatAt > 0.0f)
                    {
                        m.box (u0, v0, z0, u1, v1, seatAt, col::fabricDark);       // Unterbau
                        m.box (u0, v0, seatAt, u1, v1, top, side, topColour);     // Kissen, bündig darauf
                    }
                    else
                    {
                        m.box (u0, v0, z0, u1, v1, top, side, topColour);
                    }
                    out.push_back (std::move (part));
                };

                column (0.0f, 0.0f, 1.0f, back, hi.z, col::fabric, col::fabric.brighter (0.15f), 0.0f);
                if (arms)
                {
                    column (0.0f, back, arm, 1.0f, z0 + 0.66f * h, col::fabric, col::fabric.brighter (0.1f), 0.0f);
                    column (1.0f - arm, back, 1.0f, 1.0f, z0 + 0.66f * h, col::fabric, col::fabric.brighter (0.1f), 0.0f);
                }
                const int cushions = it.kind == ItemKind::carBench ? 3 : jlimit (1, 4, roundToInt (across / 0.75f));
                const float span = (1.0f - 2.0f * arm) / (float) cushions;
                for (int i = 0; i < cushions; ++i)
                    column (arm + span * (float) i, back, arm + span * (float) (i + 1), 1.0f, z0 + 0.52f * h,
                            col::cushion.darker (0.12f), i % 2 == 0 ? col::cushion : col::cushion.brighter (0.06f), z0 + 0.40f * h);

                if (it.kind == ItemKind::carSeat || it.kind == ItemKind::carBench)
                    for (int i = 0; i < (it.kind == ItemKind::carSeat ? 1 : 2); ++i)      // Kopfstützen, über der Lehne
                    {
                        const float u = it.kind == ItemKind::carSeat ? 0.5f : (i == 0 ? 0.2f : 0.8f);
                        k.box (u - 0.14f * 0.5f / jmax (0.3f, across), 0.06f, hi.z, u + 0.14f * 0.5f / jmax (0.3f, across), 0.22f, hi.z + 0.18f * h, col::fabricDark);
                    }
                break;
            }

            case ItemKind::pew:
                k.box (0.0f, 0.2f, z0 + 0.40f * h, 1.0f, 1.0f, z0 + 0.48f * h, col::wood);
                k.box (0.0f, 0.0f, z0 + 0.15f * h, 1.0f, 0.14f, hi.z, col::woodDark, col::wood);
                for (float u : { 0.0f, 0.5f - 0.012f, 1.0f - 0.025f })
                    k.box (u, 0.0f, z0, u + 0.025f, 1.0f, z0 + 0.62f * h, col::woodDark);
                break;

            case ItemKind::table:
            case ItemKind::desk:
            case ItemKind::workbench:
                k.box (0.0f, 0.0f, hi.z - 0.07f, 1.0f, 1.0f, hi.z, col::woodDark, col::wood);
                k.legs (z0, hi.z - 0.07f, 0.04f, 0.07f, col::woodDark);
                if (it.kind == ItemKind::workbench)
                {
                    k.box (0.04f, 0.06f, z0 + 0.25f * h, 0.96f, 0.94f, z0 + 0.3f * h, col::wood);                // Ablage
                    k.box (0.08f, 0.55f, hi.z, 0.22f, 0.95f, hi.z + 0.16f, col::metal);                             // Schraubstock
                    k.box (0.55f, 0.15f, hi.z, 0.88f, 0.6f, hi.z + 0.2f, Colour (0xffc0463c), Colour (0xffd4584c));  // Werkzeugkasten
                }
                break;

            case ItemKind::tableRound:
            {
                const float r = 0.5f * jmin (w, d);
                b.prism (2, { cx, cy, z0 }, 0.55f * r, 0.5f * r, 0.04f, 8, col::woodDark, col::woodDark);
                b.prism (2, { cx, cy, z0 + 0.04f }, 0.09f * r + 0.02f, 0.09f * r + 0.02f, h - 0.1f, 6, col::metal, col::metal);
                b.prism (2, { cx, cy, hi.z - 0.06f }, r, r, 0.06f, 8, c.darker (0.25f), c, 0.39f);
                break;
            }

            case ItemKind::stool:
            {
                const float r = 0.5f * jmin (w, d);
                b.prism (2, { cx, cy, z0 }, 0.8f * r, 0.7f * r, 0.03f, 6, col::metal, col::metal);
                b.prism (2, { cx, cy, z0 + 0.03f }, 0.03f, 0.03f, h - 0.1f, 6, col::metal, col::metal);
                b.prism (2, { cx, cy, hi.z - 0.07f }, r, r, 0.07f, 8, col::curtainDark, col::curtain, 0.39f);
                break;
            }

            case ItemKind::console:
                k.box (0.0f, 0.12f, z0, 1.0f, 1.0f, z0 + 0.82f * h, col::woodDark);
                k.box (0.03f, 0.3f, z0 + 0.82f * h, 0.97f, 0.98f, z0 + 0.88f * h, col::darker.brighter (0.1f), col::dark.brighter (0.2f));
                k.box (0.03f, 0.1f, z0 + 0.82f * h, 0.97f, 0.3f, hi.z + 0.1f, col::dark, col::dark.brighter (0.3f));       // Meterbrücke
                for (int i = 0; i < 8; ++i)      // Fader
                    k.box (0.08f + 0.11f * (float) i, 0.45f + 0.04f * (float) ((i * 5) % 7), z0 + 0.88f * h, 0.11f + 0.11f * (float) i,
                           0.5f + 0.04f * (float) ((i * 5) % 7), z0 + 0.9f * h, i % 4 == 2 ? Colour (0xfff97316) : col::porcelain);
                for (float u : { 0.2f, 0.54f })   // Bildschirme
                    k.box (u, 0.14f, hi.z + 0.12f, u + 0.26f, 0.18f, hi.z + 0.55f, col::darker, col::darker.brighter (0.2f));
                break;

            case ItemKind::speaker:
                if (jmin (w, d) > 0.9f)
                {
                    // Bühnen-Stack: Bass unten, Topteil oben, je eine Membran
                    k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, z0 + 0.55f * h, col::dark, col::dark.brighter (0.2f));
                    k.box (0.08f, 0.1f, z0 + 0.55f * h, 0.92f, 1.0f, hi.z, col::darker.brighter (0.15f), col::dark.brighter (0.25f));
                    k.disc (0.5f, 1.0f, z0 + 0.28f * h, 0.36f * jmin (across, 0.5f * h), 0.03f, col::metal.darker (0.3f));
                    k.disc (0.5f, 1.0f, z0 + 0.78f * h, 0.24f * jmin (across, 0.5f * h), 0.03f, col::metal.darker (0.3f));
                }
                else if (h > 1.1f)
                {
                    // Monitor auf Stativ
                    const float cabinet = jmin (0.5f, 0.38f * h);
                    k.box (0.2f, 0.2f, z0, 0.8f, 0.8f, z0 + 0.03f, col::metal);
                    k.box (0.44f, 0.44f, z0 + 0.03f, 0.56f, 0.56f, hi.z - cabinet, col::metal);
                    k.box (0.0f, 0.0f, hi.z - cabinet, 1.0f, 1.0f, hi.z, col::dark, col::dark.brighter (0.2f));
                    k.disc (0.5f, 1.0f, hi.z - 0.62f * cabinet, 0.3f * across, 0.02f, col::metal);
                    k.disc (0.5f, 1.0f, hi.z - 0.2f * cabinet, 0.12f * across, 0.02f, col::metal.brighter (0.2f));
                }
                else
                {
                    k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::dark, col::dark.brighter (0.2f));
                    k.disc (0.5f, 1.0f, z0 + 0.5f * h, 0.3f * jmin (across, h), 0.02f, col::metal);
                }
                break;

            case ItemKind::bassTrap:
            {
                // Dreieckssäule in der Raumecke
                const bool left = cx < 0.5f * geo.W, back = cy > 0.5f * geo.D;
                const Vec3 corner { left ? lo.x : hi.x, back ? hi.y : lo.y, z0 };
                const Vec3 a { left ? hi.x : lo.x, corner.y, z0 }, e { corner.x, back ? lo.y : hi.y, z0 };
                const Vec3 up { 0.0f, 0.0f, h }, inside = (corner + a + e) * (1.0f / 3.0f) + up * 0.5f;
                b.poly ({ a, e, e + up, a + up }, col::foamLight, inside);
                b.poly ({ corner + up, a + up, e + up }, col::foam.brighter (0.3f), inside);
                for (int i = 1; i < 6; ++i)      // Rillen im Schaum
                {
                    const Vec3 zs { 0.0f, 0.0f, h * (float) i / 6.0f };
                    const Vec3 out2 = (a + e) * 0.5f - corner;
                    const Vec3 shift = out2 * (0.02f / jmax (0.01f, out2.length()));
                    b.poly ({ a + zs + shift, e + zs + shift, e + zs + shift + Vec3 { 0.0f, 0.0f, 0.04f }, a + zs + shift + Vec3 { 0.0f, 0.0f, 0.04f } },
                            col::foam, inside);
                }
                break;
            }

            case ItemKind::panel:
            {
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::foam, col::foam);
                const int ridges = jlimit (3, 8, roundToInt (across / 0.3f));
                for (int i = 0; i < ridges; ++i)      // Keile aus Schaum
                    k.box (((float) i + 0.15f) / (float) ridges, 1.0f, z0 + 0.04f, ((float) i + 0.85f) / (float) ridges, 1.0f + 0.05f / jmax (0.05f, along),
                           hi.z - 0.04f, col::foamLight, col::foamLight.brighter (0.2f));
                break;
            }

            case ItemKind::rack:
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::dark, col::dark.brighter (0.25f));
                for (int i = 0; i < 5; ++i)
                    k.box (0.06f, 1.0f, z0 + h * (0.1f + 0.17f * (float) i), 0.94f, 1.0f + 0.02f / jmax (0.05f, along), z0 + h * (0.22f + 0.17f * (float) i),
                           i % 2 == 0 ? col::metal.darker (0.4f) : col::metal.darker (0.15f));
                break;

            case ItemKind::keyboard:
                for (float u : { 0.12f, 0.82f })
                    k.box (u, 0.3f, z0, u + 0.06f, 0.7f, hi.z - 0.1f, col::metal);
                k.box (0.0f, 0.1f, hi.z - 0.1f, 1.0f, 0.9f, hi.z, col::dark, col::dark.brighter (0.2f));
                k.box (0.03f, 0.45f, hi.z, 0.97f, 0.86f, hi.z + 0.015f, col::porcelain);
                break;

            case ItemKind::rug:
                mesh.flat = true;
                b.box (lo, { hi.x, hi.y, lo.z + 0.02f }, col::rug, col::rug);
                b.box ({ lo.x + 0.08f * w, lo.y + 0.08f * d, lo.z + 0.02f }, { hi.x - 0.08f * w, hi.y - 0.08f * d, lo.z + 0.025f }, col::rugLight, col::rug.brighter (0.12f));
                break;

            case ItemKind::bar:
                k.box (0.0f, 0.05f, z0, 1.0f, 0.95f, hi.z - 0.06f, col::woodDark);
                k.box (-0.02f, 0.0f, hi.z - 0.06f, 1.02f, 1.08f, hi.z, col::wood.darker (0.2f), col::wood);
                for (int i = 0; i < 5; ++i)      // Flaschen
                {
                    const Vec3 p = frame.at (0.12f + 0.18f * (float) i, 0.2f, hi.z);
                    static const uint32 glass[] = { 0xff86efac, 0xfffbbf24, 0xff93c5fd };
                    b.prism (2, p, 0.04f, 0.04f, 0.2f, 6, Colour (glass[i % 3]), Colour (glass[i % 3]));
                    b.prism (2, { p.x, p.y, p.z + 0.2f }, 0.04f, 0.0f, 0.1f, 6, Colour (glass[i % 3]), Colour (glass[i % 3]));
                }
                break;

            case ItemKind::stage:
                mesh.fades = false;
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::woodDark, col::woodLight);
                for (int i = 1; i < 6; ++i)      // Dielen
                    k.box (0.0f, (float) i / 6.0f - 0.004f, hi.z, 1.0f, (float) i / 6.0f + 0.004f, hi.z + 0.004f, col::wood.darker (0.2f));
                break;

            case ItemKind::curtain:
            {
                // Falten: dreieckige Säulen nebeneinander
                const bool alongX = w >= d;
                const float length = alongX ? w : d, thick = jmax (0.09f, 0.8f * (alongX ? d : w));
                const int folds = jlimit (2, 40, roundToInt (length / 0.3f));
                for (int i = 0; i < folds; ++i)
                {
                    const float t = ((float) i + 0.5f) / (float) folds;
                    const Vec3 p { alongX ? lo.x + t * w : cx, alongX ? cy : lo.y + t * d, z0 };
                    const Colour shadeColour = i % 2 == 0 ? col::curtain : col::curtainDark;
                    b.prism (2, p, thick, thick, h, 3, shadeColour, shadeColour, (alongX ? 0.52f : 0.0f) + (i % 2 == 0 ? 0.0f : 1.05f));
                }
                break;
            }

            case ItemKind::sideboard:
                k.box (0.0f, 0.0f, z0 + 0.12f, 1.0f, 1.0f, hi.z, col::wood, col::woodLight);
                k.legs (z0, z0 + 0.12f, 0.04f, 0.05f, col::woodDark);
                k.box (0.47f, 0.4f, hi.z, 0.53f, 0.6f, hi.z + 0.06f, col::darker);
                k.box (0.14f, 0.45f, hi.z + 0.06f, 0.86f, 0.55f, hi.z + 0.78f, col::darker, col::dark);
                break;

            case ItemKind::shelf:
            {
                k.box (0.0f, 0.0f, z0, 1.0f, 0.08f, hi.z, col::woodDark);
                k.box (0.0f, 0.0f, z0, 0.03f, 1.0f, hi.z, col::wood);
                k.box (0.97f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::wood);
                static const uint32 books[] = { 0xffe2725b, 0xff6aa7d8, 0xffe8c468, 0xff7fb685, 0xffb08bd6 };
                for (int level = 0; level < 5; ++level)
                {
                    const float z = z0 + h * (float) level / 5.0f;
                    k.box (0.0f, 0.0f, z, 1.0f, 1.0f, z + 0.04f, col::wood);
                    for (int i = 0; i < 4; ++i)
                    {
                        const float u = 0.06f + 0.23f * (float) i;
                        const float tall = 0.22f + 0.05f * (float) ((i + level * 2) % 3);
                        if ((i + level) % 4 != 3)
                            k.box (u, 0.15f, z + 0.04f, u + 0.17f, 0.85f, z + 0.04f + jmin (tall, 0.16f * h), Colour (books[(i + level * 3) % 5]));
                    }
                }
                k.box (0.0f, 0.0f, hi.z - 0.04f, 1.0f, 1.0f, hi.z, col::wood);
                break;
            }

            case ItemKind::plant:
            {
                const float r = 0.5f * jmin (w, d);
                b.prism (2, { cx, cy, z0 }, 0.45f * r, 0.62f * r, 0.28f * h, 6, col::terracotta, col::terracotta.darker (0.3f));
                b.prism (2, { cx, cy, z0 + 0.28f * h }, 0.12f * r, 1.25f * r, 0.3f * h, 6, col::leafDark, col::leafDark, 0.3f);
                b.prism (2, { cx, cy, z0 + 0.58f * h }, 1.25f * r, 0.0f, 0.42f * h, 6, col::leaf, col::leaf, 0.3f);
                break;
            }

            case ItemKind::bush:
            {
                mesh.fades = false;
                const float r = 0.5f * jmin (w, d);
                for (int i = 0; i < 3; ++i)
                {
                    const float a = 2.1f * (float) i + (float) index;
                    const Vec3 p { cx + 0.35f * r * std::cos (a), cy + 0.35f * r * std::sin (a), z0 };
                    const float size = r * (0.85f - 0.12f * (float) i), top = h * (1.0f - 0.15f * (float) i);
                    const Colour leaf = i % 2 == 0 ? col::leaf : col::leafDark;
                    b.prism (2, p, 0.5f * size, size, 0.45f * top, 6, leaf.darker (0.15f), leaf, 0.5f * (float) i);
                    b.prism (2, { p.x, p.y, z0 + 0.45f * top }, size, 0.0f, 0.55f * top, 6, leaf, leaf, 0.5f * (float) i);
                }
                break;
            }

            case ItemKind::tree:
            {
                mesh.fades = false;
                const float r = 0.5f * jmin (w, d), scale = h / 14.0f;
                const bool pine = index % 3 != 1;
                const float trunk = pine ? 0.3f * h : 0.42f * h;
                b.prism (2, { cx, cy, z0 }, 1.25f * r, 0.75f * r, trunk, 6, col::bark, col::bark, 0.2f * (float) index);

                if (pine)
                {
                    // Nadelbaum: drei Kegel übereinander
                    const float radii[] = { 2.5f, 1.9f, 1.25f };
                    for (int i = 0; i < 3; ++i)
                    {
                        const float zc = z0 + trunk + (h - trunk) * (float) i * 0.27f;
                        const float top = i == 2 ? hi.z - zc : (h - trunk) * 0.46f;
                        const Colour leaf = i % 2 == 0 ? col::leafDark : col::leaf.darker (0.12f);
                        b.prism (2, { cx, cy, zc }, radii[i] * scale, 0.0f, top, 7, leaf, leaf, 0.4f * (float) (index + i));
                    }
                }
                else
                {
                    // Laubbaum: kantige Krone aus zwei Kegelstümpfen und einer Kappe
                    const float crown = 2.7f * scale, base = z0 + trunk, rest = hi.z - base;
                    b.prism (2, { cx, cy, base }, 0.45f * crown, crown, 0.38f * rest, 7, col::leaf.darker (0.2f), col::leaf, 0.3f * (float) index);
                    b.prism (2, { cx, cy, base + 0.38f * rest }, crown, 0.7f * crown, 0.3f * rest, 7, col::leaf, col::leaf, 0.3f * (float) index);
                    b.prism (2, { cx, cy, base + 0.68f * rest }, 0.7f * crown, 0.0f, 0.32f * rest, 7, col::leaf.brighter (0.12f), col::leaf, 0.3f * (float) index);
                }
                break;
            }

            case ItemKind::pillar:
            {
                const float r = 0.5f * jmin (w, d);
                const float foot = jmin (0.5f, 0.06f * h), cap = jmin (0.6f, 0.07f * h);
                b.box ({ lo.x, lo.y, z0 }, { hi.x, hi.y, z0 + foot }, col::stoneDark, col::stone);
                b.prism (2, { cx, cy, z0 + foot }, 0.74f * r, 0.66f * r, h - foot - cap, 8, col::stone, col::stone, 0.39f);
                b.box ({ lo.x, lo.y, hi.z - cap }, { hi.x, hi.y, hi.z }, col::stoneDark, col::stone);
                break;
            }

            case ItemKind::altar:
                k.box (0.04f, 0.04f, z0, 0.96f, 0.96f, hi.z - 0.08f, col::stone);
                k.box (0.0f, 0.0f, hi.z - 0.08f, 1.0f, 1.0f, hi.z, col::porcelain.darker (0.1f), col::porcelain);
                k.box (0.47f, 0.08f, hi.z, 0.53f, 0.16f, hi.z + 1.3f, col::gold);
                k.box (0.36f, 0.08f, hi.z + 0.8f, 0.64f, 0.16f, hi.z + 0.92f, col::gold);
                for (float u : { 0.14f, 0.83f })      // Kerzen
                {
                    const Vec3 p = frame.at (u, 0.3f, hi.z);
                    b.prism (2, p, 0.05f, 0.05f, 0.45f, 6, col::porcelain, col::gold);
                }
                break;

            case ItemKind::djBooth:
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z - 0.05f, col::dark);
                k.box (-0.01f, -0.02f, hi.z - 0.05f, 1.01f, 1.02f, hi.z, col::darker.brighter (0.25f), col::dark.brighter (0.3f));
                for (float u : { 0.22f, 0.78f })
                {
                    const Vec3 p = frame.at (u, 0.5f, hi.z);
                    b.prism (2, p, 0.17f * jmin (across, 2.2f * along), 0.17f * jmin (across, 2.2f * along), 0.035f, 8, col::darker, col::metal.darker (0.2f));
                }
                k.box (0.42f, 0.25f, hi.z, 0.58f, 0.75f, hi.z + 0.06f, col::metal.darker (0.3f), col::metal);
                k.box (0.1f, 1.0f, z0 + 0.2f * h, 0.9f, 1.0f + 0.02f / jmax (0.05f, along), z0 + 0.7f * h, Colour (0xffff7ac6).darker (0.2f));       // Leuchtband
                break;

            case ItemKind::bathtub:
            {
                const float rim = 0.08f;
                b.box (lo, { hi.x, hi.y, hi.z - 0.12f }, col::porcelain.darker (0.08f), col::water);
                b.box (lo, { lo.x + rim, hi.y, hi.z }, col::porcelain);
                b.box ({ hi.x - rim, lo.y, z0 }, hi, col::porcelain);
                b.box ({ lo.x + rim, lo.y, z0 }, { hi.x - rim, lo.y + rim, hi.z }, col::porcelain);
                b.box ({ lo.x + rim, hi.y - rim, z0 }, { hi.x - rim, hi.y, hi.z }, col::porcelain);
                const Vec3 tap = frame.at (0.5f, 0.06f, hi.z);
                b.prism (2, tap, 0.03f, 0.03f, 0.22f, 6, col::metal, col::metal);
                break;
            }

            case ItemKind::sink:
                k.box (0.3f, 0.15f, z0, 0.7f, 0.65f, hi.z - 0.14f, col::porcelain.darker (0.1f));
                k.box (0.0f, 0.0f, hi.z - 0.14f, 1.0f, 1.0f, hi.z, col::porcelain);
                k.box (0.14f, 0.25f, hi.z, 0.86f, 0.86f, hi.z + 0.004f, col::water);
                k.box (0.47f, 0.06f, hi.z, 0.53f, 0.14f, hi.z + 0.18f, col::metal);
                k.box (0.08f, 0.0f, hi.z + 0.35f, 0.92f, 0.05f, hi.z + 1.0f, Colour (0xffa9c6d6), col::metal);       // Spiegel
                break;

            case ItemKind::toilet:
                k.box (0.08f, 0.0f, z0, 0.92f, 0.28f, hi.z + 0.38f, col::porcelain);
                k.box (0.2f, 0.28f, z0, 0.8f, 0.8f, hi.z - 0.1f, col::porcelain.darker (0.1f));
                k.box (0.1f, 0.26f, hi.z - 0.1f, 0.9f, 1.0f, hi.z, col::porcelain);
                break;

            case ItemKind::dashboard:
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, z0 + 0.72f * h, col::dark);
                k.box (0.0f, 0.0f, z0 + 0.72f * h, 1.0f, 0.7f, hi.z, col::darker.brighter (0.2f), col::dark.brighter (0.15f));
                k.box (0.25f, 1.0f, z0 + 0.7f * h, 0.3f, 1.35f, z0 + 0.78f * h, col::darker);                 // Lenksäule
                k.disc (0.275f, 1.35f, z0 + 0.82f * h, 0.17f, 0.03f, col::darker.brighter (0.1f));           // Lenkrad
                k.box (0.44f, 1.0f, z0 + 0.35f * h, 0.56f, 1.02f, z0 + 0.66f * h, col::metal.darker (0.3f));  // Radio
                break;

            case ItemKind::car:
            {
                // Karosserie, Kabine mit Scheiben, vier Räder
                const bool simple = geo.W * geo.D > 2200.0f;      // großes Parkhaus: viele kleine Autos, weniger Flächen
                static const uint32 paints[] = { 0xff7f8fa6, 0xffb5463f, 0xffd8d4c8, 0xff3f6ea8, 0xff4d5560, 0xffd9a93b };
                const Colour paint (paints[(index * 7 + 3) % 6]);
                const float wheel = jmin (0.33f, 0.23f * h);
                b.box ({ lo.x, lo.y, z0 + 0.6f * wheel }, { hi.x, hi.y, z0 + 0.56f * h }, paint.darker (0.1f), paint);
                b.taperedBox ({ lo.x + 0.04f * w, lo.y + 0.2f * d, z0 + 0.56f * h }, { hi.x - 0.04f * w, hi.y - 0.26f * d, hi.z },
                              0.09f * w, 0.11f * d, 0.07f * d, col::carGlass.brighter (0.25f), paint.brighter (0.08f));
                if (simple)
                    break;
                for (float u : { -0.02f, 0.9f })
                    for (float v : { 0.12f, 0.75f })
                    {
                        const Vec3 p { lo.x + u * w, lo.y + (v + 0.065f) * d, z0 + wheel };
                        b.prism (0, p, wheel, wheel, 0.12f * w, 8, col::darker, col::metal.darker (0.35f));
                    }
                for (float u : { 0.08f, 0.74f })     // Scheinwerfer (vorn = +Y), Rücklichter
                {
                    b.box ({ lo.x + u * w, hi.y, z0 + 0.36f * h }, { lo.x + (u + 0.18f) * w, hi.y + 0.03f, z0 + 0.46f * h }, Colour (0xfffff2c2));
                    b.box ({ lo.x + u * w, lo.y - 0.03f, z0 + 0.38f * h }, { lo.x + (u + 0.18f) * w, lo.y, z0 + 0.46f * h }, Colour (0xffc0392b));
                }
                break;
            }

            case ItemKind::tyres:
            {
                const float r = 0.5f * jmin (w, d);
                for (int i = 0; i < 3; ++i)
                    b.prism (2, { cx + 0.03f * (float) (i - 1), cy, z0 + h * (float) i / 3.0f }, r, r, h / 3.0f - 0.03f, 8, col::darker.brighter (0.12f),
                             col::dark.brighter (0.2f), 0.2f * (float) i);
                break;
            }

            case ItemKind::person:
            {
                // sitzende Figur: Beine, Rumpf, Kopf
                static const uint32 shirts[] = { 0xffc0564b, 0xff4f8a6b, 0xffd9a441, 0xff5b6fb0 };
                const Colour shirt (shirts[index % 4]);
                k.box (0.12f, 0.45f, z0, 0.88f, 1.5f, z0 + 0.2f * h, col::fabricDark.darker (0.3f));
                k.box (0.08f, 0.1f, z0 + 0.1f * h, 0.92f, 0.7f, z0 + 0.68f * h, shirt.darker (0.15f), shirt);
                const Vec3 head = frame.at (0.5f, 0.42f, z0 + 0.72f * h);
                b.prism (2, head, 0.11f, 0.13f, 0.14f * h, 6, col::skin.darker (0.1f), col::skin);
                b.prism (2, { head.x, head.y, head.z + 0.14f * h }, 0.13f, 0.06f, 0.14f * h, 6, Colour (0xff4a3528), Colour (0xff4a3528));
                break;
            }

            case ItemKind::hayBale:
            {
                // Rundballen: liegendes Achteck
                mesh.fades = false;
                const bool alongX = w >= d;
                const float r = 0.5f * h;
                const Vec3 p { alongX ? lo.x : cx, alongX ? cy : lo.y, z0 + r };
                b.prism (alongX ? 0 : 1, p, r, r, alongX ? w : d, 8, col::straw, col::strawDark, 0.39f);
                break;
            }

            case ItemKind::door:
                mesh.fades = false;
                b.box ({ lo.x - 0.06f, lo.y - 0.02f, z0 }, { hi.x + 0.06f, hi.y, hi.z + 0.06f }, col::stoneDark);
                b.box ({ lo.x, lo.y - 0.05f, z0 }, { hi.x, lo.y - 0.02f, hi.z }, col::woodDark, col::wood);
                b.box ({ hi.x - 0.14f, lo.y - 0.08f, z0 + 0.95f }, { hi.x - 0.08f, lo.y - 0.05f, z0 + 1.05f }, col::metal);
                break;

            case ItemKind::concretePillar:
                // Betonstütze mit gelb-schwarzem Anfahrschutz
                b.box (lo, { hi.x, hi.y, z0 + 0.12f * h }, col::concrete.darker (0.1f));
                for (int i = 0; i < 4; ++i)
                    b.box ({ lo.x, lo.y, z0 + (0.12f + 0.08f * (float) i) * h }, { hi.x, hi.y, z0 + (0.20f + 0.08f * (float) i) * h },
                           i % 2 == 0 ? Colour (0xffe8b92e) : col::dark);
                b.box ({ lo.x, lo.y, z0 + 0.44f * h }, hi, col::concrete);
                break;

            case ItemKind::bayLines:
            {
                // Stellplatz-Markierung: weiße Striche zwischen den Plätzen
                mesh.flat = true;
                const int bays = jmax (1, roundToInt (w / 2.65f));
                for (int i = 0; i <= bays; ++i)
                {
                    const float x = lo.x + w * (float) i / (float) bays;
                    b.poly ({ { x - 0.06f, lo.y, 0.01f }, { x + 0.06f, lo.y, 0.01f }, { x + 0.06f, hi.y, 0.01f }, { x - 0.06f, hi.y, 0.01f } },
                            col::porcelain, { x, cy, -1.0f });
                }
                break;
            }

            case ItemKind::opening:
            {
                // offene Seite über der Brüstung: nur von innen zu sehen, die vordere Wand bleibt durchsichtig
                const bool left = cx < 0.5f * geo.W;
                const float x = left ? hi.x : lo.x;
                const Vec3 outside { left ? x - 1.0f : x + 1.0f, cy, 0.5f * (lo.z + hi.z) };
                const int fields = jlimit (3, 12, roundToInt (d / 3.2f));
                for (int i = 0; i < fields; ++i)
                {
                    const float y0 = lo.y + d * ((float) i + 0.04f) / (float) fields, y1 = lo.y + d * ((float) i + 0.96f) / (float) fields;
                    b.poly ({ { x, y0, lo.z }, { x, y1, lo.z }, { x, y1, hi.z }, { x, y0, hi.z } }, col::sky, outside);
                }
                break;
            }

            case ItemKind::podium:
                mesh.flat = true;        // zuerst zeichnen: alles andere steht darauf oder davor
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::woodDark, col::woodLight);
                break;

            case ItemKind::riser:
                // Stufe im Mittelgang
                mesh.fades = false;
                mesh.sortZ = jmax (0.0f, hi.z - 0.3f);
                b.box (lo, hi, col::woodDark, col::curtainDark);
                break;

            case ItemKind::seatRow:
            case ItemKind::audience:
            {
                // In kurzen Stücken gebaut, Unterbau, Lehnen, Sitze und Menschen je als eigener Körper: so stimmt die
                // Reihenfolge beim Zeichnen aus jedem Blickwinkel. In sehr großen Sälen weniger Einzelheiten: Bänke
                // statt Sitze, und nur jeder stride-te Kopf.
                const int seats = jmax (1, roundToInt (across / seatPitch));
                const int stride = jmax (1, (int) std::ceil (geo.W * geo.D / 1250.0f));
                const int chunk = stride == 1 ? 3 : stride < 4 ? 4 : 6;
                const bool people = it.kind == ItemKind::audience, leftBlock = cx < 0.5f * geo.W;
                const float step = 1.0f / (float) seats;

                // Stufe bis zum Boden: genau unter den Sitzen eines Stücks, damit sie immer vor ihnen gezeichnet wird
                const auto addBase = [&] (int from, int to)
                {
                    if (people || z0 <= 0.02f)
                        return;
                    Mesh base;
                    base.fades = false;
                    base.sortZ = jmax (0.0f, z0 - 0.3f);
                    Maker (base, frame).box (step * (float) from, 0.0f, 0.0f, step * (float) to, 1.0f, z0, col::woodDark, col::wood);
                    out.push_back (std::move (base));
                };

                // u = 0 liegt bei facing 1 rechts: im linken Block also am Mittelgang
                const auto fromAisle = [&] (int i) { return leftBlock ? i : seats - 1 - i; };
                for (int first = 0; first < seats;)
                {
                    if (isSideAisle (fromAisle (first)))
                    {
                        addBase (first, first + 1);
                        ++first;
                        continue;
                    }
                    int last = first;
                    while (last < seats && last - first < chunk && ! isSideAisle (fromAisle (last)))
                        ++last;
                    addBase (first, last);

                    if (people)
                    {
                        Mesh crowd;
                        Maker m (crowd, frame);
                        static const uint32 shirts[] = { 0xff4a5568, 0xff8a4b52, 0xff3f6b5c, 0xffb59a6a, 0xff5b6fb0, 0xff2f3440, 0xffa8a29a };
                        if (stride > 1)
                            m.box (step * (float) first, 0.30f, z0, step * (float) last, 0.75f, z0 + 0.62f * h, col::fabricDark.darker (0.2f), col::fabricDark);
                        for (int i = first; i < last; ++i)
                        {
                            if ((i + index) % stride != 0)
                                continue;
                            const float u = step * ((float) i + 0.5f), half = 0.24f * step;
                            const int who = index * 5 + i * 2 + i / 3;
                            const Colour shirt (shirts[who % 7]);
                            if (stride == 1)
                                m.box (u - half, 0.30f, z0, u + half, 0.75f, z0 + 0.62f * h, shirt.darker (0.1f), shirt);
                            m.box (u - 0.55f * half, 0.36f, z0 + 0.66f * h, u + 0.55f * half, 0.72f, hi.z, col::skin.darker (0.1f),
                                   who % 3 == 0 ? Colour (0xffc9a86a) : Colour (0xff4a3528));
                        }
                        out.push_back (std::move (crowd));
                    }
                    else
                    {
                        Mesh backs, cushions;
                        Maker mb (backs, frame), mc (cushions, frame);
                        const int each = stride == 1 ? 1 : last - first;
                        for (int i = first; i < last; i += each)
                        {
                            const float a = step * ((float) i + 0.07f), e = step * ((float) (i + each) - 0.07f);
                            mb.box (a, 0.10f, z0, e, 0.20f, hi.z, col::curtainDark, col::curtain);
                            mc.box (a, 0.20f, z0 + 0.12f, e, 0.52f, z0 + 0.47f * h, col::curtainDark, col::curtain);
                        }
                        out.push_back (std::move (backs));
                        out.push_back (std::move (cushions));
                    }
                    first = last;
                }
                break;
            }

            case ItemKind::screen:
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, hi.z, col::darker);
                k.box (0.015f, 1.0f, z0 + 0.03f * h, 0.985f, 1.0f + 0.02f / jmax (0.05f, along), hi.z - 0.03f * h, col::porcelain);
                break;

            case ItemKind::lectern:
                k.box (0.12f, 0.2f, z0, 0.88f, 0.85f, hi.z - 0.12f, col::woodDark, col::wood);
                k.box (0.0f, 0.0f, hi.z - 0.12f, 1.0f, 1.0f, hi.z, col::wood, col::woodLight);
                k.box (0.47f, 0.7f, hi.z, 0.53f, 0.78f, hi.z + 0.3f, col::dark);       // Mikrofon
                break;

            case ItemKind::balcony:
                k.box (0.0f, 0.0f, z0, 1.0f, 1.0f, z0 + 0.2f * h, col::woodDark, col::wood);
                k.box (0.02f, 0.25f, z0 + 0.2f * h, 0.98f, 0.55f, z0 + 0.62f * h, col::curtainDark, col::curtain);     // Sitzreihe
                k.box (0.0f, 0.93f, z0 + 0.2f * h, 1.0f, 1.0f, hi.z - 0.08f, col::porcelain.darker (0.12f));            // Brüstung
                k.box (0.0f, 0.90f, hi.z - 0.08f, 1.0f, 1.02f, hi.z, col::gold);
                break;

            case ItemKind::organ:
            {
                // Gehäuse, davor die Pfeifen: drei Türme, dazwischen niedrigere Felder
                k.box (0.0f, 0.0f, z0, 1.0f, 0.55f, z0 + 0.72f * h, col::woodDark, col::wood);
                k.box (0.0f, 0.55f, z0, 1.0f, 1.0f, z0 + 0.22f * h, col::woodDark, col::wood);
                const int pipes = jlimit (9, 41, roundToInt (across * 2.1f)) | 1;
                Mesh front;      // eigener Körper: steht immer vor dem Gehäuse
                Builder pipeBuilder (front);
                for (int i = 0; i < pipes; ++i)
                {
                    const float u = ((float) i + 0.5f) / (float) pipes;
                    const float tower = std::abs (std::cos (twoPi * u));        // hoch außen und in der Mitte
                    const float radius = 0.38f * across / (float) pipes;
                    const Vec3 p = frame.at (u, 0.78f, z0 + 0.22f * h);
                    const Colour tin = i % 2 == 0 ? col::metal.brighter (0.5f) : col::metal.brighter (0.3f);
                    pipeBuilder.prism (2, p, radius, radius, (0.38f + 0.40f * tower) * h, 6, tin, col::gold);
                }
                front.sortZ = z0;
                out.push_back (std::move (front));
                break;
            }

            case ItemKind::orchestraSeat:
                // Stuhl und Notenpult
                k.box (0.1f, 0.0f, z0, 0.9f, 0.06f, z0 + 0.8f * h, col::dark, col::dark.brighter (0.2f));
                k.box (0.1f, 0.06f, z0 + 0.32f * h, 0.9f, 0.46f, z0 + 0.4f * h, col::darker, col::dark.brighter (0.2f));
                k.box (0.46f, 0.84f, z0, 0.54f, 0.88f, z0 + 0.75f * h, col::metal);
                k.box (0.08f, 0.82f, z0 + 0.75f * h, 0.92f, 0.88f, hi.z, col::dark, col::porcelain);
                break;

            case ItemKind::landing:
            {
                // Podest (Geländer zeichnet das Treppenhaus dort, wo keine Treppe ansetzt)
                mesh.fades = false;
                b.box (lo, hi, col::stoneDark, col::stone);
                break;
            }

            default:
                b.box (lo, hi, c.darker (0.15f), c);
                break;
        }

        if (! mesh.faces.empty())
            out.push_back (std::move (mesh));
    }

    //==============================================================================
    void buildStairMeshes (const Stairs& st, std::vector<Mesh>& out)
    {
        // Gerade Läufe: jede Stufe ein Block (zwei Stufenhöhen dick, damit der Lauf von unten geschlossen wirkt),
        // an beiden Seiten ein Handlauf, der mit hochläuft; am Zwischenpodest ein Geländer zur offenen Seite.
        const Vec3 railUp { 0.0f, 0.0f, 0.9f }, thick { 0.0f, 0.0f, 0.05f };

        auto handrail = [&] (Vec3 from, Vec3 to)
        {
            Mesh rail;
            rail.fades = false;
            Builder b (rail);
            b.poly ({ from + railUp, to + railUp, to + railUp + thick, from + railUp + thick }, col::metal, from + Vec3 { 0.3f, 0.0f, 0.0f });
            rail.faces.back().twoSided = true;
            for (const Vec3 p : { from, to })       // Pfosten an beiden Enden
            {
                b.poly ({ p, p + Vec3 { 0.0f, 0.03f, 0.0f }, p + Vec3 { 0.0f, 0.03f, 0.0f } + railUp, p + railUp }, col::metal.darker (0.25f),
                        p + Vec3 { 0.3f, 0.0f, 0.0f });
                rail.faces.back().twoSided = true;
            }
            out.push_back (std::move (rail));
        };

        auto flight = [&] (float xLeft, float yStart, float direction, float zBase)
        {
            for (int i = 0; i < st.stepsPerFlight; ++i)
            {
                Mesh step;
                step.fades = false;
                Builder b (step);
                const float ya = yStart + direction * (float) i * st.tread, yb = yStart + direction * (float) (i + 1) * st.tread;
                const float top = zBase + (float) (i + 1) * Stairs::rise;
                b.box ({ xLeft, jmin (ya, yb), jmax (0.0f, top - 2.0f * Stairs::rise) }, { xLeft + st.flightWidth, jmax (ya, yb), top },
                       col::stoneDark, i % 2 == 0 ? col::stone : col::stone.darker (0.07f));
                out.push_back (std::move (step));
            }

            const float yEnd = yStart + direction * (float) st.stepsPerFlight * st.tread;
            const float zEnd = zBase + (float) st.stepsPerFlight * Stairs::rise;
            for (float x : { xLeft, xLeft + st.flightWidth })
                handrail ({ x, yStart, zBase }, { x, yEnd, zEnd });
        };

        for (int k = 0; k + 1 < st.floors; ++k)
        {
            const float z = st.floorLevel (k), zMid = z + 0.5f * st.storey;
            flight (st.x0, st.yFloor, -1.0f, z);
            flight (st.x0 + st.flightWidth + st.gap, st.yTurn, 1.0f, zMid);

            // Geländer am Zwischenpodest (vorn, zur offenen Seite)
            const float yEdge = st.yTurn - st.landingDepth;
            handrail ({ st.x0, yEdge, zMid }, { st.x0 + st.coreWidth(), yEdge, zMid });
        }

        // oberstes Etagenpodest: Geländer dort, wo kein Lauf mehr ansetzt (die Treppe endet hier)
        if (st.floors > 1)
        {
            const float z = st.floorLevel (st.floors - 1);
            handrail ({ st.x0, st.yFloor, z }, { st.x0 + st.flightWidth, st.yFloor, z });
        }
    }
}
