#pragma once

// FH Reverb 4D - Material-Texturen für Raumansicht und Material-Kacheln.
// Alles wird im Code erzeugt (keine Bilddateien): je Material ein kachelbares Quadrat mit 256 x 256 Punkten,
// das eine feste Kantenlänge in Metern abbildet, dazu die verkleinerten Stufen (Mip-Stufen) gegen Flimmern.
// Erzeugt wird erst beim ersten Gebrauch und dann behalten (je Material und Hell/Dunkel).

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include "Scene.h"

namespace r3dui::tex
{
    struct Texture
    {
        static constexpr int size = 256;

        float metres = 1.0f;                           // Kantenlänge der Kachel in Metern
        std::vector<std::vector<uint32_t>> mips;       // 0x00RRGGBB; Stufe 0 = size x size, dann je die Hälfte
        mutable std::vector<juce::Image> images;       // dieselben Stufen als Bild (für gekachelte Füllungen)

        int levels() const   { return (int) mips.size(); }

        const juce::Image& image (int level) const
        {
            level = juce::jlimit (0, levels() - 1, level);
            if (images.empty())
                images.resize (mips.size());
            auto& img = images[(size_t) level];
            if (img.isNull())
            {
                const int n = size >> level;
                img = juce::Image (juce::Image::RGB, n, n, false);
                juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
                const auto& m = mips[(size_t) level];
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x)
                    {
                        const uint32_t c = m[(size_t) (y * n + x)];
                        bd.setPixelColour (x, y, juce::Colour ((juce::uint8) (c >> 16), (juce::uint8) (c >> 8), (juce::uint8) c));
                    }
            }
            return img;
        }

        /** Farbe an der Stelle u, v (in Kacheln, beliebig groß - die Kachel wiederholt sich), zwischen zwei
            Stufen gemischt: lod 0 = volle Auflösung. Ergebnis 0..255 je Kanal. */
        void sample (float u, float v, float lod, float& r, float& g, float& b) const
        {
            const int l0 = juce::jlimit (0, levels() - 1, (int) lod);
            const int l1 = juce::jmin (levels() - 1, l0 + 1);
            const float f = juce::jlimit (0.0f, 1.0f, lod - (float) l0);
            float r0, g0, b0;
            bilinear (l0, u, v, r0, g0, b0);
            if (f < 0.02f || l1 == l0)
            {
                r = r0; g = g0; b = b0;
                return;
            }
            float r1, g1, b1;
            bilinear (l1, u, v, r1, g1, b1);
            r = r0 + (r1 - r0) * f;
            g = g0 + (g1 - g0) * f;
            b = b0 + (b1 - b0) * f;
        }

