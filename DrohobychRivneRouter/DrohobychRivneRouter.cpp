#define NOMINMAX
#include <algorithm>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>

#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include "DomainTypes.hpp"
#include "GraphModel.hpp"
#include "RoutingAlgorithms.hpp"
#include "PresetsRepository.hpp"
#include "MapTileService.hpp"
#include "MapRenderer.hpp"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace RouteCore;
using namespace RouteUI;

enum ControlID {
    IDC_CB_PRESET = 1001,
    IDC_BTN_LOAD_FILE,
    IDC_BTN_SAVE_SAMPLE,
    IDC_CB_START,
    IDC_CB_TARGET,
    IDC_TIME_DEP,
    IDC_CB_WEATHER,
    IDC_CB_TRANSPORT,
    IDC_CB_MAP_PROVIDER,
    IDC_CHK_PDR,
    IDC_CHK_M06,
    IDC_CHK_N17,
    IDC_CHK_T1416,
    IDC_SLIDER_ALPHA,
    IDC_LBL_ALPHA,
    IDC_BTN_CALC,
    IDC_BTN_BENCH,
    IDC_EDIT_REPORT,
    IDC_MAP_CANVAS
};

struct AppState {
    RouteGraph graph;
    TripContext ctx;
    int startNode = 0;
    int targetNode = 1;
    double alpha = 0.50;
    MapProvider mapProvider = MapProvider::GoogleRoadmap;
    MapViewport viewport;

    RouteResult resFastest;
    RouteResult resCheapest;
    RouteResult resAlpha;
    std::vector<AlphaBreakpoint> breakpoints;
};

static AppState g_app;
static MapTileService g_tileService;
static HFONT g_fontUI = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontMono = nullptr;

static bool g_isDraggingMap = false;
static bool g_trackingMouseLeave = false;
static POINT g_lastDragPt{};

static HWND g_hPreset = nullptr;
static HWND g_hStart = nullptr;
static HWND g_hTarget = nullptr;
static HWND g_hTime = nullptr;
static HWND g_hWeather = nullptr;
static HWND g_hTransport = nullptr;
static HWND g_hMapProvider = nullptr;
static HWND g_hChkPdr = nullptr;
static HWND g_hChkM06 = nullptr;
static HWND g_hChkN17 = nullptr;
static HWND g_hChkT1416 = nullptr;
static HWND g_hSliderAlpha = nullptr;
static HWND g_hLblAlpha = nullptr;
static HWND g_hReport = nullptr;
static HWND g_hCanvas = nullptr;

static std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring res(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), res.data(), len);
    return res;
}

static std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string res(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), res.data(), len, nullptr, nullptr);
    return res;
}

static std::wstring formatDuration(double totalMin) {
    int mins = static_cast<int>(std::round(totalMin));
    int h = mins / 60;
    int m = mins % 60;
    std::wostringstream oss;
    if (h > 0) oss << h << L" год " << m << L" хв";
    else oss << m << L" хв";
    return oss.str();
}

static std::wstring formatClock(int minuteOfDay) {
    int h = ((minuteOfDay / 60) % 24 + 24) % 24;
    int m = (minuteOfDay % 60 + 60) % 60;
    std::wostringstream oss;
    oss << std::setw(2) << std::setfill(L'0') << h << L":"
        << std::setw(2) << std::setfill(L'0') << m;
    return oss.str();
}

static std::wstring formatPath(const RouteGraph& g, const std::vector<int>& path) {
    std::wostringstream oss;
    for (size_t i = 0; i < path.size(); ++i) {
        oss << utf8ToWide(g.node(path[i]).name);
        if (i + 1 < path.size()) oss << L" → ";
    }
    return oss.str();
}

