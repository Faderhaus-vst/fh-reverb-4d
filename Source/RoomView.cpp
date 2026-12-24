#include "RoomView.h"
#include "RoomModels.h"
#include "RoomTextures.h"
#include <array>
#include <complex>
#include "FhPro.h"

using namespace juce;
using namespace r3d;

namespace r3dui
{
    Colour instanceColour (int index)
    {
        static const uint32 colours[RoomLink::numColours] = { 0xff5eead4, 0xfffb923c, 0xffa78bfa, 0xfffacc15,
                                                              0xfff472b6, 0xff60a5fa, 0xff86efac, 0xfff87171 };
        return Colour (colours[((index % RoomLink::numColours) + RoomLink::numColours) % RoomLink::numColours]);
    }

    void setParameter (pb::Processor& processor, const String& id, float value, bool withGesture)
    {
        if (auto* p = processor.params.getParameter (id))
        {
            const float normalised = p->convertTo0to1 (value);
            if (withGesture) p->beginChangeGesture();
            p->setValueNotifyingHost (normalised);
            if (withGesture) p->endChangeGesture();
        }
    }
}

namespace
{
    using r3dui::instanceColour;
    using r3dui::facingOf;
    using r3dui::itemColour;
    namespace col = r3dui::col;     // Farben und Low-Poly-Modelle der Einrichtung: RoomModels

    String num (double value, int decimals)
    {
        const String text (value, decimals);
        return pb::i18n::current() == pb::Language::german ? text.replaceCharacter ('.', ',') : text;
    }

    /** Trenner in den Maßangaben: Malzeichen und Mittelpunkt (als UTF-8-Bytes, der Quelltext bleibt ASCII). */
    String times() { return String (CharPointer_UTF8 (" × ")); }
    String dot()   { return String (CharPointer_UTF8 ("  ·  "));
    }

    //==============================================================================
    /** Alles, was die Ansichten zeichnen - einmal je Bild aus den Parametern gebaut. */
    struct Model
    {
        Reverb3DDsp::Settings settings;
        Reverb3DDsp::Scene scene;
        Acoustics acoustics;
        int group = 0, colour = 0;
        bool listenerOnly = false, rays = true, dark = true, frozen = false;
        float level = 0.0f;
        String name;
        std::vector<RoomLink::Source> others;

        bool sameAs (const Model& o) const
        {
            if (frozen != o.frozen || acoustics.rt60[1] != o.acoustics.rt60[1] || group != o.group || colour != o.colour || listenerOnly != o.listenerOnly || rays != o.rays || dark != o.dark
                || std::abs (level - o.level) > 0.01f || name != o.name || others.size() != o.others.size())
                return false;

            for (int i = 0; i < numRoomFields; ++i)
                if (settings.room.v[i] != o.settings.room.v[i])
                    return false;

            if (settings.srcX != o.settings.srcX || settings.srcY != o.settings.srcY || settings.srcZ != o.settings.srcZ
                || settings.srcDirDeg != o.settings.srcDirDeg || settings.pattern != o.settings.pattern)
                return false;

            for (size_t i = 0; i < others.size(); ++i)
            {
                const auto& a = others[i];
                const auto& b = o.others[i];
                if (a.id != b.id || a.x != b.x || a.y != b.y || a.z != b.z || a.group != b.group || a.colour != b.colour
                    || a.listenerOnly != b.listenerOnly || std::abs (a.level - b.level) > 0.02f || std::strcmp (a.name, b.name) != 0)
                    return false;
            }
            return true;
        }
    };

    SceneKind kindOf (const Model& m) { return m.scene.geometry.kind; }

    /** Farbe eines Materials im Bild: im dunklen Theme etwas gedämpft, damit Quelle und Hörer leuchten. */
    Colour materialColour (int index, bool dark)
    {
        const Colour c (material (index).colour);
        return dark ? c.interpolatedWith (Colour (0xff15171b), 0.42f) : c.interpolatedWith (Colours::white, 0.12f);
    }

    //==============================================================================
    // Draufsicht der Einrichtung. c = Rechteck des Gegenstands auf dem Schirm, schon so gedreht, dass die
    // Rückseite oben liegt.
    void drawCouch (Graphics& g, Rectangle<float> c, int cushions)
    {
        const float r = jmin (c.getWidth(), c.getHeight()) * 0.16f;
        g.setColour (col::fabricDark);
        g.fillRoundedRectangle (c, r);

        auto seat = c.reduced (c.getWidth() * (cushions > 1 ? 0.07f : 0.14f), 0.0f);
        seat.removeFromTop (c.getHeight() * 0.30f);
        seat.removeFromBottom (c.getHeight() * 0.06f);
        const float cw = seat.getWidth() / (float) cushions;
        for (int i = 0; i < cushions; ++i)
        {
            g.setColour (col::cushion);
            g.fillRoundedRectangle (seat.removeFromLeft (cw).reduced (1.2f), r * 0.6f);
        }
        g.setColour (col::fabric);
        g.fillRoundedRectangle (c.withHeight (c.getHeight() * 0.26f).reduced (c.getWidth() * 0.03f, 1.5f), r * 0.6f);
    }

    void drawWoodTop (Graphics& g, Rectangle<float> c, Colour base)
    {
        const float r = jmin (3.0f, jmin (c.getWidth(), c.getHeight()) * 0.2f);
        g.setColour (base);
        g.fillRoundedRectangle (c, r);
        g.setColour (base.brighter (0.25f).withAlpha (0.6f));
        g.drawRoundedRectangle (c.reduced (1.5f), r, 1.0f);
    }

    void drawItemTop (Graphics& g, const PlacedItem& it, Rectangle<float> r, const Geometry& geo, float pxPerMetre)
    {
        if (r.getWidth() < 1.0f || r.getHeight() < 1.0f)
            return;

        const auto centre = r.getCentre();

        // Gegenstände ohne Ausrichtung
        switch (it.kind)
        {
            case ItemKind::stairBlock:
                return;     // die Wendeltreppe zeichnet die Ansicht als Ganzes

            case ItemKind::landing:
                g.setColour (col::stone.withAlpha (0.55f));
                g.fillRect (r);
                g.setColour (col::metal);
                return;

            case ItemKind::door:
                g.setColour (col::woodDark);
                g.fillRect (r.expanded (0.0f, 2.0f));
                return;

            case ItemKind::person:
            {
                // Mitfahrer von oben: Schultern und Kopf
                g.setColour (itemColour (it.kind));
                g.fillEllipse (r.reduced (r.getWidth() * 0.02f, r.getHeight() * 0.18f));
                g.setColour (Colour (0xff4a3528));
                g.fillEllipse (Rectangle<float> (r.getWidth() * 0.46f, r.getWidth() * 0.46f).withCentre (centre));
                return;
            }

            case ItemKind::hayBale:
            {
                g.setColour (col::strawDark);
                g.fillRoundedRectangle (r, 3.0f);
                g.setColour (col::straw);
                g.fillRoundedRectangle (r.reduced (1.5f), 2.5f);
                g.setColour (col::strawDark.withAlpha (0.7f));
                const bool wide = r.getWidth() >= r.getHeight();
                for (int i = 1; i < 4; ++i)
                {
                    const float t = (float) i / 4.0f;
                    if (wide) g.drawLine (r.getX() + r.getWidth() * t, r.getY() + 1.0f, r.getX() + r.getWidth() * t, r.getBottom() - 1.0f, 0.8f);
                    else      g.drawLine (r.getX() + 1.0f, r.getY() + r.getHeight() * t, r.getRight() - 1.0f, r.getY() + r.getHeight() * t, 0.8f);
                }
                return;
            }

            case ItemKind::rug:
            {
                g.setColour (col::rug.withAlpha (0.85f));
                g.fillRoundedRectangle (r, 3.0f);
                g.setColour (col::rugLight.withAlpha (0.8f));
                g.drawRoundedRectangle (r.reduced (jmin (5.0f, r.getWidth() * 0.08f)), 2.0f, 1.2f);
                return;
            }

            case ItemKind::bassTrap:
            {
                // Dreieck in der Raumecke
                const bool left = 0.5f * (it.lo.x + it.hi.x) < 0.5f * geo.W;
                const bool back = 0.5f * (it.lo.y + it.hi.y) > 0.5f * geo.D;
                const Point<float> corner (left ? r.getX() : r.getRight(), back ? r.getY() : r.getBottom());
                const Point<float> a (left ? r.getRight() : r.getX(), corner.y), b (corner.x, back ? r.getBottom() : r.getY());
                Path p;
                p.addTriangle (corner, a, b);
                g.setColour (col::foam);
                g.fillPath (p);
                g.setColour (col::foamLight);
                for (int i = 1; i <= 3; ++i)
                {
                    const float t = (float) i / 4.0f;
                    g.drawLine (Line<float> (corner + (a - corner) * t, corner + (b - corner) * t), 1.0f);
                }
                return;
            }

            case ItemKind::tableRound:
            {
                g.setColour (col::woodDark);
                for (int i = 0; i < 4; ++i)
                {
                    const float a = MathConstants<float>::halfPi * (float) i + 0.6f;
                    const float cr = r.getWidth() * 0.19f;
                    g.fillEllipse (Rectangle<float> (2.0f * cr, 2.0f * cr)
                                       .withCentre (centre + Point<float> (std::cos (a), std::sin (a)) * (r.getWidth() * 0.62f)));
                }
                g.setColour (col::wood);
                g.fillEllipse (r);
                g.setColour (col::woodLight.withAlpha (0.7f));
                g.drawEllipse (r.reduced (2.0f), 1.0f);
                return;
            }

            case ItemKind::stool:
                g.setColour (col::woodDark);
                g.fillEllipse (r);
                g.setColour (col::woodLight.withAlpha (0.6f));
                g.drawEllipse (r.reduced (1.5f), 1.0f);
                return;

            case ItemKind::plant:
            case ItemKind::bush:
            {
                const bool bush = it.kind == ItemKind::bush;
                for (int i = 0; i < (bush ? 5 : 6); ++i)
                {
                    const float a = MathConstants<float>::twoPi * (float) i / (bush ? 5.0f : 6.0f) + 0.4f;
                    const auto leaf = Rectangle<float> (r.getWidth() * 0.62f, r.getHeight() * 0.62f)
                                          .withCentre (centre + Point<float> (std::cos (a), std::sin (a)) * (r.getWidth() * 0.2f));
                    g.setColour ((i % 2 == 0 ? col::leaf : col::leafDark).withAlpha (bush ? 0.85f : 0.95f));
                    g.fillEllipse (leaf);
                }
                if (! bush)
                {
                    g.setColour (Colour (0xffb5683f));
                    g.fillEllipse (Rectangle<float> (r.getWidth() * 0.3f, r.getHeight() * 0.3f).withCentre (centre));
                }
                return;
            }

            case ItemKind::tree:
            {
                const float crown = jmax (r.getWidth() * 2.6f, 2.3f * pxPerMetre);
                for (int i = 0; i < 5; ++i)
                {
                    const float a = MathConstants<float>::twoPi * (float) i / 5.0f + (float) ((int) (it.lo.x * 7.0f) % 5);
                    g.setColour ((i % 2 == 0 ? col::leaf : col::leafDark).withAlpha (0.42f));
                    g.fillEllipse (Rectangle<float> (crown * 1.25f, crown * 1.25f)
                                       .withCentre (centre + Point<float> (std::cos (a), std::sin (a)) * (crown * 0.42f)));
                }
                g.setColour (col::bark);
                g.fillEllipse (r);
                g.setColour (col::bark.darker (0.4f));
                g.drawEllipse (r, 1.0f);
                return;
            }

            case ItemKind::pillar:
                g.setColour (col::stoneDark);
                g.fillRect (r);
                g.setColour (col::stone);
                g.fillEllipse (r.reduced (r.getWidth() * 0.1f));
                return;

            case ItemKind::concretePillar:
                g.setColour (Colour (0xffe8b92e));
                g.fillRect (r.expanded (1.0f));
                g.setColour (col::concrete.darker (0.3f));
                g.fillRect (r);
                return;

            case ItemKind::bayLines:
            {
                g.setColour (col::porcelain.withAlpha (0.75f));
                const int bays = jmax (1, roundToInt ((it.hi.x - it.lo.x) / 2.65f));
                for (int i = 0; i <= bays; ++i)
                {
                    const float x = r.getX() + r.getWidth() * (float) i / (float) bays;
                    g.drawLine (x, r.getY(), x, r.getBottom(), 1.2f);
                }
                return;
            }

            case ItemKind::opening:
                g.setColour (col::sky);
                g.fillRect (r.expanded (1.0f, 0.0f));
                return;

            case ItemKind::riser:
                g.setColour (col::curtainDark.withAlpha (0.8f));
                g.fillRect (r);
                g.setColour (Colours::black.withAlpha (0.4f));
                g.drawLine (r.getX(), r.getY(), r.getRight(), r.getY(), 1.0f);
                return;

            case ItemKind::seatRow:
            {
                const int seats = jmax (1, roundToInt ((it.hi.x - it.lo.x) / seatPitch));
                const bool leftBlock = 0.5f * (it.lo.x + it.hi.x) < 0.5f * geo.W;
                const float step = r.getWidth() / (float) seats;
                for (int i = 0; i < seats; ++i)
                {
                    if (isSideAisle (leftBlock ? seats - 1 - i : i))
                        continue;
                    const Rectangle<float> seat (r.getX() + step * ((float) i + 0.08f), r.getBottom() - r.getHeight() * 0.52f, step * 0.84f, r.getHeight() * 0.42f);
                    g.setColour (col::curtain);
                    g.fillRect (seat);
                    g.setColour (col::curtainDark);
                    g.fillRect (seat.withTrimmedTop (seat.getHeight() * 0.72f));      // Lehne: hinten, vom Podium weg
                }
                return;
            }

            case ItemKind::audience:
            {
                const int seats = jmax (1, roundToInt ((it.hi.x - it.lo.x) / seatPitch));
                const bool leftBlock = 0.5f * (it.lo.x + it.hi.x) < 0.5f * geo.W;
                const float step = r.getWidth() / (float) seats;
                for (int i = 0; i < seats; ++i)
                {
                    if (isSideAisle (leftBlock ? seats - 1 - i : i))
                        continue;
                    const Point<float> p (r.getX() + step * ((float) i + 0.5f), centre.y);
                    g.setColour (itemColour (it.kind));
                    g.fillEllipse (Rectangle<float> (step * 0.62f, step * 0.40f).withCentre (p));
                    g.setColour (Colour (0xff4a3528));
                    g.fillEllipse (Rectangle<float> (step * 0.30f, step * 0.30f).withCentre (p));
                }
                return;
            }

            case ItemKind::tyres:
                for (int i = 0; i < 2; ++i)
                {
                    const auto t = r.reduced (r.getWidth() * 0.06f).translated ((float) i * 2.0f - 1.0f, (float) i * -2.0f + 1.0f);
                    g.setColour (col::darker);
                    g.fillEllipse (t);
                    g.setColour (col::metal.withAlpha (0.8f));
                    g.fillEllipse (t.reduced (t.getWidth() * 0.3f));
                    g.setColour (col::darker);
                    g.fillEllipse (t.reduced (t.getWidth() * 0.4f));
                }
                return;

            default:
                break;
        }

        // ausgerichtete Gegenstände: so drehen, dass die Rückseite oben liegt
        const int facing = facingOf (it, geo);
        const bool sideways = facing >= 2;
        const auto c = Rectangle<float> (sideways ? r.getHeight() : r.getWidth(), sideways ? r.getWidth() : r.getHeight()).withCentre (centre);
        const float angle = facing == 0 ? 0.0f : facing == 1 ? MathConstants<float>::pi
                          : facing == 2 ? -MathConstants<float>::halfPi : MathConstants<float>::halfPi;

        Graphics::ScopedSaveState state (g);
        g.addTransform (AffineTransform::rotation (angle, centre.x, centre.y));
        const float w = c.getWidth(), h = c.getHeight();

        switch (it.kind)
        {
            case ItemKind::couch:     drawCouch (g, c, jlimit (2, 4, roundToInt (w / jmax (1.0f, h) * 1.1f))); break;
            case ItemKind::armchair:  drawCouch (g, c, 1); break;
            case ItemKind::carSeat:   drawCouch (g, c, 1); break;
            case ItemKind::carBench:  drawCouch (g, c, 3); break;

            case ItemKind::table:
            case ItemKind::desk:
                drawWoodTop (g, c, col::wood);
                break;

            case ItemKind::console:
            {
                drawWoodTop (g, c, col::woodDark);
                auto desk = c.reduced (w * 0.05f, h * 0.14f).withTrimmedTop (h * 0.12f);
                g.setColour (col::darker);
                g.fillRoundedRectangle (desk, 2.0f);
                const int faders = jlimit (6, 24, roundToInt (desk.getWidth() / 7.0f));
                for (int i = 0; i < faders; ++i)
                {
                    const float x = desk.getX() + desk.getWidth() * ((float) i + 0.5f) / (float) faders;
                    g.setColour (col::metal.withAlpha (0.5f));
                    g.drawLine (x, desk.getY() + 3.0f, x, desk.getBottom() - 3.0f, 0.8f);
                    g.setColour (i % 5 == 2 ? Colour (0xfff97316) : col::porcelain);
                    const float y = desk.getY() + 4.0f + (desk.getHeight() - 9.0f) * (0.25f + 0.5f * std::abs (std::sin ((float) i * 1.7f)));
                    g.fillRect (x - 1.5f, y, 3.0f, 2.0f);
                }
                g.setColour (col::dark);       // Bildschirme
                g.fillRoundedRectangle (c.getX() + w * 0.2f, c.getY() + 1.0f, w * 0.26f, h * 0.1f, 1.0f);
                g.fillRoundedRectangle (c.getX() + w * 0.54f, c.getY() + 1.0f, w * 0.26f, h * 0.1f, 1.0f);
                break;
            }

            case ItemKind::speaker:
                g.setColour (col::dark);
                g.fillRoundedRectangle (c, 2.0f);
                g.setColour (col::metal);
                g.drawEllipse (Rectangle<float> (jmin (w, h) * 0.6f, jmin (w, h) * 0.6f).withCentre (c.getCentre()), 1.2f);
                g.fillEllipse (Rectangle<float> (jmin (w, h) * 0.2f, jmin (w, h) * 0.2f).withCentre (c.getCentre()));
                break;

            case ItemKind::panel:
            {
                g.setColour (col::foam);
                g.fillRect (c);
                Path zig;
                const int teeth = jmax (3, roundToInt (w / 6.0f));
                zig.startNewSubPath (c.getX(), c.getBottom());
                for (int i = 0; i < teeth; ++i)
                {
                    const float x0 = c.getX() + w * (float) i / (float) teeth, x1 = c.getX() + w * ((float) i + 1.0f) / (float) teeth;
                    zig.lineTo (0.5f * (x0 + x1), c.getBottom() + jmin (5.0f, h * 0.9f));
                    zig.lineTo (x1, c.getBottom());
                }
                zig.closeSubPath();
                g.setColour (col::foamLight);
                g.fillPath (zig);
                break;
            }

            case ItemKind::rack:
                g.setColour (col::dark);
                g.fillRoundedRectangle (c, 2.0f);
                for (int i = 1; i < 6; ++i)
                {
                    const float y = c.getY() + h * (float) i / 6.0f;
                    g.setColour (col::metal.withAlpha (0.45f));
                    g.drawLine (c.getX() + 2.0f, y, c.getRight() - 2.0f, y, 0.8f);
                    g.setColour (i % 2 == 0 ? Colour (0xff34d399) : Colour (0xfffbbf24));
                    g.fillEllipse (c.getRight() - 6.0f, y - 4.0f, 2.2f, 2.2f);
                }
                break;

            case ItemKind::keyboard:
            {
                g.setColour (col::dark);
                g.fillRoundedRectangle (c, 2.0f);
                auto keys = c.reduced (2.0f).removeFromBottom (h * 0.5f);
                g.setColour (col::porcelain);
                g.fillRect (keys);
                g.setColour (col::dark);
                const int count = jmax (6, roundToInt (keys.getWidth() / 4.0f));
                for (int i = 1; i < count; ++i)
                {
                    const float x = keys.getX() + keys.getWidth() * (float) i / (float) count;
                    g.drawLine (x, keys.getY(), x, keys.getBottom(), 0.6f);
                }
                break;
            }

            case ItemKind::bar:
            {
                drawWoodTop (g, c, col::woodDark);
                g.setColour (col::wood);
                g.fillRoundedRectangle (c.withTrimmedTop (h * 0.45f).reduced (1.5f), 2.0f);
                const int bottles = jmax (3, roundToInt (w / 12.0f));
                for (int i = 0; i < bottles; ++i)
                {
                    g.setColour (i % 3 == 0 ? Colour (0xff86efac) : i % 3 == 1 ? Colour (0xfffbbf24) : Colour (0xff93c5fd));
                    g.fillEllipse (c.getX() + w * ((float) i + 0.5f) / (float) bottles - 1.6f, c.getY() + h * 0.2f - 1.6f, 3.2f, 3.2f);
                }
                break;
            }

            case ItemKind::podium:
            case ItemKind::stage:
            {
                g.setColour (col::woodLight.withAlpha (0.9f));
                g.fillRect (c);
                g.setColour (col::woodDark.withAlpha (0.45f));
                const int planks = jmax (3, roundToInt (h / 9.0f));
                for (int i = 1; i < planks; ++i)
                {
                    const float y = c.getY() + h * (float) i / (float) planks;
                    g.drawLine (c.getX(), y, c.getRight(), y, 0.8f);
                }
                g.setColour (col::woodDark);
                g.drawRect (c, 1.5f);
                break;
            }

            case ItemKind::curtain:
            {
                Path wave;
                const int folds = jmax (4, roundToInt (w / 7.0f));
                const float mid = c.getCentreY(), amp = jmax (1.5f, jmin (3.5f, h * 0.9f));
                wave.startNewSubPath (c.getX(), mid);
                for (int i = 0; i < folds; ++i)
                {
                    const float x0 = c.getX() + w * (float) i / (float) folds, x1 = c.getX() + w * ((float) i + 1.0f) / (float) folds;
                    wave.quadraticTo (0.5f * (x0 + x1), mid + (i % 2 == 0 ? amp : -amp), x1, mid);
                }
                g.setColour (col::curtainDark);
                g.strokePath (wave, PathStrokeType (jmax (3.5f, h), PathStrokeType::curved, PathStrokeType::rounded));
                g.setColour (col::curtain);
                g.strokePath (wave, PathStrokeType (jmax (1.8f, h * 0.5f), PathStrokeType::curved, PathStrokeType::rounded));
                break;
            }

            case ItemKind::sideboard:
                drawWoodTop (g, c, col::wood);
                g.setColour (col::darker);       // Fernseher
                g.fillRoundedRectangle (c.getX() + w * 0.15f, c.getY() + h * 0.2f, w * 0.7f, jmax (2.5f, h * 0.18f), 1.0f);
                break;

            case ItemKind::shelf:
            case ItemKind::workbench:
            {
                drawWoodTop (g, c, it.kind == ItemKind::shelf ? col::woodDark : col::wood);
                const int parts = jmax (3, roundToInt (w / 10.0f));
                for (int i = 0; i < parts; ++i)
                {
                    const float x = c.getX() + w * (float) i / (float) parts;
                    if (it.kind == ItemKind::shelf)
                    {
                        static const uint32 books[] = { 0xffe2725b, 0xff6aa7d8, 0xffe8c468, 0xff7fb685, 0xffb08bd6 };
                        g.setColour (Colour (books[i % 5]));
                        g.fillRect (x + 2.0f, c.getY() + h * 0.25f, w / (float) parts - 3.0f, h * 0.5f);
                    }
                    else if (i == 1)
                    {
                        g.setColour (col::metal);     // Schraubstock
                        g.fillRect (x, c.getY() + h * 0.2f, w / (float) parts * 0.7f, h * 0.6f);
                    }
                }
                break;
            }

            case ItemKind::pew:
                g.setColour (col::wood);
                g.fillRect (c);
                g.setColour (col::woodDark);
                g.fillRect (c.withHeight (h * 0.3f));
                break;

            case ItemKind::screen:
                g.setColour (col::darker);
                g.fillRect (c.expanded (0.0f, 1.0f));
                g.setColour (col::porcelain);
                g.fillRect (c.withTrimmedTop (h * 0.4f));
                break;

            case ItemKind::lectern:
                drawWoodTop (g, c, col::wood);
                break;

            case ItemKind::balcony:
                g.setColour (col::wood.withAlpha (0.85f));
                g.fillRect (c);
                g.setColour (col::curtain);
                g.fillRect (c.getX() + 2.0f, c.getY() + h * 0.25f, w - 4.0f, h * 0.3f);
                g.setColour (col::gold);
                g.fillRect (c.withTrimmedTop (h * 0.9f));
                break;

            case ItemKind::organ:
            {
                drawWoodTop (g, c, col::woodDark);
                g.setColour (col::metal.brighter (0.4f));
                const int pipes = jlimit (9, 41, roundToInt (w / pxPerMetre * 2.1f)) | 1;
                const float size = w / (float) pipes * 0.72f;
                for (int i = 0; i < pipes; ++i)
                    g.fillEllipse (Rectangle<float> (size, size).withCentre ({ c.getX() + w * ((float) i + 0.5f) / (float) pipes, c.getBottom() - 0.6f * size }));
                break;
            }

            case ItemKind::orchestraSeat:
                g.setColour (col::dark);
                g.fillRect (c.getX() + w * 0.1f, c.getY(), w * 0.8f, h * 0.45f);
                g.setColour (col::porcelain);
                g.fillRect (c.getX() + w * 0.1f, c.getY() + h * 0.8f, w * 0.8f, jmax (1.5f, h * 0.12f));
                break;

            case ItemKind::altar:
                g.setColour (col::stone);
                g.fillRect (c);
                g.setColour (col::porcelain);
                g.fillRect (c.reduced (w * 0.12f, 0.0f));
                g.setColour (col::gold);
                g.fillRect (c.getCentreX() - 1.0f, c.getY() + h * 0.15f, 2.0f, h * 0.7f);
                g.fillRect (c.getCentreX() - h * 0.22f, c.getY() + h * 0.32f, h * 0.44f, 2.0f);
                break;

            case ItemKind::djBooth:
            {
                g.setColour (col::dark);
                g.fillRoundedRectangle (c, 3.0f);
                const float deck = jmin (h * 0.7f, w * 0.26f);
                for (float x : { 0.2f, 0.8f })
                {
                    const auto disc = Rectangle<float> (deck, deck).withCentre ({ c.getX() + w * x, c.getCentreY() });
                    g.setColour (col::darker);
                    g.fillEllipse (disc);
                    g.setColour (col::metal);
                    g.drawEllipse (disc, 1.0f);
                    g.fillEllipse (disc.reduced (deck * 0.4f));
                }
                g.setColour (col::metal.withAlpha (0.7f));
                g.fillRoundedRectangle (Rectangle<float> (w * 0.2f, h * 0.7f).withCentre (c.getCentre()), 2.0f);
                break;
            }

            case ItemKind::stairs:
            {
                g.setColour (col::stone);
                g.fillRect (c);
                const bool along = w > h;
                const int steps = jmax (5, roundToInt ((along ? w : h) / 6.0f));
                for (int i = 1; i < steps; ++i)
                {
                    const float t = (float) i / (float) steps;
                    g.setColour (col::stoneDark.withAlpha (0.4f + 0.5f * t));
                    if (along) g.drawLine (c.getX() + w * t, c.getY(), c.getX() + w * t, c.getBottom(), 1.0f);
                    else       g.drawLine (c.getX(), c.getY() + h * t, c.getRight(), c.getY() + h * t, 1.0f);
                }
                g.setColour (col::stoneDark);
                g.drawRect (c, 1.0f);
                break;
            }

            case ItemKind::bathtub:
                g.setColour (col::porcelain);
                g.fillRoundedRectangle (c, jmin (w, h) * 0.25f);
                g.setColour (col::water);
                g.fillRoundedRectangle (c.reduced (jmin (w, h) * 0.14f), jmin (w, h) * 0.2f);
                g.setColour (col::metal);
                g.fillEllipse (Rectangle<float> (4.0f, 4.0f).withCentre ({ c.getCentreX(), c.getY() + jmin (w, h) * 0.3f }));
                break;

            case ItemKind::sink:
                g.setColour (col::porcelain);
                g.fillRoundedRectangle (c, 2.0f);
                g.setColour (col::water);
                g.fillEllipse (c.reduced (w * 0.18f, h * 0.2f));
                g.setColour (col::metal);
                g.fillRect (c.getCentreX() - 1.0f, c.getY() + 1.0f, 2.0f, h * 0.25f);
                break;

            case ItemKind::toilet:
                g.setColour (col::porcelain);
                g.fillRoundedRectangle (c.withHeight (h * 0.3f), 2.0f);
                g.fillEllipse (c.withTrimmedTop (h * 0.26f));
                g.setColour (col::water);
                g.fillEllipse (c.withTrimmedTop (h * 0.26f).reduced (w * 0.2f, h * 0.14f));
                break;

            case ItemKind::dashboard:
            {
                g.setColour (col::dark);
                g.fillRoundedRectangle (c, jmin (w, h) * 0.3f);
                const float wheel = jmin (h * 1.4f, w * 0.26f);
                const auto ring = Rectangle<float> (wheel, wheel).withCentre ({ c.getX() + w * 0.27f, c.getBottom() + wheel * 0.25f });
                g.setColour (col::darker);
                g.drawEllipse (ring, 2.2f);
                g.setColour (col::metal);
                g.drawLine (ring.getX() + 2.0f, ring.getCentreY(), ring.getRight() - 2.0f, ring.getCentreY(), 1.2f);
                break;
            }

            case ItemKind::car:
            {
                const float round = jmin (w, h) * 0.22f;
                g.setColour (col::car.darker (0.5f));
                g.fillRoundedRectangle (c.reduced (-1.0f), round);
                g.setColour (col::car);
                g.fillRoundedRectangle (c, round);
                g.setColour (col::carGlass);
                g.fillRoundedRectangle (c.getX() + w * 0.1f, c.getY() + h * 0.2f, w * 0.8f, h * 0.14f, 2.0f);    // Frontscheibe
                g.fillRoundedRectangle (c.getX() + w * 0.13f, c.getY() + h * 0.72f, w * 0.74f, h * 0.1f, 2.0f);  // Heckscheibe
                g.setColour (col::car.brighter (0.25f));
                g.fillRoundedRectangle (c.getX() + w * 0.12f, c.getY() + h * 0.36f, w * 0.76f, h * 0.34f, 3.0f);  // Dach
                break;
            }

            default:
                g.setColour (col::metal);
                g.fillRect (c);
                break;
        }
    }

