#pragma once

#include <array>
#include <filesystem>
#include <string_view>

struct Wing
{
    float position;
    float span;
    float root;
    float tip;
    float sweep;
    float offset;
};

struct WingOutline
{
    Wing dimensions;
    float tipOffset;
    float macSpan;
    float macLeadingEdge;
    float macLength;
};

struct Design
{
    bool twin;
    WingOutline main;
    WingOutline horizontal;
    WingOutline vertical;
    float cgPercent;
    float horizontalVolume;
    float verticalVolume;
    float macCg;
    float estimatedCg;
    float fuselageLength;
    float mainArea;
    float horizontalArea;
    float verticalArea;
    float horizontalArm;
    float verticalArm;
    float horizontalTarget;
    float verticalTarget;
    float horizontalTargetArea;
    float verticalTargetArea;
};

struct DesignInput
{
    bool twin;
    std::array<Wing, 3> wings;
    float cgPercent;
    float horizontalTarget;
    float verticalTarget;
};

DesignInput defaultDesign();
DesignInput readDesign(const std::filesystem::path& path);
Design calculateDesign(const DesignInput& input);
Design loadDesign(const std::filesystem::path& path);
void saveDesign(const DesignInput& input, const std::filesystem::path& path);
void replaceFile(std::string_view content, const std::filesystem::path& path);

enum class DrawingFormat { svg, dxf };
void exportDrawing(const Design& design, const std::filesystem::path& path, DrawingFormat format);
