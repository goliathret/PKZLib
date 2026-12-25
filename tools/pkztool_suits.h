#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../BaseUtils/BUImage.h"

// Maps for redrawn suits of Edge of Time. Their art has no shine that fits the light of the game, so it is learned
// from the original maps: which colour shines how much.
namespace pkztool
{
    class SuitShine
    {
    public:
        // Learns from one original suit. All of them come before Finish.
        void Learn(const BUImage::Image& diffuse, const BUImage::Image& specular)
        {
            if (diffuse.width != specular.width || diffuse.height != specular.height)
                throw std::runtime_error("the original maps of a suit differ in size");
            for (size_t i = 0; i < diffuse.rgba.size(); i += 4)
            {
                const size_t bin = Bin(&diffuse.rgba[i]);
                total_[bin] += specular.rgba[i];
                ++count_[bin];
            }
        }

        // Colours that no original suit has shine like the nearest one that is there.
        void Finish()
        {
            std::vector<int> filled;
            for (int bin = 0; bin < kBins; ++bin)
                if (count_[bin])
                {
                    table_[bin] = float(total_[bin] / count_[bin]);
                    filled.push_back(bin);
                }
            if (filled.empty())
                throw std::runtime_error("there is no original suit to learn the shine from");
            for (int bin = 0; bin < kBins; ++bin)
            {
                if (count_[bin])
                    continue;
                int best = filled.front(), least = INT32_MAX;
                for (const int other : filled)
                {
                    const int r = (bin >> 10) - (other >> 10);
                    const int g = ((bin >> 5) & 31) - ((other >> 5) & 31);
                    const int b = (bin & 31) - (other & 31);
                    const int distance = r * r + g * g + b * b;
                    if (distance < least)
                    {
                        least = distance;
                        best = other;
                    }
                }
                table_[bin] = table_[best];
            }
        }

        // The shine of redrawn art. Webbing, lenses and skin get the strength that they have on the original.
        BUImage::Image Make(const BUImage::Image& diffuse, const BUImage::Image& oldDiffuse,
                            const BUImage::Image& oldSpecular) const
        {
            const double web = MeanOf(oldDiffuse, oldSpecular, [](const Kind& k) { return k.web; });
            const double inside = MeanOf(oldDiffuse, oldSpecular, [](const Kind& k) { return k.inside; });

            const size_t count = diffuse.rgba.size() / 4;
            std::vector<Kind> kinds(count);
            std::vector<float> shine(count);
            Sum webSum, insideSum, skinSum;
            for (size_t i = 0; i < count; ++i)
            {
                const Kind kind = kinds[i] = KindOf(&diffuse.rgba[i * 4]);
                shine[i] = kind.lens ? float(kind.light) : table_[Bin(&diffuse.rgba[i * 4])];
                if (kind.web)
                    webSum.Add(shine[i]);
                if (kind.inside)
                    insideSum.Add(shine[i]);
                if (kind.skin)
                    skinSum.Add(shine[i]);
            }
            const float webGain = float(webSum.GainTo(web)), lensGain = float(insideSum.GainTo(inside));
            const float skinGain = skinSum.count > kLeastSkin ? float(skinSum.GainTo(kSkinShine)) : 1.0f;
            BUImage::Image out = BUImage::New(diffuse.width, diffuse.height);
            for (size_t i = 0; i < count; ++i)
            {
                const Kind& kind = kinds[i];
                const float gain = kind.lens ? lensGain : kind.web ? webGain : kind.skin ? skinGain : 1.0f;
                const uint8_t value = uint8_t(std::clamp(std::lround(shine[i] * gain), 0L, 255L));
                uint8_t* p = &out.rgba[i * 4];
                p[0] = p[1] = p[2] = value;
                p[3] = 255;
            }
            return out;
        }

    private:
        static constexpr int kBins = 32 * 32 * 32;
        static constexpr double kSkinShine = 104.0;
        static constexpr size_t kLeastSkin = 1000;