static void populateCityCombos() {
    SendMessageW(g_hStart, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_hTarget, CB_RESETCONTENT, 0, 0);

    for (const auto& nd : g_app.graph.nodes()) {
        std::wstring label = utf8ToWide(nd.name);
        SendMessageW(g_hStart, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        SendMessageW(g_hTarget, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }

    int n = g_app.graph.nodeCount();
    g_app.startNode = g_app.graph.findNodeIdByName("Дрогобич", 0);
    g_app.targetNode = g_app.graph.findNodeIdByName("Рівне", (n > 0) ? (n - 1) : 0);
    SendMessageW(g_hStart, CB_SETCURSEL, g_app.startNode, 0);
    SendMessageW(g_hTarget, CB_SETCURSEL, g_app.targetNode, 0);
}

static void readUiContext() {
    int sIdx = static_cast<int>(SendMessageW(g_hStart, CB_GETCURSEL, 0, 0));
    int tIdx = static_cast<int>(SendMessageW(g_hTarget, CB_GETCURSEL, 0, 0));
    if (sIdx >= 0) g_app.startNode = sIdx;
    if (tIdx >= 0) g_app.targetNode = tIdx;

    SYSTEMTIME st{};
    if (DateTime_GetSystemtime(g_hTime, &st) == GDT_VALID) {
        g_app.ctx.departureHour = st.wHour;
        g_app.ctx.departureMinute = st.wMinute;
    }

    int modeIdx = static_cast<int>(SendMessageW(g_hTransport, CB_GETCURSEL, 0, 0));
    if (modeIdx >= 0 && modeIdx <= 5) {
        g_app.ctx.mode = static_cast<TransportMode>(modeIdx);
    }

    int weatherIdx = static_cast<int>(SendMessageW(g_hWeather, CB_GETCURSEL, 0, 0));
    if (weatherIdx >= 0 && weatherIdx <= 3) {
        g_app.ctx.weather = static_cast<WeatherType>(weatherIdx);
    }

    int mapIdx = static_cast<int>(SendMessageW(g_hMapProvider, CB_GETCURSEL, 0, 0));
    if (mapIdx >= 0 && mapIdx <= 3) {
        g_app.mapProvider = static_cast<MapProvider>(mapIdx);
    }

    g_app.ctx.enablePdrStops = (SendMessageW(g_hChkPdr, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_app.ctx.roadworksM06 = (SendMessageW(g_hChkM06, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_app.ctx.snowCleaningN17 = (SendMessageW(g_hChkN17, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_app.ctx.accidentT1416 = (SendMessageW(g_hChkT1416, BM_GETCHECK, 0, 0) == BST_CHECKED);

    int pos = static_cast<int>(SendMessageW(g_hSliderAlpha, TBM_GETPOS, 0, 0));
    g_app.alpha = pos / 100.0;

    std::wostringstream lbl;
    lbl << L"Параметр переваги часу α = " << std::fixed << std::setprecision(2) << g_app.alpha;
    SetWindowTextW(g_hLblAlpha, lbl.str().c_str());
}

// Формування тексту підказки при наведенні на місто, знак, інцидент або зупинку за ПДР
static void updateHoverTooltip(int mouseX, int mouseY) {
    const MapHotspot* hit = nullptr;

    // Перевіряємо у зворотному порядку, щоб знаки/ДТП/ПДР поверх міст мали пріоритет
    for (auto it = g_app.viewport.hotspots.rbegin(); it != g_app.viewport.hotspots.rend(); ++it) {
        float dist = std::hypot(static_cast<float>(mouseX) - it->x, static_cast<float>(mouseY) - it->y);
        if (dist <= it->hitRadius) {
            hit = &(*it);
            break;
        }
    }

    if (!hit) {
        if (g_app.viewport.tooltip.visible) {
            g_app.viewport.tooltip.clear();
            InvalidateRect(g_hCanvas, nullptr, FALSE);
        }
        return;
    }

    // Якщо курсор лишається на тому самому об'єкті — не перераховуємо і не перемальовуємо
    if (g_app.viewport.tooltip.visible &&
        g_app.viewport.tooltip.kind == hit->kind &&
        g_app.viewport.tooltip.index == hit->index) {
        return;
    }

    HoverTooltip tip;
    tip.visible = true;
    tip.kind = hit->kind;
    tip.index = hit->index;
    tip.anchorX = hit->x;
    tip.anchorY = hit->y;

    int depMin = g_app.ctx.departureHour * 60 + g_app.ctx.departureMinute;

    if (hit->kind == HotspotKind::City && hit->index >= 0 && hit->index < g_app.graph.nodeCount()) {
        const auto& nd = g_app.graph.node(hit->index);
        std::wstring cityName = utf8ToWide(nd.name);

        if (hit->index == g_app.startNode) {
            tip.title = L"Пункт відправлення: " + cityName;
            tip.lines.push_back(L"Час виїзду: " + formatClock(depMin));
            tip.lines.push_back(L"Транспорт: " + utf8ToWide(RouteGraph::getVehicleProfile(g_app.ctx.mode).displayName));
        }
        else {
            bool onMainRoute = std::find(g_app.resAlpha.path.begin(), g_app.resAlpha.path.end(), hit->index) != g_app.resAlpha.path.end();
            tip.title = cityName + (hit->index == g_app.targetNode ? L" (фініш)" :
                onMainRoute ? L" (на обраному маршруті)" : L" (пункт графа)");

            RouteResult toCity = (hit->index == g_app.targetNode)
                ? g_app.resAlpha
                : RoutingEngine::findRouteDijkstra(g_app.graph, g_app.startNode, hit->index, g_app.alpha, g_app.ctx);

            if (!toCity.found) {
                tip.lines.push_back(L"Маршрут недоступний (дороги перекриті)");
            }
            else {
                std::wostringstream l1, l2, l3;
                l1 << std::fixed << std::setprecision(1)
                    << L"Їхати від м. " << utf8ToWide(g_app.graph.node(g_app.startNode).name)
                    << L": " << toCity.totalDistanceKm << L" км";
                tip.lines.push_back(l1.str());

                l2 << L"Час у дорозі: " << formatDuration(toCity.drivingTimeMin);
                if (!toCity.restStops.empty()) {
                    l2 << L" | З ПДР: " << formatDuration(toCity.totalTimeMin)
                        << L" (" << toCity.restStops.size() << L" зуп.)";
                }
                tip.lines.push_back(l2.str());

                int arrivalMin = depMin + static_cast<int>(std::round(toCity.totalTimeMin));
                l3 << std::fixed << std::setprecision(1)
                    << L"Прибуття: ~" << formatClock(arrivalMin)
                    << L" | Вартість: " << toCity.totalCostUah << L" грн";
                tip.lines.push_back(l3.str());
            }
        }
    }
    else if (hit->kind == HotspotKind::RoadSign &&
        hit->index >= 0 && hit->index < static_cast<int>(g_app.resAlpha.activeSigns.size())) {
        const auto& sg = g_app.resAlpha.activeSigns[hit->index];
        tip.title = L"Дорожній знак " + utf8ToWide(sg.code);
        tip.lines.push_back(utf8ToWide(sg.description));
        std::wostringstream coords;
        coords << std::fixed << std::setprecision(4)
            << L"Координати: " << sg.lat << L", " << sg.lon;
        tip.lines.push_back(coords.str());
    }
    else if (hit->kind == HotspotKind::Incident &&
        hit->index >= 0 && hit->index < static_cast<int>(g_app.resAlpha.activeIncidents.size())) {
        const auto& inc = g_app.resAlpha.activeIncidents[hit->index];
        tip.title = L"Інцидент на трасі " + utf8ToWide(inc.roadName);
        tip.lines.push_back(utf8ToWide(inc.description));
        std::wostringstream delay;
        delay << std::fixed << std::setprecision(0)
            << L"Додаткова затримка: +" << inc.delayMin << L" хв";
        tip.lines.push_back(delay.str());
    }
    else if (hit->kind == HotspotKind::PdrStop &&
        hit->index >= 0 && hit->index < static_cast<int>(g_app.resAlpha.restStops.size())) {
        const auto& st = g_app.resAlpha.restStops[hit->index];
        tip.title = L"Зупинка за ПДР (біля м. " + utf8ToWide(st.nearCity) + L")";
        std::wostringstream timeLn;
        timeLn << L"Прибуття: " << formatClock(st.arrivalMinuteOfDay)
            << L" | Відпочинок: " << st.durationMin << L" хв";
        tip.lines.push_back(timeLn.str());
        tip.lines.push_back(utf8ToWide(st.reason));
    }
    else {
        tip.clear();
    }

    g_app.viewport.tooltip = std::move(tip);
    InvalidateRect(g_hCanvas, nullptr, FALSE);
}

static void updateReportText() {
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(1);

    if (g_app.ctx.mode == TransportMode::AirplaneSim) {
        oss << L"[УВАГА] Цивільні авіарейси в Україні наразі не виконуються. "
            L"Активовано теоретичну симуляцію для перевірки моделі.\r\n\r\n";
    }

    if (!g_app.resAlpha.found) {
        oss << L"ПОМИЛКА ПОШУКУ МАРШРУТУ:\r\n"
            << utf8ToWide(g_app.resAlpha.errorMessage) << L"\r\n";
        SetWindowTextW(g_hReport, oss.str().c_str());
        return;
    }

    auto printLine = [&](const wchar_t* tag, const RouteResult& r) {
        oss << tag << L"\r\n"
            << L"  Шлях: " << formatPath(g_app.graph, r.path) << L"\r\n"
            << L"  Відстань: " << r.totalDistanceKm << L" км | "
            << L"В дорозі: " << formatDuration(r.drivingTimeMin) << L" | "
            << L"Разом (з ПДР): " << formatDuration(r.totalTimeMin) << L" | "
            << L"Вартість: " << r.totalCostUah << L" грн\r\n"
            << L"  Дейкстра: порівнянь=" << r.metrics.comparisons
            << L", релаксацій=" << r.metrics.relaxations
            << L", час=" << std::setprecision(2) << r.metrics.elapsedMicroseconds << L" мкс"
            << std::setprecision(1) << L"\r\n";
        };

    printLine(L"[СИНІЙ] НАЙШВИДШИЙ МАРШРУТ (α = 1.00):", g_app.resFastest);
    printLine(L"[ЗЕЛЕНИЙ] НАЙДЕШЕВШИЙ МАРШРУТ (α = 0.00):", g_app.resCheapest);

    std::wostringstream alphaHeader;
    alphaHeader << L"[ФІОЛЕТОВИЙ] ОБРАНИЙ МАРШРУТ (α = " << std::fixed << std::setprecision(2) << g_app.alpha << L"):";
    printLine(alphaHeader.str().c_str(), g_app.resAlpha);

    oss << L"\r\n--- ДОСЛІДЖЕННЯ ПЕРЕМИКАННЯ МАРШРУТУ ЗА α ∈ [0, 1] ---\r\n";
    if (g_app.breakpoints.empty()) {
        oss << L"За поточних умов один і той самий маршрут є оптимальним для всіх α.\r\n";
    }
    else {
        for (size_t i = 0; i < g_app.breakpoints.size(); ++i) {
            const auto& bp = g_app.breakpoints[i];
            oss << L"  Точка перемикання #" << (i + 1) << L": α* = "
                << std::setprecision(4) << bp.alpha << std::setprecision(1) << L"\r\n"
                << L"    До α*:    " << formatPath(g_app.graph, bp.routeBefore) << L"\r\n"
                << L"    Після α*: " << formatPath(g_app.graph, bp.routeAfter) << L"\r\n";
        }
    }

    oss << L"\r\n--- ЗУПИНКИ ЗА ПДР (виїзд о "
        << formatClock(g_app.ctx.departureHour * 60 + g_app.ctx.departureMinute) << L") ---\r\n";
    if (g_app.resAlpha.restStops.empty()) {
        oss << L"  Обов'язкові зупинки на обраному маршруті не потрібні (або вимкнені).\r\n";
    }
    else {
        for (const auto& s : g_app.resAlpha.restStops) {
            oss << L"  • Біля м. " << utf8ToWide(s.nearCity)
                << L" о " << formatClock(s.arrivalMinuteOfDay)
                << L" (" << s.durationMin << L" хв) — " << utf8ToWide(s.reason) << L"\r\n";
        }
    }

    if (!g_app.resAlpha.activeIncidents.empty()) {
        oss << L"\r\n--- АКТИВНІ ІНЦИДЕНТИ НА ОБРАНОМУ МАРШРУТІ ---\r\n";
        for (const auto& inc : g_app.resAlpha.activeIncidents) {
            oss << L"  ! [" << utf8ToWide(inc.roadName) << L"] " << utf8ToWide(inc.description)
                << L" (+" << inc.delayMin << L" хв)\r\n";
        }
    }

    if (!g_app.resAlpha.activeSigns.empty()) {
        oss << L"\r\n--- ДОРОЖНІ ЗНАКИ ТА ОБМЕЖЕННЯ НА МАРШРУТІ ---\r\n";
        for (const auto& sg : g_app.resAlpha.activeSigns) {
            oss << L"  • Знак " << utf8ToWide(sg.code) << L": " << utf8ToWide(sg.description) << L"\r\n";
        }
    }

    SetWindowTextW(g_hReport, oss.str().c_str());
}

static void runCalculations() {
    readUiContext();
    g_app.viewport.tooltip.clear();

    g_app.resFastest = RoutingEngine::findRouteDijkstra(g_app.graph, g_app.startNode, g_app.targetNode, 1.0, g_app.ctx);
    g_app.resCheapest = RoutingEngine::findRouteDijkstra(g_app.graph, g_app.startNode, g_app.targetNode, 0.0, g_app.ctx);
    g_app.resAlpha = RoutingEngine::findRouteDijkstra(g_app.graph, g_app.startNode, g_app.targetNode, g_app.alpha, g_app.ctx);
    g_app.breakpoints = RoutingEngine::analyzeAlphaSensitivity(g_app.graph, g_app.startNode, g_app.targetNode, g_app.ctx, 100);

    updateReportText();
    InvalidateRect(g_hCanvas, nullptr, FALSE);
}

static void loadPreset(int presetIndex) {
    if (presetIndex == 0) {
        g_app.graph = PresetsRepository::createStandardWesternUkraine();
    }
    else if (presetIndex == 1) {
        g_app.graph = PresetsRepository::createBlockedEdgeCase();
    }
    else {
        g_app.graph = PresetsRepository::createComplexAlphaCase();
    }
    g_app.viewport.reset();
    populateCityCombos();
    runCalculations();
}

static void applyMapZoom(short wheelDelta) {
    double factor = (wheelDelta > 0) ? 1.22 : (1.0 / 1.22);
    g_app.viewport.zoomMult = (std::max)(0.65, (std::min)(14.0, g_app.viewport.zoomMult * factor));
    g_app.viewport.tooltip.clear();
    InvalidateRect(g_hCanvas, nullptr, FALSE);
}

static LRESULT CALLBACK MapCanvasProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        MapRenderer::render(
            hwnd, g_app.graph, g_app.startNode, g_app.targetNode,
            g_app.resFastest, g_app.resCheapest, g_app.resAlpha,
            g_app.mapProvider, g_tileService, g_app.viewport);
        return 0;

    case WM_TILES_UPDATED:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
        g_isDraggingMap = true;
        g_app.viewport.tooltip.clear();
        g_lastDragPt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        SetCapture(hwnd);
        SetCursor(LoadCursor(nullptr, IDC_SIZEALL));
        return 0;

    case WM_MOUSEMOVE: {
        if (!g_trackingMouseLeave) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_trackingMouseLeave = true;
        }
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        if (g_isDraggingMap) {
            int dx = x - g_lastDragPt.x;
            int dy = y - g_lastDragPt.y;
            g_lastDragPt = { x, y };

            if (g_app.viewport.lastScale > 1.0) {
                g_app.viewport.panMx -= dx / g_app.viewport.lastScale;
                g_app.viewport.panMy -= dy / g_app.viewport.lastScale;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        else {
            updateHoverTooltip(x, y);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_trackingMouseLeave = false;
        if (g_app.viewport.tooltip.visible) {
            g_app.viewport.tooltip.clear();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_isDraggingMap) {
            g_isDraggingMap = false;
            ReleaseCapture();
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        g_app.viewport.reset();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOUSEWHEEL:
        applyMapZoom(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void handleLoadGraphFile(HWND hwnd) {
    wchar_t fileBuf[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Текстові файли графа (*.txt)\0*.txt\0Усі файли (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

    if (GetOpenFileNameW(&ofn)) {
        std::string err;
        if (g_app.graph.loadFromFile(wideToUtf8(fileBuf), err)) {
            g_app.viewport.reset();
            populateCityCombos();
            runCalculations();
            MessageBoxW(hwnd, L"Власний граф успішно завантажено!", L"Завантаження графа", MB_OK | MB_ICONINFORMATION);
        }
        else {
            MessageBoxW(hwnd, utf8ToWide(err).c_str(), L"Помилка файлу", MB_OK | MB_ICONERROR);
        }
    }
}

static void handleSaveSampleGraph(HWND hwnd) {
    std::ofstream fout("sample_graph.txt");
    if (!fout.is_open()) {
        MessageBoxW(hwnd, L"Не вдалося створити файл sample_graph.txt", L"Помилка", MB_OK | MB_ICONERROR);
        return;
    }
    fout << "# Формат: NODE id lat lon назва\n"
        << "# Формат: EDGE from to km speedLimit urbanRatio busFare marshrutkaFare roadName\n"
        << "NODE 0 49.3500 23.5056 Дрогобич\n"
        << "NODE 1 49.8397 24.0297 Львів\n"
        << "NODE 2 50.0833 25.1478 Броди\n"
        << "NODE 3 50.7472 25.3254 Луцьк\n"
        << "NODE 4 50.6199 26.2516 Рівне\n"
        << "EDGE 0 1 85 90 0.45 155 170 Т1416\n"
        << "EDGE 1 2 100 110 0.12 215 240 М06\n"
        << "EDGE 2 4 102 110 0.12 230 260 М06\n"
        << "EDGE 1 3 150 90 0.25 270 295 Н17\n"
        << "EDGE 3 4 72 90 0.20 145 160 Н22\n";
    fout.close();
    MessageBoxW(hwnd,
        L"Збережено шаблон sample_graph.txt у папку проєкту.\nМожеш відкрити його кнопкою «Завантажити .txt».",
        L"Шаблон збережено", MB_OK | MB_ICONINFORMATION);
}

static void handleBenchmark(HWND hwnd) {
    readUiContext();
    auto b = RoutingEngine::runBenchmark(g_app.graph, g_app.startNode, g_app.targetNode, g_app.alpha, g_app.ctx, 100);
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << L"Порівняння алгоритмів (" << b.runs << L" запусків, узагальнення — медіана):\n\n"
        << L"1. Власний Дейкстра (бінарна купа):\n"
        << L"   • Медіана часу: " << b.dijkstraMedianUs << L" мкс\n"
        << L"   • Операцій (порівняння + релаксації): " << b.dijkstraOps << L"\n\n"
        << L"2. Перевірочний Беллман–Форд:\n"
        << L"   • Медіана часу: " << b.bellmanMedianUs << L" мкс\n"
        << L"   • Операцій (порівняння + релаксації): " << b.bellmanOps << L"\n\n"
        << L"Максимальна розбіжність цільової функції: " << std::setprecision(8) << b.maxDiff
        << L"\n(0.00000000 підтверджує коректність власного алгоритму!)";
    MessageBoxW(hwnd, oss.str().c_str(), L"Дослідження алгоритмів (Вимога №5)", MB_OK | MB_ICONINFORMATION);
}

static void createControls(HWND hwnd) {
    auto addLabel = [&](const wchar_t* text, int x, int y, int w, int h, bool bold = false, int id = 0) {
        HWND lbl = CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE,
            x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? g_fontBold : g_fontUI), TRUE);
        return lbl;
        };

    int x = 14, w = 315, y = 10;

    addLabel(L"Набір даних (Вимога №4):", x, y, w, 18, true);
    y += 19;
    g_hPreset = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, w, 140, hwnd, reinterpret_cast<HMENU>(IDC_CB_PRESET), nullptr, nullptr);
    SendMessageW(g_hPreset, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    SendMessageW(g_hPreset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1. Звичайний: Дрогобич — Рівне (18 пунктів)"));
    SendMessageW(g_hPreset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2. Граничний: Перекриті в'їзди"));
    SendMessageW(g_hPreset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3. Складний: Точки перемикання α*"));
    SendMessageW(g_hPreset, CB_SETCURSEL, 0, 0);
    y += 28;

    HWND bLoad = CreateWindowW(L"BUTTON", L"Завантажити .txt", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        x, y, 152, 25, hwnd, reinterpret_cast<HMENU>(IDC_BTN_LOAD_FILE), nullptr, nullptr);
    HWND bSample = CreateWindowW(L"BUTTON", L"Створити шаблон", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        x + 163, y, 152, 25, hwnd, reinterpret_cast<HMENU>(IDC_BTN_SAVE_SAMPLE), nullptr, nullptr);
    SendMessageW(bLoad, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    SendMessageW(bSample, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    y += 33;

    addLabel(L"Звідки:", x, y, 150, 18, true);
    addLabel(L"Куди:", x + 163, y, 150, 18, true);
    y += 19;
    g_hStart = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, 152, 260, hwnd, reinterpret_cast<HMENU>(IDC_CB_START), nullptr, nullptr);
    g_hTarget = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 163, y, 152, 260, hwnd, reinterpret_cast<HMENU>(IDC_CB_TARGET), nullptr, nullptr);
    SendMessageW(g_hStart, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    SendMessageW(g_hTarget, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    y += 32;

    addLabel(L"Час виїзду (годинник):", x, y, 152, 18, true);
    addLabel(L"Погода:", x + 163, y, 152, 18, true);
    y += 19;
    g_hTime = CreateWindowW(DATETIMEPICK_CLASSW, L"", WS_CHILD | WS_VISIBLE | DTS_TIMEFORMAT | DTS_UPDOWN,
        x, y, 152, 25, hwnd, reinterpret_cast<HMENU>(IDC_TIME_DEP), nullptr, nullptr);
    SendMessageW(g_hTime, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    DateTime_SetFormat(g_hTime, L"HH:mm");
    SYSTEMTIME st{};
    GetLocalTime(&st);
    st.wHour = 8; st.wMinute = 0; st.wSecond = 0;
    DateTime_SetSystemtime(g_hTime, GDT_VALID, &st);

    g_hWeather = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
        x + 163, y, 152, 140, hwnd, reinterpret_cast<HMENU>(IDC_CB_WEATHER), nullptr, nullptr);
    SendMessageW(g_hWeather, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    SendMessageW(g_hWeather, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ясно (100%)"));
    SendMessageW(g_hWeather, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Дощ (-15%)"));
    SendMessageW(g_hWeather, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Сніг (-28%)"));
    SendMessageW(g_hWeather, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ожеледиця (-42%)"));
    SendMessageW(g_hWeather, CB_SETCURSEL, 0, 0);
    y += 33;

    addLabel(L"Вид транспорту:", x, y, w, 18, true);
    y += 19;
    g_hTransport = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
        x, y, w, 180, hwnd, reinterpret_cast<HMENU>(IDC_CB_TRANSPORT), nullptr, nullptr);
    SendMessageW(g_hTransport, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    SendMessageW(g_hTransport, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Автомобіль (пальне + знос)"));
    SendMessageW(g_hTransport, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Автобус (міжміський)"));
    SendMessageW(g_hTransport, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Маршрутка"));
    SendMessageW(g_hTransport, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Велосипед"));
    SendMessageW(g_hTransport, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Пішки"));
    SendMessageW(g_hTransport, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Літак (теоретична симуляція)"));
    SendMessageW(g_hTransport, CB_SETCURSEL, 0, 0);
    y += 33;

    addLabel(L"Підкладка карти:", x, y, w, 18, true);
    y += 19;
    g_hMapProvider = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
        x, y, w, 150, hwnd, reinterpret_cast<HMENU>(IDC_CB_MAP_PROVIDER), nullptr, nullptr);
    SendMessageW(g_hMapProvider, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    SendMessageW(g_hMapProvider, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Google Карта (схема)"));
    SendMessageW(g_hMapProvider, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Google Супутник + назви (гібрид)"));
    SendMessageW(g_hMapProvider, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"OpenStreetMap"));
    SendMessageW(g_hMapProvider, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Офлайн-схема (без інтернету)"));
    SendMessageW(g_hMapProvider, CB_SETCURSEL, 0, 0);
    y += 33;

    addLabel(L"Дорожні умови та ПДР:", x, y, w, 18, true);
    y += 20;
    auto addCheck = [&](const wchar_t* text, int id, bool checked) {
        HWND cb = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            x, y, w, 21, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        SendMessageW(cb, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
        if (checked) SendMessageW(cb, BM_SETCHECK, BST_CHECKED, 0);
        y += 22;
        return cb;
        };

    g_hChkPdr = addCheck(L"Зупинки за ПДР (втома / нічна сонливість)", IDC_CHK_PDR, true);
    g_hChkM06 = addCheck(L"Ремонт на трасі М06 біля Бродів (+42 хв)", IDC_CHK_M06, false);
    g_hChkN17 = addCheck(L"Чистка доріг спецтехнікою Н17 (+25 хв)", IDC_CHK_N17, false);
    g_hChkT1416 = addCheck(L"ДТП на ділянці Т1416 Меденичі (+35 хв)", IDC_CHK_T1416, false);
    y += 8;

    g_hLblAlpha = addLabel(L"Параметр переваги часу α = 0.50", x, y, w, 18, true, IDC_LBL_ALPHA);
    y += 20;
    g_hSliderAlpha = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS,
        x, y, w, 30, hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_ALPHA), nullptr, nullptr);
    SendMessageW(g_hSliderAlpha, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
    SendMessageW(g_hSliderAlpha, TBM_SETTICFREQ, 10, 0);
    SendMessageW(g_hSliderAlpha, TBM_SETPOS, TRUE, 50);
    y += 32;

    addLabel(L"0.00 = найдешевший", x, y, 155, 18, false);
    HWND lblFast = CreateWindowW(L"STATIC", L"1.00 = найшвидший", WS_CHILD | WS_VISIBLE | SS_RIGHT,
        x + 160, y, 155, 18, hwnd, nullptr, nullptr, nullptr);
    SendMessageW(lblFast, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);
    y += 26;

    HWND bCalc = CreateWindowW(L"BUTTON", L"Побудувати маршрути", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        x, y, w, 34, hwnd, reinterpret_cast<HMENU>(IDC_BTN_CALC), nullptr, nullptr);
    SendMessageW(bCalc, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontBold), TRUE);
    y += 42;

    HWND bBench = CreateWindowW(L"BUTTON", L"Дослідження: Дейкстра vs Беллман–Форд",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        x, y, w, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_BENCH), nullptr, nullptr);
    SendMessageW(bBench, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUI), TRUE);

    g_hCanvas = CreateWindowW(L"MapCanvasClass", L"", WS_CHILD | WS_VISIBLE,
        345, 10, 900, 460, hwnd, reinterpret_cast<HMENU>(IDC_MAP_CANVAS), nullptr, nullptr);

    g_hReport = CreateWindowW(L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
        ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
        345, 480, 900, 270, hwnd, reinterpret_cast<HMENU>(IDC_EDIT_REPORT), nullptr, nullptr);
    SendMessageW(g_hReport, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontMono), TRUE);
}

static void layoutRightPanel(HWND hwnd) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    int leftW = 345;
    int rightW = (std::max)(300, static_cast<int>(rc.right) - leftW - 14);
    int totalH = (std::max)(400, static_cast<int>(rc.bottom) - 22);
    int canvasH = static_cast<int>(totalH * 0.62);
    int reportH = totalH - canvasH - 10;

    MoveWindow(g_hCanvas, leftW, 10, rightW, canvasH, TRUE);
    MoveWindow(g_hReport, leftW, 10 + canvasH + 10, rightW, reportH, TRUE);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        createControls(hwnd);
        g_tileService.start(g_hCanvas);
        loadPreset(0);
        layoutRightPanel(hwnd);
        return 0;

    case WM_SIZE:
        layoutRightPanel(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 1040;
        mmi->ptMinTrackSize.y = 680;
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT canvasRc{};
        GetWindowRect(g_hCanvas, &canvasRc);
        if (PtInRect(&canvasRc, pt)) {
            applyMapZoom(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        break;
    }

    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lp) == g_hSliderAlpha) {
            runCalculations();
        }
        return 0;

    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm->idFrom == IDC_TIME_DEP && nm->code == DTN_DATETIMECHANGE) {
            runCalculations();
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);

        if (id == IDC_CB_PRESET && code == CBN_SELCHANGE) {
            int idx = static_cast<int>(SendMessageW(g_hPreset, CB_GETCURSEL, 0, 0));
            loadPreset(idx);
        }
        else if ((id == IDC_CB_START || id == IDC_CB_TARGET ||
            id == IDC_CB_TRANSPORT || id == IDC_CB_WEATHER ||
            id == IDC_CB_MAP_PROVIDER) && code == CBN_SELCHANGE) {
            runCalculations();
        }
        else if (id == IDC_CHK_PDR || id == IDC_CHK_M06 ||
            id == IDC_CHK_N17 || id == IDC_CHK_T1416 || id == IDC_BTN_CALC) {
            runCalculations();
        }
        else if (id == IDC_BTN_LOAD_FILE) {
            handleLoadGraphFile(hwnd);
        }
        else if (id == IDC_BTN_SAVE_SAMPLE) {
            handleSaveSampleGraph(hwnd);
        }
        else if (id == IDC_BTN_BENCH) {
            handleBenchmark(hwnd);
        }
        return 0;
    }

    case WM_DESTROY:
        g_tileService.shutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(_In_ HINSTANCE hInst, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int nCmdShow) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_DATE_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr);

    g_fontUI = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontBold = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontMono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

    WNDCLASSW canvasWc{};
    canvasWc.style = CS_DBLCLKS;
    canvasWc.lpfnWndProc = MapCanvasProc;
    canvasWc.hInstance = hInst;
    canvasWc.lpszClassName = L"MapCanvasClass";
    canvasWc.hCursor = LoadCursor(nullptr, IDC_HAND);
    RegisterClassW(&canvasWc);

    WNDCLASSW wc{};
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"DrohobychRivneRouterWnd";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowW(
        L"DrohobychRivneRouterWnd",
        L"Варіант 11 — Оптимальний маршрут за часом і вартістю (Дрогобич — Рівне)",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 780,
        nullptr, nullptr, hInst, nullptr);

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    DeleteObject(g_fontUI);
    DeleteObject(g_fontBold);
    DeleteObject(g_fontMono);
    Gdiplus::GdiplusShutdown(gdiToken);
    return 0;
}