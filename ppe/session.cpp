#define NOMINMAX
#include <windows.h>
#include <shlobj.h>

#include "design_json.h"
#include "session.h"

#include <winrt/Windows.Foundation.Collections.h>

#include <cmath>
#include <memory>

namespace
{
    using winrt::Windows::Data::Json::JsonValue;

    std::filesystem::path sessionPath()
    {
        PWSTR rawPath{};
        winrt::check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &rawPath));
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(rawPath, CoTaskMemFree);
        return std::filesystem::path{path.get()} / L"ppe" / L"session.json";
    }

    double boundedNumber(const JsonObject& object, const wchar_t* key, double fallback,
        double minimum, double maximum)
    {
        const auto value = object.GetNamedNumber(key, fallback);
        return value >= minimum && value <= maximum ? value : fallback;
    }
}

SessionState readSession()
{
    SessionState session;
    try
    {
        const auto path = sessionPath();
        if (!std::filesystem::exists(path)) return session;

        const auto object = readJsonFile(path);
        session.dpi = static_cast<float>(boundedNumber(object, L"Dpi", session.dpi, 20, 1000));
        session.actualSize = object.GetNamedBoolean(L"ActualSize", false);
        session.panX = static_cast<float>(boundedNumber(object, L"PanX", 0, -1000000, 1000000));
        session.panY = static_cast<float>(boundedNumber(object, L"PanY", 0, -1000000, 1000000));
        session.selectedWing = static_cast<size_t>(boundedNumber(object, L"SelectedWing", 0, 0, 2));
        if (object.HasKey(L"Window"))
        {
            const auto window = object.GetNamedObject(L"Window");
            const int width = static_cast<int>(boundedNumber(window, L"Width", 0, 1, 100000));
            const int height = static_cast<int>(boundedNumber(window, L"Height", 0, 1, 100000));
            if (width > 0 && height > 0)
            {
                session.window = WindowBounds{
                    static_cast<int>(boundedNumber(window, L"Left", 0, -100000, 100000)),
                    static_cast<int>(boundedNumber(window, L"Top", 0, -100000, 100000)),
                    width, height, window.GetNamedBoolean(L"Maximized", false)};
            }
        }
        if (object.HasKey(L"Design"))
        {
            const auto file = object.GetNamedString(L"DesignPath", L"");
            session.designPath = std::filesystem::path{file.c_str()};
            session.design = decodeDesign(object.GetNamedObject(L"Design"));
            session.unsaved = object.GetNamedBoolean(L"Unsaved", true);
        }
    }
    catch (const winrt::hresult_error&)
    {
        // Ignore preferences that cannot be read or no longer match the format.
    }
    catch (const std::exception&)
    {
        // Keep the defaults for values that could not be read.
    }
    return session;
}

void saveSession(const SessionState& session)
{
    const auto path = sessionPath();
    std::filesystem::create_directories(path.parent_path());

    JsonObject object;
    object.Insert(L"Dpi", JsonValue::CreateNumberValue(session.dpi));
    object.Insert(L"ActualSize", JsonValue::CreateBooleanValue(session.actualSize));
    object.Insert(L"PanX", JsonValue::CreateNumberValue(session.panX));
    object.Insert(L"PanY", JsonValue::CreateNumberValue(session.panY));
    object.Insert(L"SelectedWing", JsonValue::CreateNumberValue(static_cast<double>(session.selectedWing)));
    if (session.window)
    {
        const auto& bounds = *session.window;
        JsonObject window;
        window.Insert(L"Left", JsonValue::CreateNumberValue(bounds.left));
        window.Insert(L"Top", JsonValue::CreateNumberValue(bounds.top));
        window.Insert(L"Width", JsonValue::CreateNumberValue(bounds.width));
        window.Insert(L"Height", JsonValue::CreateNumberValue(bounds.height));
        window.Insert(L"Maximized", JsonValue::CreateBooleanValue(bounds.maximized));
        object.Insert(L"Window", window);
    }
    if (session.design)
    {
        object.Insert(L"Design", encodeDesign(*session.design));
        object.Insert(L"Unsaved", JsonValue::CreateBooleanValue(session.unsaved));
        object.Insert(L"DesignPath", JsonValue::CreateStringValue(session.designPath.native()));
    }
    writeJsonFile(object, path);
}
