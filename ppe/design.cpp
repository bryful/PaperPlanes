#define NOMINMAX
#include <windows.h>
#include <objbase.h>

#include "design_json.h"

#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <stdexcept>
#include <string>

namespace
{
    using winrt::Windows::Data::Json::JsonObject;
    using winrt::Windows::Data::Json::JsonValue;

    struct WingGeometry
    {
        float area;
        float tipOffset;
        float macSpan;
        float macLeadingEdge;
        float macLength;
        float aerodynamicCenter;
    };

    float readNumber(const JsonObject& object, const wchar_t* key)
    {
        const double value = object.GetNamedNumber(key);
        if (!std::isfinite(value) || std::abs(value) > 1e12)
        {
            throw std::runtime_error("Number is outside the supported range.");
        }
        return static_cast<float>(value);
    }

    Wing readWing(const JsonObject& object)
    {
        return {
            readNumber(object, L"PosY"),
            std::max(5.0f, readNumber(object, L"Span")),
            std::max(5.0f, readNumber(object, L"Root")),
            std::max(5.0f, readNumber(object, L"Tip")),
            std::clamp(readNumber(object, L"Swept"), -60.0f, 60.0f),
            static_cast<float>(object.GetNamedNumber(L"PosX", 0))
        };
    }

    WingGeometry geometry(const Wing& wing)
    {
        const auto angle = static_cast<double>(wing.sweep) * std::numbers::pi / 180.0;
        const auto tipOffset = static_cast<float>(wing.span * std::tan(angle));

        // Spanwise fraction at the intersection used by PP's trapezoid MAC construction.
        const float fraction = (wing.root + 2.0f * wing.tip) / (3.0f * (wing.root + wing.tip));
        const float leadingEdge = fraction * tipOffset;
        const float trailingEdge = wing.root + fraction * (tipOffset + wing.tip - wing.root);
        const float macLength = trailingEdge - leadingEdge;
        const float macLeadingEdge = wing.position + leadingEdge;

        return {
            (wing.root + wing.tip) * wing.span / 2.0f,
            tipOffset,
            wing.span * fraction,
            macLeadingEdge,
            macLength,
            macLeadingEdge + macLength * 0.25f
        };
    }

    JsonObject writeWing(const Wing& wing)
    {
        JsonObject object;
        object.Insert(L"PosY", JsonValue::CreateNumberValue(wing.position));
        object.Insert(L"PosX", JsonValue::CreateNumberValue(wing.offset));
        object.Insert(L"Span", JsonValue::CreateNumberValue(wing.span));
        object.Insert(L"Root", JsonValue::CreateNumberValue(wing.root));
        object.Insert(L"Tip", JsonValue::CreateNumberValue(wing.tip));
        object.Insert(L"Swept", JsonValue::CreateNumberValue(wing.sweep));
        return object;
    }

    // PP truncates displayed values toward zero at two decimal places.
    float truncateToHundredths(float value)
    {
        const float truncated = std::trunc(value * 100.0f) / 100.0f;
        return truncated == 0.0f ? 0.0f : truncated;
    }

    // 1.05のように既に小数2桁の値は、floatの誤差で0.01減らないようそのまま使う。
    float normalizeSavedValue(float value)
    {
        return std::round(value * 100.0f) / 100.0f == value ? value : truncateToHundredths(value);
    }
}

Design calculateDesign(const DesignInput& input)
{
    const bool twin = input.twin;
    const auto& main = input.wings[0];
    const auto& horizontal = input.wings[1];
    Wing vertical = input.wings[2];
    const float cgPercent = input.cgPercent;

    const WingGeometry mainGeometry = geometry(main);
    const WingGeometry horizontalGeometry = geometry(horizontal);
    vertical.offset = twin ? horizontal.span : 0.0f;
    if (twin)
    {
        vertical.position = std::max(0.0f, horizontal.position + horizontalGeometry.tipOffset);
        vertical.root = std::max(10.0f, horizontal.tip);
    }
    const WingGeometry verticalGeometry = geometry(vertical);

    const float mainArea = mainGeometry.area * 2.0f;
    const float horizontalArea = horizontalGeometry.area * 2.0f;
    const float verticalArea = verticalGeometry.area * (twin ? 2.0f : 1.0f);
    const float horizontalArm = horizontalGeometry.aerodynamicCenter - mainGeometry.aerodynamicCenter;
    const float verticalArm = verticalGeometry.aerodynamicCenter - mainGeometry.aerodynamicCenter;
    const float horizontalVolume = horizontalArea * truncateToHundredths(horizontalArm)
        / (mainArea * mainGeometry.macLength);
    const float verticalVolume = verticalArea * truncateToHundredths(verticalArm)
        / (mainArea * main.span * 2.0f);
    const float macCg = mainGeometry.macLeadingEdge + mainGeometry.macLength * cgPercent / 100.0f;
    const float estimatedCg = mainGeometry.aerodynamicCenter
        + horizontalArm * horizontalArea / (mainArea + horizontalArea) - horizontalArm * 0.1f;

    const float fuselageLength = std::max(horizontal.position + horizontal.root,
        twin ? 0.0f : vertical.position + vertical.root);
    const float horizontalTarget = input.horizontalTarget;
    const float verticalTarget = input.verticalTarget;
    const float horizontalDistance = truncateToHundredths(horizontalArm);
    const float verticalDistance = truncateToHundredths(verticalArm);
    return {
        twin,
        {main, mainGeometry.tipOffset, mainGeometry.macSpan, mainGeometry.macLeadingEdge, mainGeometry.macLength},
        {horizontal, horizontalGeometry.tipOffset, horizontalGeometry.macSpan,
            horizontalGeometry.macLeadingEdge, horizontalGeometry.macLength},
        {vertical, verticalGeometry.tipOffset, verticalGeometry.macSpan,
            verticalGeometry.macLeadingEdge, verticalGeometry.macLength},
        cgPercent,
        truncateToHundredths(horizontalVolume),
        truncateToHundredths(verticalVolume),
        truncateToHundredths(macCg),
        truncateToHundredths(estimatedCg),
        truncateToHundredths(fuselageLength),
        mainArea,
        horizontalArea,
        verticalArea,
        horizontalDistance,
        verticalDistance,
        horizontalTarget,
        verticalTarget,
        horizontalDistance > 0
            ? truncateToHundredths(horizontalTarget * mainArea * mainGeometry.macLength / horizontalDistance) : 0,
        verticalDistance > 0
            ? truncateToHundredths(verticalTarget * mainArea * (main.span * 2) / verticalDistance) : 0
    };
}

