#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../BaseUtils/BUImage.h"

// Packs single pictures of buttons and keys into one sheet and writes down where each one is.
//
// The list, one entry per line:
//   sheet <width> <scale>           pixels, and how many of them one unit of a slot has
//   ink <top> <height> <width>      the part of a cell that the picture may fill, 0 to 1
//   slot <hex> <width> <height>     the size of a button in the font of the game
//   set <name>                      the cells that follow belong to this controller
//   cell <hex> <picture> [as=<hex>] as: as high as that slot, as wide as the picture needs
//   caps                            the keys follow, as high as slot 00
//   cap <name> <picture>
//   cluster <name> <up> <left> <down> <right>   four keys in one cell
// Pictures are paths without .png, below the folder of the art.
namespace pkztool
{
    struct ButtonSheet
    {
        BUImage::Image image;
        // `sheet w h`, `set name`, `cell slot x0 y0 x1 y1 [slot]`, `caps` and `cap name x0 y0 x1 y1`.
        std::vector<std::string> rows;
    };

    class ButtonSheetBuilder
    {
    public:
        explicit ButtonSheetBuilder(std::string artDir) : artDir_(std::move(artDir)) {}

        ButtonSheet Build(const std::string& listPath)
        {
            std::ifstream list(listPath);
            if (!list)
                throw std::runtime_error("cannot open " + listPath);
            std::string line;
            for (int number = 1; std::getline(list, line); ++number)
            {
                std::istringstream words(line.substr(0, line.find('#')));
                std::vector<std::string> t;
                for (std::string word; words >> word;)
                    t.push_back(word);
                if (t.empty())
                    continue;
                try
                {
                    Read(t);
                }
                catch (const std::exception& error)
                {
                    throw std::runtime_error(listPath + ":" + std::to_string(number) + ": " + error.what());
                }
            }
            return Finish();
        }

    private:
        static constexpr uint32_t kPad = 2;
        static constexpr double kWidest = 3.0; // times the height

        struct Placed
        {
            BUImage::Image image;
            uint32_t x, y;
        };

        static uint32_t Number(const std::string& text, int base = 10)
        {
            size_t end = 0;
            const unsigned long value = std::stoul(text, &end, base);
            if (end != text.size())
                throw std::runtime_error("not a number: " + text);
            return uint32_t(value);
        }

        static uint32_t Round(double value) { return uint32_t(std::max(1L, std::lround(value))); }

        void Read(const std::vector<std::string>& t)
        {
            if (t[0] == "sheet" && t.size() == 3)
            {
                width_ = Number(t[1]);
                scale_ = Number(t[2]);
            }
            else if (t[0] == "ink" && t.size() == 4)
            {
                inkTop_ = std::stod(t[1]);
                inkHeight_ = std::stod(t[2]);
                inkWidth_ = std::stod(t[3]);
            }
            else if (t[0] == "slot" && t.size() == 4)
                slots_[Number(t[1], 16)] = { Number(t[2]) * scale_, Number(t[3]) * scale_ };
            else if (t[0] == "set" && t.size() == 2)
                rows_.push_back("set " + t[1]);
            else if (t[0] == "caps" && t.size() == 1)
                rows_.push_back("caps");
            else if (t[0] == "cell" && (t.size() == 3 || (t.size() == 4 && t[3].rfind("as=", 0) == 0)))
            {
                const BUImage::Image art = Art(t[2]);
                auto [width, height] = Slot(Number(t[1], 16));
                std::string suffix;
                if (t.size() == 4)
                {
                    height = Slot(Number(t[3].substr(3), 16)).second;
                    width = WidthOf(art, height, height / 2.0);
                    suffix = " " + t[3].substr(3);
                }
                rows_.push_back("cell " + t[1] + Put(Cell(art, width, height)) + suffix);
            }
            else if (t[0] == "cap" && t.size() == 3)
            {
                const uint32_t key = Slot(0).second;
                const BUImage::Image art = Art(t[2]);
                rows_.push_back("cap " + t[1] + Put(Cell(art, WidthOf(art, key, key), key)));
            }
            else if (t[0] == "cluster" && t.size() == 6)
            {
                const uint32_t key = Slot(0).second;
                BUImage::Image four = BUImage::New(key * 3, key * 2);
                const uint32_t places[4][2] = { { key, 0 }, { 0, key }, { key, key }, { 2 * key, key } };
                for (int i = 0; i < 4; ++i)
                    BUImage::Paste(four, BUImage::Fit(Art(t[2 + i]), key, key), places[i][0], places[i][1]);
                rows_.push_back("cap " + t[1] + Put(Cell(four, key * 3 / 2, key)));
            }
            else
                throw std::runtime_error("not an entry of a button list");
        }

        std::pair<uint32_t, uint32_t> Slot(uint32_t slot) const
        {
            const auto found = slots_.find(slot);
            if (found == slots_.end())
                throw std::runtime_error("the slot has no size");
            return found->second;
        }

        BUImage::Image Art(const std::string& name) const
        {
            return BUImage::Trim(BUImage::Load(artDir_ + "/" + name + ".png"));
        }

        uint32_t WidthOf(const BUImage::Image& art, uint32_t height, double least) const
        {
            const double wanted = height * inkHeight_ * art.width / art.height / inkWidth_;
            return Round(std::min(kWidest * height, std::max(least, wanted)));
        }

        BUImage::Image Cell(const BUImage::Image& art, uint32_t width, uint32_t height) const
        {
            const BUImage::Image ink = BUImage::Fit(art, Round(width * inkWidth_), Round(height * inkHeight_));
            BUImage::Image cell = BUImage::New(width, height);
            BUImage::Paste(cell, ink, (width - ink.width) / 2, uint32_t(std::lround(height * inkTop_)));
            return cell;
        }

        // Rows from left to right, as high as their highest picture.
        std::string Put(BUImage::Image image)
        {
            const uint32_t w = image.width + 2 * kPad, h = image.height + 2 * kPad;
            if (w > width_)
                throw std::runtime_error("the picture is wider than the sheet");
            if (x_ + w > width_)
            {
                x_ = 0;
                y_ += rowHeight_;
                rowHeight_ = 0;
            }
            const uint32_t x = x_ + kPad, y = y_ + kPad;
            char box[64];
            std::snprintf(box, sizeof(box), " %u %u %u %u", x, y, x + image.width, y + image.height);
            x_ += w;
            rowHeight_ = std::max(rowHeight_, h);
            placed_.push_back({ std::move(image), x, y });
            return box;
        }

        ButtonSheet Finish()
        {
            if (placed_.empty())
                throw std::runtime_error("the button list has no pictures");
            ButtonSheet sheet;
            sheet.image = BUImage::New(width_, (y_ + rowHeight_ + 3) & ~3u);
            for (const Placed& one : placed_)
                BUImage::Paste(sheet.image, one.image, one.x, one.y);
            sheet.rows.push_back("sheet " + std::to_string(sheet.image.width) + " " +
                                 std::to_string(sheet.image.height));
            sheet.rows.insert(sheet.rows.end(), rows_.begin(), rows_.end());
            return sheet;
        }

        const std::string artDir_;
        uint32_t width_ = 1024, scale_ = 1;
        double inkTop_ = 0.0, inkHeight_ = 1.0, inkWidth_ = 1.0;
        std::map<uint32_t, std::pair<uint32_t, uint32_t>> slots_;
        std::vector<std::string> rows_;
        std::vector<Placed> placed_;
        uint32_t x_ = 0, y_ = 0, rowHeight_ = 0;
    };
}
