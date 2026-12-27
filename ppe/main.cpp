#define NOMINMAX
#include <windows.h>

#include "design.h"

#include <winrt/base.h>

#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace
{
    struct Options
    {
        std::filesystem::path input;
        std::filesystem::path svg;
        std::filesystem::path dxf;
        bool json{};
    };

    std::optional<Options> parseOptions(int argc, wchar_t* argv[])
    {
        Options options;
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view argument{argv[i]};
            if (argument == L"--json")
            {
                options.json = true;
            }
            else if (argument == L"--svg" || argument == L"--dxf")
            {
                auto& output = argument == L"--svg" ? options.svg : options.dxf;
                if (!output.empty() || ++i >= argc) return std::nullopt;
                const std::wstring_view value{argv[i]};
                if (value.empty() || value.starts_with(L"--")) return std::nullopt;
                output = value;
            }
            else
            {
                if (argument.empty() || argument.starts_with(L"--") || !options.input.empty()) return std::nullopt;
                options.input = argument;
            }
        }
        if (options.input.empty()) return std::nullopt;
        return options;
    }

    bool samePath(const std::filesystem::path& first, const std::filesystem::path& second)
    {
        if (first.empty() || second.empty()) return false;
        std::error_code error;
        if (std::filesystem::equivalent(first, second, error)) return true;
        const auto a = std::filesystem::absolute(first).lexically_normal();
        const auto b = std::filesystem::absolute(second).lexically_normal();
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

    void printText(const Design& design)
    {
        std::cout << std::fixed << std::setprecision(2)
                  << "Tail mode: " << (design.twin ? "Twin" : "Normal") << '\n'
                  << "Horizontal tail volume ratio: " << design.horizontalVolume << '\n'
                  << "Vertical tail volume ratio:   " << design.verticalVolume << '\n'
                  << "CG (MAC " << design.cgPercent << "%): " << design.macCg << " mm\n"
                  << "CG (area-weighted AC - 10% of tail arm): " << design.estimatedCg << " mm\n";
    }

    void printWing(const char* name, const WingOutline& wing)
    {
        const auto& w = wing.dimensions;
        std::cout << "  \"" << name << "\": {\"position\": " << w.position
                  << ", \"span\": " << w.span
                  << ", \"root\": " << w.root
                  << ", \"tip\": " << w.tip
                  << ", \"sweep\": " << w.sweep
                  << ", \"macLeadingEdge\": " << wing.macLeadingEdge
                  << ", \"macLength\": " << wing.macLength << "},\n";
    }

    void printTail(const char* name, float volume, float target, float area, float targetArea, float arm)
    {
        std::cout << "  \"" << name << "\": {\"volumeRatio\": " << volume
                  << ", \"targetVolumeRatio\": " << target
                  << ", \"area\": " << area
                  << ", \"targetArea\": " << targetArea
                  << ", \"areaPercent\": ";
        // 理想面積が0のときはGUIの「—」と同じく値なしにする。
        if (targetArea > 0) std::cout << area / targetArea * 100.0f;
        else std::cout << "null";
        std::cout << ", \"arm\": " << arm << "},\n";
    }

    void printJson(const Design& design)
    {
        std::cout << std::fixed << std::setprecision(2)
                  << "{\n  \"tailMode\": \"" << (design.twin ? "twin" : "normal") << "\",\n";
        printWing("mainWing", design.main);
        printWing("horizontalWing", design.horizontal);
        printWing("verticalWing", design.vertical);
        std::cout << "  \"mainArea\": " << design.mainArea << ",\n";
        printTail("horizontalTail", design.horizontalVolume, design.horizontalTarget,
            design.horizontalArea, design.horizontalTargetArea, design.horizontalArm);
        printTail("verticalTail", design.verticalVolume, design.verticalTarget,
            design.verticalArea, design.verticalTargetArea, design.verticalArm);
        std::cout << "  \"cgPercent\": " << design.cgPercent << ",\n"
                  << "  \"macCg\": " << design.macCg << ",\n"
                  << "  \"estimatedCg\": " << design.estimatedCg << ",\n"
                  << "  \"fuselageLength\": " << design.fuselageLength << "\n}\n";
    }
}

int wmain(int argc, wchar_t* argv[])
{
    const auto options = parseOptions(argc, argv);
    if (!options)
    {
        std::cerr << "Usage: ppe <PP design.json> [--json] [--svg <output.svg>] [--dxf <output.dxf>]\n";
        return 2;
    }

    // エラー表示に、処理中だったファイルを添える。
    std::filesystem::path current = options->input;
    std::string reason;
    try
    {
        winrt::init_apartment();
        if (samePath(options->input, options->svg) || samePath(options->input, options->dxf)
            || samePath(options->svg, options->dxf))
        {
            std::cerr << "ppe: Input and output files must be different.\n";
            return 2;
        }

        const Design design = loadDesign(options->input);
        if (!options->svg.empty())
        {
            current = options->svg;
            exportDrawing(design, current, DrawingFormat::svg);
        }
        if (!options->dxf.empty())
        {
            current = options->dxf;
            exportDrawing(design, current, DrawingFormat::dxf);
        }

        if (options->json) printJson(design);
        else printText(design);
        return 0;
    }
    catch (const winrt::hresult_error& error)
    {
        reason = (current == options->input ? "Invalid PP JSON: " : "Cannot write the file: ")
            + winrt::to_string(error.message());
    }
    catch (const std::exception& error)
    {
        reason = (current == options->input ? "" : "Cannot write the file: ") + std::string{error.what()};
    }
    std::cerr << "ppe: " << winrt::to_string(current.native()) << ": " << reason << '\n';
    return 1;
}