    /** Rundes Schild mit Text (Namen von Quellen, Maße). */
    void drawTag (Graphics& g, const String& text, Point<float> centre, Colour textColour, Colour background)
    {
        const auto font = Font (ds::font (ds::size::s75, ds::Weight::medium));
        const float width = GlyphArrangement::getStringWidth (font, text) + 12.0f;
        const auto box = Rectangle<float> (width, 18.0f).withCentre (centre);
        g.setColour (background);
        g.fillRoundedRectangle (box, 9.0f);
        g.setColour (textColour);
        g.setFont (font);
        g.drawText (text, box, Justification::centred, false);
    }

    //==============================================================================
    /** Eine Ansicht des Raums: Draufsicht, Seitenansicht oder 3D. Zeichnet das Modell und setzt Parameter
        beim Ziehen. */
    class Canvas : public Component
    {
    public:
        enum class View { top, side, perspective };

        Canvas (pb::Processor& p, RoomViewHost& h, const Model& m, View v) : processor (p), host (h), model (m), view (v)
        {
            setMouseCursor (MouseCursor::NormalCursor);
        }

        void setView (View v)
        {
            view = v;
            repaint();
        }

        std::function<void()> onInteraction;

        /** Maße, RT60 und Abstand (im FH-Editor in der Fußleiste statt als Schild in der Ansicht). */
        bool showReadout = false;

        //--------------------------------------------------------------------------
        /** Anzeigefläche der Profi-Linie (Füllung mapBg, Radius 10), darin die Ansicht (auf die Fläche geclippt). */
        void paint (Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (model.dark ? Colour (0xff27292c) : Colour (0xfff5f6f7));   // Karte wie in den Apps
            g.fillRoundedRectangle (b, 10.0f);
            Path clip;
            clip.addRoundedRectangle (b, 10.0f);
            Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (clip);
            if (view == View::top)              paintTop (g);
            else if (view == View::side)        paintSide (g);
            else                                paintPerspective (g);
        }

        //--------------------------------------------------------------------------
        // Direkt im Raum bearbeiten (FH-Editor): Wände, Boden, Decke und Ecken. Klick (unter 4 px Bewegung) öffnet
        // ein Popover, Ziehen ändert Größe (Wand = Breite/Tiefe, Decke = Höhe) oder Form (Ecke nach innen = rund).
        enum Face { faceNone = -1, wallY0 = 0, wallXW, wallYD, wallX0, faceFloor, faceCeiling, corner0, corner1, corner2, corner3 };

        std::function<void (int face, Point<float> at)> onFaceClicked;
        std::function<void (int which, Point<float> at)> onHandleClicked;    // 0 = Quelle, 1 = Hörer

        static bool isWall (int f)     { return f >= wallY0 && f <= wallX0; }
        static bool isCorner (int f)   { return f >= corner0 && f <= corner3; }
        bool resizable() const         { return kindOf (model) == SceneKind::room; }
        bool hasWallMaterial() const   { return kindOf (model) == SceneKind::room || kindOf (model) == SceneKind::canyon; }

        /** Fläche unter der Maus oder die gerade gezogene (für Hervorhebung und Hinweis im Fuß). */
        int activeFace() const         { return faceDrag ? pressFace : hoverFace; }

        /** Hinweis für den Fuß zur aktiven Fläche (Wörterbuch-Schlüssel), leer = keiner. */
        String faceHintKey() const
        {
            const int f = activeFace();
            if (isWall (f))          return resizable() ? (f == wallXW || f == wallX0 || model.settings.room.shape() == shapeRound ? "hint.wallWidth" : "hint.wallDepth")
                                                        : "hint.wallMaterial";
            if (f == faceFloor)      return "hint.floor";
            if (f == faceCeiling)    return "hint.ceiling";
            if (isCorner (f))        return model.settings.room.shape() == shapeRound ? "hint.cornerRound" : "hint.corner";
            if (hover >= 0 && hover < (int) handles.size())
                return handles[(size_t) hover].type == Handle::listener ? "hint.listener"
                     : handles[(size_t) hover].type == Handle::source ? "hint.source" : "hint.direction";
            return {};
        }

        /** Wand, die man gerade von innen sieht (seitlich = links/rechts, sonst vorn/hinten). */
        int backWall (bool sideways) const
        {
            const auto cam = makeCamera();
            for (int f : sideways ? std::initializer_list<int> { wallXW, wallX0 } : std::initializer_list<int> { wallYD, wallY0 })
            {
                Vec3 mid, out;
                wallFrame (f, mid, out);
                if (out.dot (cam.pos - mid) < 0.0f)
                    return f;
            }
            return sideways ? wallXW : wallYD;
        }

        Point<float> wallScreenPoint (int face) const
        {
            Vec3 mid, out;
            wallFrame (face, mid, out);
            mid.z = view == View::perspective ? 0.5f * model.scene.geometry.H : 0.0f;
            return screenOf (mid);
        }

        Point<float> listenerScreenPoint() const   { return screenOf (model.scene.listener); }
        Point<float> sourceScreenPoint() const     { return screenOf (model.scene.source); }

        /** Editor-Bild: Fläche hervorheben bzw. als gezogen zeigen (mit Wert-Chip). */
        void demoFace (int face, bool dragging, Point<float> at = {})
        {
            hoverFace = face;
            pressFace = face;
            faceDrag = dragging;
            dragStart = at;
            lastMouse = at;
            if (dragging)
                chipText = dragChipText();
            repaint();
        }

        void mouseMove (const MouseEvent& e) override
        {
            const int h = hitTestHandles (e.position);
            const int f = h >= 0 ? (int) faceNone : faceAt (e.position);
            if (h != hover || f != hoverFace)
            {
                hover = h;
                hoverFace = f;
                repaint();
            }
            setMouseCursor (h >= 0 ? MouseCursor::DraggingHandCursor
                          : (isWall (f) || f == faceCeiling) && resizable() ? (f == faceCeiling ? MouseCursor::UpDownResizeCursor : MouseCursor::LeftRightResizeCursor)
                          : isCorner (f) ? MouseCursor::CrosshairCursor
                          : f != faceNone ? MouseCursor::PointingHandCursor
                          : MouseCursor::NormalCursor);
        }

        void mouseExit (const MouseEvent&) override
        {
            hover = -1;
            hoverFace = faceNone;
            repaint();
        }

        void mouseDown (const MouseEvent& e) override
        {
            dragStart = lastMouse = e.position;
            startYaw = yaw;
            startPitch = pitch;
            moved = false;
            faceDrag = false;
            pressFace = faceNone;

            // rechte Taste: nur umsehen (Kamera drehen), nie Objekte bearbeiten
            orbiting = e.mods.isPopupMenu();
            if (orbiting)
            {
                drag = -1;
                return;
            }

            drag = hitTestHandles (e.position);

            if (drag >= 0)
            {
                dragHandle = handles[(size_t) drag];      // merken: die Liste wird bei jedem Zeichnen neu gebaut
                const auto& h = dragHandle;
                if (h.type == Handle::source || h.type == Handle::listener)
                    selected = h.type;
                for (auto* id : idsFor (h))
                    if (auto* p = processor.params.getParameter (id))
                        p->beginChangeGesture();
                grabOffset = h.pos - e.position;
            }
            else
            {
                pressFace = faceAt (e.position);
                prepareFaceDrag();
            }
            repaint();
        }

        void mouseDrag (const MouseEvent& e) override
        {
            lastMouse = e.position;
            if (! moved && e.getDistanceFromDragStart() > 4)
                moved = true;
            if (! moved)
                return;

            if (orbiting)
            {
                // rechts ziehen: Orbit um die Raummitte (die Draufsicht hat keine Kamera)
                if (view == View::perspective)
                {
                    yaw = startYaw - (e.position.x - dragStart.x) * 0.008f;
                    pitch = jlimit (0.14f, 1.45f, startPitch + (e.position.y - dragStart.y) * 0.006f);
                    repaint();
                }
                return;
            }

            if (drag >= 0)
            {
                dragHandleTo (e);
                return;
            }

            if (! faceDrag && resizable() && (isWall (pressFace) || pressFace == faceCeiling || isCorner (pressFace)))
            {
                faceDrag = true;
                for (auto* id : { "width", "depth", "height", "shape" })
                    if (auto* p = processor.params.getParameter (id))
                        p->beginChangeGesture();
            }
            if (faceDrag)
                applyFaceDrag (e);   // links ziehen auf leerer Fläche dreht die Kamera nicht mehr
        }

        /** Doppelklick rechts: Kamera auf die Standardansicht. */
        void mouseDoubleClick (const MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && view == View::perspective)
            {
                yaw = defaultYaw;
                pitch = defaultPitch;
                repaint();
            }
        }

        void dragHandleTo (const MouseEvent& e)
        {
            auto h = dragHandle;
            if (h.type == Handle::other)
                for (const auto& o : model.others)
                    if (o.id == h.id)
                        h.world = model.scene.geometry.place (o.x, o.y, o.z);
            const auto pos = e.position + grabOffset;
            const auto& geo = model.scene.geometry;

            if (h.type == Handle::sourceDir || h.type == Handle::listenerDir)
            {
                const auto centre = h.type == Handle::sourceDir ? model.scene.source : model.scene.listener;
                Vec3 world;
                if (! screenToFloor (e.position, centre.z, world))
                    return;
                const float angle = std::atan2 (world.x - centre.x, world.y - centre.y) * 180.0f / MathConstants<float>::pi;
                set (h.type == Handle::sourceDir ? "srcdir" : "lisdir", angle);
                if (onInteraction != nullptr)
                    onInteraction();
                return;
            }

            const Vec3 current = h.type == Handle::source ? model.scene.source
                               : h.type == Handle::listener ? model.scene.listener : h.world;
            float nx = current.x / geo.W, ny = current.y / geo.D, z = current.z;

            if (view == View::side)
            {
                const auto r = sideRect();
                ny = (pos.x - r.getX()) / r.getWidth();
                z = (r.getBottom() - pos.y) / sideScale();
            }
            else
            {
                Vec3 world;
                if (! screenToFloor (pos, current.z, world))
                    return;
                nx = world.x / geo.W;
                ny = world.y / geo.D;
            }

            nx = jlimit (0.0f, 1.0f, nx);
            ny = jlimit (0.0f, 1.0f, ny);
            z = jlimit (0.1f, geo.H, z);

            if (h.type == Handle::source)
            {
                set ("srcx", nx);
                set ("srcy", ny);
                if (view == View::side) set ("srcz", z);
            }
            else if (h.type == Handle::listener)
            {
                set ("lisx", nx);
                set ("lisy", ny);
                if (view == View::side) set ("lisz", z);
            }
            else if (h.type == Handle::other)
            {
                host.roomLink().requestMove (h.id, nx, ny, z);
            }

            if (onInteraction != nullptr)
                onInteraction();
        }

        void mouseUp (const MouseEvent& e) override
        {
            if (orbiting)
            {
                orbiting = false;   // Rechtsklick ohne Ziehen: kein Kontextmenü vorhanden
                repaint();          // nach dem Umsehen wieder in voller Schärfe
                return;
            }
            if (drag >= 0)
            {
                for (auto* id : idsFor (dragHandle))
                    if (auto* p = processor.params.getParameter (id))
                        p->endChangeGesture();
                if (! moved && onHandleClicked != nullptr && (dragHandle.type == Handle::source || dragHandle.type == Handle::listener))
                    onHandleClicked (dragHandle.type == Handle::source ? 0 : 1, e.position);
            }
            else if (faceDrag)
            {
                for (auto* id : { "width", "depth", "height", "shape" })
                    if (auto* p = processor.params.getParameter (id))
                        p->endChangeGesture();
            }
            else if (! moved && onFaceClicked != nullptr && pressFace != faceNone && ! isCorner (pressFace))
            {
                const bool ok = pressFace == faceFloor || (isWall (pressFace) && hasWallMaterial()) || (pressFace == faceCeiling && resizable());
                if (ok)
                    onFaceClicked (pressFace, e.position);
            }
            drag = -1;
            faceDrag = false;
            pressFace = faceNone;
            chipText = {};
            repaint();
        }

