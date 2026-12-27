#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <winrt/base.h>

#include "design.h"
#include "viewer_resources.h"
#include "session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <numbers>
#include <iomanip>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace
{
    constexpr wchar_t viewerClassName[] = L"ppe.viewer";
    constexpr UINT openCommand = 100;
    constexpr UINT saveCommand = 101;
    constexpr UINT saveAsCommand = 102;
    constexpr UINT fitCommand = 103;
    constexpr UINT actualSizeCommand = 104;
    constexpr UINT dpiCommand = 105;
    constexpr UINT newCommand = 106;
    constexpr UINT exportSvgCommand = 107;
    constexpr UINT exportDxfCommand = 108;
    constexpr UINT_PTR fileCheckTimer = 1;
    constexpr UINT fileCheckInterval = 500;
    constexpr int maxReadFailures = 4;
    constexpr float millimetersPerInch = 25.4f;
    const COMDLG_FILTERSPEC designFormats[] = {{L"PP 設計ファイル (*.json)", L"*.json"}};
    constexpr int canvasLeft = 461;
    constexpr int minWindowWidth = 710;
    constexpr int minWindowHeight = 625;
    constexpr UINT firstWingField = 110;
    constexpr std::array wingFields{&Wing::position, &Wing::span, &Wing::root, &Wing::tip, &Wing::sweep};

    constexpr std::array calculationFields{
        &DesignInput::horizontalTarget, &DesignInput::verticalTarget, &DesignInput::cgPercent};
    constexpr std::array fieldRows{77, 99, 121, 143, 165, 208, 230, 252};
    static_assert(fieldRows.size() == wingFields.size() + calculationFields.size());
    constexpr std::array<size_t, 4> vertexFields{0, 1, 3, 2};

    struct DrawingTransform
    {
        float x{};
        float y{};
        float scale{};
    };

    struct WingDrag
    {
        size_t wing;
        size_t vertex;
        float startX;
        float startY;
        Wing original;
        float tipOffset;
        DrawingTransform transform;
    };
    const auto ink = D2D1::ColorF(0x121212);
    const auto cgColor = D2D1::ColorF(0xD00000);

    std::wstring decimal(float value, int places = 2)
    {
        std::wostringstream stream;
        stream << std::fixed << std::setprecision(places) << value;
        return stream.str();
    }

    D2D1_COLOR_F areaMatchColor(float current, float ideal)
    {
        if (ideal <= 0) return D2D1::ColorF(D2D1::ColorF::White);

        // Match the area tolerances and colors of PP's PNumEdit.
        const float difference = std::abs(current - ideal);
        if (difference < 10.0f) return D2D1::ColorF(D2D1::ColorF::Yellow);
        const float fraction = std::clamp((difference - 10.0f) / 290.0f, 0.0f, 1.0f);
        const float shade = (211.0f - 106.0f * fraction) / 255.0f;
        return D2D1::ColorF(shade, shade, shade);
    }

    std::optional<std::filesystem::path> choosePath(IFileDialog& dialog, HWND window)
    {
        const HRESULT result = dialog.Show(window);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return std::nullopt;
        winrt::check_hresult(result);

        winrt::com_ptr<IShellItem> item;
        winrt::check_hresult(dialog.GetResult(item.put()));
        PWSTR rawPath{};
        winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath));
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(rawPath, CoTaskMemFree);
        return std::filesystem::path{path.get()};
    }

    std::optional<float> dialogDpi(HWND dialog)
    {
        wchar_t buffer[25]{};
        GetDlgItemTextW(dialog, IDC_DISPLAY_DPI, buffer, ARRAYSIZE(buffer));
        wchar_t* end{};
        const float value = std::wcstof(buffer, &end);
        if (end == buffer) return std::nullopt;
        while (std::iswspace(*end)) ++end;
        if (*end != L'\0' || !std::isfinite(value) || value < 20 || value > 1000) return std::nullopt;
        return value;
    }

    INT_PTR CALLBACK dpiDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* dpi = reinterpret_cast<float*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (message == WM_INITDIALOG)
        {
            dpi = reinterpret_cast<float*>(lParam);
            SetWindowLongPtrW(dialog, DWLP_USER, lParam);
            SendDlgItemMessageW(dialog, IDC_DISPLAY_DPI, EM_SETLIMITTEXT, 24, 0);
            SetDlgItemTextW(dialog, IDC_DISPLAY_DPI, decimal(*dpi).c_str());
            return TRUE;
        }
        if (message == WM_DRAWITEM && wParam == IDC_DPI_RULER)
        {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            FillRect(item.hDC, &item.rcItem, GetSysColorBrush(COLOR_3DFACE));
            if (const auto value = dialogDpi(dialog))
            {
                const float pixelsPerMm = *value / millimetersPerInch;
                const int available = item.rcItem.right - item.rcItem.left - 20;
                int length = 10;
                for (int candidate : {50, 25, 10})
                {
                    if (candidate * pixelsPerMm <= available)
                    {
                        length = candidate;
                        break;
                    }
                }
                const int left = item.rcItem.left + 10;
                const int right = left + static_cast<int>(std::lround(length * pixelsPerMm));
                const int y = item.rcItem.top + 11;
                MoveToEx(item.hDC, left, y, nullptr);
                LineTo(item.hDC, right, y);
                for (int x : {left, right})
                {
                    MoveToEx(item.hDC, x, y - 5, nullptr);
                    LineTo(item.hDC, x, y + 6);
                }
                SetBkMode(item.hDC, TRANSPARENT);
                const auto caption = std::to_wstring(length) + L" mm";
                TextOutW(item.hDC, left, y + 10, caption.c_str(), static_cast<int>(caption.size()));
            }
            return TRUE;
        }
        if (message != WM_COMMAND) return FALSE;

        switch (LOWORD(wParam))
        {
        case IDC_DISPLAY_DPI:
            if (HIWORD(wParam) == EN_CHANGE)
            {
                InvalidateRect(GetDlgItem(dialog, IDC_DPI_RULER), nullptr, TRUE);
                EnableWindow(GetDlgItem(dialog, IDOK), dialogDpi(dialog).has_value());
            }
            return TRUE;
        case IDOK:
            if (const auto value = dialogDpi(dialog); dpi && value)
            {
                *dpi = *value;
                EndDialog(dialog, IDOK);
            }
            return TRUE;
        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }

    std::optional<WindowBounds> windowBounds(HWND window)
    {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (!GetWindowPlacement(window, &placement)) return std::nullopt;

        RECT bounds = placement.rcNormalPosition;
        if (!IsZoomed(window) && !IsIconic(window))
        {
            if (!GetWindowRect(window, &bounds)) return std::nullopt;
        }
        else
        {
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                OffsetRect(&bounds, monitor.rcWork.left - monitor.rcMonitor.left,
                    monitor.rcWork.top - monitor.rcMonitor.top);
            }
        }

        return WindowBounds{bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
            IsZoomed(window) != FALSE || (placement.flags & WPF_RESTORETOMAXIMIZED) != 0};
    }

    // 画面配置に使うDPI。小さい画面でも最小ウィンドウが収まる倍率までに抑える。
    UINT layoutDpi(HMONITOR handle, UINT dpi)
    {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (!GetMonitorInfoW(handle, &monitor)) return dpi;
        const auto& work = monitor.rcWork;
        const int limit = std::min(MulDiv(USER_DEFAULT_SCREEN_DPI, work.right - work.left, minWindowWidth),
            MulDiv(USER_DEFAULT_SCREEN_DPI, work.bottom - work.top, minWindowHeight));
        return static_cast<UINT>(std::max(USER_DEFAULT_SCREEN_DPI, std::min(static_cast<int>(dpi), limit)));
    }

    int scaleForDpi(int value, UINT dpi)
    {
        return MulDiv(value, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
    }

    WindowBounds startupBounds(const std::optional<WindowBounds>& previous)
    {
        const WindowBounds defaults{CW_USEDEFAULT, CW_USEDEFAULT, 950, 720, false};
        if (!previous) return defaults;

        const auto& bounds = *previous;
        const RECT rectangle{bounds.left, bounds.top, bounds.left + bounds.width, bounds.top + bounds.height};
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        const HMONITOR handle = MonitorFromRect(&rectangle, MONITOR_DEFAULTTONEAREST);
        if (!GetMonitorInfoW(handle, &monitor)) return defaults;
        UINT dpiX = USER_DEFAULT_SCREEN_DPI;
        UINT dpiY = USER_DEFAULT_SCREEN_DPI;
        winrt::check_hresult(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpiX, &dpiY));
        const UINT dpi = layoutDpi(handle, dpiX);

        const auto& work = monitor.rcWork;
        const int width = std::min(std::max(scaleForDpi(minWindowWidth, dpi), bounds.width), static_cast<int>(work.right - work.left));
        const int height = std::min(std::max(scaleForDpi(minWindowHeight, dpi), bounds.height), static_cast<int>(work.bottom - work.top));
        return {
            std::clamp(bounds.left, static_cast<int>(work.left), static_cast<int>(work.right) - width),
            std::clamp(bounds.top, static_cast<int>(work.top), static_cast<int>(work.bottom) - height),
            width, height, bounds.maximized
        };
    }

    void showError(HWND window, const wchar_t* message)
    {
        MessageBoxW(window, message, L"ppe", MB_OK | MB_ICONERROR);
    }

    std::optional<std::filesystem::file_time_type> writeTime(const std::filesystem::path& path)
    {
        std::error_code error;
        const auto time = std::filesystem::last_write_time(path, error);
        if (error) return std::nullopt;
        return time;
    }

    bool hasOtherViewer(HWND window)
    {
        HWND other{};
        while ((other = FindWindowExW(nullptr, other, viewerClassName, nullptr)) != nullptr)
        {
            if (other != window) return true;
        }
        return false;
    }

    class Viewer
    {
    public:
        HWND window{};

        void initialize()
        {
            winrt::check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
            winrt::check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(textFactory.put())));
            winrt::check_hresult(textFactory->CreateTextFormat(L"Yu Gothic UI", nullptr,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                13.0f, L"ja-JP", textFormat.put()));
        }

        void restore(const SessionState& session)
        {
            displayDpi = session.dpi;
            setActualSize(session.actualSize);
            pan = {session.panX, session.panY};
            backupNeeded = session.loadFailed;
            if (backupNeeded)
            {
                MessageBoxW(window, L"前回の状態を読み込めませんでした。\n"
                    L"前回のデータは、終了時に %LOCALAPPDATA%\\ppe\\session.backup-番号.json として残します。",
                    L"ppe", MB_OK | MB_ICONWARNING);
            }
            auto restored = session.design.value_or(defaultDesign());
            bool restoredUnsaved = session.design.has_value() && session.unsaved;
            const auto time = writeTime(session.designPath);
            // 未保存の変更がなければ、終了後に他のアプリで更新された内容を読み直す。
            if (session.design && !session.unsaved && session.designPath.is_absolute())
            {
                try { restored = readDesign(session.designPath); }
                catch (...)
                {
                    restoredUnsaved = true;
                    const auto message = L"前回のファイルを読み込めないため、前回終了時の内容を未保存の設計として表示します。\n"
                        + session.designPath.wstring();
                    MessageBoxW(window, message.c_str(), L"ppe", MB_OK | MB_ICONWARNING);
                }
            }
            showDesign(restored, session.designPath, session.selectedWing);
            fileTime = time;
            unsaved = restoredUnsaved;
            updateTitle();
        }

        bool prepareClose()
        {
            // 状態の保存先は共通のため、他のppeが後から上書きする前に保存を確認する。
            const bool confirmed = unsaved && hasOtherViewer(window);
            if (confirmed && !canReplaceDesign()) return false;
            try { remember(); }
            catch (...)
            {
                showError(window, L"現在の状態を保存できませんでした。");
                return confirmed || canReplaceDesign();
            }
            return true;
        }

        void remember()
        {
            SessionState session;
            session.dpi = displayDpi;
            session.actualSize = actualSize;
            session.panX = pan.x;
            session.panY = pan.y;
            session.selectedWing = selectedWing;
            session.window = windowBounds(window);
            if (design)
            {
                session.design = input;
                session.unsaved = unsaved;
                session.designPath = filePath;
            }
            if (backupNeeded)
            {
                backupSession();
                backupNeeded = false;
            }
            saveSession(session);
        }

        void open(const std::filesystem::path& path)
        {
            // 同じファイルへ保存した場合に備え、保存確認の後で読み込む。
            if (!canReplaceDesign()) return;
            const auto absolutePath = std::filesystem::absolute(path);
            const auto time = writeTime(absolutePath);
            const auto loaded = readDesign(absolutePath);
            pan = {};
            showDesign(loaded, absolutePath, 0);
            fileTime = time;
        }

        // 開いているファイルが他のアプリで更新されていれば読み直す。
        void checkFile()
        {
            // 確認画面の表示中（ウィンドウが無効）やドラッグ中は、終わってから調べる。
            if (filePath.empty() || drag || panAnchor || !IsWindowEnabled(window)) return;
            const auto time = writeTime(filePath);
            if (!time || time == fileTime) return;

            DesignInput loaded{};
            try { loaded = readDesign(filePath); }
            catch (...)
            {
                // 書き込みの途中かもしれないため、続けて失敗したときだけ知らせる。
                if (++readFailures < maxReadFailures) return;
                readFailures = 0;
                fileTime = time;
                const auto message = L"他のアプリで変更されたファイルを読み込めませんでした。\n"
                    L"表示中の設計はそのまま残します。\n" + filePath.wstring();
                showError(window, message.c_str());
                return;
            }
            readFailures = 0;
            fileTime = time;
            if (unsaved)
            {
                const auto message = L"開いているファイルが他のアプリで変更されました。\n"
                    L"編集中の内容を破棄して読み直しますか？\n" + filePath.wstring();
                if (MessageBoxW(window, message.c_str(), L"ppe",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
            }
            showDesign(loaded, filePath, selectedWing);
        }

        void newDesign()
        {
            if (!canReplaceDesign()) return;
            pan = {};
            showDesign(defaultDesign(), {}, 0);
        }

        void chooseFile()
        {
            auto dialog = winrt::create_instance<IFileOpenDialog>(CLSID_FileOpenDialog);
            winrt::check_hresult(dialog->SetFileTypes(ARRAYSIZE(designFormats), designFormats));
            winrt::check_hresult(dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST));
            if (const auto path = choosePath(*dialog, window))
            {
                open(*path);
            }
        }

        bool save(bool saveAs, std::optional<DrawingFormat> format = std::nullopt)
        {
            if (!design) return false;
            if (!format && !saveAs && !filePath.empty())
            {
                const auto time = writeTime(filePath);
                if (time && time != fileTime && MessageBoxW(window,
                    L"開いているファイルが他のアプリで変更されています。\n編集中の内容で上書きしますか？", L"ppe",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return false;
                saveDesign(input, filePath);
                fileTime = writeTime(filePath);
                unsaved = false;
                updateTitle();
                return true;
            }

            auto dialog = winrt::create_instance<IFileSaveDialog>(CLSID_FileSaveDialog);
            const auto extension = !format ? L"json" : *format == DrawingFormat::svg ? L"svg" : L"dxf";
            const COMDLG_FILTERSPEC drawingFilter = *extension == L's'
                ? COMDLG_FILTERSPEC{L"SVG (*.svg)", L"*.svg"}
                : COMDLG_FILTERSPEC{L"DXF (*.dxf)", L"*.dxf"};
            winrt::check_hresult(dialog->SetFileTypes(1, format ? &drawingFilter : designFormats));
            winrt::check_hresult(dialog->SetDefaultExtension(extension));
            winrt::check_hresult(dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_OVERWRITEPROMPT));
            if (!filePath.empty())
            {
                auto name = filePath.filename();
                name.replace_extension(extension);
                winrt::check_hresult(dialog->SetFileName(name.c_str()));
                winrt::com_ptr<IShellItem> folder;
                const auto parent = std::filesystem::absolute(filePath).parent_path();
                if (SUCCEEDED(SHCreateItemFromParsingName(parent.c_str(), nullptr, IID_PPV_ARGS(folder.put()))))
                {
                    winrt::check_hresult(dialog->SetFolder(folder.get()));
                }
            }
            else
            {
                winrt::check_hresult(dialog->SetFileName((std::wstring(L"新規設計.") + extension).c_str()));
            }
            if (const auto path = choosePath(*dialog, window))
            {
                if (format)
                {
                    exportDrawing(*design, *path, *format);
                    return true;
                }
                saveDesign(input, *path);
                filePath = *path;
                fileTime = writeTime(filePath);
                unsaved = false;
                updateTitle();
                return true;
            }
            return false;
        }

        void setActualSize(bool value)
        {
            actualSize = value;
            pan = {};
            CheckMenuRadioItem(GetSubMenu(GetMenu(window), 1), fitCommand, actualSizeCommand,
                actualSize ? actualSizeCommand : fitCommand, MF_BYCOMMAND);
            InvalidateRect(window, nullptr, FALSE);
        }

        void calibrateDpi()
        {
            float dpi = displayDpi;
            const INT_PTR result = DialogBoxParamW(GetModuleHandleW(nullptr),
                MAKEINTRESOURCEW(IDD_DISPLAY_DPI), window, dpiDialogProc, reinterpret_cast<LPARAM>(&dpi));
            if (result == -1) throw std::runtime_error("Could not open the DPI dialog");
            if (result == IDOK)
            {
                displayDpi = dpi;
                setActualSize(true);
            }
        }

        void setDpi(UINT value)
        {
            endDrag();
            endPan();
            windowDpi = value;
            LOGFONTW description{};
            if (!GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(description), &description))
            {
                throw std::runtime_error("Could not read the default font");
            }
            if (windowDpi != USER_DEFAULT_SCREEN_DPI) description.lfHeight = -scaleForDpi(12, windowDpi);
            FontHandle font{CreateFontIndirectW(&description), DeleteObject};
            if (!font) throw std::runtime_error("Could not create the field font");
            for (size_t i = 0; i < fields.size(); ++i)
            {
                SendMessageW(fields[i], WM_SETFONT, reinterpret_cast<WPARAM>(font.get()), FALSE);
                SetWindowPos(fields[i], nullptr, scaleForDpi(218, windowDpi), scaleForDpi(fieldRows[i], windowDpi),
                    scaleForDpi(79, windowDpi), scaleForDpi(20, windowDpi), SWP_NOZORDER | SWP_NOACTIVATE);
            }
            fieldFont = std::move(font);
            resize();
        }

        UINT currentDpi() const
        {
            return windowDpi;
        }

        // マウス座標を、拡大率100%を基準とした画面配置の座標に変換する。
        float layoutPosition(int pixels) const
        {
            return pixels * static_cast<float>(USER_DEFAULT_SCREEN_DPI) / windowDpi;
        }

        void beginPan(float x, float y)
        {
            if (!design || !actualSize || drag || x < canvasLeft) return;
            panAnchor = D2D1::Point2F(x, y);
            SetCapture(window);
        }

        void endPan()
        {
            if (!panAnchor) return;
            panAnchor.reset();
            if (GetCapture() == window) ReleaseCapture();
        }

        void createFields()
        {
            for (size_t i = 0; i < fields.size(); ++i)
            {
                fields[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                    WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_RIGHT,
                    218, fieldRows[i], 79, 20, window,
                    reinterpret_cast<HMENU>(static_cast<UINT_PTR>(firstWingField + i)),
                    GetModuleHandleW(nullptr), nullptr);
                if (!fields[i]) throw std::runtime_error("Could not create wing fields");
                SendMessageW(fields[i], EM_SETLIMITTEXT, 24, 0);
            }
            setDpi(layoutDpi(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), GetDpiForWindow(window)));
        }

        void fieldChanged(size_t field, UINT notification)
        {
            if (!design || syncingFields || !editable(selectedWing, field)) return;
            if (notification == EN_KILLFOCUS)
            {
                syncFields();
                return;
            }
            if (notification != EN_CHANGE) return;

            wchar_t buffer[25]{};
            GetWindowTextW(fields[field], buffer, ARRAYSIZE(buffer));
            wchar_t* end{};
            const float value = std::wcstof(buffer, &end);
            if (end == buffer || !std::isfinite(value) || std::abs(value) > 1e12f) return;
            while (std::iswspace(*end)) ++end;
            if (*end != L'\0') return;

            if (field < wingFields.size())
            {
                float normalized = value;
                if (field == 1) normalized = std::max(10.0f, value);
                if (field == 2 || field == 3) normalized = std::max(5.0f, value);
                if (field == 4) normalized = std::clamp(value, -60.0f, 60.0f);
                input.wings[selectedWing].*wingFields[field] = normalized;
            }
            else
            {
                input.*calculationFields[field - wingFields.size()] =
                    std::round(std::max(0.0f, value) * 100.0f) / 100.0f;
            }
            designChanged();
        }

        bool handleFieldKey(const MSG& message)
        {
            if (message.message != WM_KEYDOWN) return false;
            const auto current = std::find(fields.begin(), fields.end(), message.hwnd);
            if (current == fields.end()) return false;
            if (message.wParam == VK_RETURN)
            {
                SetFocus(window);
                return true;
            }
            if (message.wParam != VK_TAB) return false;

            size_t next = static_cast<size_t>(current - fields.begin());
            const size_t step = GetKeyState(VK_SHIFT) < 0 ? fields.size() - 1 : 1;
            do
            {
                next = (next + step) % fields.size();
            } while (!editable(selectedWing, next));
            SetFocus(fields[next]);
            SendMessageW(fields[next], EM_SETSEL, 0, -1);
            return true;
        }

        void pointerDown(float x, float y)
        {
            if (!design || panAnchor) return;
            SetFocus(window);

            if (y >= 18 && y < 41 && x >= 24 && x < 280)
            {
                const bool twin = x >= 152;
                if (input.twin == twin) return;
                input.twin = twin;
                designChanged();
                syncFields();
                return;
            }
            if (y >= 47 && y <= 70 && x >= 24 && x <= 249)
            {
                selectedWing = x < 83 ? 0 : x < 166 ? 1 : 2;
                syncFields();
                InvalidateRect(window, nullptr, FALSE);
                return;
            }
            if (x < canvasLeft || transform.scale <= 0) return;

            const std::array outlines{&design->main, &design->horizontal, &design->vertical};
            float closest = 8.0f * 8.0f;
            for (size_t offset = 0; offset < outlines.size(); ++offset)
            {
                const size_t wing = (selectedWing + offset) % outlines.size();
                const auto& outline = *outlines[wing];
                const auto points = vertices(outline, wing == 2 && design->twin
                    ? design->horizontal.dimensions.span : 0.0f, transform);
                for (size_t vertex = 0; vertex < points.size(); ++vertex)
                {
                    if (!editable(wing, vertexFields[vertex])) continue;
                    const float dx = points[vertex].x - x;
                    const float dy = points[vertex].y - y;
                    const float distance = dx * dx + dy * dy;
                    if (distance >= closest) continue;
                    closest = distance;
                    drag = WingDrag{wing, vertex, x, y, outline.dimensions, outline.tipOffset, transform};
                }
            }
            if (!drag) return;
            selectedWing = drag->wing;
            syncFields();
            SetCapture(window);
            InvalidateRect(window, nullptr, FALSE);
        }

        void pointerMove(float x, float y)
        {
            if (panAnchor)
            {
                pan.x += x - panAnchor->x;
                pan.y += y - panAnchor->y;
                panAnchor = D2D1::Point2F(x, y);
                InvalidateRect(window, nullptr, FALSE);
                return;
            }
            if (!drag) return;
            const float dx = (x - drag->startX) / drag->transform.scale;
            const float dy = (y - drag->startY) / drag->transform.scale;
            // 連動して計算された寸法を入力値へ書き戻さないよう、操作した項目だけを変更する。
            const Wing& original = drag->original;
            Wing& wing = input.wings[drag->wing];
            switch (drag->vertex)
            {
            case 0:
                wing.position = original.position + dy;
                break;
            case 1:
                wing.span = std::max(5.0f, original.span + dx);
                wing.sweep = std::clamp(std::atan2(drag->tipOffset + dy, wing.span)
                    * 180.0f / std::numbers::pi_v<float>, -60.0f, 60.0f);
                break;
            case 2:
                wing.tip = std::max(5.0f, original.tip + dy);
                break;
            case 3:
                wing.root = std::max(10.0f, original.root + dy);
                break;
            }
            designChanged();
            syncFields();
        }

        void endDrag()
        {
            if (!drag) return;
            drag.reset();
            if (GetCapture() == window) ReleaseCapture();
            InvalidateRect(window, nullptr, FALSE);
        }

        void resize()
        {
            target = nullptr;
            brush = nullptr;
            InvalidateRect(window, nullptr, FALSE);
        }

        void paint()
        {
            RECT bounds{};
            GetClientRect(window, &bounds);
            if (bounds.right == 0 || bounds.bottom == 0) return;
            if (!target)
            {
                winrt::check_hresult(factory->CreateHwndRenderTarget(
                    D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                        D2D1::PixelFormat(), static_cast<float>(windowDpi), static_cast<float>(windowDpi)),
                    D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(bounds.right, bounds.bottom)),
                    target.put()));
                winrt::check_hresult(target->CreateSolidColorBrush(ink, brush.put()));
            }

            const auto size = target->GetSize();
            target->BeginDraw();
            target->Clear(D2D1::ColorF(0xEEEEEE));
            if (design)
            {
                drawDesign(size, *design);
            }
            else
            {
                text(L"ファイル → 開く（Ctrl+O）から PP の設計 JSON を選択してください。",
                    24, 24, size.width - 24, ink);
            }
            const HRESULT result = target->EndDraw();
            if (result == D2DERR_RECREATE_TARGET) resize();
            else winrt::check_hresult(result);
        }

    private:
        using FontHandle = std::unique_ptr<std::remove_pointer_t<HFONT>, decltype(&DeleteObject)>;

        DesignInput input{};
        std::filesystem::path filePath;
        std::optional<std::filesystem::file_time_type> fileTime;
        int readFailures = 0;
        std::optional<Design> design;
        std::array<HWND, fieldRows.size()> fields{};
        bool unsaved = false;
        bool syncingFields = false;
        bool backupNeeded = false;
        DrawingTransform transform{};
        float displayDpi = 82.0f;
        UINT windowDpi = USER_DEFAULT_SCREEN_DPI;
        FontHandle fieldFont{nullptr, DeleteObject};
        bool actualSize = false;
        D2D1_POINT_2F pan{};
        std::optional<D2D1_POINT_2F> panAnchor;
        std::optional<WingDrag> drag;
        size_t selectedWing = 0;
        winrt::com_ptr<ID2D1Factory> factory;
        winrt::com_ptr<IDWriteFactory> textFactory;
        winrt::com_ptr<IDWriteTextFormat> textFormat;
        winrt::com_ptr<ID2D1HwndRenderTarget> target;
        winrt::com_ptr<ID2D1SolidColorBrush> brush;

        void showDesign(const DesignInput& loaded, const std::filesystem::path& path, size_t wing)
        {
            endDrag();
            endPan();
            input = loaded;
            selectedWing = wing;
            recalculate();
            syncFields();
            filePath = path;
            unsaved = false;
            updateTitle();
        }

        void updateTitle()
        {
            const auto name = filePath.empty() ? L"新規設計" : filePath.filename().wstring();
            const auto title = L"ppe — " + name + (unsaved ? L" *" : L"");
            SetWindowTextW(window, title.c_str());
        }

        void designChanged()
        {
            if (!unsaved)
            {
                unsaved = true;
                updateTitle();
            }
            recalculate();
        }

        bool canReplaceDesign()
        {
            if (!unsaved) return true;
            const int choice = MessageBoxW(window, L"編集中の設計を保存しますか？", L"ppe",
                MB_YESNOCANCEL | MB_ICONQUESTION);
            return choice == IDNO || (choice == IDYES && save(false));
        }

        bool editable(size_t wing, size_t field) const
        {
            return !(input.twin && wing == 2 && (field == 0 || field == 2));
        }

        void recalculate()
        {
            design = calculateDesign(input);
            InvalidateRect(window, nullptr, FALSE);
        }

        void syncFields()
        {
            if (!design) return;
            const std::array outlines{&design->main, &design->horizontal, &design->vertical};
            const Wing& wing = outlines[selectedWing]->dimensions;
            syncingFields = true;
            for (size_t i = 0; i < fields.size(); ++i)
            {
                SendMessageW(fields[i], EM_SETREADONLY, !editable(selectedWing, i), 0);
                const float value = i < wingFields.size() ? wing.*wingFields[i]
                    : input.*calculationFields[i - wingFields.size()];
                SetWindowTextW(fields[i], decimal(value).c_str());
                ShowWindow(fields[i], SW_SHOWNA);
            }
            syncingFields = false;
        }

        static std::array<D2D1_POINT_2F, 4> vertices(
            const WingOutline& wing, float base, const DrawingTransform& map)
        {
            const auto project = [&](float across, float chord) {
                return D2D1::Point2F(map.x + across * map.scale, map.y + chord * map.scale);
            };
            const auto& w = wing.dimensions;
            const float tip = w.position + wing.tipOffset;
            return {project(base, w.position), project(base + w.span, tip),
                project(base + w.span, tip + w.tip), project(base, w.position + w.root)};
        }

        void text(const std::wstring& label, float left, float top, float right, D2D1_COLOR_F color)
        {
            brush->SetColor(color);
            target->DrawText(label.data(), static_cast<UINT32>(label.size()), textFormat.get(),
                D2D1::RectF(left, top, right, top + 20), brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        void line(D2D1_POINT_2F first, D2D1_POINT_2F second, D2D1_COLOR_F color, float width)
        {
            brush->SetColor(color);
            target->DrawLine(first, second, brush.get(), width);
        }

        void fill(D2D1_RECT_F rectangle, D2D1_COLOR_F color)
        {
            brush->SetColor(color);
            target->FillRectangle(rectangle, brush.get());
        }

        void box(D2D1_RECT_F rectangle, D2D1_COLOR_F color)
        {
            brush->SetColor(color);
            target->DrawRectangle(rectangle, brush.get());
        }

        void field(float x, float y, float width, const std::wstring& value,
            D2D1_COLOR_F background = D2D1::ColorF(D2D1::ColorF::White))
        {
            const auto rect = D2D1::RectF(x, y, x + width, y + 19);
            fill(rect, background);
            box(rect, D2D1::ColorF(0x929292));
            const auto foreground = background.g < 125.0f / 255.0f
                ? D2D1::ColorF(D2D1::ColorF::White) : ink;
            text(value, x + 3, y, x + width - 2, foreground);
        }

        void tab(float x, float y, float width, const wchar_t* label, bool selected)
        {
            const auto rect = D2D1::RectF(x, y, x + width, y + 23);
            fill(rect, D2D1::ColorF(selected ? 0xFFFFFF : 0xD6D6D6));
            box(rect, D2D1::ColorF(0x929292));
            text(label, x + 7, y + 2, x + width - 2, ink);
        }

        void drawPanel(const Design& d)
        {
            tab(24, 18, 128, L"通常垂直尾翼", !d.twin);
            tab(152, 18, 128, L"双垂直尾翼", d.twin);
            const auto border = D2D1::ColorF(0x929292);
            box(D2D1::RectF(24, 70, 365, 195), border);
            tab(24, 47, 59, L"主翼", selectedWing == 0);
            tab(83, 47, 83, L"水平尾翼", selectedWing == 1);
            tab(166, 47, 83, L"垂直尾翼", selectedWing == 2);

            const auto row = [&](float y, const wchar_t* label, float value, const wchar_t* unit = L"") {
                text(label, 32, y, 215, ink);
                field(218, y, 79, decimal(value));
                text(unit, 302, y, 375, ink);
            };
            const std::array labels{L"位置", L"翼長", L"翼根", L"翼端", L"後退角"};
            for (size_t i = 0; i < labels.size(); ++i)
            {
                const float y = 77.0f + static_cast<float>(i) * 22.0f;
                text(labels[i], 32, y, 215, ink);
                text(i == 4 ? L"°" : L"mm", 302, y, 375, ink);
            }
            text(L"水平尾翼容積比（理想値）", 32, 208, 215, ink);
            text(L"垂直尾翼容積比（理想値）", 32, 230, 215, ink);
            text(L"重心位置（MAC）", 32, 252, 215, ink);
            text(L"%", 302, 252, 375, ink);
            row(282, L"胴体長", d.fuselageLength, L"mm");
            row(304, L"主翼面積", d.mainArea, L"mm²");
            text(L"現在", 218, 331, 294, ink);
            text(L"理想値", 298, 331, 365, ink);
            text(L"理想比 (%)", 371, 331, 446, ink);
            const auto areaRow = [&](float y, const wchar_t* label, float current, float ideal) {
                row(y, label, current);
                field(298, y, 67, decimal(ideal));
                field(371, y, 72, ideal > 0 ? decimal(current / ideal * 100.0f, 1) : L"—",
                    areaMatchColor(current, ideal));
            };
            row(352, L"主翼–水平尾翼間距離", d.horizontalArm, L"mm");
            areaRow(374, L"水平尾翼面積（mm²）", d.horizontalArea, d.horizontalTargetArea);
            row(396, L"水平尾翼容積比（現在）", d.horizontalVolume);
            row(424, L"主翼–垂直尾翼間距離", d.verticalArm, L"mm");
            areaRow(446, L"垂直尾翼面積（mm²）", d.verticalArea, d.verticalTargetArea);
            row(468, L"垂直尾翼容積比（現在）", d.verticalVolume);
            text(L"重心（MAC）", 32, 508, 215, ink);
            field(218, 508, 79, decimal(d.macCg));
            text(L"mm", 302, 508, 375, ink);
            text(L"重心（全機空力中心から補正）", 32, 530, 217, cgColor);
            field(218, 530, 79, decimal(d.estimatedCg));
            text(L"mm", 302, 530, 375, ink);
        }

        void drawDesign(D2D1_SIZE_F size, const Design& d)
        {
            drawPanel(d);
            const auto canvas = D2D1::RectF(canvasLeft, 12, size.width - 12, size.height - 12);
            fill(canvas, D2D1::ColorF(D2D1::ColorF::White));
            target->PushAxisAlignedClip(canvas, D2D1_ANTIALIAS_MODE_ALIASED);
            float front = std::min({0.0f, d.macCg, d.estimatedCg});
            float back = std::max({d.fuselageLength, d.macCg, d.estimatedCg});
            float span = 0;
            const std::array wings{&d.main, &d.horizontal, &d.vertical};
            const std::array bases{0.0f, 0.0f, d.twin ? d.horizontal.dimensions.span : 0.0f};
            for (size_t i = 0; i < wings.size(); ++i)
            {
                const auto& w = wings[i]->dimensions;
                const float tip = w.position + wings[i]->tipOffset;
                front = std::min({front, w.position, tip});
                back = std::max({back, w.position + w.root, tip + w.tip});
                span = std::max(span, bases[i] + w.span);
            }
            // 実寸は物理ピクセルで決まるため、Direct2Dによる拡大分を打ち消す。
            const float actualScale = layoutPosition(1) * displayDpi / millimetersPerInch;
            const float scaleToUse = actualSize ? actualScale : std::min({actualScale,
                std::max(1.0f, canvas.right - canvas.left - 48) / span,
                std::max(1.0f, canvas.bottom - canvas.top - 44) / (back - front)});
            const auto grid = D2D1::ColorF(0xB3B3B3);
            transform = drag ? drag->transform
                : DrawingTransform{canvas.left + 32 + pan.x, canvas.top + 22 - front * scaleToUse + pan.y, scaleToUse};
            const auto [baseX, baseY, scale] = transform;
            const float step = 5.0f * scale * std::max(1.0f, std::ceil(8.0f / (5.0f * scale)));
            for (float x = baseX - std::ceil((baseX - canvas.left) / step) * step; x < canvas.right; x += step)
            {
                line(D2D1::Point2F(x, canvas.top), D2D1::Point2F(x, canvas.bottom), grid, 0.7f);
            }
            const float firstY = baseY - std::ceil((baseY - canvas.top) / step) * step;
            for (float y = firstY; y < canvas.bottom; y += step)
            {
                line(D2D1::Point2F(canvas.left, y), D2D1::Point2F(canvas.right, y), grid, 0.7f);
            }
            const auto project = [&](float across, float chord) {
                return D2D1::Point2F(baseX + across * scale, baseY + chord * scale);
            };
            line(project(0, 0), project(0, d.fuselageLength), D2D1::ColorF(0x765252), 1);
            for (size_t i = 0; i < wings.size(); ++i)
            {
                const auto& wing = *wings[i];
                const float base = bases[i];
                const float macX = base + wing.macSpan;
                const float ac = wing.macLeadingEdge + wing.macLength * 0.25f;
                line(project(macX, wing.macLeadingEdge), project(macX, wing.macLeadingEdge + wing.macLength),
                    D2D1::ColorF(0x777777), 1);
                line(project(base, ac), project(macX, ac), D2D1::ColorF(0x777777), 1);
                const auto points = vertices(wing, base, transform);
                for (size_t j = 1; j < points.size(); ++j)
                {
                    line(points[j - 1], points[j], ink, 1.6f);
                }
            }
            const auto points = vertices(*wings[selectedWing], bases[selectedWing], transform);
            for (size_t i = 0; i < points.size(); ++i)
            {
                if (!editable(selectedWing, vertexFields[i])) continue;
                brush->SetColor(ink);
                const auto handle = D2D1::Ellipse(points[i], 3, 3);
                if (drag && drag->vertex == i) target->FillEllipse(handle, brush.get());
                else target->DrawEllipse(handle, brush.get(), 1.2f);
            }
            const auto mac = project(0, d.macCg);
            const auto estimated = project(0, d.estimatedCg);
            line(D2D1::Point2F(mac.x - 10, mac.y), mac, ink, 1.2f);
            line(estimated, D2D1::Point2F(estimated.x + 20, estimated.y), cgColor, 1.2f);
            target->PopAxisAlignedClip();
            box(canvas, ink);
        }
    };

    LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            auto* viewer = static_cast<Viewer*>(create->lpCreateParams);
            viewer->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(viewer));
        }
        auto* viewer = reinterpret_cast<Viewer*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!viewer) return DefWindowProcW(window, message, wParam, lParam);

        switch (message)
        {
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {
                scaleForDpi(minWindowWidth, viewer->currentDpi()), scaleForDpi(minWindowHeight, viewer->currentDpi())};
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) >= firstWingField && LOWORD(wParam) < firstWingField + fieldRows.size())
            {
                viewer->fieldChanged(LOWORD(wParam) - firstWingField, HIWORD(wParam));
                return 0;
            }
            if (LOWORD(wParam) == fitCommand || LOWORD(wParam) == actualSizeCommand)
            {
                viewer->setActualSize(LOWORD(wParam) == actualSizeCommand);
                return 0;
            }
            if (LOWORD(wParam) == dpiCommand)
            {
                try { viewer->calibrateDpi(); }
                catch (...) { showError(window, L"DPI調整画面を開けませんでした。"); }
                return 0;
            }
            if (LOWORD(wParam) == newCommand)
            {
                try { viewer->newDesign(); }
                catch (...) { showError(window, L"新規設計を作成できませんでした。"); }
                return 0;
            }
            if (LOWORD(wParam) == openCommand)
            {
                try { viewer->chooseFile(); }
                catch (...) { showError(window, L"PPの設計JSONを開けませんでした。"); }
                return 0;
            }
            if (LOWORD(wParam) == exportSvgCommand || LOWORD(wParam) == exportDxfCommand)
            {
                try
                {
                    viewer->save(true, LOWORD(wParam) == exportSvgCommand
                        ? DrawingFormat::svg : DrawingFormat::dxf);
                }
                catch (...) { showError(window, L"図面を書き出せませんでした。"); }
                return 0;
            }
            if (LOWORD(wParam) == saveCommand || LOWORD(wParam) == saveAsCommand)
            {
                try { viewer->save(LOWORD(wParam) == saveAsCommand); }
                catch (...) { showError(window, L"PPの設計JSONを保存できませんでした。"); }
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            viewer->pointerDown(viewer->layoutPosition(GET_X_LPARAM(lParam)),
                viewer->layoutPosition(GET_Y_LPARAM(lParam)));
            return 0;
        case WM_MOUSEMOVE:
            viewer->pointerMove(viewer->layoutPosition(GET_X_LPARAM(lParam)),
                viewer->layoutPosition(GET_Y_LPARAM(lParam)));
            return 0;
        case WM_RBUTTONDOWN:
            viewer->beginPan(viewer->layoutPosition(GET_X_LPARAM(lParam)),
                viewer->layoutPosition(GET_Y_LPARAM(lParam)));
            return 0;
        case WM_RBUTTONUP:
            viewer->endPan();
            return 0;
        case WM_LBUTTONUP:
            viewer->endDrag();
            return 0;
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            viewer->endDrag();
            viewer->endPan();
            return 0;
        case WM_DPICHANGED:
        {
            const auto& bounds = *reinterpret_cast<const RECT*>(lParam);
            try { viewer->setDpi(layoutDpi(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), LOWORD(wParam))); }
            catch (...) { showError(window, L"画面の拡大率に合わせて表示を変更できませんでした。"); }
            SetWindowPos(window, nullptr, bounds.left, bounds.top,
                bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_TIMER:
            if (wParam != fileCheckTimer) break;
            try { viewer->checkFile(); }
            catch (...) { OutputDebugStringW(L"ppe: ファイルの更新を確認できませんでした。\n"); }
            return 0;
        case WM_SIZE:
            viewer->resize();
            return 0;
        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            BeginPaint(window, &paint);
            try { viewer->paint(); }
            catch (...)
            {
                constexpr wchar_t error[] = L"描画できませんでした。";
                TextOutW(paint.hdc, 24, 24, error, ARRAYSIZE(error) - 1);
            }
            EndPaint(window, &paint);
            return 0;
        }
        case WM_CLOSE:
            try
            {
                if (!viewer->prepareClose()) return 0;
            }
            catch (...)
            {
                showError(window, L"PPの設計JSONを保存できませんでした。");
                return 0;
            }
            DestroyWindow(window);
            return 0;
        case WM_ENDSESSION:
            if (wParam)
            {
                try { viewer->remember(); }
                catch (...)
                {
                    // Windowsの終了処理中は、応答待ちになるメッセージを表示しない。
                    OutputDebugStringW(L"ppe: 現在の状態を保存できませんでした。\n");
                }
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    try
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        const SessionState session = readSession();
        const WindowBounds bounds = startupBounds(session.window);
        Viewer viewer;
        viewer.initialize();

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = windowProc;
        windowClass.hInstance = instance;
        const auto icon = MAKEINTRESOURCEW(IDI_PPE);
        windowClass.hIcon = LoadIconW(instance, icon);
        windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance, icon, IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.lpszClassName = viewerClassName;
        if (!RegisterClassExW(&windowClass)) throw std::runtime_error("RegisterClassEx failed");

        HMENU menu = CreateMenu();
        HMENU file = CreatePopupMenu();
        AppendMenuW(file, MF_STRING, newCommand, L"新規(&N)\tCtrl+N");
        AppendMenuW(file, MF_STRING, openCommand, L"開く(&O)…\tCtrl+O");
        AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(file, MF_STRING, saveCommand, L"保存(&S)\tCtrl+S");
        AppendMenuW(file, MF_STRING, saveAsCommand, L"名前を付けて保存(&A)…\tCtrl+Shift+S");
        AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(file, MF_STRING, exportSvgCommand, L"SVGに書き出す…");
        AppendMenuW(file, MF_STRING, exportDxfCommand, L"DXFに書き出す…");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"ファイル(&F)");
        HMENU view = CreatePopupMenu();
        AppendMenuW(view, MF_STRING, fitCommand, L"全体表示");
        AppendMenuW(view, MF_STRING, actualSizeCommand, L"実寸表示");
        CheckMenuRadioItem(view, fitCommand, actualSizeCommand, fitCommand, MF_BYCOMMAND);
        AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(view, MF_STRING, dpiCommand, L"DPI調整…");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"表示(&V)");
        HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"ppe", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            bounds.left, bounds.top, bounds.width, bounds.height, nullptr, menu, instance, &viewer);
        if (!window)
        {
            DestroyMenu(menu);
            throw std::runtime_error("CreateWindow failed");
        }

        viewer.createFields();
        if (bounds.left == CW_USEDEFAULT && viewer.currentDpi() != USER_DEFAULT_SCREEN_DPI)
        {
            // 拡大した初期サイズが画面からはみ出さないように収める。
            RECT initial{};
            winrt::check_bool(GetWindowRect(window, &initial));
            const auto fitted = startupBounds(WindowBounds{initial.left, initial.top,
                scaleForDpi(bounds.width, viewer.currentDpi()), scaleForDpi(bounds.height, viewer.currentDpi()), false});
            SetWindowPos(window, nullptr, fitted.left, fitted.top, fitted.width, fitted.height,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        viewer.restore(session);
        // 保存確認の対象が見えるよう、引数のファイルを開く前に表示する。
        ShowWindow(window, bounds.maximized ? SW_SHOWMAXIMIZED : show);
        int argc{};
        const auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv && argc == 2)
        {
            try { viewer.open(argv[1]); }
            catch (...) { showError(window, L"PPの設計JSONを開けませんでした。"); }
        }
        LocalFree(argv);
        winrt::check_bool(SetTimer(window, fileCheckTimer, fileCheckInterval, nullptr));

        ACCEL fileShortcuts[] = {
            {FVIRTKEY | FCONTROL, 'N', newCommand},
            {FVIRTKEY | FCONTROL, 'O', openCommand},
            {FVIRTKEY | FCONTROL, 'S', saveCommand},
            {FVIRTKEY | FCONTROL | FSHIFT, 'S', saveAsCommand}
        };
        HACCEL shortcuts = CreateAcceleratorTableW(fileShortcuts, ARRAYSIZE(fileShortcuts));
        MSG message{};
        int status;
        while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0)
        {
            if (shortcuts && TranslateAcceleratorW(window, shortcuts, &message)) continue;
            if (viewer.handleFieldKey(message)) continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (shortcuts) DestroyAcceleratorTable(shortcuts);
        return status < 0 ? 1 : static_cast<int>(message.wParam);
    }
    catch (...)
    {
        showError(nullptr, L"ppeを起動できませんでした。");
        return 1;
    }
}