DesignInput defaultDesign()
{
    return {
        true,
        {{{50.0f, 85.0f, 28.0f, 16.0f, 8.0f, 0.0f},
          {160.0f, 28.7f, 19.0f, 14.284f, 13.0f, 0.0f},
          {166.63f, 14.0f, 14.284f, 6.0f, 40.0f, 28.7f}}},
        85.0f, 1.2f, 0.05f
    };
}

JsonObject readJsonFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        throw std::runtime_error("Cannot open the input file.");
    }
    std::string json{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    if (json.starts_with("\xEF\xBB\xBF"))
    {
        json.erase(0, 3);
    }
    return JsonObject::Parse(winrt::to_hstring(json));
}

DesignInput decodeDesign(const JsonObject& design)
{
    const double mode = design.GetNamedNumber(L"TailMode");
    if (mode != 0 && mode != 1)
    {
        throw std::runtime_error("TailMode must be 0 (normal) or 1 (twin).");
    }
    const float savedCg = readNumber(design, L"CG");
    return {
        mode == 1,
        {readWing(design.GetNamedObject(L"Main")), readWing(design.GetNamedObject(L"HTail")),
            readWing(design.GetNamedObject(L"VTail"))},
        savedCg >= 0 ? savedCg : 85.0f,
        std::max(0.0f, static_cast<float>(design.GetNamedNumber(L"HTailVRT", 1.2))),
        std::max(0.0f, static_cast<float>(design.GetNamedNumber(L"VTailVRT", 0.05)))
    };
}

DesignInput readDesign(const std::filesystem::path& path)
{
    auto input = decodeDesign(readJsonFile(path));
    input.cgPercent = normalizeSavedValue(input.cgPercent);
    input.horizontalTarget = normalizeSavedValue(input.horizontalTarget);
    input.verticalTarget = normalizeSavedValue(input.verticalTarget);
    return input;
}

Design loadDesign(const std::filesystem::path& path)
{
    return calculateDesign(readDesign(path));
}

JsonObject encodeDesign(const DesignInput& input)
{
    JsonObject object;
    object.Insert(L"TailMode", JsonValue::CreateNumberValue(input.twin ? 1 : 0));
    object.Insert(L"HTailVRT", JsonValue::CreateNumberValue(input.horizontalTarget));
    object.Insert(L"VTailVRT", JsonValue::CreateNumberValue(input.verticalTarget));
    object.Insert(L"CG", JsonValue::CreateNumberValue(input.cgPercent));
    object.Insert(L"Main", writeWing(input.wings[0]));
    object.Insert(L"HTail", writeWing(input.wings[1]));
    object.Insert(L"VTail", writeWing(input.wings[2]));
    return object;
}

// 書き込みに失敗しても元のファイルを壊さないよう、一時ファイルから置き換える。
void replaceFile(std::string_view content, const std::filesystem::path& path)
{
    const auto destination = std::filesystem::absolute(path);
    GUID id{};
    winrt::check_hresult(CoCreateGuid(&id));
    wchar_t name[39]{};
    if (!StringFromGUID2(id, name, ARRAYSIZE(name)))
    {
        throw std::runtime_error("Cannot create a temporary file name.");
    }
    const auto temporary = destination.parent_path() / (std::wstring{name} + L".tmp");

    try
    {
        std::ofstream output(temporary, std::ios::binary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.close();
        winrt::check_bool(MoveFileExW(temporary.c_str(), destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
    }
    catch (...)
    {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw;
    }
}

void writeJsonFile(const JsonObject& object, const std::filesystem::path& path)
{
    replaceFile(winrt::to_string(object.Stringify()), path);
}

void saveDesign(const DesignInput& input, const std::filesystem::path& path)
{
    auto saved = input;
    saved.wings[2] = calculateDesign(input).vertical.dimensions;
    writeJsonFile(encodeDesign(saved), path);
}