        struct Kind
        {
            int light = 0;
            bool lens = false, inside = false, web = false, skin = false;
        };

        struct Sum
        {
            double total = 0;
            size_t count = 0;

            void Add(double value)
            {
                total += value;
                ++count;
            }
            double Mean() const { return count ? total / double(count) : 0.0; }
            double GainTo(double wanted) const { return Mean() > 0.0 ? wanted / Mean() : 1.0; }
        };

        static size_t Bin(const uint8_t* p)
        {
            return (size_t(p[0] >> 3) << 10) | (size_t(p[1] >> 3) << 5) | size_t(p[2] >> 3);
        }

        static Kind KindOf(const uint8_t* p)
        {
            const int r = p[0], g = p[1], b = p[2];
            const int spread = std::max({ r, g, b }) - std::min({ r, g, b });
            Kind kind;
            kind.light = (r * 3 + g * 6 + b) / 10;
            kind.lens = spread < 45 && kind.light > 95;
            kind.inside = kind.lens && kind.light > 150;
            kind.web = spread < 40 && kind.light < 45;
            kind.skin = !kind.lens && r > 120 && r - b > 25 && r - b < 110 && g > 70 && b > 60 && std::abs(g - b) < 40;
            return kind;
        }

        template <typename Wanted>
        static double MeanOf(const BUImage::Image& diffuse, const BUImage::Image& specular, Wanted wanted)
        {
            Sum sum;
            for (size_t i = 0; i < diffuse.rgba.size(); i += 4)
                if (wanted(KindOf(&diffuse.rgba[i])))
                    sum.Add(specular.rgba[i]);
            return sum.Mean();
        }

        std::vector<double> total_ = std::vector<double>(kBins);
        std::vector<uint32_t> count_ = std::vector<uint32_t>(kBins);
        std::vector<float> table_ = std::vector<float>(kBins);
    };

    // The ear of the original Amazing suit, which the redrawn art leaves out. It is found on the original map and
    // copied from there into all maps.
    class SuitEar
    {
    public:
        explicit SuitEar(const BUImage::Image& diffuse) : box_(BoxOf(diffuse))
        {
            const uint32_t w = box_[2], h = box_[3];
            const BUImage::Image part = BUImage::Crop(diffuse, box_[0], box_[1], w, h);
            std::vector<uint8_t> open(size_t(w) * h), red(open.size()), blue(open.size());
            std::vector<uint32_t> xs, ys;
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                {
                    const size_t i = size_t(y) * w + x;
                    const int r = part.rgba[i * 4], g = part.rgba[i * 4 + 1], b = part.rgba[i * 4 + 2];
                    blue[i] = b > r;
                    red[i] = g < 0.45 * r;
                    open[i] = !red[i] && !blue[i];
                    if (r > 170 && g > 110 && b > 100)
                    {
                        xs.push_back(x);
                        ys.push_back(y);
                    }
                }
            if (xs.empty())
                throw std::runtime_error("there is no ear on the original suit");
            std::vector<uint8_t> island = Flood(open, w, h, { { Median(xs), Median(ys) } });

            // Holes inside belong to it, so it is everything that the border does not reach.
            std::vector<uint8_t> outside(island.size());
            for (size_t i = 0; i < island.size(); ++i)
                outside[i] = !island[i];
            std::vector<std::pair<uint32_t, uint32_t>> edge;
            for (uint32_t y = 0; y < h; ++y)
            {
                edge.push_back({ 0, y });
                edge.push_back({ w - 1, y });
            }
            for (uint32_t x = 0; x < w; ++x)
            {
                edge.push_back({ x, 0 });
                edge.push_back({ x, h - 1 });
            }
            outside = Flood(outside, w, h, edge);
            for (size_t i = 0; i < island.size(); ++i)
                island[i] = !outside[i];

            std::vector<uint8_t> grown = island;
            for (int ring = 0; ring < kRing; ++ring)
            {
                std::vector<uint8_t> next = grown;
                for (uint32_t y = 0; y < h; ++y)
                    for (uint32_t x = 0; x < w; ++x)
                    {
                        const size_t i = size_t(y) * w + x;
                        if ((y && grown[i - w]) || (y + 1 < h && grown[i + w]) || (x && grown[i - 1]) ||
                            (x + 1 < w && grown[i + 1]))
                            next[i] = 1;
                    }
                grown = std::move(next);
            }
            mask_.resize(grown.size());
            for (size_t i = 0; i < grown.size(); ++i)
                mask_[i] = grown[i] && (island[i] || red[i]) && !blue[i];
        }

