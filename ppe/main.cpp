#include "design.h"

#include <winrt/base.h>

#include <iomanip>
#include <iostream>

int wmain(int argc, wchar_t* argv[])
{
    if (argc != 2)
    {
        std::cerr << "Usage: ppe <PP design.json>\n";
        return 2;
    }

    try
    {
        winrt::init_apartment();
        const Design design = loadDesign(argv[1]);
        std::cout << std::fixed << std::setprecision(2)
                  << "Tail mode: " << (design.twin ? "Twin" : "Normal") << '\n'
                  << "Horizontal tail volume ratio: " << design.horizontalVolume << '\n'
                  << "Vertical tail volume ratio:   " << design.verticalVolume << '\n'
                  << "CG (MAC " << design.cgPercent << "%): " << design.macCg << " mm\n"
                  << "CG (area-weighted AC - 10% of tail arm): " << design.estimatedCg << " mm\n";
        return 0;
    }
    catch (const winrt::hresult_error& error)
    {
        std::wcerr << L"Invalid PP JSON: " << error.message().c_str() << L'\n';
    }
    catch (const std::exception& error)
    {
        std::cerr << "ppe: " << error.what() << '\n';
    }
    return 1;
}