        void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& wheel) override
        {
            // Mausrad = Höhe: der Punkt unter der Maus, sonst der zuletzt angefasste (Quelle oder Hörer)
            const int h = hitTestHandles (e.position);
            int type = selected;
            uint32 otherId = 0;
            Vec3 otherPos;
            if (h >= 0)
            {
                type = handles[(size_t) h].type;
                otherId = handles[(size_t) h].id;
                otherPos = handles[(size_t) h].world;
            }

            const float step = (wheel.isReversed ? -1.0f : 1.0f) * wheel.deltaY * (e.mods.isShiftDown() ? 0.25f : 1.0f);
            const float maxHeight = model.scene.geometry.H;

            if (type == Handle::other && otherId != 0)
            {
                const auto& geo = model.scene.geometry;
                host.roomLink().requestMove (otherId, otherPos.x / geo.W, otherPos.y / geo.D, jlimit (0.1f, maxHeight, otherPos.z + step));
            }
            else if (type == Handle::listener || type == Handle::listenerDir)
            {
                r3dui::setParameter (processor, "lisz", jlimit (0.1f, maxHeight, model.scene.listener.z + step));
            }
            else if (! model.listenerOnly)
            {
                r3dui::setParameter (processor, "srcz", jlimit (0.1f, maxHeight, model.scene.source.z + step));
            }

            if (onInteraction != nullptr)
                onInteraction();
        }

    private:
        struct Handle
        {
            enum Type { source = 0, listener, sourceDir, listenerDir, other };
            int type = source;
            Point<float> pos;
            Vec3 world;
            uint32 id = 0;
        };

        std::vector<const char*> idsFor (const Handle& h) const
        {
            switch (h.type)
            {
                case Handle::source:      return { "srcx", "srcy", "srcz" };
                case Handle::listener:    return { "lisx", "lisy", "lisz" };
                case Handle::sourceDir:   return { "srcdir" };
                case Handle::listenerDir: return { "lisdir" };
                default:                  return {};
            }
        }

        void set (const char* id, float value) { r3dui::setParameter (processor, id, value, false); }

        int hitTestHandles (Point<float> p) const
        {
            int best = -1;
            float bestDist = 15.0f;
            for (int i = 0; i < (int) handles.size(); ++i)
            {
                const auto& h = handles[(size_t) i];
                const float limit = h.type == Handle::sourceDir || h.type == Handle::listenerDir ? 9.0f : 15.0f;
                const float d = h.pos.getDistanceFrom (p);
                if (d < limit && d < bestDist)
                {
                    bestDist = d;
                    best = i;
                }
            }
            return best;
        }

        //--- Abbildungen -------------------------------------------------------------
        float topScale() const
        {
            const auto& geo = model.scene.geometry;
            const auto area = getLocalBounds().toFloat().reduced (kindOf (model) == SceneKind::canyon ? 60.0f : 24.0f, 22.0f);
            return jmin (area.getWidth() / geo.W, area.getHeight() / geo.D);
        }

        Rectangle<float> topRect() const
        {
            const auto& geo = model.scene.geometry;
            const float s = topScale();
            return Rectangle<float> (geo.W * s, geo.D * s).withCentre (getLocalBounds().toFloat().getCentre());
        }

        Point<float> toTop (Vec3 p) const
        {
            const auto r = topRect();
            const float s = topScale();
            return { r.getX() + p.x * s, r.getBottom() - p.y * s };
        }

        float sideScale() const
        {
            const auto& geo = model.scene.geometry;
            const auto area = sideArea();
            return jmin (area.getWidth() / geo.D, area.getHeight() / geo.H);
        }

        Rectangle<float> sideRect() const
        {
            const auto& geo = model.scene.geometry;
            const float s = sideScale();
            const auto area = sideArea();
            return Rectangle<float> (geo.D * s, geo.H * s).withCentre ({ area.getCentreX(), area.getBottom() - 0.5f * geo.H * s });
        }

        /** Fläche der Seitenansicht; flach (Profi-Linie, 58 px): links Platz für die Beschriftung. */
        Rectangle<float> sideArea() const
        {
            if (compactSide())
                return getLocalBounds().toFloat().withTrimmedLeft (130.0f).withTrimmedRight (60.0f).reduced (0.0f, 7.0f);
            return getLocalBounds().toFloat().reduced (34.0f, 14.0f).withTrimmedTop (10.0f);
        }

        bool compactSide() const   { return getHeight() < 90; }

        Point<float> toSide (Vec3 p) const
        {
            const auto r = sideRect();
            const float s = sideScale();
            return { r.getX() + p.y * s, r.getBottom() - p.z * s };
        }

        //--- Kamera der 3D-Ansicht -----------------------------------------------------
        struct Camera
        {
            Vec3 pos, forward, right, up;
            float focal = 1.0f;
            Point<float> centre;

            Point<float> project (Vec3 p, float* depth = nullptr) const
            {
                const Vec3 v = p - pos;
                const float z = jmax (0.05f, v.dot (forward));
                if (depth != nullptr)
                    *depth = z;
                return { centre.x + focal * v.dot (right) / z, centre.y - focal * v.dot (up) / z };
            }
        };

        static Vec3 cross (Vec3 a, Vec3 b)
        {
            return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
        }

        Camera makeCamera() const
        {
            const auto& geo = model.scene.geometry;
            const Vec3 target { 0.5f * geo.W, 0.5f * geo.D, 0.35f * geo.H };
            const float radius = 0.5f * std::sqrt (geo.W * geo.W + geo.D * geo.D + geo.H * geo.H);

            Camera c;
            c.forward = { std::sin (yaw) * std::cos (pitch), std::cos (yaw) * std::cos (pitch), -std::sin (pitch) };
            c.right = { std::cos (yaw), -std::sin (yaw), 0.0f };
            c.up = cross (c.right, c.forward);
            c.pos = target - c.forward * (radius * 3.2f);

            // so groß, dass der Raum die Fläche füllt
            float left = 1.0e9f, top = 1.0e9f, rightEdge = -1.0e9f, bottom = -1.0e9f;
            for (int i = 0; i < 8; ++i)
            {
                const Vec3 corner { (i & 1) != 0 ? geo.W : 0.0f, (i & 2) != 0 ? geo.D : 0.0f, (i & 4) != 0 ? geo.H : 0.0f };
                const auto p = c.project (corner);
                left = jmin (left, p.x);
                top = jmin (top, p.y);
                rightEdge = jmax (rightEdge, p.x);
                bottom = jmax (bottom, p.y);
            }
            const auto box = Rectangle<float>::leftTopRightBottom (left, top, rightEdge, bottom);

            const auto area = getLocalBounds().toFloat().reduced (18.0f, 16.0f);
            c.focal = jmin (area.getWidth() / jmax (1.0e-4f, box.getWidth()), area.getHeight() / jmax (1.0e-4f, box.getHeight()));
            c.centre = area.getCentre() - box.getCentre() * c.focal;
            return c;
        }

        /** Punkt auf der waagerechten Ebene in Höhe z unter dem Mauszeiger. */
        bool screenToFloor (Point<float> p, float z, Vec3& out) const
        {
            const auto& geo = model.scene.geometry;

            if (view == View::top)
            {
                const auto r = topRect();
                const float s = topScale();
                out = { (p.x - r.getX()) / s, (r.getBottom() - p.y) / s, z };
                return true;
            }

            if (view == View::side)
            {
                const auto r = sideRect();
                out = { (p.x - r.getX()) / sideScale(), 0.5f * geo.D, z };
                return false;
            }

            const auto cam = makeCamera();
            const Vec3 dir = cam.forward + cam.right * ((p.x - cam.centre.x) / cam.focal) + cam.up * (-(p.y - cam.centre.y) / cam.focal);
            if (std::abs (dir.z) < 1.0e-5f)
                return false;
            const float t = (z - cam.pos.z) / dir.z;
            if (t <= 0.0f)
                return false;
            out = cam.pos + dir * t;
            return true;
        }

        //--- gemeinsame Zeichenhilfen --------------------------------------------------
        Colour ownColour() const { return instanceColour (model.colour); }
        Colour textOn (Colour c) const { return model.dark ? c : c.darker (0.62f); }      // lesbar auf hellem Grund
        Colour inkColour() const { return pb::pro::lookOf (*this).tokens().text; }
        Colour wellTop() const { return model.dark ? Colour (0xff15171b) : Colours::white; }
        Colour tagBackground() const { return wellTop().withAlpha (0.78f); }

        void drawSourceDot (Graphics& g, Point<float> p, Colour c, bool own, float level, bool hollow, bool hot)
        {
            const float radius = own ? 9.0f : 6.5f;
            if (level > 0.002f)
            {
                const float glow = jlimit (0.0f, 1.0f, 0.35f + 0.25f * std::log10 (jmax (1.0e-4f, level)) + 0.6f);
                g.setColour (c.withAlpha (0.22f * glow));
                g.fillEllipse (Rectangle<float> (2.0f, 2.0f).withCentre (p).expanded (radius + 3.0f + 9.0f * glow));
            }

            if (hollow)
            {
                g.setColour (c.withAlpha (0.55f));
                g.drawEllipse (Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (p).reduced (1.0f), 2.0f);
                return;
            }

            g.setColour (wellTop());
            g.fillEllipse (Rectangle<float> (2.0f * radius + 4.0f, 2.0f * radius + 4.0f).withCentre (p));
            g.setColour (c);
            g.fillEllipse (Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (p));
            if (hot)
            {
                g.setColour (inkColour());
                g.drawEllipse (Rectangle<float> (2.0f * radius + 7.0f, 2.0f * radius + 7.0f).withCentre (p), 1.5f);
            }
        }

        void drawListener (Graphics& g, Point<float> p, Point<float> front, Point<float> right, bool hot)
        {
            const Colour ink = inkColour(), back = wellTop();
            const int mode = model.settings.room.mode();

            if (mode == modeHeadphones || mode == modeSpeakers)
            {
                // Kopf von oben: Kreis, Nase, Ohren
                g.setColour (back);
                g.fillEllipse (Rectangle<float> (25.0f, 25.0f).withCentre (p));
                g.setColour (ink);
                for (float side : { -1.0f, 1.0f })
                    g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre (p + right * (side * 10.5f)));
                Path nose;
                nose.addTriangle (p + front * 15.5f, p + front * 8.0f + right * 4.5f, p + front * 8.0f - right * 4.5f);
                g.fillPath (nose);
                g.fillEllipse (Rectangle<float> (21.0f, 21.0f).withCentre (p));
                g.setColour (back);
                g.fillEllipse (Rectangle<float> (15.0f, 15.0f).withCentre (p));
                if (mode == modeHeadphones)
                {
                    g.setColour (ink);      // Bügel des Kopfhörers
                    g.drawLine (Line<float> (p - right * 10.0f, p + right * 10.0f), 2.5f);
                }
            }
            else
            {
                // Mikrofone: XY gekreuzt, AB mit Abstand, Mono einzeln
                g.setColour (back);
                g.fillEllipse (Rectangle<float> (27.0f, 27.0f).withCentre (p));
                g.setColour (ink);
                auto capsule = [&] (Point<float> from, Point<float> to)
                {
                    g.drawLine (Line<float> (from, to), 4.5f);
                    g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre (to));
                };
                if (mode == modeMicXY)
                {
                    capsule (p - right * 4.0f - front * 4.0f, p + (front + right) * 6.5f);
                    capsule (p + right * 4.0f - front * 4.0f, p + (front - right) * 6.5f);
                }
                else if (mode == modeMicAB)
                {
                    capsule (p - right * 7.5f - front * 5.0f, p - right * 7.5f + front * 6.0f);
                    capsule (p + right * 7.5f - front * 5.0f, p + right * 7.5f + front * 6.0f);
                }
                else
                {
                    capsule (p - front * 6.0f, p + front * 6.0f);
                }
            }

            if (hot)
            {
                g.setColour (ink.withAlpha (0.7f));
                g.drawEllipse (Rectangle<float> (33.0f, 33.0f).withCentre (p), 1.5f);
            }
        }

        void drawDirectionHandle (Graphics& g, Point<float> from, Point<float> to, Colour c, bool hot)
        {
            g.setColour (c.withAlpha (0.8f));
            g.drawLine (Line<float> (from, to), 1.6f);
            g.setColour (wellTop());
            g.fillEllipse (Rectangle<float> (12.0f, 12.0f).withCentre (to));
            g.setColour (c);
            g.fillEllipse (Rectangle<float> (hot ? 10.0f : 8.0f, hot ? 10.0f : 8.0f).withCentre (to));
        }

        bool isHot (int type) const
        {
            if (drag >= 0)
                return dragHandle.type == type;
            const int index = hover;
            return index >= 0 && index < (int) handles.size() && handles[(size_t) index].type == type;
        }

        /** Strahlen der ersten Reflexionen und des Direktschalls, in beliebiger Abbildung. */
        template <typename Project>
        void drawRays (Graphics& g, Project&& project)
        {
            if (! model.rays || model.listenerOnly)
                return;

            const auto& sc = model.scene;
            const float furnish = model.settings.room.v[fFurnish];
            const auto direct = Reverb3DDsp::directPath (sc, furnish);
            Reverb3DDsp::SoundPath paths[Reverb3DDsp::maxPaths];
            const int n = Reverb3DDsp::reflectionPaths (model.settings, sc, paths);
            const Colour c = ownColour();
            const auto src = project (sc.source), lis = project (sc.listener);

            for (int i = 0; i < n; ++i)
            {
                const auto& p = paths[i];
                if (! p.hasBounce || p.order != 1)
                    continue;
                const float strength = p.gain[1] * p.spreading * jmax (direct.length, 0.25f);
                if (strength < 0.02f)
                    continue;
                const auto b = project (p.bounce);
                g.setColour (c.withAlpha (jlimit (0.12f, 0.6f, 0.12f + 0.5f * strength)));
                g.drawLine (Line<float> (src, b), 1.0f);
                g.drawLine (Line<float> (b, lis), 1.0f);
                g.fillEllipse (Rectangle<float> (4.0f, 4.0f).withCentre (b));
            }

            g.setColour (c.withAlpha (0.85f * jlimit (0.25f, 1.0f, direct.gain[2])));
            g.drawLine (Line<float> (src, lis), 1.6f);
        }

    public:
        String readoutText() const
        {
            const auto& geo = model.scene.geometry;
            String text = num (geo.W, 1) + times() + num (geo.D, 1);
            if (kindOf (model) == SceneKind::room)
                text << times() << num (geo.H, 1);
            text << " m";

            if (model.acoustics.hasTail)
                text << dot() << pb::tr ("readout.rt60", num (model.acoustics.rt60[1], model.acoustics.rt60[1] < 1.0f ? 2 : 1));
            else
                text << dot() << pb::tr ("readout.noTail");
            if (model.frozen)
                text << dot() << pb::tr ("param.freeze");

            if (! model.listenerOnly)
            {
                const float d = (model.scene.listener - model.scene.source).length();
                text << dot() << pb::tr ("readout.distance", num (d, 2), num (d / speedOfSound * 1000.0f, 1));
            }

            return text;
        }

    private:
        void drawReadout (Graphics& g)
        {
            if (! showReadout)
                return;
            const auto text = readoutText();
            const auto font = Font (ds::font (ds::size::s75, ds::Weight::medium));
            const float width = GlyphArrangement::getStringWidth (font, text) + 16.0f;
            drawTag (g, text, { (float) getWidth() - 10.0f - 0.5f * width + 2.0f, (float) getHeight() - 17.0f }, inkColour().withAlpha (0.85f), tagBackground());
        }

        //==============================================================================
        // Draufsicht
        void paintTop (Graphics& g)
        {
            handles.clear();
            const auto& geo = model.scene.geometry;
            const auto& room = model.settings.room;
            const auto kind = kindOf (model);
            const auto r = topRect();
            const float s = topScale();
            const bool dark = model.dark;
            const float furnish = jlimit (0.0f, 1.0f, room.v[fFurnish]);
            const Colour floorColour = materialColour (room.floor(), dark), wallColour = materialColour (room.wall(), dark);

            Path floor;
            if (geo.round) floor.addEllipse (r);
            else           floor.addRectangle (r);

            //--- Umgebung und Boden
            if (kind == SceneKind::room)
            {
                r3dui::tex::setFill (g, room.floor(), dark, s * textureZoom(), r.getBottomLeft(), physicalScale (g));
                g.fillPath (floor);
                // leichter Schatten entlang der Wände
                Graphics::ScopedSaveState state (g);
                g.reduceClipRegion (floor);
                g.setColour (Colours::black.withAlpha (0.10f));
                g.strokePath (floor, PathStrokeType (22.0f));
                g.strokePath (floor, PathStrokeType (10.0f));
            }
            else
            {
                const auto all = getLocalBounds().toFloat();
                if (kind == SceneKind::canyon)
                {
                    // Straße zwischen zwei Häuserzeilen
                    g.setColour (dark ? Colour (0xff25272c) : Colour (0xffb9bcc2));
                    g.fillRect (all.withX (r.getX()).withWidth (r.getWidth()));
                    const float walk = jmin (1.8f * s, r.getWidth() * 0.16f);
                    g.setColour (dark ? Colour (0xff3a3d44) : Colour (0xffd4d6da));
                    g.fillRect (all.withX (r.getX()).withWidth (walk));
                    g.fillRect (all.withX (r.getRight() - walk).withWidth (walk));
                    g.setColour ((dark ? Colours::white : Colours::white).withAlpha (dark ? 0.5f : 0.9f));
                    for (float y = all.getY() - 4.0f; y < all.getBottom(); y += 26.0f)
                        g.fillRect (r.getCentreX() - 1.2f, y, 2.4f, 13.0f);

                    for (int sideIndex = 0; sideIndex < 2; ++sideIndex)
                    {
                        const auto block = sideIndex == 0 ? all.withRight (r.getX()) : all.withX (r.getRight());
                        g.setColour (wallColour.darker (0.15f));
                        g.fillRect (block);
                        g.setColour (wallColour.brighter (0.12f));
                        for (float y = all.getY() + 10.0f; y < all.getBottom(); y += 74.0f)
                            g.fillRect (block.withY (y).withHeight (2.0f));
                        g.setColour ((dark ? Colours::black : Colours::white).withAlpha (0.14f));
                        for (float y = all.getY() + 30.0f; y < all.getBottom(); y += 37.0f)
                            g.fillRoundedRectangle (sideIndex == 0 ? block.getRight() - 15.0f : block.getX() + 6.0f, y, 9.0f, 14.0f, 1.5f);
                    }
                }
                else
                {
                    const bool forest = kind == SceneKind::forest;
                    const Colour ground = forest ? (dark ? Colour (0xff27301f) : Colour (0xff9fae7c))
                                                 : (dark ? Colour (0xff254a25) : Colour (0xff8fca7a));
                    g.fillAll (ground);
                    Random rng (forest ? 11 : 3);
                    for (int i = 0; i < 260; ++i)
                    {
                        const float x = rng.nextFloat() * all.getWidth(), y = rng.nextFloat() * all.getHeight();
                        const int pick = rng.nextInt (forest ? 12 : 40);
                        if (forest)
                        {
                            g.setColour ((pick < 6 ? Colour (0xff8a6a3c) : Colour (0xff4f6b35)).withAlpha (0.35f));
                            g.fillEllipse (x, y, 3.0f + (float) (pick % 3), 2.0f);
                        }
                        else if (pick < 3)
                        {
                            g.setColour (pick == 0 ? Colour (0xfffde68a) : pick == 1 ? Colours::white : Colour (0xfff9a8d4));
                            g.fillEllipse (x, y, 2.6f, 2.6f);
                        }
                        else
                        {
                            g.setColour (ground.brighter (0.28f).withAlpha (0.55f));
                            g.drawLine (x, y, x + 1.5f, y - 4.0f, 1.0f);
                        }
                    }

                    // das Gelände, in dem sich Quelle und Hörer bewegen
                    g.setColour (inkColour().withAlpha (0.25f));
                    const float dashes[] = { 5.0f, 5.0f };
                    Path outline, dashed;
                    outline.addRectangle (r);
                    PathStrokeType (1.0f).createDashedStroke (dashed, outline, dashes, 2);
                    g.fillPath (dashed);
                }
            }

            //--- Einrichtung
            if (furnish > 0.01f && model.scene.numItems > 0)
            {
                if (furnish < 0.99f)
                    g.beginTransparencyLayer (0.15f + 0.85f * furnish);

                for (int i = 0; i < model.scene.numItems; ++i)
                {
                    const auto& it = model.scene.items[i];
                    const auto a = toTop (it.lo), b = toTop (it.hi);
                    drawItemTop (g, it, Rectangle<float> (a, b), geo, s);
                }

                if (room.sceneId() == sceneStairwell)
                {
                    // Treppenhaus von oben: zwei Läufe nebeneinander (alle Etagen liegen übereinander), mit Stufen
                    // und Pfeilen in Laufrichtung nach oben
                    const auto st = stairsOf (geo, specialCount (room));
                    if (st.floors > 1)
                    {
                        for (int side = 0; side < 2; ++side)
                        {
                            const float x = side == 0 ? st.x0 : st.x0 + st.flightWidth + st.gap;
                            const auto a = toTop ({ x, st.yTurn, 0.0f }), b = toTop ({ x + st.flightWidth, st.yFloor, 0.0f });
                            const Rectangle<float> run (a, b);
                            g.setColour (side == 0 ? col::stone.darker (0.12f) : col::stone);
                            g.fillRect (run);
                            g.setColour (col::stoneDark.darker (0.35f));
                            for (int i = 1; i < st.stepsPerFlight; ++i)
                            {
                                const float y = run.getY() + run.getHeight() * (float) i / (float) st.stepsPerFlight;
                                g.drawLine (run.getX(), y, run.getRight(), y, 0.8f);
                            }
                            g.drawRect (run, 1.0f);

                            // Pfeil: Lauf A steigt nach vorn (unten im Bild), Lauf B zurück zur Tür
                            const float cx = run.getCentreX(), tip = side == 0 ? run.getBottom() - 5.0f : run.getY() + 5.0f;
                            const float tail = side == 0 ? run.getY() + 6.0f : run.getBottom() - 6.0f, dir = side == 0 ? -1.0f : 1.0f;
                            g.setColour (col::darker.withAlpha (0.7f));
                            g.drawLine (cx, tail, cx, tip, 1.2f);
                            Path head;
                            head.addTriangle (cx, tip, cx - 4.0f, tip + dir * 6.0f, cx + 4.0f, tip + dir * 6.0f);
                            g.fillPath (head);
                        }
                    }
                }

                if (furnish < 0.99f)
                    g.endTransparencyLayer();
            }

            //--- Wände
            if (kind == SceneKind::room)
            {
                // Wände als Band im Material der Wand
                Path band;
                if (geo.round) { band.addEllipse (r.expanded (6.0f)); band.addEllipse (r); }
                else           { band.addRectangle (r.expanded (6.0f)); band.addRectangle (r); }
                band.setUsingNonZeroWinding (false);
                r3dui::tex::setFill (g, room.wall(), dark, s * textureZoom(), r.getBottomLeft(), physicalScale (g));
                g.fillPath (band);
                g.setColour ((dark ? Colours::white : Colours::black).withAlpha (dark ? 0.30f : 0.38f));
                if (geo.round) { g.drawEllipse (r.expanded (6.0f), 1.0f); g.drawEllipse (r, 0.8f); }
                else           { g.drawRect (r.expanded (6.0f), 1.0f); g.drawRect (r, 0.8f); }
            }

            //--- Strahlen, Quellen, Hörer
            drawRays (g, [this] (Vec3 p) { return toTop (p); });
            drawOthers (g, [this] (Vec3 p) { return toTop (p); }, false);

            const auto lis = toTop (model.scene.listener);
            const auto& sc = model.scene;
            const Point<float> front (sc.listenerFront.x, -sc.listenerFront.y), right (sc.listenerRight.x, -sc.listenerRight.y);

            if (! model.listenerOnly)
            {
                const auto src = toTop (sc.source);
                const Point<float> facing (sc.sourceFacing.x, -sc.sourceFacing.y);
                const Colour c = ownColour();

                // Abstrahlung der Quelle als Keule
                Path lobe;
                for (int i = 0; i <= 72; ++i)
                {
                    const float a = MathConstants<float>::twoPi * (float) i / 72.0f;
                    const float radius = 40.0f * (0.22f + 0.78f * directivity (model.settings.pattern, std::cos (a))[1]);
                    const Point<float> dir (facing.x * std::cos (a) - facing.y * std::sin (a), facing.x * std::sin (a) + facing.y * std::cos (a));
                    if (i == 0) lobe.startNewSubPath (src + dir * radius);
                    else        lobe.lineTo (src + dir * radius);
                }
                lobe.closeSubPath();
                g.setColour (c.withAlpha (0.14f));
                g.fillPath (lobe);
                g.setColour (c.withAlpha (0.45f));
                g.strokePath (lobe, PathStrokeType (1.0f));

                const auto tip = src + facing * 46.0f;
                drawDirectionHandle (g, src, tip, c, isHot (Handle::sourceDir));
                drawSourceDot (g, src, c, true, model.level, false, isHot (Handle::source) || selected == Handle::source);
                drawTag (g, model.name, src + Point<float> (0.0f, facing.y > 0.3f ? -22.0f : 23.0f), textOn (c), tagBackground());

                handles.push_back ({ Handle::sourceDir, tip, sc.source, 0 });
                handles.push_back ({ Handle::source, src, sc.source, 0 });
            }

            const auto lisTip = lis + front * 40.0f;
            drawDirectionHandle (g, lis, lisTip, inkColour(), isHot (Handle::listenerDir));
            drawListener (g, lis, front, right, isHot (Handle::listener) || selected == Handle::listener);
            drawTag (g, pb::tr ("label.listener"), lis + Point<float> (0.0f, front.y > 0.3f ? -26.0f : 27.0f), inkColour(), tagBackground());
            handles.push_back ({ Handle::listenerDir, lisTip, sc.listener, 0 });
            handles.push_back ({ Handle::listener, lis, sc.listener, 0 });

            //--- Maßstab
            float metres = 1.0f;
            for (float candidate : { 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 50.0f })
                if (candidate * s <= 110.0f)
                    metres = candidate;
            const float barY = (float) getHeight() - 14.0f;
            g.setColour (inkColour().withAlpha (0.8f));
            g.fillRect (12.0f, barY, metres * s, 2.0f);
            g.fillRect (12.0f, barY - 3.0f, 1.5f, 8.0f);
            g.fillRect (12.0f + metres * s - 1.5f, barY - 3.0f, 1.5f, 8.0f);
            g.setFont (ds::font (ds::size::s75, ds::Weight::medium));
            g.drawText (num (metres, metres < 1.0f ? 1 : 0) + " m", Rectangle<float> (12.0f, barY - 20.0f, 80.0f, 16.0f), Justification::centredLeft);

            // Flächen zum direkten Bearbeiten: Wände als Kanten (12 px breit), Boden als Fläche
            facePaths.clear();
            ceilingPath.clear();
            floorPath.clear();
            if (geo.round) floorPath.addEllipse (r);
            else           floorPath.addRectangle (r);
            if (kind == SceneKind::room || kind == SceneKind::canyon)
            {
                const auto edge = [&] (int face, Point<float> a, Point<float> b)
                {
                    Path line, thick;
                    line.startNewSubPath (a);
                    line.lineTo (b);
                    PathStrokeType (12.0f).createStrokedPath (thick, line);
                    facePaths.push_back ({ face, thick });
                };
                if (geo.round)
                {
                    Path thick;
                    PathStrokeType (12.0f).createStrokedPath (thick, floorPath);
                    facePaths.push_back ({ (int) wallXW, thick });
                }
                else
                {
                    if (kind == SceneKind::room)
                    {
                        edge (wallYD, r.getTopLeft(), r.getTopRight());           // oben = hinten (y = D)
                        edge (wallY0, r.getBottomLeft(), r.getBottomRight());
                    }
                    edge (wallX0, r.getTopLeft(), r.getBottomLeft());
                    edge (wallXW, r.getTopRight(), r.getBottomRight());
                }
            }
            collectCorners();
            paintFaceOverlay (g);
            drawReadout (g);
        }

        /** Quellen der anderen Instanzen: farbige Punkte mit Namen. Gleiche Gruppe = gefüllt und verschiebbar. */
        template <typename Project>
        void drawOthers (Graphics& g, Project&& project, bool dropLines)
        {
            for (const auto& o : model.others)
            {
                if (o.listenerOnly)
                    continue;

                const Vec3 world = model.scene.geometry.place (o.x, o.y, o.z);
                const auto p = project (world);
                const bool sameGroup = model.group > 0 && o.group == model.group;
                const Colour c = instanceColour (o.colour);

                if (dropLines)
                {
                    g.setColour (c.withAlpha (0.35f));
                    g.drawLine (Line<float> (p, project ({ world.x, world.y, 0.0f })), 1.0f);
                }

                drawSourceDot (g, p, c, false, o.level, ! sameGroup, false);
                drawTag (g, String::fromUTF8 (o.name), p + Point<float> (0.0f, 18.0f), textOn (c).withAlpha (sameGroup ? 1.0f : 0.7f), tagBackground());

                if (sameGroup)
                    handles.push_back ({ Handle::other, p, world, o.id });
            }
        }

        //==============================================================================
        // Seitenansicht (von links gesehen): Tiefe waagerecht (vorn links, hinten rechts), Höhe senkrecht
        void paintSide (Graphics& g)
        {
            handles.clear();
            const auto& room = model.settings.room;
            const auto kind = kindOf (model);
            const auto r = sideRect();
            const bool dark = model.dark;
            const float furnish = jlimit (0.0f, 1.0f, room.v[fFurnish]);
            const Colour wallColour = materialColour (room.wall(), dark), floorColour = materialColour (room.floor(), dark);

            if (kind == SceneKind::room)
            {
                g.setColour (wallColour.withAlpha (0.35f));
                g.fillRect (r);
                g.setColour (wallColour.brighter (dark ? 0.35f : 0.0f).darker (dark ? 0.0f : 0.3f));
                g.drawRect (r.expanded (3.0f), 3.0f);
            }
            else
            {
                g.setColour ((dark ? Colour (0xff1f3550) : Colour (0xffcfe4f7)).withAlpha (0.8f));       // Himmel
                g.fillRect (getLocalBounds().toFloat().withBottom (r.getBottom()));
                if (kind == SceneKind::canyon)
                {
                    g.setColour (wallColour);
                    g.fillRect (r);       // Hausfassade als Hintergrund
                }
            }

            g.setColour (floorColour.brighter (0.1f));
            g.fillRect (Rectangle<float> (kind == SceneKind::room ? r.getX() : 0.0f, r.getBottom(),
                                          kind == SceneKind::room ? r.getWidth() : (float) getWidth(), 4.0f));

            if (furnish > 0.01f)
                for (int i = 0; i < model.scene.numItems; ++i)
                {
                    const auto& it = model.scene.items[i];
                    if (it.kind == ItemKind::rug || it.kind == ItemKind::bayLines)
                        continue;
                    const auto a = toSide (it.lo), b = toSide (it.hi);
                    g.setColour (itemColour (it.kind).withAlpha ((0.25f + 0.35f * it.solidity) * furnish));
                    g.fillRect (Rectangle<float> (a, b));
                }

            g.setColour (inkColour().withAlpha (0.55f));
            g.setFont (ds::font (ds::size::s75, ds::Weight::medium));
            if (compactSide())
            {
                g.setColour (pb::pro::lookOf (*this).tokens().muted);
                pb::pro::drawText (g, pb::pro::upper (pb::tr ("label.sideView")), getLocalBounds().toFloat().reduced (16.0f, 8.0f).withHeight (14.0f),
                                   pb::pro::font (9.0f, pb::pro::Weight::bold, 0.14f), pb::pro::lookOf (*this).tokens().muted, Justification::centredLeft);
            }
            else
                g.drawText (pb::tr ("hint.side"), getLocalBounds().toFloat().reduced (10.0f, 4.0f),
                            Justification::topLeft);

            drawRays (g, [this] (Vec3 p) { return toSide (p); });
            drawOthers (g, [this] (Vec3 p) { return toSide (p); }, false);

            const auto drawHeight = [&] (Point<float> p, float z, Colour c)
            {
                g.setColour (c.withAlpha (0.4f));
                g.drawLine (p.x, p.y, p.x, r.getBottom(), 1.0f);
                g.setColour (textOn (c));
                g.setFont (ds::font (ds::size::s75, ds::Weight::medium));
                g.drawText (num (z, 2) + " m", Rectangle<float> (p.x + 13.0f, p.y - 8.0f, 70.0f, 16.0f), Justification::centredLeft);
            };

            if (! model.listenerOnly)
            {
                const auto src = toSide (model.scene.source);
                drawHeight (src, model.scene.source.z, ownColour());
                drawSourceDot (g, src, ownColour(), true, 0.0f, false, isHot (Handle::source) || selected == Handle::source);
                handles.push_back ({ Handle::source, src, model.scene.source, 0 });
            }

            const auto lis = toSide (model.scene.listener);
            drawHeight (lis, model.scene.listener.z, inkColour());
            g.setColour (dark ? Colour (0xff0b0c0e) : Colours::white);
            g.fillEllipse (Rectangle<float> (22.0f, 22.0f).withCentre (lis));
            g.setColour (inkColour());
            g.fillEllipse (Rectangle<float> (18.0f, 18.0f).withCentre (lis));
            g.setColour (dark ? Colour (0xff0b0c0e) : Colours::white);
            g.fillEllipse (Rectangle<float> (12.0f, 12.0f).withCentre (lis));
            if (isHot (Handle::listener) || selected == Handle::listener)
            {
                g.setColour (inkColour().withAlpha (0.7f));
                g.drawEllipse (Rectangle<float> (28.0f, 28.0f).withCentre (lis), 1.5f);
            }
            handles.push_back ({ Handle::listener, lis, model.scene.listener, 0 });
        }

        //==============================================================================
        // 3D-Ansicht
        void fillQuad (Graphics& g, const Camera& cam, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Colour colour)
        {
            Path p;
            p.startNewSubPath (cam.project (a));
            p.lineTo (cam.project (b));
            p.lineTo (cam.project (c));
            p.lineTo (cam.project (d));
            p.closeSubPath();
            g.setColour (colour);
            g.fillPath (p);
        }

        static Colour shade (Colour c, Vec3 normal)
        {
            const Vec3 light { -0.38f, -0.48f, 0.79f };
            const float amount = 0.58f + 0.42f * jmax (0.0f, normal.dot (light));
            return c.withMultipliedBrightness (amount);
        }

        /** Zeichnet einen Low-Poly-Körper: abgewandte Flächen fallen weg, der Rest von hinten nach vorn,
            jede Fläche nach ihrer Neigung zum Licht getönt, mit feiner dunkler Kante (das macht die Form lesbar). */
        void drawMesh (Graphics& g, const Camera& cam, const r3dui::Mesh& mesh, float alpha)
        {
            struct Visible { const r3dui::Face* face; float depth; };
            std::vector<Visible> order;
            order.reserve (mesh.faces.size());
            int count = 0;

            for (const auto& f : mesh.faces)
            {
                Vec3 centre;
                for (int i = 0; i < f.n; ++i)
                    centre = centre + f.v[i];
                centre = centre * (1.0f / (float) f.n);
                const Vec3 toCam = cam.pos - centre;
                if (! f.twoSided && f.normal.dot (toCam) <= 0.0f)
                    continue;
                ++count;
                order.push_back ({ &f, toCam.length() });
            }

            std::sort (order.begin(), order.end(), [] (const Visible& a, const Visible& b) { return a.depth > b.depth; });

            for (int k = 0; k < count; ++k)
            {
                const auto& f = *order[(size_t) k].face;
                Path p;
                p.startNewSubPath (cam.project (f.v[0]));
                for (int i = 1; i < f.n; ++i)
                    p.lineTo (cam.project (f.v[i]));
                p.closeSubPath();

                const Colour fill = shade (f.colour, f.normal).withMultipliedAlpha (alpha);
                g.setColour (fill);
                g.fillPath (p);
                g.setColour (fill.darker (0.45f).withMultipliedAlpha (0.55f));
                g.strokePath (p, PathStrokeType (0.6f));
            }
        }

        void paintPerspective (Graphics& g)
        {
            handles.clear();
            const auto& geo = model.scene.geometry;
            const auto& room = model.settings.room;
            const auto kind = kindOf (model);
            const bool dark = model.dark;
            const float furnish = jlimit (0.0f, 1.0f, room.v[fFurnish]);
            const auto cam = makeCamera();
            const Colour floorColour = kind == SceneKind::meadow ? (dark ? Colour (0xff2c5a2c) : Colour (0xff8fca7a))
                                     : kind == SceneKind::forest ? (dark ? Colour (0xff2c3722) : Colour (0xff9fae7c))
                                     : kind == SceneKind::canyon ? (dark ? Colour (0xff2c2e33) : Colour (0xffb9bcc2))
                                                                 : materialColour (room.floor(), dark);
            const Colour wallColour = materialColour (room.wall(), dark);
            auto project = [&cam] (Vec3 p) { return cam.project (p); };

            // Umriss des Bodens: Rechteck oder Kreis (als Vieleck)
            std::vector<Vec3> outline;
            if (geo.round)
            {
                for (int i = 0; i < 40; ++i)
                {
                    const float a = MathConstants<float>::twoPi * (float) i / 40.0f;
                    outline.push_back ({ 0.5f * geo.W * (1.0f + std::cos (a)), 0.5f * geo.D * (1.0f + std::sin (a)), 0.0f });
                }
            }
            else
            {
                outline = { { 0.0f, 0.0f, 0.0f }, { geo.W, 0.0f, 0.0f }, { geo.W, geo.D, 0.0f }, { 0.0f, geo.D, 0.0f } };
            }

            Path floor;
            for (size_t i = 0; i < outline.size(); ++i)
            {
                if (i == 0) floor.startNewSubPath (project (outline[i]));
                else        floor.lineTo (project (outline[i]));
            }
            floor.closeSubPath();
            facePaths.clear();
            floorPath = floor;
            ceilingPath.clear();
            if (kind == SceneKind::room)
            {
                for (size_t i = 0; i < outline.size(); ++i)
                {
                    const auto p = project (outline[i] + Vec3 { 0.0f, 0.0f, geo.H });
                    if (i == 0) ceilingPath.startNewSubPath (p); else ceilingPath.lineTo (p);
                }
                ceilingPath.closeSubPath();
            }

            // Flächen mit Material: Boden, hintere Wände und ein Streifen Decke über den hinteren Wänden.
            // Die Textur liegt perspektivisch richtig auf der Fläche (je Bildpunkt gerechnet, siehe renderFace).
            const bool hasWalls = kind == SceneKind::room || kind == SceneKind::canyon;
            const bool roofed = geo.roof != roofFlat && ! geo.round;      // Kirche mit Gewölbe oder Satteldach
            const auto isBack = [&] (Vec3 a, Vec3 b)
            {
                const Vec3 mid = (a + b) * 0.5f;
                return unitOf ({ b.y - a.y, a.x - b.x, 0.0f }).dot (cam.pos - mid) < 0.0f;
            };
            // Wand bis unter das Dach: bei Gewölbe und Satteldach folgt die Oberkante der Dachform
            const auto wallPathOf = [&] (Vec3 a, Vec3 b)
            {
                Path wall;
                wall.startNewSubPath (project (a));
                wall.lineTo (project (b));
                const int samples = roofed ? 14 : 1;
                for (int k = 0; k <= samples; ++k)
                {
                    const Vec3 p = b + (a - b) * ((float) k / (float) samples);
                    wall.lineTo (project ({ p.x, p.y, roofed ? geo.ceilingAt (p.x) : geo.H }));
                }
                wall.closeSubPath();
                return wall;
            };

            std::vector<TexFace> faces[numTexLayers];
            Path wallsClip;
            rimPath.clear();
            {
                TexFace f;
                f.e = { 1.0f, 0.0f, 0.0f };
                f.w = { 0.0f, 1.0f, 0.0f };
                f.n = { 0.0f, 0.0f, 1.0f };
                f.len = geo.W;
                f.hmax = geo.D;
                f.shape = geo.round ? TexFace::ellipse : TexFace::rect;
                f.material = kind == SceneKind::room ? room.floor() : kind == SceneKind::canyon ? (int) matConcrete : (int) matGrass;
                f.ao = hasWalls ? TexFace::aoFloor : TexFace::aoNone;
                f.aoSidesOnly = kind == SceneKind::canyon;
                const float light = lightOn (f.n);
                const Vec3 tint = kind == SceneKind::forest ? Vec3 { 0.86f, 0.80f, 0.62f } : kind == SceneKind::canyon ? Vec3 { 0.58f, 0.59f, 0.62f } : Vec3 { 1.0f, 1.0f, 1.0f };
                f.mul[0] = light * tint.x;  f.mul[1] = light * tint.y;  f.mul[2] = light * tint.z;
                f.uv[1] = 1.0f;
                f.uv[5] = 1.0f;
                faces[layerFloor].push_back (f);
            }
            if (hasWalls)
            {
                const bool rim = kind == SceneKind::room && ! roofed;
                const float rimWidth = jlimit (0.2f, 1.5f, 0.075f * jmin (geo.W, geo.D));
                const Vec3 centre { 0.5f * geo.W, 0.5f * geo.D, 0.0f }, up { 0.0f, 0.0f, geo.H };
                const float ringInner = 1.0f - rimWidth / jmax (0.1f, 0.5f * jmin (geo.W, geo.D));
                float along = 0.0f;
                for (size_t i = 0; i < outline.size(); ++i)
                {
                    const Vec3 a = outline[i], b = outline[(i + 1) % outline.size()];
                    const float len = (b - a).length();
                    along += len;
                    if ((kind == SceneKind::canyon && std::abs (a.x - b.x) > 0.01f) || ! isBack (a, b))
                        continue;
                    const Vec3 inward = unitOf ({ b.y - a.y, a.x - b.x, 0.0f }) * -1.0f;

                    TexFace f;
                    f.A = a;
                    f.e = unitOf (b - a);
                    f.w = { 0.0f, 0.0f, 1.0f };
                    f.n = inward;
                    f.len = len;
                    f.hmax = geo.H;
                    f.shape = roofed ? TexFace::gable : TexFace::rect;
                    f.material = room.wall();
                    f.ao = TexFace::aoWall;
                    f.corners = ! geo.round;
                    f.marginA = false;       // die Wände stoßen aneinander: jede füllt genau ihr Stück
                    f.mul[0] = f.mul[1] = f.mul[2] = lightOn (inward);
                    f.uv[0] = geo.round ? along - len : 0.0f;      // im runden Raum läuft das Muster um die Wand
                    f.uv[1] = 1.0f;
                    f.uv[5] = 1.0f;
                    faces[layerWalls].push_back (f);
                    wallsClip.addPath (wallPathOf (a, b));

                    if (rim)
                    {
                        // Deckenstreifen: zeigt das Material der Decke, ohne den Raum zu verdecken
                        const Vec3 ia = geo.round ? centre + (a - centre) * ringInner : a + inward * rimWidth;
                        const Vec3 ib = geo.round ? centre + (b - centre) * ringInner : b + inward * rimWidth;
                        rimPath.startNewSubPath (project (a + up));
                        rimPath.lineTo (project (b + up));
                        rimPath.lineTo (project (ib + up));
                        rimPath.lineTo (project (ia + up));
                        rimPath.closeSubPath();
                        if (! geo.round)
                        {
                            TexFace c;
                            c.A = a + up;
                            c.e = f.e;
                            c.w = inward;
                            c.n = { 0.0f, 0.0f, 1.0f };
                            c.len = len;
                            c.hmax = rimWidth;
                            c.material = room.ceiling();
                            c.mul[0] = c.mul[1] = c.mul[2] = 0.86f;
                            c.uv[0] = a.x;  c.uv[1] = c.e.x;  c.uv[2] = c.w.x;
                            c.uv[3] = a.y;  c.uv[4] = c.e.y;  c.uv[5] = c.w.y;
                            faces[layerRim].push_back (c);
                        }
                    }
                }
                if (rim && geo.round && ! rimPath.isEmpty())
                {
                    TexFace c;
                    c.A = up;
                    c.e = { 1.0f, 0.0f, 0.0f };
                    c.w = { 0.0f, 1.0f, 0.0f };
                    c.n = { 0.0f, 0.0f, 1.0f };
                    c.len = geo.W;
                    c.hmax = geo.D;
                    c.shape = TexFace::ring;
                    c.ringInner = ringInner;
                    c.material = room.ceiling();
                    c.mul[0] = c.mul[1] = c.mul[2] = 0.86f;
                    c.uv[1] = 1.0f;
                    c.uv[5] = 1.0f;
                    faces[layerRim].push_back (c);
                }
            }
            updateRoomTextures (g, cam, faces);
            drawTexLayer (g, texLayers[layerFloor], floor);

            // Meterraster auf dem Boden
            {
                Graphics::ScopedSaveState state (g);
                g.reduceClipRegion (floor);
                float grid = 1.0f;
                while (jmax (geo.W, geo.D) / grid > 14.0f)
                    grid *= (grid == 2.0f ? 2.5f : 2.0f);
                g.setColour ((dark ? Colours::white : Colours::black).withAlpha (dark ? 0.10f : 0.12f));
                for (float x = grid; x < geo.W; x += grid)
                    g.drawLine (Line<float> (project ({ x, 0.0f, 0.0f }), project ({ x, geo.D, 0.0f })), 0.8f);
                for (float y = grid; y < geo.D; y += grid)
                    g.drawLine (Line<float> (project ({ 0.0f, y, 0.0f }), project ({ geo.W, y, 0.0f })), 0.8f);
            }

            // Wände: hintere gefüllt, vordere nur als Kante, damit man hineinsieht
            drawTexLayer (g, texLayers[layerWalls], wallsClip);
            std::vector<std::pair<Vec3, Vec3>> frontEdges;
            if (hasWalls)
            {
                for (size_t i = 0; i < outline.size(); ++i)
                {
                    const Vec3 a = outline[i], b = outline[(i + 1) % outline.size()];
                    if (kind == SceneKind::canyon && std::abs (a.x - b.x) > 0.01f)
                        continue;      // die Straße ist vorn und hinten offen

                    if (isBack (a, b))
                    {
                        const auto wall = wallPathOf (a, b);
                        if (! geo.round)
                        {
                            // feine Kante: trennt die Wände voneinander und vom Boden
                            g.setColour (Colours::black.withAlpha (dark ? 0.35f : 0.22f));
                            g.strokePath (wall, PathStrokeType (0.8f));
                        }
                        const int face = geo.round ? (int) wallXW
                                       : std::abs (a.y - b.y) < 0.01f ? (a.y < 0.5f * geo.D ? (int) wallY0 : (int) wallYD)
                                                                      : (a.x < 0.5f * geo.W ? (int) wallX0 : (int) wallXW);
                        facePaths.push_back ({ face, wall });
                        if (kind == SceneKind::canyon)
                        {
                            // Fenster der Häuser
                            g.setColour ((dark ? Colours::black : Colours::white).withAlpha (0.2f));
                            for (float z = 2.0f; z + 1.6f < geo.H; z += 3.2f)
                                for (float t = 0.04f; t < 0.98f; t += 0.07f)
                                {
                                    const Vec3 p0 = a + (b - a) * t, p1 = a + (b - a) * (t + 0.035f);
                                    Path win;
                                    win.startNewSubPath (project (p0 + Vec3 { 0.0f, 0.0f, z }));
                                    win.lineTo (project (p1 + Vec3 { 0.0f, 0.0f, z }));
                                    win.lineTo (project (p1 + Vec3 { 0.0f, 0.0f, z + 1.6f }));
                                    win.lineTo (project (p0 + Vec3 { 0.0f, 0.0f, z + 1.6f }));
                                    win.closeSubPath();
                                    g.fillPath (win);
                                }
                        }
                    }
                    else
                    {
                        frontEdges.push_back ({ a, b });
                    }
                }
            }

            // Einrichtung als Low-Poly-Körper, von hinten nach vorn
            if (furnish > 0.01f)
            {
                std::vector<r3dui::Mesh> meshes;
                for (int i = 0; i < model.scene.numItems; ++i)
                    r3dui::buildItemMeshes (model.scene.items[i], geo, i, meshes);
                if (room.sceneId() == sceneStairwell)
                    r3dui::buildStairMeshes (stairsOf (geo, specialCount (room)), meshes);

                struct Entry { const r3dui::Mesh* mesh; float depth, alpha; };
                std::vector<Entry> entries;
                const Vec3 roomCentre { 0.5f * geo.W, 0.5f * geo.D, 0.0f };
                const float centreDistance = (roomCentre - cam.pos).length();

                for (const auto& mesh : meshes)
                {
                    const Vec3 mid = (mesh.lo + mesh.hi) * 0.5f;
                    float depth = (Vec3 { mid.x, mid.y, mesh.sortZ >= 0.0f ? mesh.sortZ : mesh.lo.z } - cam.pos).length();
                    if (mesh.flat)
                        depth += 1000.0f;       // Teppiche zuerst

                    // hohe Möbel vorn (Bassfallen, Regale, Säulen) durchscheinend, damit man in den Raum sieht
                    const bool inFront = depth < centreDistance - 0.15f * jmax (geo.W, geo.D);
                    const bool fade = kind == SceneKind::room && mesh.fades && mesh.hi.z - mesh.lo.z > 1.5f && inFront;
                    entries.push_back ({ &mesh, depth, fade ? 0.32f : 1.0f });
                }
                std::sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b) { return a.depth > b.depth; });

                if (furnish < 0.99f)
                    g.beginTransparencyLayer (0.15f + 0.85f * furnish);
                for (const auto& e : entries)
                    drawMesh (g, cam, *e.mesh, e.alpha);
                if (furnish < 0.99f)
                    g.endTransparencyLayer();
            }

            if (! rimPath.isEmpty())
            {
                drawTexLayer (g, texLayers[layerRim], rimPath);
                g.setColour (Colours::black.withAlpha (dark ? 0.30f : 0.18f));
                g.fillPath (rimPath);      // Unterseite liegt im Schatten: hebt den Streifen von der Wand ab
            }

            drawRays (g, project);
            drawOthers (g, project, true);

            // Höhe zeigen: Lot auf den Boden mit Schatten
            auto drop = [&] (Vec3 p, Colour c)
            {
                const Vec3 foot { p.x, p.y, 0.0f };
                float depth = 1.0f;
                const auto f = cam.project (foot, &depth);
                const float radius = 0.22f * cam.focal / depth;
                g.setColour (Colours::black.withAlpha (0.3f));
                g.fillEllipse (Rectangle<float> (2.4f * radius, 1.2f * radius * std::sin (pitch) + 1.0f).withCentre (f));
                g.setColour (c.withAlpha (0.55f));
                g.drawLine (Line<float> (cam.project (p), f), 1.2f);
            };

            const auto& sc = model.scene;
            const float arrow = jmax (0.6f, 0.09f * jmax (geo.W, geo.D));

            if (! model.listenerOnly)
            {
                const Colour c = ownColour();
                drop (sc.source, c);
                const auto src = cam.project (sc.source);
                const auto tip = cam.project (sc.source + sc.sourceFacing * arrow);
                drawDirectionHandle (g, src, tip, c, isHot (Handle::sourceDir));
                drawSourceDot (g, src, c, true, model.level, false, isHot (Handle::source) || selected == Handle::source);
                drawTag (g, model.name, src + Point<float> (0.0f, -22.0f), textOn (c), tagBackground());
                handles.push_back ({ Handle::sourceDir, tip, sc.source, 0 });
                handles.push_back ({ Handle::source, src, sc.source, 0 });
            }

            drop (sc.listener, inkColour());
            const auto lis = cam.project (sc.listener);
            const auto lisTip = cam.project (sc.listener + sc.listenerFront * arrow);
            auto screenDir = [&] (Vec3 dir)
            {
                const auto p = cam.project (sc.listener + dir * 0.5f) - lis;
                const float len = p.getDistanceFromOrigin();
                return len > 1.0e-3f ? p / len : Point<float> (0.0f, -1.0f);
            };
            drawDirectionHandle (g, lis, lisTip, inkColour(), isHot (Handle::listenerDir));
            drawListener (g, lis, screenDir (sc.listenerFront), screenDir (sc.listenerRight), isHot (Handle::listener) || selected == Handle::listener);
            drawTag (g, pb::tr ("label.listener"), lis + Point<float> (0.0f, 27.0f), inkColour(), tagBackground());
            handles.push_back ({ Handle::listenerDir, lisTip, sc.listener, 0 });
            handles.push_back ({ Handle::listener, lis, sc.listener, 0 });

            // vordere Wände und Decke als Kanten
            if (hasWalls)
            {
                g.setColour (wallColour.brighter (dark ? 0.6f : 0.0f).darker (dark ? 0.0f : 0.4f).withAlpha (0.55f));
                const Vec3 top { 0.0f, 0.0f, geo.H };
                for (const auto& e : frontEdges)
                {
                    g.drawLine (Line<float> (project (e.first), project (e.second)), 1.5f);
                    if (! geo.round)
                    {
                        const Vec3 topA { 0.0f, 0.0f, roofed ? geo.ceilingAt (e.first.x) : geo.H };
                        const Vec3 topB { 0.0f, 0.0f, roofed ? geo.ceilingAt (e.second.x) : geo.H };
                        g.drawLine (Line<float> (project (e.first), project (e.first + topA)), 1.2f);
                        g.drawLine (Line<float> (project (e.second), project (e.second + topB)), 1.2f);
                    }
                }

                if (roofed)
                {
                    // Dach als Gerippe: Bögen (oder Sparren) quer, Pfetten längs - man sieht hindurch in den Raum
                    const bool vault = geo.roof == roofVault;
                    const int ribs = jlimit (2, 8, roundToInt (geo.D / 6.0f));
                    for (int rib = 0; rib <= ribs; ++rib)
                    {
                        const float y = geo.D * (float) rib / (float) ribs;
                        Path arc;
                        const int samples = vault ? 16 : 2;
                        for (int k = 0; k <= samples; ++k)
                        {
                            const float x = geo.W * (float) k / (float) samples;
                            const auto p = project ({ x, y, geo.ceilingAt (x) });
                            if (k == 0) arc.startNewSubPath (p); else arc.lineTo (p);
                        }
                        g.strokePath (arc, PathStrokeType (rib == 0 || rib == ribs ? 1.4f : 0.9f));
                    }
                    const int purlins = vault ? 6 : 2;
                    for (int k = 0; k <= purlins; ++k)
                    {
                        const float x = geo.W * (float) k / (float) purlins;
                        g.drawLine (Line<float> (project ({ x, 0.0f, geo.ceilingAt (x) }), project ({ x, geo.D, geo.ceilingAt (x) })),
                                    k == purlins / 2 ? 1.4f : 0.8f);
                    }
                }
                else if (kind == SceneKind::room)
                {
                    Path ceiling;
                    for (size_t i = 0; i < outline.size(); ++i)
                    {
                        if (i == 0) ceiling.startNewSubPath (project (outline[i] + top));
                        else        ceiling.lineTo (project (outline[i] + top));
                    }
                    ceiling.closeSubPath();
                    g.strokePath (ceiling, PathStrokeType (1.2f));
                }
            }

            collectCorners();
            paintFaceOverlay (g);
            drawReadout (g);
        }

        //--- Flächen: Treffer, Ziehen, Hervorhebung ----------------------------------------
        Point<float> screenOf (Vec3 p) const
        {
            if (view == View::top)   return toTop (p);
            if (view == View::side)  return toSide (p);
            return makeCamera().project (p);
        }

        int faceAt (Point<float> p) const
        {
            if (view == View::side)
                return faceNone;
            if (resizable() && haveCorners)
                for (int i = 0; i < 4; ++i)
                    if (cornerPts[i].getDistanceFrom (p) < 10.0f)
                        return corner0 + i;
            if (view == View::perspective && resizable() && ! ceilingPath.isEmpty())
            {
                Point<float> nearest;
                ceilingPath.getNearestPoint (p, nearest);
                if (nearest.getDistanceFrom (p) < 7.0f || rimPath.contains (p))
                    return faceCeiling;
            }
            for (const auto& f : facePaths)
                if (f.path.contains (p))
                    return f.face;
            if (floorPath.contains (p))
                return faceFloor;
            return faceNone;
        }

        /** Mitte einer Wand (Boden-Höhe) und ihre Richtung nach außen. */
        void wallFrame (int face, Vec3& mid, Vec3& outward) const
        {
            const auto& geo = model.scene.geometry;
            switch (face)
            {
                case wallY0: mid = { 0.5f * geo.W, 0.0f, 0.0f };  outward = { 0.0f, -1.0f, 0.0f }; break;
                case wallXW: mid = { geo.W, 0.5f * geo.D, 0.0f }; outward = { 1.0f, 0.0f, 0.0f };  break;
                case wallYD: mid = { 0.5f * geo.W, geo.D, 0.0f }; outward = { 0.0f, 1.0f, 0.0f };  break;
                default:     mid = { 0.0f, 0.5f * geo.D, 0.0f };  outward = { -1.0f, 0.0f, 0.0f }; break;
            }
        }

        Vec3 cornerWorld (int i) const
        {
            const auto& geo = model.scene.geometry;
            const float x = (i == 1 || i == 2) ? geo.W : 0.0f, y = i >= 2 ? geo.D : 0.0f;
            return { x, y, 0.0f };
        }

        void prepareFaceDrag()
        {
            const auto& room = model.settings.room;
            startShape = room.shape();
            startW = room.v[fWidth];
            startD = startShape == shapeRect ? room.v[fDepth] : startW;
            startH = room.v[fHeight];
            const auto& geo = model.scene.geometry;
            if (isWall (pressFace))
            {
                Vec3 mid, out;
                wallFrame (pressFace, mid, out);
                mid.z = view == View::perspective ? 0.5f * geo.H : 0.0f;
                faceVector = screenOf (mid + out) - screenOf (mid);
            }
            else if (pressFace == faceCeiling)
            {
                const Vec3 c { 0.5f * geo.W, 0.5f * geo.D, geo.H };
                faceVector = screenOf (c + Vec3 { 0.0f, 0.0f, 1.0f }) - screenOf (c);
            }
            else if (isCorner (pressFace))
            {
                const auto v = screenOf ({ 0.5f * geo.W, 0.5f * geo.D, 0.0f }) - cornerPts[pressFace - corner0];
                const float len = v.getDistanceFromOrigin();
                faceVector = len > 1.0e-3f ? v / len : Point<float> (1.0f, 0.0f);
            }
        }

        void setRoom (const char* id, float v)   { r3dui::setParameter (processor, id, v, false); }

        void applyFaceDrag (const MouseEvent& e)
        {
            const auto d = e.position - dragStart;
            const float fine = e.mods.isShiftDown() ? 0.25f : 1.0f;
            const float len2 = jmax (1.0e-3f, faceVector.x * faceVector.x + faceVector.y * faceVector.y);
            const float metres = (d.x * faceVector.x + d.y * faceVector.y) / len2 * fine;
            const auto snap = [] (float a, float b) { return std::abs (a - b) < jmax (0.2f, 0.03f * jmax (a, b)); };

            if (pressFace == faceCeiling)
            {
                setRoom ("height", jlimit (1.0f, 40.0f, startH + metres));
            }
            else if (isCorner (pressFace))
            {
                const float inward = (d.x * faceVector.x + d.y * faceVector.y) * fine;   // faceVector ist hier Einheitsvektor
                int shape = startShape;
                if (startShape != shapeRound && inward > 24.0f)        shape = shapeRound;
                else if (startShape == shapeRound && inward < -24.0f)  shape = shapeRect;
                setRoom ("shape", (float) shape);
                if (shape == shapeRect)
                    setRoom ("depth", startD);
            }
            else if (startShape == shapeRound || pressFace == wallXW || pressFace == wallX0)
            {
                const float w = jlimit (1.0f, 100.0f, startW + metres);
                if (startShape == shapeRect && snap (w, startD))
                {
                    setRoom ("width", startD);
                    setRoom ("shape", (float) shapeSquare);      // Breite = Tiefe: rastet als Quadrat ein
                }
                else
                {
                    setRoom ("width", w);
                    setRoom ("shape", (float) startShape);
                }
            }
            else
            {
                const float dd = jlimit (1.0f, 100.0f, startD + metres);
                if (snap (dd, startW))
                {
                    setRoom ("depth", startW);
                    setRoom ("shape", (float) shapeSquare);
                }
                else
                {
                    setRoom ("depth", dd);
                    setRoom ("shape", (float) shapeRect);
                }
            }
            chipText = dragChipText();
            if (onInteraction != nullptr)
                onInteraction();
            repaint();
        }

        String dragChipText() const
        {
            const auto& room = model.settings.room;
            const auto metres = [] (float v) { return pb::pro::fmt::number (v, v < 10.0f ? 2 : 1) + " m"; };
            if (pressFace == faceCeiling)
                return pb::tr ("label.height") + " " + metres (room.v[fHeight]);
            if (isCorner (pressFace))
                return pb::tr (room.shape() == shapeRound ? "choice.shape.round" : room.shape() == shapeSquare ? "choice.shape.square" : "choice.shape.rect");
            if (room.shape() == shapeSquare)
                return pb::tr ("choice.shape.square") + " " + metres (room.v[fWidth]);
            if (room.shape() == shapeRound || pressFace == wallXW || pressFace == wallX0)
                return pb::tr ("label.width") + " " + metres (room.v[fWidth]);
            return pb::tr ("label.depth") + " " + metres (room.v[fDepth]);
        }

        /** Ecken des Bodens (bzw. des umschreibenden Rechtecks bei rundem Raum) für die Eckgriffe. */
        void collectCorners()
        {
            haveCorners = resizable();
            for (int i = 0; i < 4; ++i)
                cornerPts[i] = screenOf (cornerWorld (i));
        }

        /** Hervorhebung der aktiven Fläche, Eckgriffe und Wert-Chip beim Ziehen. */
        void paintFaceOverlay (Graphics& g)
        {
            const auto& look = pb::pro::lookOf (*this);
            const auto acc = look.acc();
            const int f = activeFace();
            const auto outline = [&] (const Path& p, bool fill)
            {
                if (fill)
                {
                    g.setColour (acc.withAlpha (faceDrag ? 0.22f : 0.14f));
                    g.fillPath (p);
                }
                g.setColour (acc.withAlpha (0.9f));
                g.strokePath (p, PathStrokeType (faceDrag ? 2.2f : 1.6f, PathStrokeType::curved, PathStrokeType::rounded));
            };
            if (isWall (f))
                for (const auto& fp : facePaths)
                    if (fp.face == f)
                        outline (fp.path, true);
            if (f == faceFloor)
                outline (floorPath, true);
            if (f == faceCeiling)
            {
                if (view == View::perspective && ! rimPath.isEmpty())
                {
                    g.setColour (acc.withAlpha (faceDrag ? 0.30f : 0.20f));
                    g.fillPath (rimPath);
                }
                outline (ceilingPath, false);
            }

            if (haveCorners && (f != faceNone || hover < 0))
                for (int i = 0; i < 4; ++i)
                {
                    const bool hot = f == corner0 + i;
                    const float r = hot ? 6.5f : 4.5f;
                    const auto c = Rectangle<float> (2.0f * r, 2.0f * r).withCentre (cornerPts[i]);
                    g.setColour (wellTop());
                    g.fillEllipse (c);
                    g.setColour (acc.withAlpha (hot ? 1.0f : 0.7f));
                    g.drawEllipse (c, 1.8f);
                }

            if (faceDrag && chipText.isNotEmpty())
            {
                auto cb = pb::pro::chipBounds ({}, chipText, pb::pro::ChipStyle::accent);
                auto pos = lastMouse + Point<float> (14.0f, -34.0f);
                pos.x = jlimit (6.0f, (float) getWidth() - cb.getWidth() - 6.0f, pos.x);
                pos.y = jlimit (6.0f, (float) getHeight() - 28.0f, pos.y);
                pb::pro::drawChip (g, pos, chipText, look);
            }
        }

        static Vec3 unitOf (Vec3 v)
        {
            const float len = v.length();
            return len > 1.0e-6f ? v * (1.0f / len) : Vec3 { 1.0f, 0.0f, 0.0f };
        }

        //--- Flächen mit Material ---------------------------------------------------------
        // Eine ebene Fläche des Raums: Ursprung A, Achsen e und w (Einheitsvektoren), Ausdehnung len x hmax in Metern.
        struct TexFace
        {
            enum Shape { rect, ellipse, gable, ring };
            enum Ao { aoNone, aoFloor, aoWall };

            Vec3 A, e, w, n;
            float len = 0.0f, hmax = 0.0f, ringInner = 0.0f;
            int material = 0, shape = rect, ao = aoNone;
            bool aoSidesOnly = false, corners = false, marginA = true;
            float mul[3] = { 1.0f, 1.0f, 1.0f };                    // Licht und Tönung je Farbkanal
            float uv[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };   // Muster in Metern: u = uv0 + uv1 a + uv2 h, v = uv3 + uv4 a + uv5 h
        };

        enum { layerFloor = 0, layerWalls, layerRim, numTexLayers };

        struct TexLayer
        {
            Image image;
            Rectangle<int> bounds;
            float scale = 1.0f;
        };

        /** Helligkeit einer Fläche nach ihrer Neigung zum Licht (wie bei der Einrichtung). */
        static float lightOn (Vec3 normal)
        {
            const Vec3 light { -0.38f, -0.48f, 0.79f };
            return 0.58f + 0.42f * jmax (0.0f, normal.dot (light));
        }

        /** In großen Räumen wird das Muster etwas größer gezeichnet, damit es erkennbar bleibt. */
        float textureZoom() const
        {
            const auto& geo = model.scene.geometry;
            return std::pow (jmax (1.0f, jmax (geo.W, geo.D) / 10.0f), 0.7f);
        }

        static float physicalScale (Graphics& g)   { return (float) g.getInternalContext().getPhysicalPixelScaleFactor(); }

        /** Rechnet die Bilder der drei Ebenen neu, wenn sich Kamera, Raum, Material oder Größe geändert haben.
            Sonst bleibt alles stehen: Zeiger, Pegel und Hervorhebungen kosten dann nur das Kopieren der Bilder. */
        void updateRoomTextures (Graphics& g, const Camera& cam, const std::vector<TexFace>* faces)
        {
            float rs = jlimit (1.0f, 2.0f, physicalScale (g));
            if (orbiting || faceDrag)
                rs = jmin (rs, 1.25f);        // beim Drehen und Ziehen etwas gröber, dafür flüssig

            std::vector<float> key { cam.pos.x, cam.pos.y, cam.pos.z, cam.forward.x, cam.forward.y, cam.forward.z, cam.focal, cam.centre.x, cam.centre.y,
                                     rs, model.dark ? 1.0f : 0.0f, (float) getWidth(), (float) getHeight(), textureZoom(), (float) model.scene.geometry.roof };
            for (int l = 0; l < numTexLayers; ++l)
            {
                key.push_back (-1.0f);
                for (const auto& f : faces[l])
                {
                    for (Vec3 v : { f.A, f.e, f.w })
                    {
                        key.push_back (v.x);
                        key.push_back (v.y);
                        key.push_back (v.z);
                    }
                    for (float v : { f.len, f.hmax, f.ringInner, (float) f.material, (float) f.shape, (float) f.ao, f.mul[0], f.mul[1], f.mul[2], f.uv[0], f.uv[3] })
                        key.push_back (v);
                }
            }
            if (key == texKey)
                return;
            texKey = std::move (key);

            for (int l = 0; l < numTexLayers; ++l)
            {
                auto& layer = texLayers[l];
                layer.image = {};
                if (faces[l].empty())
                    continue;

                float x0 = 1.0e9f, y0 = 1.0e9f, x1 = -1.0e9f, y1 = -1.0e9f;
                for (const auto& f : faces[l])
                    for (int i = 0; i < 4; ++i)
                    {
                        const auto p = cam.project (f.A + f.e * ((i & 1) != 0 ? f.len : 0.0f) + f.w * ((i & 2) != 0 ? f.hmax : 0.0f));
                        x0 = jmin (x0, p.x);  y0 = jmin (y0, p.y);
                        x1 = jmax (x1, p.x);  y1 = jmax (y1, p.y);
                    }
                const auto lb = Rectangle<float>::leftTopRightBottom (x0, y0, x1, y1).expanded (3.0f).getSmallestIntegerContainer().getIntersection (getLocalBounds());
                if (lb.isEmpty())
                    continue;

                Image img (Image::ARGB, jmax (1, (int) std::ceil ((float) lb.getWidth() * rs)), jmax (1, (int) std::ceil ((float) lb.getHeight() * rs)), true, SoftwareImageType());
                {
                    Image::BitmapData bd (img, Image::BitmapData::readWrite);
                    for (const auto& f : faces[l])
                        renderFace (bd, lb, rs, cam, f);
                }
                layer.image = img;
                layer.bounds = lb;
                layer.scale = rs;
            }
        }

        void drawTexLayer (Graphics& g, const TexLayer& layer, const Path& clip)
        {
            if (layer.image.isNull())
                return;
            Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (clip);
            g.setImageResamplingQuality (Graphics::mediumResamplingQuality);
            g.setOpacity (1.0f);
            g.drawImage (layer.image, Rectangle<float> ((float) layer.bounds.getX(), (float) layer.bounds.getY(),
                                                        (float) layer.image.getWidth() / layer.scale, (float) layer.image.getHeight() / layer.scale));
        }

        /** Zeichnet eine Fläche in das Bild ihrer Ebene: für jeden Bildpunkt der Sehstrahl bis zur Ebene der Fläche,
            dort die Stelle im Muster (perspektivisch richtig), dazu Licht und ein Schatten in Ecken und Kehlen.
            Der Rand steht etwas über, die scharfe Kante schneidet danach der Umriss (drawTexLayer). */
        void renderFace (Image::BitmapData& bd, Rectangle<int> lb, float rs, const Camera& cam, const TexFace& f) const
        {
            const auto& geo = model.scene.geometry;
            const auto& tx = r3dui::tex::get (f.material, model.dark);
            const float tileMetres = tx.metres * textureZoom();

            const Vec3 centre = f.A + f.e * (0.5f * f.len) + f.w * (0.5f * f.hmax);
            const Vec3 toCam = cam.pos - centre;
            const float depth = jmax (0.1f, (centre - cam.pos).dot (cam.forward));
            const float tilt = jlimit (0.15f, 1.0f, std::abs (f.n.dot (toCam)) / jmax (1.0e-4f, toCam.length()));
            const float pxPerMetre = cam.focal * rs / depth;
            const float lod = jlimit (0.0f, (float) tx.levels() - 3.0f,
                                      std::log2 (jmax (1.0f, ((float) r3dui::tex::Texture::size / tileMetres) / (pxPerMetre * std::sqrt (tilt)))));
            const float margin = 1.5f * depth / cam.focal, marginA = f.marginA ? margin : 0.0f;

            float bx0 = 1.0e9f, by0 = 1.0e9f, bx1 = -1.0e9f, by1 = -1.0e9f;
            for (int i = 0; i < 4; ++i)
            {
                const auto p = cam.project (f.A + f.e * ((i & 1) != 0 ? f.len : 0.0f) + f.w * ((i & 2) != 0 ? f.hmax : 0.0f));
                bx0 = jmin (bx0, p.x);  by0 = jmin (by0, p.y);
                bx1 = jmax (bx1, p.x);  by1 = jmax (by1, p.y);
            }
            const int ix0 = jlimit (0, bd.width, (int) std::floor ((bx0 - 2.0f - (float) lb.getX()) * rs));
            const int ix1 = jlimit (0, bd.width, (int) std::ceil ((bx1 + 2.0f - (float) lb.getX()) * rs));
            const int iy0 = jlimit (0, bd.height, (int) std::floor ((by0 - 2.0f - (float) lb.getY()) * rs));
            const int iy1 = jlimit (0, bd.height, (int) std::ceil ((by1 + 2.0f - (float) lb.getY()) * rs));

            // Sehstrahl durch den Bildpunkt: dir = forward + right * sx + up * sy; Treffer bei pos + dir * t
            const Vec3 rel = cam.pos - f.A;
            const float num = -rel.dot (f.n), pa = rel.dot (f.e), pw = rel.dot (f.w);
            const float Fn = cam.forward.dot (f.n), Rn = cam.right.dot (f.n), Un = cam.up.dot (f.n);
            const float Fe = cam.forward.dot (f.e), Re = cam.right.dot (f.e), Ue = cam.up.dot (f.e);
            const float Fw = cam.forward.dot (f.w), Rw = cam.right.dot (f.w), Uw = cam.up.dot (f.w);
            const float step = 1.0f / (cam.focal * rs);
            const float sx0 = ((float) lb.getX() - cam.centre.x) / cam.focal + 0.5f * step;
            const float sy0 = -(((float) lb.getY() - cam.centre.y) / cam.focal + 0.5f * step);

            const float invTile = 1.0f / tileMetres;
            const float aoRange = jmax (0.25f, 0.05f * jmax (geo.W, geo.D)), invAo = 2.0f / aoRange;
            const float cx = 0.5f * f.len, cy = 0.5f * f.hmax;
            const float invCx = 1.0f / (cx + margin), invCy = 1.0f / (cy + margin);
            const float innerSquared = jmax (0.0f, f.ringInner - margin / jmax (0.1f, jmin (cx, cy))) * jmax (0.0f, f.ringInner - margin / jmax (0.1f, jmin (cx, cy)));
            const float invH = 1.0f / jmax (0.1f, f.hmax);

            for (int iy = iy0; iy < iy1; ++iy)
            {
                const float sy = sy0 - step * (float) iy;
                const float rowN = Fn + Un * sy, rowE = Fe + Ue * sy, rowW = Fw + Uw * sy;
                auto* line = bd.getLinePointer (iy);

                for (int ix = ix0; ix < ix1; ++ix)
                {
                    const float sx = sx0 + step * (float) ix;
                    const float den = rowN + Rn * sx;
                    if (std::abs (den) < 1.0e-7f)
                        continue;
                    const float t = num / den;
                    if (t <= 0.05f)
                        continue;
                    const float a = pa + (rowE + Re * sx) * t, h = pw + (rowW + Rw * sx) * t;

                    float light = 1.0f, radius = 0.0f;
                    if (f.shape == TexFace::ellipse || f.shape == TexFace::ring)
                    {
                        const float nx = (a - cx) * invCx, ny = (h - cy) * invCy;
                        const float rr = nx * nx + ny * ny;
                        if (rr > 1.0f || (f.shape == TexFace::ring && rr < innerSquared))
                            continue;
                        radius = std::sqrt (rr);
                    }
                    else
                    {
                        if (a < -marginA || a > f.len + marginA || h < -margin)
                            continue;
                        const float top = f.shape == TexFace::gable ? geo.ceilingAt (f.A.x + f.e.x * a) : f.hmax;
                        if (h > top + margin)
                            continue;
                    }

                    if (f.ao == TexFace::aoFloor)
                    {
                        const float d = f.shape == TexFace::ellipse ? (1.0f - radius) * jmin (cx, cy)
                                      : f.aoSidesOnly ? jmin (a, f.len - a)
                                                      : jmin (jmin (a, f.len - a), jmin (h, f.hmax - h));
                        const float q = jmax (0.0f, d) * invAo;
                        light = 1.0f - 0.30f / (1.0f + q * q);
                    }
                    else if (f.ao == TexFace::aoWall)
                    {
                        const float q = jmax (0.0f, h) * invAo;
                        light = (1.0f - 0.26f / (1.0f + q * q)) * (0.94f + 0.09f * h * invH);
                        if (f.corners)
                        {
                            const float qa = jmax (0.0f, jmin (a, f.len - a)) * invAo;
                            light *= 1.0f - 0.16f / (1.0f + qa * qa);
                        }
                    }

                    float r, gr, b;
                    tx.sample ((f.uv[0] + f.uv[1] * a + f.uv[2] * h) * invTile, (f.uv[3] + f.uv[4] * a + f.uv[5] * h) * invTile, lod, r, gr, b);
                    auto* px = (PixelARGB*) (line + ix * bd.pixelStride);
                    px->setARGB (255, (uint8) jmin (255.0f, r * light * f.mul[0]), (uint8) jmin (255.0f, gr * light * f.mul[1]),
                                 (uint8) jmin (255.0f, b * light * f.mul[2]));
                }
            }
        }

        TexLayer texLayers[numTexLayers];
        std::vector<float> texKey;
        Path rimPath;        // Deckenstreifen in der 3D-Ansicht (Klick = Material der Decke)

        pb::Processor& processor;
        RoomViewHost& host;
        const Model& model;
        View view;

        std::vector<Handle> handles;
        int hover = -1, drag = -1, selected = Handle::source;

        // Flächen zum direkten Bearbeiten (bei jedem Zeichnen neu)
        struct FacePath { int face; Path path; };
        std::vector<FacePath> facePaths;          // Wände (3D: hintere Flächen, Draufsicht: Kanten)
        Path floorPath, ceilingPath;
        Point<float> cornerPts[4];
        bool haveCorners = false;
        int hoverFace = faceNone, pressFace = faceNone;
        bool moved = false, faceDrag = false;
        Point<float> faceVector, lastMouse;       // Bildschirm-Verschiebung je Meter (Wand/Decke) bzw. Richtung zur Mitte (Ecke)
        float startW = 1.0f, startD = 1.0f, startH = 1.0f;
        int startShape = 0;
        String chipText;
        Handle dragHandle;
        Point<float> dragStart, grabOffset;
        static constexpr float defaultYaw = -0.55f, defaultPitch = 0.55f;
        float yaw = defaultYaw, pitch = defaultPitch, startYaw = 0.0f, startPitch = 0.0f;
        bool orbiting = false;
    };

    //==============================================================================
    // FH Reverb 4D im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Reverb 4D"
    // (nur Richtung), mockups/quelle/Reverb4D.dc.html. Maße in Design-Pixeln des Inhalts 960 x 520:
    //   links   Leiste (Draufsicht/3D, RAYS, FREEZE, LOCK MIX), Draufsicht (14, 40, 456 x 262) mit "Standardplätze",
    //           Seitenansicht (14, 310, 456 x 58); in 3D eine Fläche (14, 40, 456 x 328)
    //   rechts  Box (486, 14, 460 x 354) mit den Reitern Room / Reverb
    //   unten   Konsole (150 hoch): Source Dir, Length als Ring, Listener Dir, Early, Late, Mix, Output
    //   Fuß     Maße · RT60 · Abstand

    namespace pro = pb::pro;

    /** Leucht-Schild 22 hoch (Mockup Reverb4D: Leiste und LISTENER ONLY) an einem Bool-Parameter oder an Funktionen. */
    class Tag : public Component, public SettableTooltipClient, private Timer
    {
    public:
        Tag (const String& textKey, std::function<bool()> isOnFn, std::function<void()> toggleFn)
            : key (textKey), isOn (std::move (isOnFn)), toggle (std::move (toggleFn))
        {
            setMouseCursor (MouseCursor::PointingHandCursor);
            startTimerHz (10);
        }

        Tag (AudioProcessorValueTreeState& p, const String& id, const String& textKey)
            : Tag (textKey, {}, {})
        {
            param = std::make_unique<pro::ParamRef> (p, id);
            isOn = [this] { return param->value01() > 0.5f; };
            toggle = [this] { param->setOnce01 (param->value01() > 0.5f ? 0.0f : 1.0f); };
        }

        int preferredWidth() const
        {
            return (int) std::ceil (20.0f + 12.0f + pro::textWidth (textFont(), pb::tr (key))) + 2;
        }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const bool on = isOn != nullptr && isOn();
            shown = on;
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            if (on || isMouseOver())
            {
                g.setColour (on ? acc : T.ctrlHi);   // Chip an: gefüllt in der Hauptfarbe
                g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
            }
            if (! on && ! isMouseOver())
            {
                g.setColour (T.ctrl);    // App-Look: flach gefüllt, ohne Rand
                g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
            }
            if (on)
            {
                g.setColour (acc);
                g.drawRoundedRectangle (b, b.getHeight() * 0.5f, 1.0f);
            }
            const auto dot = Rectangle<float> (6.0f, 6.0f).withCentre ({ b.getX() + 13.0f, b.getCentreY() });
            if (on)
            {
                Path p;
                p.addEllipse (dot);
                g.setColour (T.ink);
                g.fillPath (p);
            }
            else
            {
                g.setColour (T.faint);
                g.drawEllipse (dot.reduced (0.75f), 1.5f);
            }
            pro::drawText (g, pb::tr (key), b.withTrimmedLeft (22.0f).withTrimmedRight (8.0f), textFont(),
                           on ? T.ink : T.muted, Justification::centredLeft);
        }

        void mouseEnter (const MouseEvent&) override  { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()) && toggle != nullptr)
            {
                toggle();
                repaint();
            }
        }

    private:
        void timerCallback() override
        {
            if (isOn != nullptr && isOn() != shown)
                repaint();
        }
        static Font textFont()   { return pro::font (11.5f, pro::Weight::semiBold); }
        String key;
        std::function<bool()> isOn;
        std::function<void()> toggle;
        std::unique_ptr<pro::ParamRef> param;
        bool shown = false;
    };

    /** Pillen ohne Parameter (Draufsicht/3D, Room/Reverb). */
    class ChoicePills : public Component
    {
    public:
        ChoicePills (StringArray textKeys, int padX) : keys (std::move (textKeys)), px (padX)   { setMouseCursor (MouseCursor::PointingHandCursor); }

        std::function<void (int)> onSelect;
        int selected = 0;

        StringArray items() const
        {
            StringArray out;
            for (auto& k : keys)
                out.add (pb::tr (k));
            return out;
        }

        int preferredWidth() const
        {
            float w = 0.0f;
            for (auto& t : items())
                w += pro::Pills::itemWidth (t, px, 11.0f) + 2.0f;
            return (int) std::ceil (w);
        }

        void paint (Graphics& g) override
        {
            // Segment-Umschalter wie in den Apps: gefüllte Spur, gewählter Teil als eigene Fläche
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto b = getLocalBounds().toFloat();
            g.setColour (T.ctrl);
            g.fillRoundedRectangle (b, 8.0f);
            float x = 0.0f;
            const auto list = items();
            for (int i = 0; i < list.size(); ++i)
            {
                const float w = pro::Pills::itemWidth (list[i], px, 11.0f) + 2.0f;
                const auto r = Rectangle<float> (x, 0.0f, w, b.getHeight());
                if (i == selected)
                {
                    const auto tab = r.reduced (2.0f);
                    g.setColour (Colours::black.withAlpha (look.dark ? 0.35f : 0.12f));
                    g.fillRoundedRectangle (tab.translated (0.0f, 1.0f), 6.0f);
                    g.setColour (look.dark ? Colour (0xff4a4d53) : Colours::white);
                    g.fillRoundedRectangle (tab, 6.0f);
                }
                pro::drawText (g, list[i], r, pro::font (11.5f, pro::Weight::semiBold), i == selected ? T.text : T.muted);
                x += w;
            }
        }

        void mouseUp (const MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            float x = 0.0f;
            const auto list = items();
            for (int i = 0; i < list.size(); ++i)
            {
                const float w = pro::Pills::itemWidth (list[i], px, 11.0f);
                if (e.position.x >= x && e.position.x < x + w + 2.0f)
                {
                    selected = i;
                    repaint();
                    if (onSelect != nullptr)
                        onSelect (i);
                    return;
                }
                x += w + 2.0f;
            }
        }

    private:
        StringArray keys;
        int px;
    };

    /** Kapsel-Knopf (Standardplätze). */
    class CapsuleButton : public Component, public SettableTooltipClient
    {
    public:
        explicit CapsuleButton (const String& textKey) : key (textKey)   { setMouseCursor (MouseCursor::PointingHandCursor); }
        std::function<void()> onClick;

        int preferredWidth() const   { return (int) std::ceil (20.0f + pro::textWidth (font(), pb::tr (key))) + 2; }

        void paint (Graphics& g) override
        {
            const auto& T = pro::lookOf (*this).tokens();
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (isMouseOver() ? T.ctrlHi : T.ctrl);
            g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
            pro::drawText (g, pb::tr (key), b, font(), T.text);
        }

        void mouseEnter (const MouseEvent&) override  { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (e.mouseWasClicked() && onClick != nullptr)
                onClick();
        }

    private:
        static Font font()   { return pro::font (11.5f, pro::Weight::semiBold); }
        String key;
    };

    /** Fläche der rechten Box (486, 14, 460 x 354). */
    class BoxPanel : public Component
    {
    public:
        BoxPanel()   { setInterceptsMouseClicks (false, false); }
        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto b = getLocalBounds().toFloat();
            g.setColour (look.tokens().panel);   // Karte: flach, ohne Rand
            g.fillRoundedRectangle (b, 14.0f);
        }
    };

    /** Bogenschieber der rechten Leiste: Name oben, darunter der Bogen, darunter der Wert - feste Höhe 60. */
    class NamedArc : public pro::Control
    {
    public:
        NamedArc (AudioProcessorValueTreeState& p, const String& id, int arcWidth = 96) : pro::Control (p, id), w (arcWidth) {}

        static constexpr int height = 60;
        Point<int> preferredSize() const override   { return { w + 40, height }; }
        void resized() override                     { setDragAxis (Axis::horizontal, (float) w); }

        bool hitTest (int x, int) override
        {
            const float x0 = arcX();
            return (float) x >= x0 - 8.0f && (float) x <= x0 + (float) w + 8.0f;
        }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const float full = (float) getWidth();
            pro::drawText (g, pro::upper (caption()), { 0.0f, 0.0f, full, 14.0f }, pro::font (10.0f, pro::Weight::bold, 0.13f), T.muted);

            const float x0 = arcX(), ww = (float) w;
            const auto point = [&] (float u)
            {
                const float a = x0 + 4.0f, c = x0 + ww - 4.0f, top = 18.0f, bottom = 34.0f;
                return Point<float> ((1 - u) * (1 - u) * a + 2 * (1 - u) * u * (x0 + ww * 0.5f) + u * u * c,
                                     (1 - u) * (1 - u) * top + 2 * (1 - u) * u * bottom + u * u * top);
            };
            const auto segment = [&] (float from, float to)
            {
                Path p;
                for (int i = 0; i <= 24; ++i)
                {
                    const auto pt = point (from + (to - from) * (float) i / 24.0f);
                    if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
                }
                return p;
            };
            const PathStrokeType thin (3.0f, PathStrokeType::curved, PathStrokeType::rounded), glow (7.0f, PathStrokeType::curved, PathStrokeType::rounded);
            const float t = jlimit (0.0f, 1.0f, ref().value01());
            const bool bip = ref().isBipolar();
            g.setColour (T.track);
            g.strokePath (segment (0.0f, 1.0f), thin);
            const float from = bip ? jmin (0.5f, t) : 0.0f, to = bip ? jmax (0.5f, t) : t;
            if (to - from >= 0.005f)
            {
                const auto fill = segment (from, to);
                g.setColour (acc.withAlpha (isDragging() ? 0.38f : 0.18f));
                g.strokePath (fill, glow);
                g.setColour (acc);
                g.strokePath (fill, thin);
            }
            const float r = isHovered() || isDragging() ? 6.0f : 5.0f;
            const auto thumb = Rectangle<float> (2.0f * r, 2.0f * r).withCentre (point (t));
            g.setColour (look.dark ? Colour (0xffe9ecf0) : Colours::white);
            g.fillEllipse (thumb);
            g.setColour (acc);
            g.drawEllipse (thumb, 2.0f);

            pro::drawText (g, valueText(), { 0.0f, 42.0f, full, 16.0f }, pro::font (11.5f, pro::Weight::semiBold, 0.0f, true),
                           isDragging() ? look.accText() : T.text);
        }

    protected:
        bool hitsHandle (Point<float> p) const override   { return p.y >= 10.0f && p.y <= 42.0f; }

    private:
        float arcX() const   { return ((float) getWidth() - (float) w) * 0.5f; }
        int w;
    };

    /** Überschrift einer Gruppe in der rechten Box ("ROOM", "MATERIALS" ...). */
    class GroupLabel : public Component
    {
    public:
        explicit GroupLabel (const String& textKey) : key (textKey)   { setInterceptsMouseClicks (false, false); }
        void paint (Graphics& g) override
        {
            pro::drawText (g, pb::tr (key), getLocalBounds().toFloat(), pro::font (12.0f, pro::Weight::semiBold),
                           pro::lookOf (*this).tokens().text, Justification::centredLeft);
        }

    private:
        String key;
    };

    /** Bogenschieber, der nur über seinem Bogen Klicks annimmt (eng stehende Schieber überlappen sonst). */
    class Arc : public pro::ArcSlider
    {
    public:
        Arc (AudioProcessorValueTreeState& p, const String& id, int w) : pro::ArcSlider (p, id, w), arcW (w) {}
        bool hitTest (int x, int) override
        {
            const float x0 = ((float) getWidth() - (float) arcW) * 0.5f;
            return (float) x >= x0 - 8.0f && (float) x <= x0 + (float) arcW + 8.0f;
        }

    private:
        int arcW;
    };

    /** Auswahl-Feld mit Beschriftung darüber: "ROOM TYPE" / ‹ Bar Stage ›. Klick auf den Wert öffnet die Liste.
        onPick: eigene Übernahme statt den Parameter zu setzen (Raumart bringt Größe und Material mit). */
    class ColumnField : public Component, public SettableTooltipClient,
                        private AudioProcessorParameter::Listener, private AsyncUpdater
    {
    public:
        ColumnField (AudioProcessorValueTreeState& p, const String& id, const String& captionKey, float minValueW)
            : param (p, id), caption (captionKey), minW (minValueW)
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        ~ColumnField() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        std::function<void (int)> onPick;

        void setTooltipKey (const String& k)   { pb::setTooltipKey (*this, k); }
        void setActive (bool a)                { setAlpha (a ? 1.0f : 0.4f); setInterceptsMouseClicks (a, a); }

        Point<int> preferredSize() const
        {
            return { (int) std::ceil (jmax (rowW(), pro::textWidth (capFont(), capText()) + 2.0f)), (int) std::ceil (capH() + 3.0f + 22.0f) };
        }

        void setTopCentre (int x, int top)
        {
            const auto s = preferredSize();
            setBounds (x - s.x / 2, top, s.x, s.y);
        }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            pro::drawText (g, capText(), { 0.0f, 0.0f, (float) getWidth(), capH() }, capFont(), T.muted);
            const float x0 = ((float) getWidth() - rowW()) * 0.5f, y = capH() + 3.0f;
            const auto arrowFont = pro::font (14.0f, pro::Weight::regular);
            pro::drawText (g, String::charToString ((juce_wchar) 0x2039), { x0, y, 14.0f, 22.0f }, arrowFont, T.muted);
            pro::drawText (g, String::charToString ((juce_wchar) 0x203a), { x0 + rowW() - 14.0f, y, 14.0f, 22.0f }, arrowFont, T.muted);
            const auto value = Rectangle<float> (x0 + 16.0f, y, valueW(), 22.0f).reduced (0.5f);
            g.setColour (open ? T.ctrlHi : T.ctrl);
            g.fillRoundedRectangle (value, 10.5f);
            g.setColour (open ? look.acc() : T.line2);
            g.drawRoundedRectangle (value, 10.5f, 1.0f);
            pro::drawText (g, param.text(), value, valueFont(), T.text);
        }

        void mouseUp (const MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            const float x0 = ((float) getWidth() - rowW()) * 0.5f;
            if (e.position.x < x0 + 14.0f)                  step (-1);
            else if (e.position.x > x0 + rowW() - 14.0f)    step (+1);
            else                                            showList();
        }

        void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
        {
            if (w.deltaY != 0.0f)
                step (w.deltaY > 0.0f ? -1 : 1);
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }

        static Font capFont()          { return pro::font (9.5f, pro::Weight::bold, 0.14f); }
        static Font valueFont()        { return pro::font (11.5f, pro::Weight::bold); }
        static float capH()            { return pro::lineHeight (9.5f); }
        String capText() const         { return pro::upper (pb::tr (caption)); }
        int current() const            { return roundToInt (param.plain()); }
        float rowW() const             { return 14.0f + 2.0f + valueW() + 2.0f + 14.0f; }

        float valueW() const
        {
            float w = minW;
            for (auto& t : param.choices())
                w = jmax (w, std::ceil (pro::textWidth (valueFont(), t)) + 18.0f);
            return w;
        }

        void pick (int i)
        {
            if (onPick != nullptr) onPick (i);
            else                   param.setOncePlain ((float) i);
        }

        void step (int d)
        {
            const int n = param.numChoices();
            if (n > 0)
                pick ((current() + d + n) % n);
        }

        void showList()
        {
            PopupMenu menu;
            const auto list = param.choices();
            for (int i = 0; i < list.size(); ++i)
                menu.addItem (i + 1, list[i], true, i == current());
            auto* lnf = dynamic_cast<pro::LookAndFeel*> (&getLookAndFeel());
            if (lnf != nullptr)
                menu.setLookAndFeel (lnf);
            open = true;
            repaint();
            auto options = lnf != nullptr ? lnf->menuOptions (*this) : PopupMenu::Options().withTargetComponent (this);
            menu.showMenuAsync (options, [safe = Component::SafePointer<ColumnField> (this)] (int result)
            {
                if (safe == nullptr)
                    return;
                safe->open = false;
                safe->repaint();
                if (result > 0)
                    safe->pick (result - 1);
            });
        }

        pro::ParamRef param;
        String caption;
        float minW;
        bool open = false;
    };

    /** Name und Farbe der Quelle, rechts der Status der anderen Instanzen. */
    class NameRow : public Component, public TooltipClient
    {
    public:
        NameRow (RoomViewHost& h) : host (h)
        {
            addAndMakeVisible (editor);
            editor.setText (host.customName(), dontSendNotification);
            editor.onTextChange = [this] { host.setCustomName (editor.getText()); };
            editor.setJustification (Justification::centredLeft);
            editor.setIndents (10, 3);
            editor.setBorder ({});
            pb::setTooltipKey (editor, "tip.name");
        }

        String status, statusTip;
        std::function<void()> onColour;

        void updateLook()
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            editor.setFont (pro::font (11.5f, pro::Weight::bold));
            editor.setColour (TextEditor::backgroundColourId, Colours::transparentBlack);
            editor.setColour (TextEditor::outlineColourId, Colours::transparentBlack);
            editor.setColour (TextEditor::focusedOutlineColourId, Colours::transparentBlack);
            editor.setColour (TextEditor::textColourId, T.text);
            editor.setColour (TextEditor::highlightColourId, look.A (0.3f));
            editor.setColour (CaretComponent::caretColourId, look.acc());
            editor.setTextToShowWhenEmpty (host.sourceName(), T.faint);
        }

        void resized() override
        {
            editor.setBounds (Rectangle<int> (capW(), 0, 170, getHeight()).reduced (0, 1));
        }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto cap = pro::upper (pb::tr ("label.name"));
            pro::drawText (g, cap, { 0.0f, 0.0f, (float) capW() - 8.0f, (float) getHeight() }, capFont(), T.faint, Justification::centredLeft);
            const auto field = editor.getBounds().toFloat().reduced (0.5f);
            g.setColour (T.ctrl);
            g.fillRoundedRectangle (field, field.getHeight() * 0.5f);
            g.setColour (editor.hasKeyboardFocus (true) ? look.acc() : T.line2);
            g.drawRoundedRectangle (field, field.getHeight() * 0.5f, 1.0f);

            const auto dot = colourDot();
            g.setColour (r3dui::instanceColour (host.sourceColour()));
            g.fillEllipse (dot.reduced (3.0f));
            g.setColour (T.line2);
            g.drawEllipse (dot.reduced (1.0f), 1.0f);

            pro::drawText (g, status, { dot.getRight() + 10.0f, 0.0f, (float) getWidth() - dot.getRight() - 10.0f, (float) getHeight() },
                           pro::font (10.5f, pro::Weight::semiBold), T.faint, Justification::centredRight);
        }

        void mouseUp (const MouseEvent& e) override
        {
            if (e.mouseWasClicked() && colourDot().contains (e.position) && onColour != nullptr)
            {
                onColour();
                repaint();
            }
        }

        String getTooltip() override
        {
            if (colourDot().contains (getMouseXYRelative().toFloat()))  return pb::tr ("tip.colour");
            return statusTip;
        }

    private:
        static Font capFont()          { return pro::font (9.5f, pro::Weight::bold, 0.14f); }
        int capW() const               { return (int) std::ceil (pro::textWidth (capFont(), pro::upper (pb::tr ("label.name")))) + 10; }
        Rectangle<float> colourDot() const
        {
            return Rectangle<float> (22.0f, 22.0f).withCentre ({ (float) editor.getRight() + 16.0f, (float) getHeight() * 0.5f });
        }

        RoomViewHost& host;
        TextEditor editor;
    };

    //==============================================================================
    /** Symbole der Kacheln: Aufnahmeart (Hörer) und Abstrahlung (Quelle), in eine Fläche gezeichnet. */
    void drawModeIcon (Graphics& g, int mode, Rectangle<float> r, Colour c)
    {
        const auto cc = r.getCentre();
        const float u = jmin (r.getWidth(), r.getHeight()) / 24.0f;
        g.setColour (c);
        const PathStrokeType stroke (1.6f * u, PathStrokeType::curved, PathStrokeType::rounded);
        const auto mic = [&] (Point<float> p, float angleDeg)
        {
            Path m;
            m.addRoundedRectangle (-2.5f * u, -6.0f * u, 5.0f * u, 9.0f * u, 2.5f * u);
            m.startNewSubPath (0.0f, 3.0f * u);
            m.lineTo (0.0f, 7.0f * u);
            g.strokePath (m, stroke, AffineTransform::rotation (degreesToRadians (angleDeg)).translated (p));
        };
        switch (mode)
        {
            case modeHeadphones:
            {
                Path head;
                head.addEllipse (cc.x - 6.0f * u, cc.y - 7.0f * u, 12.0f * u, 14.0f * u);
                g.strokePath (head, stroke);
                g.fillRoundedRectangle (cc.x - 8.5f * u, cc.y - 2.5f * u, 3.0f * u, 5.0f * u, 1.2f * u);
                g.fillRoundedRectangle (cc.x + 5.5f * u, cc.y - 2.5f * u, 3.0f * u, 5.0f * u, 1.2f * u);
                Path nose;
                nose.addTriangle (cc.x - 2.0f * u, cc.y - 6.5f * u, cc.x + 2.0f * u, cc.y - 6.5f * u, cc.x, cc.y - 9.5f * u);
                g.fillPath (nose);
                break;
            }
            case modeSpeakers:
                for (float side : { -1.0f, 1.0f })
                {
                    const auto box = Rectangle<float> (7.0f * u, 11.0f * u).withCentre ({ cc.x + side * 6.0f * u, cc.y });
                    g.drawRoundedRectangle (box, 1.5f * u, 1.6f * u);
                    g.drawEllipse (Rectangle<float> (3.6f * u, 3.6f * u).withCentre ({ box.getCentreX(), box.getCentreY() + 1.8f * u }), 1.3f * u);
                }
                break;
            case modeMicXY:
                mic ({ cc.x - 1.5f * u, cc.y + 1.0f * u }, -45.0f);
                mic ({ cc.x + 1.5f * u, cc.y + 1.0f * u }, 45.0f);
                break;
            case modeMicAB:
                mic ({ cc.x - 6.0f * u, cc.y }, 0.0f);
                mic ({ cc.x + 6.0f * u, cc.y }, 0.0f);
                break;
            default:
                mic (cc, 0.0f);
                break;
        }
    }

    void drawPatternIcon (Graphics& g, int pattern, Rectangle<float> r, Colour c)
    {
        const auto cc = r.getCentre();
        const float u = jmin (r.getWidth(), r.getHeight()) / 24.0f;
        g.setColour (c);
        if (pattern == patternGuitarAmp)
        {
            const auto box = Rectangle<float> (18.0f * u, 13.0f * u).withCentre (cc);
            g.drawRoundedRectangle (box, 1.5f * u, 1.6f * u);
            for (int i = 1; i < 4; ++i)
                g.drawLine (box.getX() + 2.5f * u, box.getY() + (float) i * 3.2f * u, box.getRight() - 2.5f * u, box.getY() + (float) i * 3.2f * u, 1.0f * u);
            return;
        }
        Path p;
        for (int i = 0; i <= 64; ++i)
        {
            const float a = MathConstants<float>::twoPi * (float) i / 64.0f;
            const float rr = (pattern == patternOmni ? 1.0f : 0.5f * (1.0f + std::cos (a))) * 9.0f * u;
            const Point<float> pt (cc.x + rr * std::sin (a), cc.y + 3.0f * u * (pattern == patternOmni ? 0.0f : 1.0f) - rr * std::cos (a));
            if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
        }
        g.strokePath (p, PathStrokeType (1.6f * u, PathStrokeType::curved, PathStrokeType::rounded));
        g.fillEllipse (Rectangle<float> (3.0f * u, 3.0f * u).withCentre ({ cc.x, pattern == patternOmni ? cc.y : cc.y + 3.0f * u }));
    }

    //==============================================================================
    /** Kacheln für einen Auswahl-Parameter (Aufnahmeart, Abstrahlung, Material). Klick = Wahl (mit Geste). */
    class ChoiceTiles : public Component, private AudioProcessorParameter::Listener, private AsyncUpdater
    {
    public:
        enum class Kind { mode, pattern, material };

        ChoiceTiles (AudioProcessorValueTreeState& p, const String& id, Kind k, int columns, float tileW, float tileH)
            : param (p, id), kind (k), cols (columns), tw (tileW), th (tileH)
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        ~ChoiceTiles() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        std::function<void()> onPicked;

        Point<int> preferredSize() const
        {
            const int n = param.numChoices(), rows = (n + cols - 1) / cols;
            return { (int) std::ceil ((float) cols * tw + (float) (cols - 1) * gap), (int) std::ceil ((float) rows * th + (float) (rows - 1) * gap) };
        }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto names = param.choices();
            const int sel = roundToInt (param.plain());
            const auto mouse = isMouseOver() ? getMouseXYRelative().toFloat() : Point<float> (-100.0f, -100.0f);
            for (int i = 0; i < names.size(); ++i)
            {
                const auto r = tile (i);
                const bool on = i == sel, hot = r.contains (mouse);
                if (kind == Kind::material)
                {
                    // Muster des Materials als Bild (im Code erzeugt, siehe RoomTextures.h), der Name klein darunter
                    const auto swatch = r.withTrimmedBottom (17.0f);
                    Path shape;
                    shape.addRoundedRectangle (swatch, 7.0f);
                    {
                        Graphics::ScopedSaveState state (g);
                        g.reduceClipRegion (shape);
                        r3dui::tex::setFill (g, i, false, swatch.getWidth() / swatchMetres (i), swatch.getBottomLeft(),
                                             (float) g.getInternalContext().getPhysicalPixelScaleFactor());
                        g.fillRect (swatch);
                        g.setGradientFill (ColourGradient::vertical (Colours::white.withAlpha (0.10f), swatch.getY(), Colours::black.withAlpha (0.20f), swatch.getBottom()));
                        g.fillRect (swatch);
                        if (look.dark)
                        {
                            g.setColour (Colours::black.withAlpha (0.10f));
                            g.fillRect (swatch);
                        }
                    }
                    g.setColour (on ? look.acc() : hot ? T.text.withAlpha (0.6f) : T.line2);
                    g.drawRoundedRectangle (swatch.reduced (on ? 1.0f : 0.5f), 7.0f, on ? 2.0f : 1.0f);
                    if (on)
                    {
                        g.setColour (look.A (0.30f));
                        g.drawRoundedRectangle (swatch.expanded (1.5f), 8.5f, 2.0f);
                    }
                    pro::drawText (g, names[i], { r.getX() - 3.0f, r.getBottom() - 14.0f, r.getWidth() + 6.0f, 14.0f }, pro::font (10.0f, on ? pro::Weight::bold : pro::Weight::semiBold),
                                   on ? (look.dark ? look.acc() : look.accText()) : hot ? T.text : T.muted);
                    continue;
                }
                g.setColour (on ? look.A (look.dark ? 0.15f : 0.10f) : hot ? T.ctrlHi : T.ctrl);
                g.fillRoundedRectangle (r, 8.0f);
                g.setColour (on ? look.acc() : T.line2);
                g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
                const auto iconArea = r.withTrimmedBottom (18.0f).withSizeKeepingCentre (26.0f, 26.0f).translated (0.0f, 2.0f);
                const auto ic = on ? (look.dark ? look.acc() : look.accText()) : T.muted;
                if (kind == Kind::mode) drawModeIcon (g, i, iconArea, ic);
                else                    drawPatternIcon (g, i, iconArea, ic);
                pro::drawText (g, names[i], r.withTrimmedTop (r.getHeight() - 20.0f).reduced (4.0f, 2.0f), pro::font (10.5f, pro::Weight::bold),
                               on ? (look.dark ? look.acc() : T.text) : T.text);
            }
        }

        void mouseMove (const MouseEvent&) override   { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }

        void mouseUp (const MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            for (int i = 0; i < param.numChoices(); ++i)
                if (tile (i).contains (e.position))
                {
                    param.setOncePlain ((float) i);
                    if (onPicked != nullptr)
                        onPicked();
                    return;
                }
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }

        Rectangle<float> tile (int i) const
        {
            return { (float) (i % cols) * (tw + gap), (float) (i / cols) * (th + gap), tw, th };
        }

        /** So viele Meter zeigt eine Material-Kachel in der Breite (so gewählt, dass das Muster klar zu lesen ist). */
        static float swatchMetres (int material)
        {
            switch (material)
            {
                case matConcrete: return 2.0f;
                case matBrick:    return 0.78f;
                case matPlaster:  return 1.3f;
                case matWood:     return 0.75f;
                case matParquet:  return 0.64f;
                case matGlass:    return 1.2f;
                case matTiles:    return 0.9f;
                case matCarpet:   return 0.4f;
                case matCurtain:  return 0.8f;
                case matFoam:     return 0.4f;
                default:          return 0.5f;
            }
        }

        static constexpr float gap = 8.0f;
        pro::ParamRef param;
        Kind kind;
        int cols;
        float tw, th;
    };

    //==============================================================================
    /** Popover im FH-Look: Fläche mit Titel, schwebt über dem Inhalt. Ein Klick daneben schließt es (PopoverLayer). */
    class PopoverPanel : public Component
    {
    public:
        String titleKey;

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto b = getLocalBounds().toFloat().reduced (8.0f);
            Path p;
            p.addRoundedRectangle (b, 12.0f);
            DropShadow (Colours::black.withAlpha (look.dark ? 0.55f : 0.2f), 16, { 0, 6 }).drawForPath (g, p);
            g.setColour (look.dark ? Colour (0xff1c1d1f) : Colours::white);
            g.fillPath (p);
            g.setColour (T.line2);
            g.strokePath (p, PathStrokeType (1.0f));
            pro::drawText (g, pb::tr (titleKey), { b.getX() + 14.0f, b.getY() + 12.0f, b.getWidth() - 28.0f, 18.0f },
                           pro::font (13.0f, pro::Weight::bold), T.text, Justification::centredLeft);
        }

        /** Innenfläche (Design-Pixel, ohne Schattenrand und Titel). */
        Rectangle<int> inner() const   { return getLocalBounds().reduced (8).withTrimmedTop (34).reduced (14, 0).withTrimmedBottom (12); }
    };

    /** Durchsichtige Ebene über dem Inhalt: hält ein Popover, ein Klick daneben schließt es. */
    class PopoverLayer : public Component
    {
    public:
        PopoverLayer()   { addAndMakeVisible (panel); }

        PopoverPanel panel;
        std::vector<std::unique_ptr<Component>> parts;
        std::function<void()> onClose;

        void open (const String& titleKey, Point<int> size, Point<float> anchor)
        {
            panel.titleKey = titleKey;
            const int w = size.x + 16 + 28, h = size.y + 16 + 34 + 12;
            int x = roundToInt (anchor.x) + 14, y = roundToInt (anchor.y) - h / 2;
            if (x + w > getWidth() - 4)
                x = roundToInt (anchor.x) - 14 - w;
            x = jlimit (4, jmax (4, getWidth() - w - 4), x);
            y = jlimit (4, jmax (4, getHeight() - h - 4), y);
            panel.setBounds (x, y, w, h);
            setVisible (true);
            toFront (false);
            panel.repaint();
        }

        void close()
        {
            setVisible (false);
            for (auto& p : parts)
                panel.removeChildComponent (p.get());
            parts.clear();
            if (onClose != nullptr)
                onClose();
        }

        template <typename T> T& add (std::unique_ptr<T> c)
        {
            auto& ref = *c;
            panel.addAndMakeVisible (ref);
            parts.push_back (std::move (c));
            return ref;
        }

        void mouseDown (const MouseEvent& e) override
        {
            if (! panel.getBounds().contains (e.getPosition()))
                close();
        }
    };

    /** Griff am rechten Rand: klappt die Leiste auf und zu. */
    class Grip : public Component, public SettableTooltipClient
    {
    public:
        Grip()   { setMouseCursor (MouseCursor::PointingHandCursor); }
        bool open = true;
        std::function<void()> onClick;

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (isMouseOver() ? T.ctrlHi : T.ctrl);
            g.fillRoundedRectangle (b, 7.0f);
            g.setColour (isMouseOver() ? look.acc() : T.line2);
            g.drawRoundedRectangle (b, 7.0f, 1.0f);
            Path chev;
            const auto c = b.getCentre();
            const float d = open ? 1.0f : -1.0f;   // offen: Pfeil nach rechts (zuklappen)
            chev.startNewSubPath (c.x - 2.0f * d, c.y - 5.0f);
            chev.lineTo (c.x + 2.0f * d, c.y);
            chev.lineTo (c.x - 2.0f * d, c.y + 5.0f);
            g.setColour (isMouseOver() ? look.acc() : T.muted);
            g.strokePath (chev, PathStrokeType (1.6f, PathStrokeType::curved, PathStrokeType::rounded));
        }

        void mouseEnter (const MouseEvent&) override  { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (e.mouseWasClicked() && onClick != nullptr)
                onClick();
        }
    };

    /** Eine Zeile Text (Zusammenfassung, Status). */
    class TextLine : public Component, public SettableTooltipClient
    {
    public:
        TextLine()   { setInterceptsMouseClicks (true, false); }
        String text;
        bool strong = false;
        void paint (Graphics& g) override
        {
            const auto& T = pro::lookOf (*this).tokens();
            pro::drawText (g, text, getLocalBounds().toFloat(), pro::font (strong ? 11.0f : 10.5f, strong ? pro::Weight::bold : pro::Weight::semiBold, 0.0f, true),
                           strong ? T.text : T.faint, Justification::centredLeft);
        }
    };

    //==============================================================================
    /** EQ auf dem Hall als Kurve mit Griffpunkten: Frequenz 20 Hz bis 20 kHz (logarithmisch), Pegel +-12 dB.
        Low Cut und High Cut zieht man waagerecht, Low und High senkrecht, Mid in beide Richtungen.
        Mausrad = fein (Umschalt: noch feiner), Doppelklick = Standard. Darunter die Werte als kleine Zeilen. */
    class EqDisplay : public Component
    {
    public:
        enum Band { bandLowCut = 0, bandLow, bandMid, bandHigh, bandHighCut, numBands };

        explicit EqDisplay (AudioProcessorValueTreeState& p)
            : lowCut (p, "lowcut"), low (p, "eqlow"), midF (p, "eqmidfreq"), mid (p, "eqmid"), high (p, "eqhigh"), highCut (p, "highcut")
        {
        }

        /** Im Takt des Editors: neu zeichnen, wenn sich ein Wert geändert hat (auch durch Host oder Preset). */
        void sync()
        {
            const std::array<float, 6> now { lowCut.plain(), low.plain(), midF.plain(), mid.plain(), high.plain(), highCut.plain() };
            if (now != shown)
            {
                shown = now;
                repaint();
            }
        }

        /** Editor-Bild: einen Punkt als gezogen zeigen (mit Wert-Chip). */
        void demoDrag (int band)
        {
            dragBand = hoverBand = band;
            repaint();
        }

        bool isActive() const   { return hoverBand >= 0 || dragBand >= 0; }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto plot = plotArea();
            pro::drawPanel (g, plot, look, 10.0f);

            {
                Graphics::ScopedSaveState state (g);
                Path clip;
                clip.addRoundedRectangle (plot.reduced (1.0f), 9.0f);
                g.reduceClipRegion (clip);

                // Raster: Frequenzen und Pegel
                const auto small = pro::font (9.0f, pro::Weight::semiBold, 0.0f, true);
                for (float hz : { 30.0f, 40.0f, 50.0f, 60.0f, 70.0f, 80.0f, 90.0f, 200.0f, 300.0f, 400.0f, 500.0f, 600.0f, 700.0f, 800.0f, 900.0f,
                                  2000.0f, 3000.0f, 4000.0f, 5000.0f, 6000.0f, 7000.0f, 8000.0f, 9000.0f })
                {
                    g.setColour (T.grid.withMultipliedAlpha (0.55f));
                    g.fillRect (xOf (hz) - 0.5f, plot.getY(), 1.0f, plot.getHeight());
                }
                for (float hz : { 100.0f, 1000.0f, 10000.0f })
                {
                    g.setColour (T.grid2);
                    g.fillRect (xOf (hz) - 0.5f, plot.getY(), 1.0f, plot.getHeight());
                    pro::drawText (g, hz < 1000.0f ? String ("100") : hz < 10000.0f ? String ("1k") : String ("10k"),
                                   { xOf (hz) + 4.0f, plot.getBottom() - 15.0f, 30.0f, 12.0f }, small, T.faint, Justification::centredLeft);
                }
                for (float db : { -12.0f, -6.0f, 0.0f, 6.0f, 12.0f })
                {
                    g.setColour (db == 0.0f ? T.line2 : T.grid2);
                    g.fillRect (plot.getX(), yOf (db) - 0.5f, plot.getWidth(), 1.0f);
                    if (db != 6.0f && db != -6.0f)
                        pro::drawText (g, db == 0.0f ? String ("0") : pro::fmt::realMinus ((db > 0.0f ? "+" : "") + String (roundToInt (db))),
                                       { plot.getX() + 5.0f, yOf (db) - 13.0f, 30.0f, 12.0f }, small, T.faint, Justification::centredLeft);
                }

                // Kurve aus allen fünf Bändern
                Path curve;
                const float zero = yOf (0.0f);
                bool first = true;
                for (float x = plot.getX(); x <= plot.getRight() + 0.5f; x += 1.5f)
                {
                    const float y = jlimit (plot.getY() - 4.0f, plot.getBottom() + 4.0f, yOf (responseDb (hzAt (x))));
                    if (first) curve.startNewSubPath (x, y);
                    else       curve.lineTo (x, y);
                    first = false;
                }
                Path area (curve);
                area.lineTo (plot.getRight(), zero);
                area.lineTo (plot.getX(), zero);
                area.closeSubPath();
                g.setColour (acc.withAlpha (look.dark ? 0.13f : 0.11f));
                g.fillPath (area);
                pro::strokeGlow (g, curve, acc, 2.0f, 7.0f);

                // Griffpunkte
                for (int band = 0; band < numBands; ++band)
                {
                    const auto pt = pointOf (band);
                    const bool hot = band == dragBand || (dragBand < 0 && band == hoverBand);
                    const bool idle = isOff (band);
                    if (band == bandLow || band == bandMid || band == bandHigh)
                    {
                        g.setColour (acc.withAlpha (hot ? 0.55f : 0.28f));       // Lot zur Nulllinie
                        g.drawLine (pt.x, pt.y, pt.x, zero, 1.0f);
                    }
                    if (hot)
                    {
                        g.setColour (acc.withAlpha (0.22f));
                        g.fillEllipse (Rectangle<float> (26.0f, 26.0f).withCentre (pt));
                    }
                    const float radius = hot ? 6.5f : 5.5f;
                    const auto dotArea = Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (pt);
                    g.setColour (look.dark ? Colour (0xff15171b) : Colours::white);
                    g.fillEllipse (dotArea);
                    g.setColour (idle && ! hot ? T.muted : acc);
                    g.drawEllipse (dotArea, 2.0f);
                    if (band == bandLowCut || band == bandHighCut)
                        g.fillRect (pt.x - 0.75f, pt.y - 2.5f, 1.5f, 5.0f);      // Strich: wird waagerecht gezogen
                    else
                        g.fillEllipse (Rectangle<float> (3.0f, 3.0f).withCentre (pt));
                }
            }

            if (dragBand >= 0)
            {
                const auto text = chipText (dragBand);
                const auto pt = pointOf (dragBand);
                const auto cb = pro::chipBounds ({}, text, pro::ChipStyle::accent);
                Point<float> pos (pt.x - 0.5f * cb.getWidth(), pt.y - 36.0f);
                if (pos.y < plot.getY() + 4.0f)
                    pos.y = pt.y + 14.0f;
                pos.x = jlimit (plot.getX() + 4.0f, plot.getRight() - cb.getWidth() - 4.0f, pos.x);
                pro::drawChip (g, pos, text, look);
            }

            // Werte: oben die Frequenzen, darunter die Pegel - jeweils links, Mitte, rechts wie in der Kurve
            const int cellBand[6] = { bandLowCut, bandMid, bandHighCut, bandLow, bandMid, bandHigh };
            pro::ParamRef* refs[6] = { &lowCut, &midF, &highCut, &low, &mid, &high };
            const float cw = (float) getWidth() / 3.0f, top = plot.getBottom() + 10.0f;
            for (int i = 0; i < 6; ++i)
            {
                const Rectangle<float> cell ((float) (i % 3) * cw, top + (float) (i / 3) * 31.0f, cw, 27.0f);
                const bool hot = cellBand[i] == dragBand || (dragBand < 0 && cellBand[i] == hoverBand);
                pro::drawText (g, pro::upper (refs[i]->name()), cell.withHeight (12.0f), pro::font (9.0f, pro::Weight::bold, 0.12f), T.muted);
                pro::drawText (g, valueText (i), cell.withTrimmedTop (12.0f), pro::font (11.5f, pro::Weight::semiBold, 0.0f, true),
                               hot ? look.accText() : T.text);
            }
        }

        void mouseMove (const MouseEvent& e) override
        {
            const int band = bandAt (e.position);
            if (band != hoverBand)
            {
                hoverBand = band;
                repaint();
            }
            setMouseCursor (band < 0 ? MouseCursor::NormalCursor
                          : band == bandMid ? MouseCursor::UpDownLeftRightResizeCursor
                          : band == bandLowCut || band == bandHighCut ? MouseCursor::LeftRightResizeCursor
                                                                      : MouseCursor::UpDownResizeCursor);
        }

        void mouseExit (const MouseEvent&) override
        {
            hoverBand = -1;
            repaint();
        }

        void mouseDown (const MouseEvent& e) override
        {
            dragBand = e.mods.isPopupMenu() ? -1 : bandAt (e.position);
            if (dragBand < 0)
                return;
            startHz = dragBand == bandLowCut ? lowCut.plain() : dragBand == bandHighCut ? highCut.plain() : midF.plain();
            startDb = dragBand == bandLow ? low.plain() : dragBand == bandHigh ? high.plain() : mid.plain();
            for (auto* r : refsOf (dragBand))
                r->begin();
            repaint();
        }

        void mouseDrag (const MouseEvent& e) override
        {
            if (dragBand < 0)
                return;
            const auto plot = plotArea();
            const float fine = e.mods.isShiftDown() ? 0.25f : 1.0f;
            const float dx = (e.position.x - e.mouseDownPosition.x) * fine, dy = (e.position.y - e.mouseDownPosition.y) * fine;
            const float hz = startHz * std::exp (dx / plot.getWidth() * std::log (fMax / fMin));
            const float db = jlimit (-12.0f, 12.0f, startDb - dy / (0.5f * plot.getHeight()) * dbRange);
            switch (dragBand)
            {
                case bandLowCut:  lowCut.setPlain (jlimit (20.0f, 1000.0f, hz)); break;
                case bandHighCut: highCut.setPlain (jlimit (1000.0f, 20000.0f, hz)); break;
                case bandLow:     low.setPlain (db); break;
                case bandHigh:    high.setPlain (db); break;
                default:          midF.setPlain (jlimit (150.0f, 8000.0f, hz)); mid.setPlain (db); break;
            }
            repaint();
        }

        void mouseUp (const MouseEvent& e) override
        {
            if (dragBand >= 0)
                for (auto* r : refsOf (dragBand))
                    r->end();
            dragBand = -1;
            hoverBand = bandAt (e.position);
            repaint();
        }

        void mouseDoubleClick (const MouseEvent& e) override
        {
            const int band = bandAt (e.position);
            if (band >= 0)
                for (auto* r : refsOf (band))
                    r->reset();
            repaint();
        }

        void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& wheel) override
        {
            const int band = bandAt (e.position);
            if (band < 0)
                return;
            const float notch = (wheel.isReversed ? -1.0f : 1.0f) * wheel.deltaY / 0.234375f;     // eine Raste unter Windows
            const bool fine = e.mods.isShiftDown();
            const bool frequency = band == bandLowCut || band == bandHighCut || (band == bandMid && (e.mods.isCtrlDown() || e.mods.isAltDown()));
            if (frequency)
            {
                auto& ref = band == bandLowCut ? lowCut : band == bandHighCut ? highCut : midF;
                const float lo = band == bandLowCut ? 20.0f : band == bandHighCut ? 1000.0f : 150.0f;
                const float hi = band == bandLowCut ? 1000.0f : band == bandHighCut ? 20000.0f : 8000.0f;
                ref.setOncePlain (jlimit (lo, hi, ref.plain() * std::pow (2.0f, notch * (fine ? 1.0f / 48.0f : 1.0f / 12.0f))));
            }
            else
            {
                auto& ref = band == bandLow ? low : band == bandHigh ? high : mid;
                ref.setOncePlain (jlimit (-12.0f, 12.0f, ref.plain() + notch * (fine ? 0.1f : 0.5f)));
            }
            repaint();
        }

    private:
        static constexpr float fMin = 20.0f, fMax = 20000.0f, dbRange = 15.0f;
        static constexpr float valueRows = 70.0f;

        Rectangle<float> plotArea() const   { return getLocalBounds().toFloat().withTrimmedBottom (valueRows); }
        float xOf (float hz) const          { const auto p = plotArea(); return p.getX() + p.getWidth() * std::log (hz / fMin) / std::log (fMax / fMin); }
        float hzAt (float x) const          { const auto p = plotArea(); return fMin * std::exp ((x - p.getX()) / p.getWidth() * std::log (fMax / fMin)); }
        float yOf (float db) const          { const auto p = plotArea(); return p.getCentreY() - db / dbRange * 0.5f * p.getHeight(); }

        bool isOff (int band) const
        {
            switch (band)
            {
                case bandLowCut:  return lowCut.plain() <= 20.5f;
                case bandHighCut: return highCut.plain() >= 19900.0f;
                case bandLow:     return std::abs (low.plain()) < 0.05f;
                case bandHigh:    return std::abs (high.plain()) < 0.05f;
                default:          return std::abs (mid.plain()) < 0.05f;
            }
        }

        Point<float> pointOf (int band) const
        {
            switch (band)
            {
                case bandLowCut:  return { xOf (jlimit (20.0f, 1000.0f, lowCut.plain())), yOf (0.0f) };
                case bandHighCut: return { xOf (jlimit (1000.0f, 20000.0f, highCut.plain())), yOf (0.0f) };
                case bandLow:     return { xOf (Reverb3DDsp::eqLowHz), yOf (low.plain()) };
                case bandHigh:    return { xOf (Reverb3DDsp::eqHighHz), yOf (high.plain()) };
                default:          return { xOf (midF.plain()), yOf (mid.plain()) };
            }
        }

        int bandAt (Point<float> p) const
        {
            int best = -1;
            float bestDistance = 13.0f;
            for (int band : { (int) bandMid, (int) bandLow, (int) bandHigh, (int) bandLowCut, (int) bandHighCut })
            {
                const float d = pointOf (band).getDistanceFrom (p);
                if (d < bestDistance)
                {
                    bestDistance = d;
                    best = band;
                }
            }
            return best;
        }

        std::vector<pro::ParamRef*> refsOf (int band)
        {
            switch (band)
            {
                case bandLowCut:  return { &lowCut };
                case bandHighCut: return { &highCut };
                case bandLow:     return { &low };
                case bandHigh:    return { &high };
                default:          return { &midF, &mid };
            }
        }

        String cutText (bool isLow) const
        {
            if (isLow ? lowCut.plain() <= 20.5f : highCut.plain() >= 19900.0f)
                return pb::tr ("value.off");
            return pro::fmt::hz (isLow ? lowCut.plain() : highCut.plain());
        }

        String valueText (int cell) const
        {
            switch (cell)
            {
                case 0:  return cutText (true);
                case 1:  return pro::fmt::hz (midF.plain());
                case 2:  return cutText (false);
                case 3:  return pro::fmt::db (low.plain());
                case 4:  return pro::fmt::db (mid.plain());
                default: return pro::fmt::db (high.plain());
            }
        }

        String chipText (int band) const
        {
            const auto sep = String::fromUTF8 ("  \xc2\xb7  ");
            switch (band)
            {
                case bandLowCut:  return lowCut.name() + " " + cutText (true);
                case bandHighCut: return highCut.name() + " " + cutText (false);
                case bandLow:     return low.name() + " " + pro::fmt::db (low.plain());
                case bandHigh:    return high.name() + " " + pro::fmt::db (high.plain());
                default:          return pro::fmt::hz (midF.plain()) + sep + pro::fmt::db (mid.plain());
            }
        }

        /** Frequenzgang aller Bänder in dB - dieselben Filter wie im Klang (Reverb3DDsp::updateRoomEq), als
            analoge Vorbilder gerechnet: H(s) = m0 + (m1 s + m2) / (s^2 + k s + 1), s = j f / fc. */
        float responseDb (float hz) const
        {
            using C = std::complex<float>;
            const auto section = [hz] (float fc, float k, float m0, float m1, float m2)
            {
                const C s (0.0f, hz / fc);
                return C (m0, 0.0f) + (m1 * s + C (m2, 0.0f)) / (s * s + k * s + C (1.0f, 0.0f));
            };
            constexpr float butterworth = 1.41421356f;
            C h (1.0f, 0.0f);
            if (lowCut.plain() > 20.5f)
                h *= section (lowCut.plain(), butterworth, 1.0f, -butterworth, -1.0f);
            if (highCut.plain() < 19900.0f)
                h *= section (highCut.plain(), butterworth, 0.0f, 0.0f, 1.0f);
            if (std::abs (low.plain()) > 0.01f)
            {
                const float a = std::pow (10.0f, low.plain() / 40.0f);
                h *= section (Reverb3DDsp::eqLowHz / std::sqrt (a), butterworth, 1.0f, butterworth * (a - 1.0f), a * a - 1.0f);
            }
            if (std::abs (mid.plain()) > 0.01f)
            {
                const float a = std::pow (10.0f, mid.plain() / 40.0f), k = 1.0f / (0.9f * a);
                h *= section (midF.plain(), k, 1.0f, k * (a * a - 1.0f), 0.0f);
            }
            if (std::abs (high.plain()) > 0.01f)
            {
                const float a = std::pow (10.0f, high.plain() / 40.0f);
                h *= section (Reverb3DDsp::eqHighHz * std::sqrt (a), butterworth, a * a, butterworth * (1.0f - a) * a, 1.0f - a * a);
            }
            return 20.0f * std::log10 (jmax (1.0e-6f, std::abs (h)));
        }

        pro::ParamRef lowCut, low, midF, mid, high, highCut;
        std::array<float, 6> shown { -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        int hoverBand = -1, dragBand = -1;
        float startHz = 1000.0f, startDb = 0.0f;
    };

    //==============================================================================
    //==============================================================================
    // App-Look (wie die Faderhaus-App): flache Flächen, Seitenleiste, Zeilen mit Schiebern, Feldern und Kacheln

    /** Schieber als Zeile: Name links, Wert rechts, darunter die schmale Spur mit Griff. */
    class ValueSlider : public pro::Control
    {
    public:
        ValueSlider (AudioProcessorValueTreeState& p, const String& id) : pro::Control (p, id) {}

        static constexpr int height = 34;
        Point<int> preferredSize() const override   { return { 120, height }; }
        void resized() override                     { setDragAxis (Axis::horizontal, jmax (40.0f, (float) getWidth() - 12.0f)); }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const float w = (float) getWidth();
            const auto value = valueText();
            const auto valueFont = pro::font (11.5f, pro::Weight::semiBold, 0.0f, true);
            const float vw = std::ceil (pro::textWidth (valueFont, value)) + 2.0f;
            pro::drawText (g, caption(), { 0.0f, 0.0f, jmax (10.0f, w - vw - 6.0f), 16.0f }, pro::font (11.5f), T.muted, Justification::centredLeft);
            pro::drawText (g, value, { w - vw, 0.0f, vw, 16.0f }, valueFont, isDragging() ? look.accText() : T.text, Justification::centredRight);

            const float t = jlimit (0.0f, 1.0f, ref().value01());
            const float x0 = 6.0f, x1 = w - 6.0f, y = 25.0f;
            const auto xAt = [&] (float u) { return x0 + (x1 - x0) * u; };
            g.setColour (T.track);
            g.fillRoundedRectangle (0.0f, y - 2.0f, w, 4.0f, 2.0f);
            const bool bip = ref().isBipolar();
            const float from = bip ? jmin (0.5f, t) : 0.0f, to = bip ? jmax (0.5f, t) : t;
            g.setColour (acc);
            if (bip)
                g.fillRoundedRectangle (xAt (from), y - 2.0f, jmax (0.0f, xAt (to) - xAt (from)), 4.0f, 2.0f);
            else
                g.fillRoundedRectangle (0.0f, y - 2.0f, xAt (to), 4.0f, 2.0f);
            const float r = isHovered() || isDragging() ? 6.5f : 5.5f;
            const auto thumb = Rectangle<float> (2.0f * r, 2.0f * r).withCentre ({ xAt (t), y });
            g.setColour (Colours::black.withAlpha (look.dark ? 0.35f : 0.18f));
            g.fillEllipse (thumb.translated (0.0f, 1.0f));
            g.setColour (look.dark ? Colour (0xffeef0f3) : Colours::white);
            g.fillEllipse (thumb);
            g.setColour (acc);
            g.drawEllipse (thumb.reduced (0.75f), 1.5f);
        }

    protected:
        bool hitsHandle (Point<float> p) const override   { return p.y >= 12.0f; }
    };

    /** Auswahl als Zeile: Name links, rechts ein Feld mit dem Wert, Klick öffnet die Liste. */
    class SelectRow : public Component, public SettableTooltipClient,
                      private AudioProcessorParameter::Listener, private AsyncUpdater
    {
    public:
        SelectRow (AudioProcessorValueTreeState& p, const String& id, const String& captionKey, float fieldWidth)
            : param (p, id), caption (captionKey), fieldW (fieldWidth)
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        ~SelectRow() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        static constexpr int height = 28;
        std::function<void (int)> onPick;

        void setTooltipKey (const String& k)   { pb::setTooltipKey (*this, k); }
        void setActive (bool a)                { setAlpha (a ? 1.0f : 0.4f); setInterceptsMouseClicks (a, a); }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto b = getLocalBounds().toFloat();
            pro::drawText (g, pb::tr (caption), b.withTrimmedRight (fieldW + 8.0f), pro::font (11.5f), T.muted, Justification::centredLeft);
            const auto field = b.withTrimmedLeft (b.getWidth() - fieldW);
            g.setColour (open || isMouseOver() ? T.ctrlHi : T.ctrl);
            g.fillRoundedRectangle (field, 8.0f);
            if (open)
            {
                g.setColour (look.acc());
                g.drawRoundedRectangle (field.reduced (0.5f), 8.0f, 1.0f);
            }
            pro::drawText (g, param.text(), field.withTrimmedLeft (10.0f).withTrimmedRight (24.0f), pro::font (11.5f, pro::Weight::semiBold), T.text, Justification::centredLeft);
            Path chev;
            const float cx = field.getRight() - 14.0f, cy = field.getCentreY();
            chev.startNewSubPath (cx - 4.0f, cy - 2.0f);
            chev.lineTo (cx, cy + 2.0f);
            chev.lineTo (cx + 4.0f, cy - 2.0f);
            g.setColour (T.muted);
            g.strokePath (chev, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
        }

        void mouseEnter (const MouseEvent&) override  { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (e.mouseWasClicked())
                showList();
        }

        void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
        {
            const int n = param.numChoices();
            if (w.deltaY != 0.0f && n > 0)
                pick ((current() + (w.deltaY > 0.0f ? -1 : 1) + n) % n);
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }

        int current() const   { return roundToInt (param.plain()); }

        void pick (int i)
        {
            if (onPick != nullptr) onPick (i);
            else                   param.setOncePlain ((float) i);
        }

        void showList()
        {
            PopupMenu menu;
            const auto list = param.choices();
            for (int i = 0; i < list.size(); ++i)
                menu.addItem (i + 1, list[i], true, i == current());
            auto* lnf = dynamic_cast<pro::LookAndFeel*> (&getLookAndFeel());
            if (lnf != nullptr)
                menu.setLookAndFeel (lnf);
            open = true;
            repaint();
            auto options = lnf != nullptr ? lnf->menuOptions (*this) : PopupMenu::Options().withTargetComponent (this);
            menu.showMenuAsync (options, [safe = Component::SafePointer<SelectRow> (this)] (int result)
            {
                if (safe == nullptr)
                    return;
                safe->open = false;
                safe->repaint();
                if (result > 0)
                    safe->pick (result - 1);
            });
        }

        pro::ParamRef param;
        String caption;
        float fieldW;
        bool open = false;
    };

    /** Schalter als Zeile: Name links, rechts der Umschalter. */
    class SwitchRow : public Component, public SettableTooltipClient, private Timer
    {
    public:
        SwitchRow (AudioProcessorValueTreeState& p, const String& id, const String& textKey) : param (p, id), key (textKey)
        {
            setMouseCursor (MouseCursor::PointingHandCursor);
            startTimerHz (10);
        }

        static constexpr int height = 28;

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto b = getLocalBounds().toFloat();
            const bool on = isOn();
            shown = on;
            pro::drawText (g, pb::tr (key), b.withTrimmedRight (44.0f), pro::font (11.5f), T.muted, Justification::centredLeft);
            const auto track = Rectangle<float> (34.0f, 20.0f).withCentre ({ b.getRight() - 17.0f, b.getCentreY() });
            g.setColour (on ? look.acc() : (isMouseOver() ? T.line2 : T.track));
            g.fillRoundedRectangle (track, 10.0f);
            const auto knob = Rectangle<float> (14.0f, 14.0f).withCentre ({ on ? track.getRight() - 10.0f : track.getX() + 10.0f, track.getCentreY() });
            g.setColour (on && look.dark ? Colour (0xff101214) : look.dark ? Colour (0xffd6d9de) : Colours::white);
            g.fillEllipse (knob);
        }

        void mouseEnter (const MouseEvent&) override  { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (e.mouseWasClicked())
            {
                param.setOnce01 (isOn() ? 0.0f : 1.0f);
                repaint();
            }
        }

    private:
        bool isOn() const   { return param.value01() > 0.5f; }
        void timerCallback() override
        {
            if (isOn() != shown)
                repaint();
        }

        pro::ParamRef param;
        String key;
        bool shown = false;
    };

    /** Raumart als Kachel-Galerie: je Raumart ein kleines Bild aus Wand- und Bodenmuster, der Name darunter. */
    class SceneGallery : public Component, private AudioProcessorParameter::Listener, private AsyncUpdater
    {
    public:
        explicit SceneGallery (AudioProcessorValueTreeState& p) : param (p, "scene")
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        ~SceneGallery() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        static constexpr int cols = 3, tileH = 34, gap = 6, rowGap = 4;     // fünf Reihen, so hoch wie vorher vier
        std::function<void (int)> onPick;

        static int preferredHeight()
        {
            const int rows = ((int) numScenes + cols - 1) / cols;
            return rows * tileH + (rows - 1) * rowGap;
        }

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto names = param.choices();
            const int sel = roundToInt (param.plain());
            const auto mouse = isMouseOver() ? getMouseXYRelative().toFloat() : Point<float> (-100.0f, -100.0f);
            const float phys = (float) g.getInternalContext().getPhysicalPixelScaleFactor();
            for (int i = 0; i < jmin ((int) numScenes, names.size()); ++i)
            {
                const auto r = tile (i);
                const bool on = i == sel, hot = r.contains (mouse);
                const auto picture = r.withTrimmedBottom (15.0f);
                const auto& info = scene (i);
                Path shape;
                shape.addRoundedRectangle (picture, 6.0f);
                {
                    Graphics::ScopedSaveState state (g);
                    g.reduceClipRegion (shape);
                    const auto back = picture.withTrimmedBottom (picture.getHeight() * 0.48f);
                    const auto floor = picture.withTrimmedTop (back.getHeight());
                    if (info.kind == SceneKind::room)
                    {
                        r3dui::tex::setFill (g, info.wall, false, picture.getWidth() / 1.6f, back.getBottomLeft(), phys);
                        g.fillRect (back);
                    }
                    else
                    {
                        // draußen: Himmel statt Wand
                        g.setGradientFill (ColourGradient::vertical (Colour (0xff8fb6dc), back.getY(), Colour (0xffd5e4ee), back.getBottom()));
                        g.fillRect (back);
                        if (info.kind != SceneKind::meadow)
                        {
                            g.setColour (info.kind == SceneKind::forest ? Colour (0xff3f6a45) : Colour (0xff9a8266));
                            Path ridge;
                            ridge.startNewSubPath (back.getX(), back.getBottom());
                            const int steps = 6;
                            for (int k = 0; k <= steps; ++k)
                                ridge.lineTo (back.getX() + back.getWidth() * (float) k / (float) steps,
                                              back.getBottom() - back.getHeight() * (k % 2 == 0 ? 0.35f : 0.8f));
                            ridge.lineTo (back.getRight(), back.getBottom());
                            ridge.closeSubPath();
                            g.fillPath (ridge);
                        }
                    }
                    r3dui::tex::setFill (g, info.floor, false, picture.getWidth() / 1.1f, floor.getBottomLeft(), phys);
                    g.fillRect (floor);
                    g.setColour (Colours::black.withAlpha (0.16f));
                    g.fillRect (floor.withHeight (2.0f));
                    g.setGradientFill (ColourGradient::vertical (Colours::white.withAlpha (0.08f), picture.getY(), Colours::black.withAlpha (0.22f), picture.getBottom()));
                    g.fillRect (picture);
                }
                if (on)
                {
                    g.setColour (look.acc());
                    g.drawRoundedRectangle (picture.reduced (1.0f), 6.0f, 2.0f);
                }
                else if (hot)
                {
                    g.setColour (T.text.withAlpha (0.55f));
                    g.drawRoundedRectangle (picture.reduced (0.5f), 6.0f, 1.0f);
                }
                pro::drawText (g, names[i], { r.getX() - 2.0f, r.getBottom() - 14.0f, r.getWidth() + 4.0f, 14.0f }, pro::font (10.0f, on ? pro::Weight::bold : pro::Weight::semiBold),
                               on ? (look.dark ? look.acc() : look.accText()) : hot ? T.text : T.muted);
            }
        }

        void mouseMove (const MouseEvent&) override   { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            for (int i = 0; i < (int) numScenes; ++i)
                if (tile (i).contains (e.position) && onPick != nullptr)
                {
                    onPick (i);
                    return;
                }
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }

        Rectangle<float> tile (int i) const
        {
            const float tw = ((float) getWidth() - (float) ((cols - 1) * gap)) / (float) cols;
            return { (float) (i % cols) * (tw + (float) gap), (float) (i / cols) * (float) (tileH + rowGap), tw, (float) tileH };
        }

        pro::ParamRef param;
    };

    /** Wände, Boden, Decke als drei Kacheln mit dem gewählten Muster; ein Klick öffnet die Material-Auswahl. */
    class MaterialSlots : public Component
    {
    public:
        explicit MaterialSlots (AudioProcessorValueTreeState& p) : wall (p, "wall"), floor (p, "floor"), ceiling (p, "ceiling")
        {
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        static constexpr int height = 56, gap = 6;
        bool ceilingOn = true;
        std::function<void (int slot, Point<float> at)> onClick;   // 0 Wand, 1 Boden, 2 Decke

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const char* keys[] = { "label.walls", "label.floor", "label.ceiling" };
            const pro::ParamRef* refs[] = { &wall, &floor, &ceiling };
            const auto mouse = isMouseOver() ? getMouseXYRelative().toFloat() : Point<float> (-100.0f, -100.0f);
            for (int i = 0; i < 3; ++i)
            {
                const auto r = slot (i);
                const bool hot = r.contains (mouse) && (i < 2 || ceilingOn);
                const float alpha = i == 2 && ! ceilingOn ? 0.35f : 1.0f;
                pro::drawText (g, pb::tr (keys[i]), r.withHeight (13.0f), pro::font (10.0f, pro::Weight::semiBold), T.muted.withMultipliedAlpha (alpha), Justification::centredLeft);
                const auto swatch = Rectangle<float> (r.getX(), r.getY() + 15.0f, r.getWidth(), 25.0f);
                Path shape;
                shape.addRoundedRectangle (swatch, 6.0f);
                {
                    Graphics::ScopedSaveState state (g);
                    g.reduceClipRegion (shape);
                    r3dui::tex::setFill (g, roundToInt (refs[i]->plain()), false, swatch.getWidth() / 1.0f, swatch.getBottomLeft(),
                                         (float) g.getInternalContext().getPhysicalPixelScaleFactor());
                    g.setOpacity (alpha);
                    g.fillRect (swatch);
                    g.setGradientFill (ColourGradient::vertical (Colours::white.withAlpha (0.08f), swatch.getY(), Colours::black.withAlpha (0.20f * alpha), swatch.getBottom()));
                    g.fillRect (swatch);
                }
                if (hot)
                {
                    g.setColour (look.acc());
                    g.drawRoundedRectangle (swatch.reduced (0.75f), 6.0f, 1.5f);
                }
                pro::drawText (g, refs[i]->text(), { r.getX(), r.getBottom() - 14.0f, r.getWidth(), 14.0f }, pro::font (10.5f, pro::Weight::semiBold),
                               (hot ? T.text : T.text.withAlpha (0.86f)).withMultipliedAlpha (alpha), Justification::centredLeft);
            }
        }

        void mouseMove (const MouseEvent&) override   { repaint(); }
        void mouseExit (const MouseEvent&) override   { repaint(); }
        void mouseUp (const MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            for (int i = 0; i < 3; ++i)
                if (slot (i).contains (e.position) && (i < 2 || ceilingOn) && onClick != nullptr)
                {
                    onClick (i, { slot (i).getX(), slot (i).getCentreY() });
                    return;
                }
        }

    private:
        Rectangle<float> slot (int i) const
        {
            const float w = ((float) getWidth() - 2.0f * (float) gap) / 3.0f;
            return { (float) i * (w + (float) gap), 0.0f, w, (float) getHeight() };
        }

        pro::ParamRef wall, floor, ceiling;
    };

    /** Schmale Seitenleiste wie in der App: ein Eintrag je Bereich (Raum, Hall, EQ, Instanzen). */
    class NavRail : public Component
    {
    public:
        explicit NavRail (StringArray textKeys) : keys (std::move (textKeys))   {}

        static constexpr int width = 96, rowH = 30, rowGap = 4, top = 10;
        int selected = 0;
        bool selectionShown = true;     // Panel rechts zu: kein Eintrag hervorgehoben
        std::function<void (int)> onSelect;

        void paint (Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            g.setColour (look.dark ? Colour (0xff232528) : Colour (0xffeff0f2));   // Leiste: eigene Fläche
            g.fillRect (getLocalBounds());
            g.setColour (T.line);
            g.fillRect ((float) getWidth() - 1.0f, 0.0f, 1.0f, (float) getHeight());
            for (int i = 0; i < keys.size(); ++i)
            {
                const auto r = row (i);
                const bool on = selectionShown && i == selected, hot = i == hover;
                if (on || hot)
                {
                    g.setColour (on ? (look.dark ? Colour (0xffe6e8eb).withAlpha (0.10f) : Colour (0xff25282c).withAlpha (0.085f)) : T.ctrl);
                    g.fillRoundedRectangle (r, 7.0f);
                }
                const auto ink = on || hot ? T.text : T.muted;
                drawIcon (g, i, Rectangle<float> (16.0f, 16.0f).withCentre ({ r.getX() + 17.0f, r.getCentreY() }), on ? (look.dark ? look.acc() : look.accText()) : ink);
                pro::drawText (g, pb::tr (keys[i]), r.withTrimmedLeft (32.0f).withTrimmedRight (4.0f), pro::font (12.5f, pro::Weight::semiBold), ink, Justification::centredLeft);
            }
        }

        void mouseMove (const MouseEvent& e) override   { setHover (rowAt (e.position)); }
        void mouseExit (const MouseEvent&) override     { setHover (-1); }
        void mouseUp (const MouseEvent& e) override
        {
            const int i = rowAt (e.position);
            if (e.mouseWasClicked() && i >= 0 && onSelect != nullptr)
                onSelect (i);
        }

    private:
        Rectangle<float> row (int i) const   { return { 8.0f, (float) (top + i * (rowH + rowGap)), (float) getWidth() - 16.0f, (float) rowH }; }

        int rowAt (Point<float> p) const
        {
            for (int i = 0; i < keys.size(); ++i)
                if (row (i).contains (p))
                    return i;
            return -1;
        }

        void setHover (int i)
        {
            if (i != hover)
            {
                hover = i;
                setMouseCursor (i >= 0 ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
                repaint();
            }
        }

        static void drawIcon (Graphics& g, int index, Rectangle<float> r, Colour c)
        {
            const PathStrokeType stroke (1.5f, PathStrokeType::curved, PathStrokeType::rounded);
            const float x = r.getX(), y = r.getY(), w = r.getWidth(), h = r.getHeight();
            Path p;
            g.setColour (c);
            if (index == 0)          // Raum: Würfel
            {
                p.startNewSubPath (x + w * 0.5f, y + h * 0.06f);
                p.lineTo (x + w * 0.92f, y + h * 0.28f);
                p.lineTo (x + w * 0.92f, y + h * 0.72f);
                p.lineTo (x + w * 0.5f, y + h * 0.94f);
                p.lineTo (x + w * 0.08f, y + h * 0.72f);
                p.lineTo (x + w * 0.08f, y + h * 0.28f);
                p.closeSubPath();
                p.startNewSubPath (x + w * 0.08f, y + h * 0.28f);
                p.lineTo (x + w * 0.5f, y + h * 0.5f);
                p.lineTo (x + w * 0.92f, y + h * 0.28f);
                p.startNewSubPath (x + w * 0.5f, y + h * 0.5f);
                p.lineTo (x + w * 0.5f, y + h * 0.94f);
            }
            else if (index == 1)     // Hall: ausklingende Balken
            {
                const float heights[] = { 0.9f, 0.62f, 0.4f, 0.22f };
                for (int i = 0; i < 4; ++i)
                {
                    const float bx = x + w * (0.12f + 0.25f * (float) i);
                    p.startNewSubPath (bx, y + h * 0.95f);
                    p.lineTo (bx, y + h * (0.95f - 0.85f * heights[i]));
                }
            }
            else if (index == 2)     // EQ: Kurve mit Griffpunkt
            {
                p.startNewSubPath (x, y + h * 0.7f);
                p.cubicTo (x + w * 0.3f, y + h * 0.7f, x + w * 0.35f, y + h * 0.25f, x + w * 0.5f, y + h * 0.25f);
                p.cubicTo (x + w * 0.65f, y + h * 0.25f, x + w * 0.7f, y + h * 0.6f, x + w, y + h * 0.6f);
                g.fillEllipse (Rectangle<float> (5.0f, 5.0f).withCentre ({ x + w * 0.5f, y + h * 0.25f }));
            }
            else                     // Instanzen: zwei verbundene Punkte
            {
                p.addEllipse (Rectangle<float> (6.0f, 6.0f).withCentre ({ x + w * 0.22f, y + h * 0.7f }));
                p.addEllipse (Rectangle<float> (6.0f, 6.0f).withCentre ({ x + w * 0.78f, y + h * 0.3f }));
                p.startNewSubPath (x + w * 0.36f, y + h * 0.6f);
                p.lineTo (x + w * 0.64f, y + h * 0.4f);
            }
            g.strokePath (p, stroke);
        }

        StringArray keys;
        int hover = -1;
    };

    /** Überschrift des Bereichs oben im Panel. */
    class PageTitle : public Component
    {
    public:
        PageTitle()   { setInterceptsMouseClicks (false, false); }
        String key;
        void paint (Graphics& g) override
        {
            pro::drawText (g, pb::tr (key), getLocalBounds().toFloat(), pro::font (16.0f, pro::Weight::bold),
                           pro::lookOf (*this).tokens().text, Justification::centredLeft);
        }
    };

    /** Haarlinie (über der unteren Leiste). */
    class Hairline : public Component
    {
    public:
        Hairline()   { setInterceptsMouseClicks (false, false); }
        void paint (Graphics& g) override   { g.fillAll (pro::lookOf (*this).tokens().line); }
    };

    /** Ruhige Liste der anderen Instanzen: Farbpunkt, Name, Gruppe. */
    class InstanceList : public Component
    {
    public:
        InstanceList()   { setInterceptsMouseClicks (false, false); }
        struct Row { Colour colour; String name, group; };
        std::vector<Row> rows;
        static constexpr int rowH = 26;

        void paint (Graphics& g) override
        {
            const auto& T = pro::lookOf (*this).tokens();
            int y = 0;
            for (const auto& r : rows)
            {
                if (y + rowH > getHeight())
                    break;
                const auto b = Rectangle<float> (0.0f, (float) y, (float) getWidth(), (float) rowH);
                g.setColour (T.line);
                g.fillRect (b.withHeight (1.0f));
                g.setColour (r.colour);
                g.fillEllipse (Rectangle<float> (8.0f, 8.0f).withCentre ({ 6.0f, b.getCentreY() }));
                pro::drawText (g, r.name, b.withTrimmedLeft (18.0f).withTrimmedRight (30.0f), pro::font (11.5f, pro::Weight::semiBold), T.text, Justification::centredLeft);
                pro::drawText (g, r.group, b.withTrimmedLeft (b.getWidth() - 28.0f), pro::font (11.5f, pro::Weight::bold, 0.0f, true), T.muted, Justification::centredRight);
                y += rowH;
            }
        }
    };

    class ProEditor : public pro::Editor
    {
    public:
        ProEditor (pb::Processor& p, RoomViewHost& h)
            : pro::Editor (p, appAccent()), processor (p), host (h),
              mainCanvas (p, h, model, Canvas::View::perspective), sideCanvas (p, h, model, Canvas::View::side),
              viewPills ({ "button.top", "button.perspective" }, 10), rail ({ "button.room", "button.reverb", "button.eq", "head.instances" }),
              rays ("button.rays", [this] { return host.showRays(); }, [this] { host.setShowRays (! host.showRays()); refresh(); }),
              freeze (p.params, "freeze", "param.freeze"), mixLock (p.params, "mixlock", "param.mixlock"),
              listenerOnly (p.params, "master", "param.master"), places ("button.places"),
              gScene ("label.scene"), gMaterial ("head.materials"), gInput ("head.input"), gTime ("head.time"), gSpace ("head.space"),
              gallery (p.params), materials (p.params),
              groupField (p.params, "group", "label.sync", 110.0f),
              presyncField (p.params, "presync", "label.presync", 110.0f),
              furnish (p.params, "furnish"), special (p.params, "special"),
              dereverb (p.params, "dereverb"), predelay (p.params, "predelay"), lows (p.params, "dlowmul"), highs (p.params, "dhighmul"),
              ducking (p.params, "ducking"), tailWidth (p.params, "tailwidth"), modulation (p.params, "modulation"),
              eqDisplay (p.params),
              length (p.params, "decaymul"), srcDir (p.params, "srcdir"), lisDir (p.params, "lisdir"),
              early (p.params, "early"), late (p.params, "late"), mix (p.params, "mix"), output (p.params, "output")
        {
            rebuildModel();
            auto& c = content();
            panelOpen = (bool) p.params.state.getProperty (panelProperty, true);
            mainCanvas.onInteraction = sideCanvas.onInteraction = [this] { refresh(); };
            for (auto* comp : std::initializer_list<Component*> { &rail, &barLine, &mainCanvas, &sideCanvas, &viewPills, &rays, &freeze, &mixLock, &grip,
                                                                  &length, &srcDir, &lisDir, &early, &late, &mix, &output })
                c.addAndMakeVisible (comp);
            c.addChildComponent (boxPanel);
            c.addChildComponent (pageTitle);
            for (int page = 0; page < numPages; ++page)
                for (auto* comp : pageControls (page))
                    c.addChildComponent (comp);
            c.addChildComponent (popover);

            viewPills.onSelect = [this] (int i) { setPerspective (i == 1); };
            rail.onSelect = [this] (int i)
            {
                // Eintrag wählen öffnet das Panel; der gewählte Eintrag klappt es wieder zu
                if (panelOpen && i == currentPage)
                {
                    setPanelOpen (false);
                    return;
                }
                currentPage = i;
                setPanelOpen (true);
            };
            materials.onClick = [this] (int slot, Point<float> at)
            {
                openFacePopover (slot == 1 ? Canvas::faceFloor : slot == 2 ? Canvas::faceCeiling : mainCanvas.backWall (true),
                                 materials.getPosition().toFloat() + at, true);
            };
            places.onClick = [this] { resetPlaces(); };
            grip.onClick = [this] { setPanelOpen (! panelOpen); };
            gallery.onPick = [this] (int i) { applyScene (i); };   // Raumart bringt Größe, Form und Material mit

            for (auto* cv : { &mainCanvas, &sideCanvas })
            {
                cv->onFaceClicked = [this, cv] (int face, Point<float> at) { openFacePopover (face, cv->getPosition().toFloat() + at); };
                cv->onHandleClicked = [this, cv] (int which, Point<float> at)
                {
                    if (which == 0) openSourcePopover (cv->getPosition().toFloat() + at);
                    else            openListenerPopover (cv->getPosition().toFloat() + at);
                };
            }

            rays.setTooltip (pb::tr ("tip.rays"));
            freeze.setTooltip (pb::tr ("tip.freeze"));
            mixLock.setTooltip (pb::tr ("tip.mixlock"));
            places.setTooltip (pb::tr ("tip.places"));
            listenerOnly.setTooltip (pb::tr ("tip.master"));
            grip.setTooltip (pb::tr ("tip.panel"));
            special.setTooltipKey ("tip.special");
            presyncField.setTooltipKey ("tip.presync");
            dereverb.setTooltipKey ("tip.dereverb");
            predelay.setTooltipKey ("tip.predelay");
            length.setTooltipKey ("tip.length");
            lows.setTooltipKey ("tip.lows");
            highs.setTooltipKey ("tip.highs");
            modulation.setTooltipKey ("tip.modulation");
            tailWidth.setTooltipKey ("tip.tailwidth");
            ducking.setTooltipKey ("tip.ducking");

            length.setCaptionKey ("label.length");
            lows.setCaptionKey ("label.lengthLows");
            highs.setCaptionKey ("label.lengthHighs");
            tailWidth.setCaptionKey ("label.width");
            furnish.setCaptionKey ("label.furnish");
            srcDir.setCaptionKey ("label.srcDir");
            lisDir.setCaptionKey ("label.lisDir");
            const auto mul = [] (float v) { return String::fromUTF8 ("×") + pro::fmt::number (v, 2); };
            length.setFormatter (mul);
            lows.setFormatter (mul);
            highs.setFormatter (mul);
            srcDir.setFormatter (degrees);
            lisDir.setFormatter (degrees);
            const auto level = [] (float v) { return v <= -59.9f ? pb::tr ("value.off") : pro::fmt::db (v); };
            early.setFormatter (level);
            late.setFormatter (level);
            special.setFormatter ([this] (float v)
            {
                auto room = model.settings.room;
                room.v[fSpecial] = jlimit (0.0f, 1.0f, v);   // Prozent-Parameter: intern 0..1
                const auto value = specialValue (room);
                return pb::tr (value.key, value.count);
            });

            // Editor-Bilder: PB_DEMO_VIEW mit top, reverb, eqpage, eqcurve, eqdrag, closed, wallpop, walldrag, listenerpop,
            // sourcepop, floorpop; PB_DEMO_MATS = Wand,Boden,Decke als Nummern der Materialien (z. B. "1,4,2")
            const auto view = SystemStats::getEnvironmentVariable ("PB_DEMO_VIEW", {});
            const auto mats = StringArray::fromTokens (SystemStats::getEnvironmentVariable ("PB_DEMO_MATS", {}), ",", {});
            if (mats.size() == 3)
            {
                r3dui::setParameter (processor, "wall", (float) mats[0].getIntValue());
                r3dui::setParameter (processor, "floor", (float) mats[1].getIntValue());
                r3dui::setParameter (processor, "ceiling", (float) mats[2].getIntValue());
                rebuildModel();
            }
            if (view.contains ("eqcurve") || view.contains ("eqdrag"))
            {
                r3dui::setParameter (processor, "lowcut", 90.0f);
                r3dui::setParameter (processor, "eqlow", 3.0f);
                r3dui::setParameter (processor, "eqmidfreq", 1800.0f);
                r3dui::setParameter (processor, "eqmid", -4.5f);
                r3dui::setParameter (processor, "eqhigh", 2.5f);
                r3dui::setParameter (processor, "highcut", 12000.0f);
            }
            if (view.contains ("eqdrag"))
                eqDisplay.demoDrag (EqDisplay::bandMid);
            if (view.contains ("closed")) panelOpen = false;
            if (view.contains ("open"))   panelOpen = true;
            showPage (view.contains ("reverb") ? 1 : view.contains ("eqpage") ? 2 : view.contains ("instances") ? 3 : 0);
            setPerspective (! view.contains ("top"));
            layoutContent();
            syncControls();
            tick();

            if (view.contains ("wallpop") || view.contains ("walldrag"))
            {
                const int face = mainCanvas.backWall (true);
                if (view.contains ("walldrag"))
                    mainCanvas.demoFace (face, true, mainCanvas.wallScreenPoint (face));
                else
                    openFacePopover (face, mainCanvas.getPosition().toFloat() + mainCanvas.wallScreenPoint (face));
            }
            if (view.contains ("floorpop"))
                openFacePopover (Canvas::faceFloor, mainCanvas.getPosition().toFloat() + mainCanvas.listenerScreenPoint() + Point<float> (40.0f, 40.0f));
            if (view.contains ("listenerpop"))
                openListenerPopover (mainCanvas.getPosition().toFloat() + mainCanvas.listenerScreenPoint());
            if (view.contains ("sourcepop"))
                openSourcePopover (mainCanvas.getPosition().toFloat() + mainCanvas.sourceScreenPoint());
            updateHint();

            // Editor-Bild in kleinerem Fenster: PB_DEMO_WIDTH (Design-Breite 960, Seitenverhältnis 8 : 5)
            const int demoWidth = SystemStats::getEnvironmentVariable ("PB_DEMO_WIDTH", {}).getIntValue();
            if (demoWidth > 0)
                setSize (demoWidth, demoWidth * 5 / 8);
        }

    protected:
        void layoutContent() override
        {
            // App-Look: links die schmale Seitenleiste (Raum, Hall, EQ, Instanzen), in der Mitte die Ansicht mit der
            // Schalterleiste darüber, rechts das Panel des gewählten Bereichs, unten die Leiste mit den wichtigen Werten
            rail.setBounds (0, 0, NavRail::width, contentH);
            const int barTop = contentH - bottomH;
            barLine.setBounds (NavRail::width, barTop, designW - NavRail::width, 1);

            const int toolTop = 10, toolH = 22;
            const int left = NavRail::width + 12, right = panelOpen ? panelX - 22 : designW - 14 - 22;
            viewPills.setBounds (left, toolTop, viewPills.preferredWidth(), toolH);
            int x = viewPills.getRight() + 14;
            for (auto* t : { &rays, &freeze, &mixLock })
            {
                t->setBounds (x, toolTop, t->preferredWidth(), toolH);
                x += t->preferredWidth() + 8;
            }

            const int panelTop = 10, viewTop = toolTop + toolH + 8, viewBottom = barTop - 8;
            grip.setBounds (right + 4, (panelTop + viewBottom) / 2 - 32, 14, 64);
            grip.open = panelOpen;
            if (perspective)
                mainCanvas.setBounds (left, viewTop, right - left, viewBottom - viewTop);
            else
            {
                mainCanvas.setBounds (left, viewTop, right - left, viewBottom - viewTop - 66);
                sideCanvas.setBounds (left, viewBottom - 58, right - left, 58);
            }

            boxPanel.setBounds (panelX, panelTop, designW - 14 - panelX, viewBottom - panelTop);
            const int px = panelX + 14, pw = designW - 14 - panelX - 28;
            pageTitle.setBounds (px, panelTop + 10, pw, 22);
            const int pageTop = panelTop + 42, rowStep = ValueSlider::height + 8, groupH = 14, groupGap = 6;

            // Bereich Raum: Zusammenfassung, Raumart als Galerie, Materialien, Einrichtung + Spezial, Standardplätze
            int ry = pageTop;
            summary.setBounds (px, ry, pw, 16);
            ry += 16 + 8;
            gScene.setBounds (px, ry, pw, groupH);
            ry += groupH + groupGap;
            gallery.setBounds (px, ry, pw, SceneGallery::preferredHeight());
            ry += SceneGallery::preferredHeight() + 10;
            gMaterial.setBounds (px, ry, pw, groupH);
            ry += groupH + groupGap - 2;
            materials.setBounds (px, ry, pw, MaterialSlots::height);
            ry += MaterialSlots::height + 10;
            const int half = (pw - 14) / 2;
            furnish.setBounds (px, ry, half, ValueSlider::height);
            special.setBounds (px + pw - half, ry, half, ValueSlider::height);

            // Bereich Hall: Eingang (Enthallen), Zeit (Pre-Delay, Takt, Länge Tiefen/Höhen), Raumbild (Breite, Modulation, Ducking)
            ry = pageTop;
            gInput.setBounds (px, ry, pw, groupH);
            ry += groupH + groupGap + 2;
            dereverb.setBounds (px, ry, pw, ValueSlider::height);
            ry += rowStep + 10;
            gTime.setBounds (px, ry, pw, groupH);
            ry += groupH + groupGap + 2;
            predelay.setBounds (px, ry, pw, ValueSlider::height);
            ry += rowStep;
            presyncField.setBounds (px, ry, pw, SelectRow::height);
            ry += SelectRow::height + 10;
            lows.setBounds (px, ry, half, ValueSlider::height);
            highs.setBounds (px + pw - half, ry, half, ValueSlider::height);
            ry += rowStep + 10;
            gSpace.setBounds (px, ry, pw, groupH);
            ry += groupH + groupGap + 2;
            tailWidth.setBounds (px, ry, pw, ValueSlider::height);
            ry += rowStep;
            modulation.setBounds (px, ry, pw, ValueSlider::height);
            ry += rowStep;
            ducking.setBounds (px, ry, pw, ValueSlider::height);

            // Bereich EQ: die Kurve mit Griffpunkten, darunter die Werte
            eqDisplay.setBounds (px, pageTop, pw, viewBottom - 12 - pageTop);

            // Bereich Instanzen: Sync-Gruppe, Nur Hörer, Status, Liste der anderen
            ry = pageTop;
            groupField.setBounds (px, ry, pw, SelectRow::height);
            ry += SelectRow::height + 8;
            listenerOnly.setBounds (px, ry, pw, SwitchRow::height);
            ry += SwitchRow::height + 10;
            status.setBounds (px, ry, pw, 16);
            ry += 16 + 8;
            const int placesTop = viewBottom - 12 - 22;
            others.setBounds (px, ry, pw, jmax (0, viewBottom - 12 - ry));
            places.setBounds (px, placesTop, places.preferredWidth(), 22);

            // untere Leiste: die wichtigen Werte als kompakte Schieber in gleichen Abständen
            const int barLeft = NavRail::width + 16, barRight = designW - 16, fieldGap = 18, fields = 7;
            const int fieldW = (barRight - barLeft - (fields - 1) * fieldGap) / fields;
            int i = 0;
            for (auto* k : { &length, &early, &late, &mix, &output, &srcDir, &lisDir })
            {
                k->setBounds (barLeft + i * (fieldW + fieldGap), barTop + (bottomH - ValueSlider::height) / 2 + 1, fieldW, ValueSlider::height);
                ++i;
            }

            popover.setBounds (0, 0, designW, contentH);
        }

        void tick() override
        {
            applyAppLook();
            rebuildModel();
            if (changed)
            {
                syncControls();
                mainCanvas.repaint();
                sideCanvas.repaint();
            }
            eqDisplay.sync();
            updateHint();
        }

        void lookChanged() override   { applyAppLook(); refresh(); }

    private:
        static constexpr int panelX = 668, bottomH = 58;

        //--- Farben der Faderhaus-Apps (Audio Splitter, Vocal Chain): Graphit und Silber, flach, ohne Farbakzent ---
        /** Hauptfarbe wie in den Apps: hell auf Graphit, Tinte auf Weiß. */
        static pro::Accent appAccent()   { return { Colour (0xffe6e8eb), Colour (0xff25282c), Colour (0xff25282c) }; }

        static const pro::Tokens& appTokens (bool dark)
        {
            static const pro::Tokens d = []
            {
                auto t = pro::Tokens::get (true);
                const Colour kappe (0xffe6e8eb);
                t.bgTop = t.bgBottom = t.glowBase = Colour (0xff1c1d1f);
                t.text = kappe;                        t.muted = Colour (0xffabaeb4);          t.faint = Colour (0xff9c9fa5);
                t.line = kappe.withAlpha (0.08f);      t.line2 = kappe.withAlpha (0.13f);
                t.ctrl = kappe.withAlpha (0.08f);      t.ctrlHi = kappe.withAlpha (0.12f);     t.track = kappe.withAlpha (0.10f);
                t.ink = Colour (0xff232528);           t.panel = Colour (0xff27292c);          t.chipBg = Colour (0xff27292c);
                t.footBg = Colours::transparentBlack;
                return t;
            }();
            static const pro::Tokens l = []
            {
                auto t = pro::Tokens::get (false);
                const Colour tinte (0xff25282c);
                t.bgTop = t.bgBottom = t.glowBase = Colours::white;
                t.text = tinte;                        t.muted = Colour (0xff606369);          t.faint = Colour (0xff6b6e74);
                t.line = tinte.withAlpha (0.09f);      t.line2 = tinte.withAlpha (0.14f);
                t.ctrl = tinte.withAlpha (0.065f);     t.ctrlHi = tinte.withAlpha (0.10f);     t.track = tinte.withAlpha (0.10f);
                t.ink = Colours::white;                t.panel = Colour (0xfff5f6f7);          t.chipBg = Colours::white;
                t.footBg = Colours::transparentBlack;
                return t;
            }();
            return dark ? d : l;
        }

        /** Tokens des Fensters und des Inhalts auf die App-Farben stellen (das Kit setzt sie bei jedem Wechsel neu). */
        void applyAppLook()
        {
            bool swapped = false;
            for (auto* comp = &content(); comp != nullptr; comp = comp->getParentComponent())
                if (auto* h = dynamic_cast<pro::LookHolder*> (comp))
                    if (h->look.t != &appTokens (h->look.dark))
                    {
                        h->look.t = &appTokens (h->look.dark);
                        swapped = true;
                    }
            if (swapped && content().getParentComponent() != nullptr)
                content().getParentComponent()->repaint();
        }
        inline static const Identifier panelProperty { "fhSidePanelOpen" };

        static String degrees (float v)
        {
            const int d = roundToInt (v);
            return pro::fmt::realMinus ((d > 0 ? "+" : "") + String (d)) + String::fromUTF8 ("°");
        }

        static constexpr int numPages = 4;   // Raum, Hall, EQ, Instanzen

        std::vector<Component*> pageControls (int page)
        {
            if (page == 0)
                return { &summary, &gScene, &gallery, &gMaterial, &materials, &furnish, &special, &places };
            if (page == 1)
                return { &gInput, &dereverb, &gTime, &predelay, &presyncField, &lows, &highs, &gSpace, &tailWidth, &modulation, &ducking };
            if (page == 2)
                return { &eqDisplay };
            return { &groupField, &listenerOnly, &status, &others };
        }

        void showPage (int page)
        {
            currentPage = page;
            for (int i = 0; i < numPages; ++i)
                for (auto* comp : pageControls (i))
                    comp->setVisible (panelOpen && i == page);
            boxPanel.setVisible (panelOpen);
            static const char* const titles[] = { "button.room", "button.reverb", "head.eq", "head.instances" };
            pageTitle.key = titles[page];
            pageTitle.setVisible (panelOpen);
            pageTitle.repaint();
            rail.selected = page;
            rail.selectionShown = panelOpen;
            rail.repaint();
        }

        void setPanelOpen (bool open)
        {
            panelOpen = open;
            processor.params.state.setProperty (panelProperty, open, nullptr);
            showPage (currentPage);
            layoutContent();
            grip.repaint();
        }

        void setPerspective (bool on)
        {
            perspective = on;
            mainCanvas.setView (on ? Canvas::View::perspective : Canvas::View::top);
            sideCanvas.setVisible (! on);    // in 3D geht die Höhe direkt
            viewPills.selected = on ? 1 : 0;
            viewPills.repaint();
            layoutContent();
        }

        //--- Popover ---------------------------------------------------------------------
        void openFacePopover (int face, Point<float> at, bool toLeft = false)
        {
            const char* id = face == Canvas::faceFloor ? "floor" : face == Canvas::faceCeiling ? "ceiling" : "wall";
            const char* title = face == Canvas::faceFloor ? "label.floor" : face == Canvas::faceCeiling ? "label.ceiling" : "label.walls";
            popover.close();
            auto& tiles = popover.add (std::make_unique<ChoiceTiles> (processor.params, id, ChoiceTiles::Kind::material, 4, 82.0f, 66.0f));
            const auto size = tiles.preferredSize();
            popover.open (title, size, toLeft ? at.translated ((float) -(size.x + 16 + 28 + 28), 0.0f) : at);
            tiles.setBounds (popover.panel.inner().getX(), popover.panel.inner().getY(), size.x, size.y);
            ProEditor* self = this;
            tiles.onPicked = [self]
            {
                // erst nach dem Klick schließen (die Kacheln gehören zum Popover)
                MessageManager::callAsync ([safe = Component::SafePointer<ProEditor> (self)]
                {
                    if (safe != nullptr)
                    {
                        safe->popover.close();
                        safe->refresh();
                    }
                });
            };
        }

        void openListenerPopover (Point<float> at)
        {
            popover.close();
            auto& tiles = popover.add (std::make_unique<ChoiceTiles> (processor.params, "mode", ChoiceTiles::Kind::mode, 3, 92.0f, 58.0f));
            auto& dir = popover.add (std::make_unique<ValueSlider> (processor.params, "lisdir"));
            auto& height = popover.add (std::make_unique<ValueSlider> (processor.params, "lisz"));
            dir.setCaptionKey ("label.direction");
            dir.setFormatter (degrees);
            height.setCaptionKey ("label.height");
            height.setFormatter ([] (float v) { return pro::fmt::number (v, 2) + " m"; });
            const auto ts = tiles.preferredSize();
            const int w = ts.x, half = (w - 16) / 2, h = ts.y + 14 + ValueSlider::height;
            popover.open ("head.listener", { w, h }, at);
            const auto in = popover.panel.inner();
            tiles.setBounds (in.getX(), in.getY(), ts.x, ts.y);
            dir.setBounds (in.getX(), in.getY() + ts.y + 14, half, ValueSlider::height);
            height.setBounds (in.getX() + w - half, in.getY() + ts.y + 14, half, ValueSlider::height);
        }

        void openSourcePopover (Point<float> at)
        {
            popover.close();
            auto& tiles = popover.add (std::make_unique<ChoiceTiles> (processor.params, "pattern", ChoiceTiles::Kind::pattern, 3, 92.0f, 58.0f));
            auto& dir = popover.add (std::make_unique<ValueSlider> (processor.params, "srcdir"));
            auto& height = popover.add (std::make_unique<ValueSlider> (processor.params, "srcz"));
            auto& name = popover.add (std::make_unique<NameRow> (host));
            dir.setCaptionKey ("label.direction");
            dir.setFormatter (degrees);
            height.setCaptionKey ("label.height");
            height.setFormatter ([] (float v) { return pro::fmt::number (v, 2) + " m"; });
            name.onColour = [this] { host.setSourceColour ((host.sourceColour() + 1) % RoomLink::numColours); refresh(); };
            name.updateLook();
            const auto ts = tiles.preferredSize();
            const int w = ts.x, half = (w - 16) / 2, kh = ValueSlider::height, h = ts.y + 14 + kh + 12 + 24;
            popover.open ("head.source", { w, h }, at);
            const auto in = popover.panel.inner();
            tiles.setBounds (in.getX(), in.getY(), ts.x, ts.y);
            dir.setBounds (in.getX(), in.getY() + ts.y + 14, half, kh);
            height.setBounds (in.getX() + w - half, in.getY() + ts.y + 14, half, kh);
            name.setBounds (in.getX(), in.getY() + ts.y + 14 + kh + 12, w, 24);
        }

        //--- Raum ------------------------------------------------------------------------
        /** Raumart gewählt: Größe, Form, Material und Einrichtung der Raumart übernehmen. Plätze bleiben. */
        void applyScene (int id)
        {
            if (id < 0 || id == roundToInt (processor.param ("scene")))
                return;
            const auto room = defaultRoom (id);
            for (int field : { fScene, fShape, fWidth, fDepth, fHeight, fWall, fFloor, fCeiling, fFurnish, fSpecial })
                r3dui::setParameter (processor, roomParamIds[field], room.v[field]);
            refresh();
        }

        void resetPlaces()
        {
            const auto& s = scene (roundToInt (processor.param ("scene")));
            r3dui::setParameter (processor, "lisx", s.lisX);
            r3dui::setParameter (processor, "lisy", s.lisY);
            r3dui::setParameter (processor, "lisz", s.lisZ);
            r3dui::setParameter (processor, "lisdir", s.lisDir);
            r3dui::setParameter (processor, "srcx", s.srcX);
            r3dui::setParameter (processor, "srcy", s.srcY);
            r3dui::setParameter (processor, "srcz", s.srcZ);
            r3dui::setParameter (processor, "srcdir", s.srcDir);
            refresh();
        }

        void rebuildModel()
        {
            Model m;
            for (int i = 0; i < numRoomFields; ++i)
                m.settings.room.v[i] = processor.param (roomParamIds[i]);
            m.settings.srcX = processor.param ("srcx");
            m.settings.srcY = processor.param ("srcy");
            m.settings.srcZ = processor.param ("srcz");
            m.settings.srcDirDeg = processor.param ("srcdir");
            m.settings.pattern = roundToInt (processor.param ("pattern"));
            m.scene = Reverb3DDsp::buildScene (m.settings);
            m.acoustics = computeAcoustics (m.settings.room, m.scene.items, m.scene.numItems);
            m.settings.decayMul = processor.param ("decaymul");
            m.settings.decayLowMul = processor.param ("dlowmul");
            m.settings.decayHighMul = processor.param ("dhighmul");
            m.acoustics.rt60 = Reverb3DDsp::effectiveRt60 (m.settings);      // mit dem Faktor "Länge"
            m.frozen = processor.param ("freeze") > 0.5f;
            m.group = roundToInt (processor.param ("group"));
            m.listenerOnly = processor.param ("master") > 0.5f;
            m.colour = host.sourceColour();
            m.rays = host.showRays();
            m.dark = look().dark;   // Profi-Linie: die Ansicht folgt Hell/Dunkel
            m.level = host.sourceLevel();
            m.name = host.sourceName();

            RoomLink::Source all[RoomLink::maxInstances];
            const int n = host.roomLink().list (all, RoomLink::maxInstances);
            for (int i = 0; i < n; ++i)
                if (! all[i].self)
                    m.others.push_back (all[i]);

            changed = ! m.sameAs (model);
            model = std::move (m);
        }

        void refresh()
        {
            rebuildModel();
            syncControls();
            mainCanvas.repaint();
            sideCanvas.repaint();
            updateHint();
        }

        /** Fuß: Maße · RT60 · Abstand, dazu der Hinweis zur Fläche unter der Maus. */
        void updateHint()
        {
            auto key = mainCanvas.faceHintKey();
            if (key.isEmpty())
                key = sideCanvas.faceHintKey();
            if (key.isEmpty() && eqDisplay.isVisible() && eqDisplay.isActive())
                key = "hint.eq";
            const auto hint = mainCanvas.readoutText() + "  " + String::charToString ((juce_wchar) 0x00b7) + "  "
                              + pb::tr (key.isNotEmpty() ? key : String (perspective ? "hint.navigate3d" : "hint.dragPlaces"));
            if (hint != lastHint)
            {
                lastHint = hint;
                setHintKey (hint);
            }
        }

        /** Was gerade gilt: inaktive Regler abgeblendet, Spezial-Regler der Raumart, Zusammenfassung, Status. */
        void syncControls()
        {
            predelay.setActive (processor.isControlActive ("predelay"));
            dereverb.setActive (processor.isControlActive ("dereverb"));
            const auto& room = model.settings.room;
            special.setCaptionKey (scene (room.sceneId()).specialName);

            // schreibgeschützte Zusammenfassung dessen, was im Raum direkt eingestellt wird
            const auto& geo = model.scene.geometry;
            String text = num (geo.W, 1) + times() + num (geo.D, 1);
            if (kindOf (model) == SceneKind::room)
                text << times() << num (geo.H, 1);
            text << " m  " << String::charToString ((juce_wchar) 0x00b7) << "  ";
            const auto matName = [this] (const char* id) { return pro::ParamRef (processor.params, id).text(); };
            text << matName ("wall") << " / " << matName ("floor");
            if (kindOf (model) == SceneKind::room)
                text << " / " << matName ("ceiling");
            summary.text = text;
            summary.strong = true;
            summary.repaint();
            materials.ceilingOn = kindOf (model) == SceneKind::room;
            materials.repaint();
            gallery.repaint();

            std::vector<InstanceList::Row> rows;
            for (const auto& o : model.others)
                rows.push_back ({ instanceColour (o.colour), String::fromUTF8 (o.name),
                                  o.group > 0 ? String::charToString ((juce_wchar) ('A' + o.group - 1)) : String() });
            others.rows = std::move (rows);
            others.repaint();

            int inGroup = 0;
            for (const auto& o : model.others)
                inGroup += model.group > 0 && o.group == model.group ? 1 : 0;
            const int found = (int) model.others.size();
            const auto letter = String::charToString ((juce_wchar) ('A' + model.group - 1));
            String full;
            if (model.others.empty())   full = pb::tr ("status.none");
            else if (model.group > 0)   full = pb::tr (inGroup == 1 ? "status.groupOne" : "status.groupMany", inGroup, letter);
            else                        full = pb::tr (found == 1 ? "status.foundOne" : "status.foundMany", found);
            if (! host.roomLink().isShared())
                full << " " << pb::tr ("status.notShared");
            auto shortStatus = model.others.empty() ? pb::tr ("status.short.none")
                             : model.group > 0      ? pb::tr (inGroup == 1 ? "status.short.groupOne" : "status.short.groupMany", inGroup, letter)
                                                    : pb::tr (found == 1 ? "status.short.foundOne" : "status.short.foundMany", found);
            if (! host.roomLink().isShared())
                shortStatus << " *";
            if (shortStatus != status.text)
            {
                status.text = shortStatus;
                status.setTooltip (full);
                status.repaint();
                groupField.setTooltip (full);
                listenerOnly.setTooltip (pb::tr ("tip.master") + "\n\n" + full);
            }
        }

        pb::Processor& processor;
        RoomViewHost& host;
        Model model;
        bool changed = true, perspective = true, panelOpen = true;
        int currentPage = 0;
        String lastHint;

        Canvas mainCanvas, sideCanvas;
        ChoicePills viewPills;
        NavRail rail;
        Hairline barLine;
        PageTitle pageTitle;
        Tag rays, freeze, mixLock;
        SwitchRow listenerOnly;
        CapsuleButton places;
        Grip grip;
        BoxPanel boxPanel;
        GroupLabel gScene, gMaterial, gInput, gTime, gSpace;
        SceneGallery gallery;
        MaterialSlots materials;
        TextLine summary, status;
        InstanceList others;
        SelectRow groupField, presyncField;
        ValueSlider furnish, special;
        ValueSlider dereverb, predelay, lows, highs, ducking, tailWidth, modulation;
        EqDisplay eqDisplay;
        ValueSlider length, srcDir, lisDir, early, late, mix, output;
        PopoverLayer popover;
    };
}

namespace r3dui
{
    AudioProcessorEditor* createEditor (pb::Processor& processor, RoomViewHost& host)
    {
        return new ProEditor (processor, host);
    }
}
