#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <ole2.h>
#include <shellapi.h>
#include <algorithm>
#include <string>
#include "../../resource.h"

extern "C" HWND WINAPI ListLoadW(HWND parent, WCHAR* file, int flags);
extern "C" int WINAPI ListLoadNextW(HWND parent, HWND view, WCHAR* file, int flags);

namespace {

constexpr wchar_t appName[] = L"MDViewer";
constexpr wchar_t windowClass[] = L"MDViewerWindow";
constexpr wchar_t openFilter[] = L"Markdown files (*.md)\0*.md\0";
constexpr wchar_t switchToNight[] = L"Switch to night theme";
constexpr wchar_t switchToDay[] = L"Switch to day theme";
constexpr wchar_t settingsKey[] = L"Software\\MDViewer";
constexpr wchar_t emptyViewThemeValue[] = L"EmptyViewNightMode";
constexpr int openCommand = 100;
constexpr int themeCommand = 101;
constexpr int openWidth = 160;
constexpr int openHeight = 52;
constexpr int hintGap = 8;
constexpr int hintHeight = 25;
constexpr int themeSize = 38;
constexpr int themeMargin = 12;
constexpr int themeIconSize = 24;
constexpr COLORREF nightBackground = RGB(21, 26, 36);

struct Viewer {
    HWND openButton = nullptr;
    HWND hint = nullptr;
    HWND themeButton = nullptr;
    HWND document = nullptr;
    HFONT buttonFont = nullptr;
    HFONT hintFont = nullptr;
    HBRUSH nightBrush = nullptr;
    HICON sunIcon = nullptr;
    HICON moonIcon = nullptr;
    bool openHovered = false;
    bool themeHovered = false;
    bool nightMode = false;
    bool opening = false;
    bool closePending = false;
};

void show_error(HWND window, const wchar_t* message) {
    MessageBoxW(window, message, appName, MB_OK | MB_ICONERROR);
}

bool load_night_mode() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, settingsKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;

    DWORD value = 0;
    DWORD type = 0;
    DWORD size = sizeof(value);
    const auto result = RegQueryValueExW(key, emptyViewThemeValue, nullptr, &type,
        reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(value) && value == 1;
}

void save_night_mode(bool nightMode) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, settingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;

    const DWORD value = nightMode ? 1 : 0;
    RegSetValueExW(key, emptyViewThemeValue, 0, REG_DWORD,
        reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
}

bool is_high_contrast() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)
        && (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

void redraw_empty_view(HWND window) {
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void layout(HWND window, const Viewer& viewer) {
    RECT client{};
    GetClientRect(window, &client);
    if (viewer.document) {
        MoveWindow(viewer.document, 0, 0, client.right, client.bottom, TRUE);
        return;
    }
    const int x = (client.right - openWidth) / 2;
    const int centeredY = (client.bottom - (openHeight + hintGap + hintHeight)) / 2;
    const int y = std::max(centeredY, themeMargin + themeSize);

    // Move the controls before repainting their new positions and the exposed background.
    constexpr UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW | SWP_NOCOPYBITS;
    SetWindowPos(viewer.openButton, nullptr, x, y, openWidth, openHeight, flags);
    SetWindowPos(viewer.hint, nullptr, x, y + openHeight + hintGap, openWidth, hintHeight, flags);
    SetWindowPos(viewer.themeButton, nullptr, client.right - themeMargin - themeSize, themeMargin,
        themeSize, themeSize, flags);
    redraw_empty_view(window);
}

HFONT make_font(int height, int weight) {
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

void draw_open_button(const DRAWITEMSTRUCT& button, const Viewer& viewer) {
    HDC dc = button.hDC;
    RECT rect = button.rcItem;
    const bool highContrast = is_high_contrast();
    const bool night = viewer.nightMode && !highContrast;
    FillRect(dc, &rect, night ? viewer.nightBrush : GetSysColorBrush(COLOR_WINDOW));

    const COLORREF accent = highContrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(31, 95, 210);
    COLORREF fill = accent;
    if (!highContrast && (button.itemState & ODS_SELECTED)) fill = RGB(23, 69, 163);
    else if (!highContrast && viewer.openHovered) fill = RGB(26, 82, 188);

    const int saved = SaveDC(dc);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    if ((button.itemState & ODS_FOCUS) && !(button.itemState & ODS_NOFOCUSRECT)) {
        SetDCBrushColor(dc, night ? RGB(128, 174, 255) : accent);
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 16, 16);
        InflateRect(&rect, -2, -2);
        SetDCBrushColor(dc, night ? nightBackground : GetSysColor(COLOR_WINDOW));
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 12, 12);
        InflateRect(&rect, -2, -2);
    } else {
        InflateRect(&rect, -4, -4);
    }
    SetDCBrushColor(dc, fill);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 10, 10);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255));
    if (viewer.buttonFont) SelectObject(dc, viewer.buttonFont);
    wchar_t label[16];
    GetWindowTextW(button.hwndItem, label, ARRAYSIZE(label));
    DrawTextW(dc, label, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RestoreDC(dc, saved);
}