        void Carry(BUImage::Image& target, const BUImage::Image& original) const
        {
            const auto to = BoxOf(target), from = BoxOf(original);
            const BUImage::Image patch = BUImage::Resize(BUImage::Crop(original, from[0], from[1], from[2], from[3]),
                                                         to[2], to[3], BUImage::Alpha::Data);
            for (uint32_t y = 0; y < to[3]; ++y)
                for (uint32_t x = 0; x < to[2]; ++x)
                {
                    const size_t place = size_t(y * box_[3] / to[3]) * box_[2] + x * box_[2] / to[2];
                    if (mask_[place])
                        std::copy_n(&patch.rgba[(size_t(y) * to[2] + x) * 4], 4,
                                    &target.rgba[(size_t(to[1] + y) * target.width + to[0] + x) * 4]);
                }
        }

    private:
        static constexpr int kRing = 4;

        // Left, top, width and height of the part of the map that has the ear.
        static std::array<uint32_t, 4> BoxOf(const BUImage::Image& image)
        {
            const uint32_t x0 = uint32_t(0.80 * image.width), y0 = uint32_t(0.17 * image.height);
            return { x0, y0, image.width - x0, uint32_t(0.31 * image.height) - y0 };
        }

        static uint32_t Median(std::vector<uint32_t> values)
        {
            const auto middle = values.begin() + std::ptrdiff_t(values.size() / 2);
            std::nth_element(values.begin(), middle, values.end());
            return *middle;
        }

        static std::vector<uint8_t> Flood(const std::vector<uint8_t>& open, uint32_t w, uint32_t h,
                                          std::vector<std::pair<uint32_t, uint32_t>> todo)
        {
            std::vector<uint8_t> out(open.size());
            while (!todo.empty())
            {
                const auto [x, y] = todo.back();
                todo.pop_back();
                const size_t i = size_t(y) * w + x;
                if (!open[i] || out[i])
                    continue;
                out[i] = 1;
                if (x)
                    todo.push_back({ x - 1, y });
                if (x + 1 < w)
                    todo.push_back({ x + 1, y });
                if (y)
                    todo.push_back({ x, y - 1 });
                if (y + 1 < h)
                    todo.push_back({ x, y + 1 });
            }
            return out;
        }

        std::array<uint32_t, 4> box_;
        std::vector<uint8_t> mask_;
    };

    // Dims the original shine where the redrawn 2099 suit is red. Its emblem is brighter than the old one.
    inline BUImage::Image DimRed(const BUImage::Image& specular, const BUImage::Image& diffuse, float gain)
    {
        BUImage::Image out = specular;
        const BUImage::Image colour = BUImage::Resize(diffuse, out.width, out.height, BUImage::Alpha::Data);
        for (size_t i = 0; i < out.rgba.size(); i += 4)
        {
            const int r = colour.rgba[i], g = colour.rgba[i + 1], b = colour.rgba[i + 2];
            const bool isRed = r > b + 25 && r > 40 && g < 90;
            const uint8_t value = isRed ? uint8_t(std::lround(out.rgba[i] * gain)) : out.rgba[i];
            out.rgba[i] = out.rgba[i + 1] = out.rgba[i + 2] = value;
            out.rgba[i + 3] = 255;
        }
        return out;
    }
}
