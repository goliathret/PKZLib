#pragma once

#include <string>
#include <unordered_set>
#include <vector>

#include "../BaseUtils/BUImage.h"
#include "../Package/PKPackage.h"
#include "ResourceHeader.h"

class RZModelPicture
{
public:
    enum class Fit
    {
        Fill,
        Whole,
    };

    struct View
    {
        float position[3] = {};
        float verticalFieldOfView = 0.7854f;
        float aspect = 16.f / 9.f;
        float distance = 35.f;
        float overscan = 1.03f;
    };

    struct Corner
    {
        float x = 0, y = 0, u = 0, v = 0;
    };
    struct Panel
    {
        Corner corners[4];
    };
    struct Layout
    {
        BUImage::Image texture;
        std::vector<Panel> panels;
    };

    struct Donor
    {
        const CMChunk* material = nullptr;
        std::string modelName;
    };

    struct Options
    {
        View view;
        Fit fit = Fit::Fill;
        float focus = 0.5f;
        size_t material = 0;
    };

    static View PhoneMenu();
    static View FlatBoard(const PKPackage& package, const CMChunkResourceHeader& model);
    static View DefaultView(const PKPackage& package, const CMChunkResourceHeader& model);

    static Layout BuildLayout(const BUImage::Image& picture, uint32_t width, uint32_t height, const View& view, Fit fit,
                         float focus = 0.5f);

    static std::vector<Donor> FindDonors(const PKPackage& package, const CMChunkResourceHeader& model, size_t material = 0);
    static std::unordered_set<uint32_t> FindReferences(const PKPackage& package,
                                                       const std::unordered_set<uint32_t>& crcs);
    static std::vector<CMChunkResourceHeader> FindUnusedTextures(const PKPackage& package);

    static void Apply(PKPackage& package, const CMChunkResourceHeader& model, const CMChunkResourceHeader& texture,
                      const BUImage::Image& picture, const Options& options);
};