void draw_theme_button(const DRAWITEMSTRUCT& button, const Viewer& viewer) {
    HDC dc = button.hDC;
    const RECT& rect = button.rcItem;
    const bool highContrast = is_high_contrast();
    const bool night = viewer.nightMode && !highContrast;
    const bool pressed = (button.itemState & ODS_SELECTED) != 0;
    const bool focused = (button.itemState & ODS_FOCUS) && !(button.itemState & ODS_NOFOCUSRECT);
    COLORREF fill;
    COLORREF border;
    if (highContrast) {
        fill = GetSysColor(pressed ? COLOR_HIGHLIGHT : COLOR_WINDOW);
        border = GetSysColor(COLOR_WINDOWTEXT);
    } else if (night) {
        fill = pressed ? RGB(55, 69, 91) : viewer.themeHovered ? RGB(45, 57, 76) : RGB(34, 43, 60);
        border = RGB(77, 91, 114);
    } else {
        fill = pressed ? RGB(218, 227, 241) : viewer.themeHovered ? RGB(232, 238, 248) : RGB(245, 247, 251);
        border = RGB(211, 219, 232);
    }

    FillRect(dc, &rect, night ? viewer.nightBrush : GetSysColorBrush(COLOR_WINDOW));
    const int saved = SaveDC(dc);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, border);
    SetDCBrushColor(dc, fill);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 12, 12);
    if (focused) {
        RECT focus = rect;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(dc, &focus);
    }

    const int x = (rect.left + rect.right - themeIconSize) / 2;
    const int y = (rect.top + rect.bottom - themeIconSize) / 2;
    const HICON icon = viewer.nightMode ? viewer.sunIcon : viewer.moonIcon;
    ICONINFO iconInfo{};
    bool drawn = false;
    if (highContrast && GetIconInfo(icon, &iconInfo)) {
        SelectObject(dc, GetSysColorBrush(pressed ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
        // Copy the existing background where the icon's AND mask is set.
        drawn = MaskBlt(dc, x, y, themeIconSize, themeIconSize, dc, x, y,
            iconInfo.hbmMask, 0, 0, MAKEROP4(SRCCOPY, PATCOPY)) != FALSE;
        DeleteObject(iconInfo.hbmMask);
        DeleteObject(iconInfo.hbmColor);
    }
    if (!drawn) {
        DrawIconEx(dc, x, y, icon, themeIconSize, themeIconSize, 0, nullptr, DI_NORMAL);
    }
    RestoreDC(dc, saved);
}

LRESULT CALLBACK button_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                             UINT_PTR subclassId, DWORD_PTR data) {
    auto& viewer = *reinterpret_cast<Viewer*>(data);
    bool& hovered = window == viewer.openButton ? viewer.openHovered : viewer.themeHovered;
    if (message == WM_MOUSEMOVE && !hovered) {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window};
        if (TrackMouseEvent(&tracking)) {
            hovered = true;
            InvalidateRect(window, nullptr, FALSE);
        }
    } else if (message == WM_MOUSELEAVE) {
        hovered = false;
        InvalidateRect(window, nullptr, FALSE);
    } else if (message == WM_KEYDOWN && wParam == VK_ESCAPE) {
        return SendMessageW(GetParent(window), message, wParam, lParam);
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, button_proc, subclassId);
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void open_file(HWND window, Viewer& viewer, const std::wstring& path) {
    if (viewer.opening) return;

    const DWORD capacity = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!capacity) {
        show_error(window, L"The selected file path could not be resolved.");
        return;
    }
    std::wstring fullPath(capacity, L'\0');
    wchar_t* filename = nullptr;
    const DWORD length = GetFullPathNameW(path.c_str(), capacity, fullPath.data(), &filename);
    if (!length || length >= capacity || !filename) {
        show_error(window, L"The selected file path could not be resolved.");
        return;
    }
    const wchar_t* extension = wcsrchr(filename, L'.');
    if (!extension || _wcsicmp(extension, L".md") != 0) {
        show_error(window, L"Choose a .md file.");
        return;
    }
    const DWORD attributes = GetFileAttributesW(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        show_error(window, L"The selected file could not be found or accessed.");
        return;
    }

    // The embedded browser dispatches window messages while loading a document.
    viewer.opening = true;
    bool opened;
    if (viewer.document) {
        opened = ListLoadNextW(window, viewer.document, fullPath.data(), 0) == 0;
    } else {
        viewer.document = ListLoadW(window, fullPath.data(), 0);
        opened = viewer.document != nullptr;
    }
    viewer.opening = false;

    if (viewer.closePending) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    } else if (opened) {
        ShowWindow(viewer.openButton, SW_HIDE);
        ShowWindow(viewer.hint, SW_HIDE);
        ShowWindow(viewer.themeButton, SW_HIDE);
        const std::wstring folder(fullPath.data(), static_cast<size_t>(filename - fullPath.data()));
        const std::wstring title = std::wstring(filename) + L" [" + folder + L"] - " + appName;
        SetWindowTextW(window, title.c_str());
        layout(window, viewer);
        SetFocus(viewer.document);
    } else {
        show_error(window, L"The selected file could not be opened.");
    }
}