    private:
        void bilinear (int level, float u, float v, float& r, float& g, float& b) const
        {
            const int n = size >> level, mask = n - 1;
            const float x = u * (float) n - 0.5f, y = v * (float) n - 0.5f;
            const float fx0 = std::floor (x), fy0 = std::floor (y);
            const float fx = x - fx0, fy = y - fy0;
            const int x0 = (int) fx0 & mask, y0 = (int) fy0 & mask, x1 = (x0 + 1) & mask, y1 = (y0 + 1) & mask;
            const uint32_t* m = mips[(size_t) level].data();
            const uint32_t c00 = m[y0 * n + x0], c10 = m[y0 * n + x1], c01 = m[y1 * n + x0], c11 = m[y1 * n + x1];
            const float w00 = (1.0f - fx) * (1.0f - fy), w10 = fx * (1.0f - fy), w01 = (1.0f - fx) * fy, w11 = fx * fy;
            r = w00 * (float) ((c00 >> 16) & 255) + w10 * (float) ((c10 >> 16) & 255) + w01 * (float) ((c01 >> 16) & 255) + w11 * (float) ((c11 >> 16) & 255);
            g = w00 * (float) ((c00 >> 8) & 255) + w10 * (float) ((c10 >> 8) & 255) + w01 * (float) ((c01 >> 8) & 255) + w11 * (float) ((c11 >> 8) & 255);
            b = w00 * (float) (c00 & 255) + w10 * (float) (c10 & 255) + w01 * (float) (c01 & 255) + w11 * (float) (c11 & 255);
        }
    };

    //==============================================================================
    namespace detail
    {
        constexpr float twoPi = 6.28318530718f;

        struct Rgb
        {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            Rgb operator* (float k) const   { return { r * k, g * k, b * k }; }
        };

        inline Rgb mix (Rgb a, Rgb b, float t)   { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }

        inline int wrap (int i, int n)
        {
            i %= n;
            return i < 0 ? i + n : i;
        }

        inline float hash (int x, int y, int seed)
        {
            uint32_t h = (uint32_t) x * 374761393u + (uint32_t) y * 668265263u + (uint32_t) seed * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return (float) (h & 0xffffffu) / 16777216.0f;
        }

        /** Weiches Rauschen auf einem Gitter, das sich nach px/py Gitterpunkten wiederholt (kachelbar). */
        inline float noise (float x, float y, int px, int py, int seed)
        {
            const float x0 = std::floor (x), y0 = std::floor (y);
            float fx = x - x0, fy = y - y0;
            fx = fx * fx * (3.0f - 2.0f * fx);
            fy = fy * fy * (3.0f - 2.0f * fy);
            const int ix = wrap ((int) x0, px), iy = wrap ((int) y0, py), jx = (ix + 1) % px, jy = (iy + 1) % py;
            const float a = hash (ix, iy, seed), b = hash (jx, iy, seed), c = hash (ix, jy, seed), d = hash (jx, jy, seed);
            return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
        }

        /** Mehrere Oktaven Rauschen, u/v in Kacheln (0..1), freq Gitterpunkte je Kachel. Ergebnis etwa 0..1. */
        inline float fbm (float u, float v, int freq, int octaves, int seed)
        {
            float sum = 0.0f, amp = 0.5f, norm = 0.0f;
            for (int o = 0; o < octaves; ++o)
            {
                sum += amp * noise (u * (float) freq, v * (float) freq, freq, freq, seed + o);
                norm += amp;
                amp *= 0.5f;
                freq *= 2;
            }
            return sum / norm;
        }

        inline float smooth (float a, float b, float x)
        {
            const float t = juce::jlimit (0.0f, 1.0f, (x - a) / (b - a));
            return t * t * (3.0f - 2.0f * t);
        }

        inline float frac (float x)   { return x - std::floor (x); }

        //--- die Materialien: u nach rechts, v nach oben (an Wänden die Höhe), je 0..1 über die Kachel ----------
        inline Rgb concrete (float u, float v, Rgb base, int px, int py)
        {
            float k = 0.84f + 0.30f * fbm (u, v, 3, 5, 11) + 0.05f * (hash (px, py, 3) - 0.5f);
            const float pore = noise (u * 70.0f, v * 70.0f, 70, 70, 17);
            if (pore > 0.80f)
                k *= 1.0f - 1.1f * (pore - 0.80f);
            // Schalungsfugen: senkrecht alle 2,4 m, waagerecht alle 1,2 m
            const float du = juce::jmin (u, 1.0f - u), dv = juce::jmin (juce::jmin (v, 1.0f - v), std::abs (v - 0.5f));
            const float j = juce::jmin (du, dv);
            k *= 0.80f + 0.20f * smooth (0.003f, 0.011f, j);
            // Ankerlöcher der Schalung
            for (float cu : { 0.25f, 0.75f })
                for (float cv : { 0.25f, 0.75f })
                {
                    const float d = std::hypot (u - cu, v - cv);
                    k *= 0.70f + 0.30f * smooth (0.008f, 0.013f, d);
                }
            return base * k;
        }

        inline Rgb brick (float u, float v, Rgb base)
        {
            // Läuferverband: 5 Steine (24 cm) x 16 Schichten (7,5 cm) auf 1,2 m, jede zweite Schicht um einen halben Stein versetzt
            constexpr int cols = 5, rows = 16;
            const float fy = v * (float) rows;
            const int row = wrap ((int) std::floor (fy), rows);
            const float fx = u * (float) cols + ((row & 1) != 0 ? 0.5f : 0.0f);
            const int bi = wrap ((int) std::floor (fx), cols);
            const float lx = frac (fx), ly = frac (fy);
            constexpr float mu = 0.05f, mv = 0.16f;       // Fuge als Anteil des Steins
            if (lx < mu || ly < mv)
            {
                const Rgb mortar { 0.74f, 0.72f, 0.68f };
                const float deep = juce::jmin (lx < mu ? std::abs (lx - 0.5f * mu) / (0.5f * mu) : 1.0f, ly < mv ? std::abs (ly - 0.5f * mv) / (0.5f * mv) : 1.0f);
                return mortar * ((0.86f + 0.16f * noise (u * 90.0f, v * 90.0f, 90, 90, 5)) * (0.90f + 0.10f * deep));
            }
            const float tone = 0.78f + 0.40f * hash (bi, row, 7), warm = hash (bi, row, 9) - 0.5f;
            Rgb c = base * tone;
            c.r *= 1.0f + 0.10f * warm;
            c.b *= 1.0f - 0.25f * warm;
            c = c * (0.86f + 0.28f * fbm (u, v, 24, 3, 13));
            const float d = juce::jmin ((lx - mu) * 0.24f, (1.0f - lx) * 0.24f, juce::jmin ((ly - mv) * 0.075f, (1.0f - ly) * 0.075f));
            return c * (0.78f + 0.22f * smooth (0.0f, 0.007f, d));
        }

        inline Rgb plaster (float u, float v, Rgb base, int px, int py)
        {
            const float k = 0.92f + 0.09f * fbm (u, v, 4, 4, 21) + 0.05f * (noise (u * 6.0f, v * 40.0f, 6, 40, 23) - 0.5f)
                            + 0.05f * (noise (u * 48.0f, v * 48.0f, 48, 48, 25) - 0.5f) + 0.025f * (hash (px, py, 27) - 0.5f);
            return base * k;
        }

        inline Rgb wood (float u, float v, Rgb base)
        {
            // Wandverkleidung: 8 senkrechte Bretter (15 cm) auf 1,2 m, Maserung entlang der Bretter
            constexpr int planks = 8;
            const float fx = u * (float) planks;
            const int plank = wrap ((int) std::floor (fx), planks);
            const float lx = frac (fx);
            const float tone = 0.84f + 0.30f * hash (plank, 0, 31);
            const float wobble = noise (lx * 2.0f + (float) plank * 3.0f, v * 4.0f, 4096, 4, 33);
            const float rings = std::sin ((lx * 5.0f + wobble * 3.0f) * twoPi);
            const float fine = noise (lx * 34.0f + (float) plank * 41.0f, v * 3.0f, 4096, 3, 35);
            float k = tone * (0.92f + 0.07f * rings + 0.12f * (fine - 0.5f));
            k *= 0.60f + 0.40f * smooth (0.0f, 0.045f, juce::jmin (lx, 1.0f - lx));
            return base * k;
        }

        inline Rgb parquet (float u, float v, Rgb base)
        {
            // Fischgrät aus Stäben 4 : 1 (32 x 8 cm): Zelle (i, j) gehört zu einem liegenden Stab, wenn
            // (i - j) mod 8 < 4, sonst zu einem stehenden. Das Muster wiederholt sich nach 8 Zellen.
            constexpr int n = 4, period = 2 * n;
            const float x = u * (float) period, y = v * (float) period;
            const int i = (int) std::floor (x), j = (int) std::floor (y);
            const float fx = x - (float) i, fy = y - (float) j;
            const int k = wrap (i - j, period);
            float along, across, end;
            int idX, idY;
            const bool lying = k < n;
            if (lying)
            {
                idX = wrap (i - k, period);
                idY = wrap (j, period);
                along = ((float) k + fx) / (float) n;
                across = fy;
                end = k == 0 ? fx : k == n - 1 ? 1.0f - fx : 1.0f;
            }
            else
            {
                const int step = period - 1 - k;      // 0 am unteren Ende des Stabs
                idX = wrap (i, period) + 16;
                idY = wrap (j - step, period);
                along = ((float) step + fy) / (float) n;
                across = fx;
                end = step == 0 ? fy : step == n - 1 ? 1.0f - fy : 1.0f;
            }
            const float tone = (lying ? 1.03f : 0.95f) * (0.84f + 0.30f * hash (idX, idY, 37));
            const float grain = noise (along * 3.0f + 5.0f * hash (idX, idY, 39), across * 9.0f + 7.0f * hash (idY, idX, 41), 4096, 4096, 43);
            float shade = tone * (0.93f + 0.14f * (grain - 0.5f));
            const float edge = juce::jmin (juce::jmin (across, 1.0f - across), end);
            shade *= 0.66f + 0.34f * smooth (0.0f, 0.07f, edge);
            return base * shade;
        }

        inline Rgb glass (float u, float v, Rgb base)
        {
            // Scheiben 1,2 m mit dunklem Rahmen, schräge Spiegelung
            const float d = juce::jmin (juce::jmin (u, 1.0f - u), juce::jmin (v, 1.0f - v));
            if (d < 0.026f)
                return Rgb { 0.30f, 0.34f, 0.38f } * (0.80f + 0.20f * smooth (0.0f, 0.008f, d) - 0.15f * smooth (0.018f, 0.026f, d));
            Rgb c = base * (0.86f + 0.14f * v + 0.04f * (fbm (u, v, 4, 2, 45) - 0.5f));
            const float s = frac (u + v);
            const float band = smooth (0.16f, 0.19f, s) * (1.0f - smooth (0.29f, 0.32f, s)) * 0.42f
                             + smooth (0.37f, 0.385f, s) * (1.0f - smooth (0.41f, 0.425f, s)) * 0.30f
                             + smooth (0.70f, 0.72f, s) * (1.0f - smooth (0.74f, 0.76f, s)) * 0.14f;
            return mix (c, { 1.0f, 1.0f, 1.0f }, band);
        }

        inline Rgb tiles (float u, float v, Rgb base)
        {
            // 4 x 4 Fliesen (30 cm) mit Fuge; Lichtkante oben und links, Schatten unten und rechts
            constexpr int count = 4;
            const float fx = u * (float) count, fy = v * (float) count;
            const int tx = wrap ((int) std::floor (fx), count), ty = wrap ((int) std::floor (fy), count);
            const float lx = frac (fx), ly = frac (fy);
            constexpr float grout = 0.032f;
            if (lx < grout || ly < grout)
                return Rgb { 0.56f, 0.58f, 0.60f } * (0.92f + 0.14f * noise (u * 80.0f, v * 80.0f, 80, 80, 47));
            float k = 0.94f + 0.08f * hash (tx, ty, 49) + 0.05f * (fbm (u, v, 8, 3, 51) - 0.5f);
            const float left = lx - grout, bottom = ly - grout, right = 1.0f - lx, top = 1.0f - ly;
            k *= 1.0f + 0.07f * (1.0f - smooth (0.0f, 0.06f, juce::jmin (left, top)));
            k *= 1.0f - 0.12f * (1.0f - smooth (0.0f, 0.06f, juce::jmin (right, bottom)));
            k *= 0.97f + 0.05f * smooth (0.2f, 0.9f, 0.5f * (lx + ly));
            return base * k;
        }

        inline Rgb carpet (float u, float v, Rgb base, int px, int py)
        {
            // Schlingenware: feine Faser, darunter ein grobes Flor-Muster, das auch klein noch zu sehen ist
            const float fibre = noise (u * 128.0f, v * 128.0f, 128, 128, 53), stroke = noise (u * 200.0f, v * 60.0f, 200, 60, 55);
            const float pile = noise (u * 24.0f, v * 24.0f, 24, 24, 57), low = fbm (u, v, 5, 3, 59);
            const float k = 0.80f + 0.20f * fibre + 0.14f * (stroke - 0.5f) + 0.10f * (hash (px, py, 61) - 0.5f)
                            + 0.16f * (pile - 0.5f) + 0.14f * (low - 0.5f);
            return base * k;
        }

        inline Rgb curtain (float u, float v, Rgb base, int px, int py)
        {
            // Falten: 6 je 1,2 m, unterschiedlich breit, leicht schwingend
            const float p = u * 6.0f + 0.22f * std::sin (twoPi * 2.0f * u + 1.0f) + 0.06f * std::sin (twoPi * v);
            const float s = 0.5f + 0.5f * std::sin (twoPi * p);
            const float k = 0.56f + 0.58f * std::pow (s, 1.5f) + 0.05f * (hash (px, py, 63) - 0.5f)
                            + 0.03f * std::sin (twoPi * 64.0f * v);
            return base * k;
        }

        inline Rgb foam (float u, float v, Rgb base, int px, int py)
        {
            // Pyramiden 10 cm: vier Flanken, Licht von links oben
            constexpr int count = 4;
            const float a = frac (u * (float) count) - 0.5f, b = frac (v * (float) count) - 0.5f;
            const float m = 2.0f * juce::jmax (std::abs (a), std::abs (b));       // 0 an der Spitze, 1 im Tal
            const float facet = std::abs (a) > std::abs (b) ? (a < 0.0f ? 1.25f : 0.80f) : (b > 0.0f ? 1.50f : 0.62f);
            float k = facet * (1.05f - 0.30f * m * m) * (0.93f + 0.14f * hash (px, py, 65));
            k *= 1.0f + 0.25f * (1.0f - smooth (0.0f, 0.14f, m));
            return base * k;
        }

        inline Rgb grass (float u, float v, Rgb base)
        {
            const float low = fbm (u, v, 4, 3, 67), blades = noise (u * 110.0f, v * 26.0f, 110, 26, 69), more = noise (u * 70.0f + 3.3f, v * 18.0f, 70, 18, 71);
            const float tufts = noise (u * 16.0f, v * 16.0f, 16, 16, 73);
            Rgb c = base * (0.70f + 0.30f * low + 0.30f * (blades - 0.5f) + 0.20f * (more - 0.5f) + 0.18f * (tufts - 0.5f));
            c.r *= 1.0f + 0.30f * (noise (u * 9.0f, v * 9.0f, 9, 9, 75) - 0.5f);
            return c;
        }

        inline float tileMetres (int material)
        {
            switch (material)
            {
                case r3d::matConcrete: return 2.4f;
                case r3d::matBrick:    return 1.2f;
                case r3d::matPlaster:  return 2.0f;
                case r3d::matWood:     return 1.2f;
                case r3d::matParquet:  return 0.64f;
                case r3d::matGlass:    return 1.2f;
                case r3d::matTiles:    return 1.2f;
                case r3d::matCarpet:   return 1.0f;
                case r3d::matCurtain:  return 1.2f;
                case r3d::matFoam:     return 0.4f;
                default:               return 1.0f;
            }
        }

        inline std::unique_ptr<Texture> build (int material, bool dark)
        {
            auto t = std::make_unique<Texture>();
            t->metres = tileMetres (material);
            constexpr int n = Texture::size;
            const juce::Colour bc (r3d::material (material).colour);
            const Rgb base { bc.getFloatRed(), bc.getFloatGreen(), bc.getFloatBlue() };
            // wie die Flächenfarbe bisher: im dunklen Theme gedämpft, damit Quelle und Hörer leuchten
            const Rgb towards = dark ? Rgb { 0.082f, 0.090f, 0.106f } : Rgb { 1.0f, 1.0f, 1.0f };
            const float amount = dark ? 0.42f : 0.12f;

            std::vector<uint32_t> top ((size_t) (n * n));
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x)
                {
                    const float u = ((float) x + 0.5f) / (float) n, v = ((float) y + 0.5f) / (float) n;
                    Rgb c;
                    switch (material)
                    {
                        case r3d::matConcrete: c = concrete (u, v, base, x, y); break;
                        case r3d::matBrick:    c = brick (u, v, base); break;
                        case r3d::matPlaster:  c = plaster (u, v, base, x, y); break;
                        case r3d::matWood:     c = wood (u, v, base); break;
                        case r3d::matParquet:  c = parquet (u, v, base); break;
                        case r3d::matGlass:    c = glass (u, v, base); break;
                        case r3d::matTiles:    c = tiles (u, v, base); break;
                        case r3d::matCarpet:   c = carpet (u, v, base, x, y); break;
                        case r3d::matCurtain:  c = curtain (u, v, base, x, y); break;
                        case r3d::matFoam:     c = foam (u, v, base, x, y); break;
                        default:               c = grass (u, v, base); break;
                    }
                    c = mix (c, towards, amount);
                    const auto byte = [] (float f) { return (uint32_t) juce::jlimit (0, 255, juce::roundToInt (f * 255.0f)); };
                    top[(size_t) (y * n + x)] = (byte (c.r) << 16) | (byte (c.g) << 8) | byte (c.b);
                }
            t->mips.push_back (std::move (top));

            for (int size = n / 2; size >= 2; size /= 2)
            {
                const auto& src = t->mips.back();
                std::vector<uint32_t> next ((size_t) (size * size));
                for (int y = 0; y < size; ++y)
                    for (int x = 0; x < size; ++x)
                    {
                        uint32_t r = 0, g = 0, b = 0;
                        for (int k = 0; k < 4; ++k)
                        {
                            const uint32_t c = src[(size_t) ((2 * y + (k >> 1)) * 2 * size + 2 * x + (k & 1))];
                            r += (c >> 16) & 255;
                            g += (c >> 8) & 255;
                            b += c & 255;
                        }
                        next[(size_t) (y * size + x)] = (((r + 2) >> 2) << 16) | (((g + 2) >> 2) << 8) | ((b + 2) >> 2);
                    }
                t->mips.push_back (std::move (next));
            }
            return t;
        }
    }

    /** Textur eines Materials (nur im Message-Thread benutzen). */
    inline const Texture& get (int material, bool dark)
    {
        static std::array<std::unique_ptr<Texture>, (size_t) r3d::numMaterials * 2> cache;
        material = juce::jlimit (0, (int) r3d::numMaterials - 1, material);
        auto& slot = cache[(size_t) (material * 2 + (dark ? 1 : 0))];
        if (slot == nullptr)
            slot = detail::build (material, dark);
        return *slot;
    }

    /** Füllt mit der gekachelten Textur: pxPerMetre Bildpunkte je Meter, origin = Weltpunkt (0, 0) auf dem Schirm,
        v zeigt nach oben. physicalScale: Gerätepunkte je Bildpunkt (wählt die passende Stufe). */
    inline void setFill (juce::Graphics& g, int material, bool dark, float pxPerMetre, juce::Point<float> origin, float physicalScale = 1.0f)
    {
        const auto& t = get (material, dark);
        const float texelsPerPixel = ((float) Texture::size / t.metres) / juce::jmax (1.0e-3f, pxPerMetre * physicalScale);
        const int level = juce::jlimit (0, t.levels() - 3, juce::roundToInt (std::log2 (juce::jmax (1.0f, texelsPerPixel))));
        const float k = t.metres * pxPerMetre / (float) (Texture::size >> level);
        g.setFillType (juce::FillType (t.image (level), juce::AffineTransform::scale (k, -k).translated (origin.x, origin.y)));
    }
}