void choose_file(HWND window, Viewer& viewer) {
    if (viewer.opening) return;

    std::wstring path(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFilter = openFilter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) {
        path.resize(wcslen(path.c_str()));
        open_file(window, viewer, path);
    } else if (CommDlgExtendedError()) {
        show_error(window, L"The Open dialog could not be displayed.");
    }
}

void drop_file(HWND window, Viewer& viewer, HDROP drop) {
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    const UINT length = count == 1 ? DragQueryFileW(drop, 0, nullptr, 0) : 0;
    std::wstring path(length + 1, L'\0');
    const UINT copied = length ? DragQueryFileW(drop, 0, path.data(), length + 1) : 0;
    DragFinish(drop);

    if (viewer.opening) return;
    if (count > 1) {
        show_error(window, L"Drop one .md file at a time.");
    } else if (copied) {
        path.resize(copied);
        open_file(window, viewer, path);
    }
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
    }
    auto* state = reinterpret_cast<Viewer*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state) return DefWindowProcW(window, message, wParam, lParam);
    Viewer& viewer = *state;

    switch (message) {
    case WM_CREATE: {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        viewer.openButton = CreateWindowExW(0, L"BUTTON", L"Open", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(openCommand)), creation->hInstance, nullptr);
        viewer.hint = CreateWindowExW(0, L"STATIC", L"Drop a .md file here",
            WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE,
            0, 0, 0, 0, window, nullptr, creation->hInstance, nullptr);
        viewer.themeButton = CreateWindowExW(0, L"BUTTON", viewer.nightMode ? switchToDay : switchToNight,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(themeCommand)), creation->hInstance, nullptr);
        viewer.nightBrush = CreateSolidBrush(nightBackground);
        viewer.sunIcon = static_cast<HICON>(LoadImageW(creation->hInstance, MAKEINTRESOURCEW(IDI_THEME_SUN),
            IMAGE_ICON, themeIconSize, themeIconSize, LR_SHARED));
        viewer.moonIcon = static_cast<HICON>(LoadImageW(creation->hInstance, MAKEINTRESOURCEW(IDI_THEME_MOON),
            IMAGE_ICON, themeIconSize, themeIconSize, LR_SHARED));
        if (!viewer.openButton || !viewer.hint || !viewer.themeButton || !viewer.nightBrush
                || !viewer.sunIcon || !viewer.moonIcon) return -1;
        viewer.buttonFont = make_font(16, FW_SEMIBOLD);
        viewer.hintFont = make_font(14, FW_NORMAL);
        if (viewer.hintFont) SendMessageW(viewer.hint, WM_SETFONT, reinterpret_cast<WPARAM>(viewer.hintFont), FALSE);
        SetWindowSubclass(viewer.openButton, button_proc, 1, reinterpret_cast<DWORD_PTR>(&viewer));
        SetWindowSubclass(viewer.themeButton, button_proc, 1, reinterpret_cast<DWORD_PTR>(&viewer));
        return 0;
    }
    case WM_DRAWITEM:
        if (wParam == openCommand) {
            draw_open_button(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), viewer);
            return TRUE;
        }
        if (wParam == themeCommand) {
            draw_theme_button(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), viewer);
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(lParam) == viewer.hint) {
            const HDC dc = reinterpret_cast<HDC>(wParam);
            const bool night = viewer.nightMode && !is_high_contrast();
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, night ? RGB(164, 176, 194) : GetSysColor(COLOR_GRAYTEXT));
            return reinterpret_cast<LRESULT>(night ? viewer.nightBrush : GetSysColorBrush(COLOR_WINDOW));
        }
        break;
    case WM_ERASEBKGND:
        if (!viewer.document && viewer.nightMode && !is_high_contrast()) {
            RECT client{};
            GetClientRect(window, &client);
            return FillRect(reinterpret_cast<HDC>(wParam), &client, viewer.nightBrush);
        }
        break;
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        if (!viewer.document) redraw_empty_view(window);
        break;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) layout(window, viewer);
        return 0;
    case WM_SETFOCUS:
        SetFocus(viewer.document ? viewer.document : viewer.openButton);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == openCommand) {
            choose_file(window, viewer);
            return 0;
        }
        if (LOWORD(wParam) == themeCommand && HIWORD(wParam) == BN_CLICKED && !viewer.document && !viewer.opening) {
            viewer.nightMode = !viewer.nightMode;
            save_night_mode(viewer.nightMode);
            SetWindowTextW(viewer.themeButton, viewer.nightMode ? switchToDay : switchToNight);
            redraw_empty_view(window);
            return 0;
        }
        break;
    case WM_DROPFILES:
        drop_file(window, viewer, reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            PostMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (viewer.opening) {
            viewer.closePending = true;
            return 0;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (viewer.buttonFont) DeleteObject(viewer.buttonFont);
        if (viewer.hintFont) DeleteObject(viewer.hintFont);
        if (viewer.nightBrush) DeleteObject(viewer.nightBrush);
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

int run_viewer(HINSTANCE instance, int show, const wchar_t* path) {
    WNDCLASSEXW windowType{};
    windowType.cbSize = sizeof(windowType);
    windowType.lpfnWndProc = window_proc;
    windowType.hInstance = instance;
    windowType.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_MDVIEWER));
    windowType.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_MDVIEWER), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    windowType.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowType.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    windowType.lpszClassName = windowClass;
    if (!RegisterClassExW(&windowType)) return 1;

    Viewer viewer;
    viewer.nightMode = load_night_mode();
    const HWND window = CreateWindowExW(WS_EX_ACCEPTFILES, windowClass, appName,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 960, 700,
        nullptr, nullptr, instance, &viewer);
    if (!window) return 1;

    ShowWindow(window, show);
    if (path) open_file(window, viewer, path);

    ACCEL openShortcut{FVIRTKEY | FCONTROL, 'O', openCommand};
    const HACCEL shortcuts = CreateAcceleratorTableW(&openShortcut, 1);
    MSG message{};
    BOOL result = 0;
    while (IsWindow(window) && (result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (!viewer.document && message.message == WM_KEYDOWN && message.wParam == VK_TAB
                && IsDialogMessageW(window, &message)) continue;
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE && IsChild(window, message.hwnd)) {
            SendMessageW(window, message.message, message.wParam, message.lParam);
        } else if (!shortcuts || !TranslateAcceleratorW(window, shortcuts, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (shortcuts) DestroyAcceleratorTable(shortcuts);
    if (IsWindow(window)) DestroyWindow(window);
    return result == -1 ? 1 : 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int argc = 0;
    const auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    if (argc > 2) {
        show_error(nullptr, L"Usage: MDViewer.exe [document.md]");
        LocalFree(argv);
        return 1;
    }

    int result = 1;
    if (SUCCEEDED(OleInitialize(nullptr))) {
        result = run_viewer(instance, show, argc == 2 ? argv[1] : nullptr);
        OleUninitialize();
        if (result) show_error(nullptr, L"The viewer could not start.");
    } else {
        show_error(nullptr, L"The Windows document renderer could not be initialized.");
    }
    LocalFree(argv);
    return result;
}
