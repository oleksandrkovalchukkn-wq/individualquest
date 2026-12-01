#pragma once

#define NOMINMAX
#include <algorithm>
namespace Gdiplus {
    using std::min;
    using std::max;
}

#include <windows.h>
#include <gdiplus.h>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#include "GraphModel.hpp"
#include "MapTileService.hpp"

namespace RouteUI {

    constexpr double PI = 3.14159265358979323846;

    enum class HotspotKind {
        None = 0,
        City,
        RoadSign,
        Incident,
        PdrStop
    };

    struct MapHotspot {
        HotspotKind kind = HotspotKind::None;
        int index = -1; // nodeId для City або індекс у відповідному векторі resAlpha
        float x = 0.0f;
        float y = 0.0f;
        float hitRadius = 11.0f;
    };

    struct HoverTooltip {
        bool visible = false;
        HotspotKind kind = HotspotKind::None;
        int index = -1;
        float anchorX = 0.0f;
        float anchorY = 0.0f;
        std::wstring title;
        std::vector<std::wstring> lines;

        void clear() {
            visible = false;
            kind = HotspotKind::None;
            index = -1;
            title.clear();
            lines.clear();
        }
    };

    struct MapViewport {
        double zoomMult = 1.0;
        double panMx = 0.0;
        double panMy = 0.0;
        double lastScale = 100000.0;
        std::vector<MapHotspot> hotspots;
        HoverTooltip tooltip;

        void reset() {
            zoomMult = 1.0;
            panMx = 0.0;
            panMy = 0.0;
            tooltip.clear();
        }
    };

    // Проєкція Web Mercator (EPSG:3857) — 100% збіг із Google Maps та OpenStreetMap
    struct MercatorProjection {
        double centerMx = 0.5;
        double centerMy = 0.5;
        double worldScalePx = 100000.0;
        float centerScreenX = 300.0f;
        float centerScreenY = 200.0f;

        static double lonToMx(double lon) {
            return (lon + 180.0) / 360.0;
        }

        static double latToMy(double lat) {
            double clamped = (std::max)(-85.0511, (std::min)(85.0511, lat));
            double rad = clamped * PI / 180.0;
            return (1.0 - std::asinh(std::tan(rad)) / PI) * 0.5;
        }

        Gdiplus::PointF toScreen(double lat, double lon) const {
            double mx = lonToMx(lon);
            double my = latToMy(lat);
            float sx = centerScreenX + static_cast<float>((mx - centerMx) * worldScalePx);
            float sy = centerScreenY + static_cast<float>((my - centerMy) * worldScalePx);
            return { sx, sy };
        }

        Gdiplus::PointF mercatorToScreen(double mx, double my) const {
            float sx = centerScreenX + static_cast<float>((mx - centerMx) * worldScalePx);
            float sy = centerScreenY + static_cast<float>((my - centerMy) * worldScalePx);
            return { sx, sy };
        }

        double screenXToMx(float sx) const {
            return centerMx + (sx - centerScreenX) / worldScalePx;
        }

        double screenYToMy(float sy) const {
            return centerMy + (sy - centerScreenY) / worldScalePx;
        }
    };

    class MapRenderer {
    public:
        static void render(
            HWND hwnd,
            const RouteCore::RouteGraph& graph,
            int startNode,
            int targetNode,
            const RouteCore::RouteResult& resFastest,
            const RouteCore::RouteResult& resCheapest,
            const RouteCore::RouteResult& resAlpha,
            MapProvider provider,
            MapTileService& tileService,
            MapViewport& viewport) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = (std::max)(1, static_cast<int>(rc.right - rc.left));
            int h = (std::max)(1, static_cast<int>(rc.bottom - rc.top));

            viewport.hotspots.clear();

            Gdiplus::Bitmap backBuffer(w, h, PixelFormat32bppPARGB);
            Gdiplus::Graphics gr(&backBuffer);
            gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            gr.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
            gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            gr.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 240, 244, 248));
            gr.FillRectangle(&bgBrush, 0, 0, w, h);

            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font cityFont(&ff, 8.8f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font smallFont(&ff, 7.6f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::Font tipTitleFont(&ff, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font tipBodyFont(&ff, 8.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::SolidBrush darkText(Gdiplus::Color(255, 24, 34, 48));
            Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));

            bool isRealMap = (provider != MapProvider::OfflineScheme);

            if (graph.nodeCount() > 0) {
                double minMx = 1.0, maxMx = 0.0, minMy = 1.0, maxMy = 0.0;
                for (const auto& nd : graph.nodes()) {
                    double mx = MercatorProjection::lonToMx(nd.lon);
                    double my = MercatorProjection::latToMy(nd.lat);
                    minMx = (std::min)(minMx, mx);
                    maxMx = (std::max)(maxMx, mx);
                    minMy = (std::min)(minMy, my);
                    maxMy = (std::max)(maxMy, my);
                }

                double spanMx = (std::max)(0.0005, maxMx - minMx);
                double spanMy = (std::max)(0.0005, maxMy - minMy);

                float usableW = (std::max)(120.0f, static_cast<float>(w) - 160.0f);
                float usableH = (std::max)(120.0f, static_cast<float>(h) - 110.0f);
                double baseScale = (std::min)(usableW / spanMx, usableH / spanMy);

                MercatorProjection proj;
                proj.worldScalePx = baseScale * viewport.zoomMult;
                proj.centerMx = 0.5 * (minMx + maxMx) + viewport.panMx;
                proj.centerMy = 0.5 * (minMy + maxMy) + viewport.panMy;
                proj.centerScreenX = static_cast<float>(w) * 0.52f;
                proj.centerScreenY = static_cast<float>(h) * 0.52f;
                viewport.lastScale = proj.worldScalePx;

                // 1. Тайли Google / OpenStreetMap або сітка
                if (isRealMap) {
                    double exactZoom = std::log2(proj.worldScalePx / 256.0);
                    int tileZ = static_cast<int>(std::round(exactZoom + 0.15));
                    tileZ = (std::max)(5, (std::min)(14, tileZ));
                    int nTiles = 1 << tileZ;

                    double leftMx = proj.screenXToMx(0.0f);
                    double rightMx = proj.screenXToMx(static_cast<float>(w));
                    double topMy = proj.screenYToMy(0.0f);
                    double botMy = proj.screenYToMy(static_cast<float>(h));

                    int minTx = static_cast<int>(std::floor(leftMx * nTiles));
                    int maxTx = static_cast<int>(std::floor(rightMx * nTiles));
                    int minTy = (std::max)(0, static_cast<int>(std::floor(topMy * nTiles)));
                    int maxTy = (std::min)(nTiles - 1, static_cast<int>(std::floor(botMy * nTiles)));

                    int drawnCount = 0;
                    for (int ty = minTy; ty <= maxTy; ++ty) {
                        for (int tx = minTx; tx <= maxTx; ++tx) {
                            if (++drawnCount > 80) break;
                            int wrapTx = ((tx % nTiles) + nTiles) % nTiles;

                            auto p1 = proj.mercatorToScreen(static_cast<double>(tx) / nTiles, static_cast<double>(ty) / nTiles);
                            auto p2 = proj.mercatorToScreen(static_cast<double>(tx + 1) / nTiles, static_cast<double>(ty + 1) / nTiles);
                            float tw = p2.X - p1.X;
                            float th = p2.Y - p1.Y;

                            auto bmp = tileService.requestTile(provider, tileZ, wrapTx, ty);
                            if (bmp) {
                                gr.DrawImage(bmp.get(), p1.X, p1.Y, tw + 0.5f, th + 0.5f);
                            }
                            else {
                                Gdiplus::Pen placeholderPen(Gdiplus::Color(255, 218, 226, 236), 1.0f);
                                gr.DrawRectangle(&placeholderPen, p1.X, p1.Y, tw, th);
                            }
                        }
                    }
                }
                else {
                    Gdiplus::Pen gridPen(Gdiplus::Color(255, 224, 232, 240), 1.0f);
                    for (int gx = 60; gx < w; gx += 80) gr.DrawLine(&gridPen, gx, 0, gx, h);
                    for (int gy = 50; gy < h; gy += 70) gr.DrawLine(&gridPen, 0, gy, w, gy);
                }

                // 2. Ребра графа
                Gdiplus::Pen roadPen(
                    isRealMap ? Gdiplus::Color(135, 51, 65, 85) : Gdiplus::Color(255, 190, 200, 214),
                    isRealMap ? 1.8f : 2.3f);
                Gdiplus::Pen closedPen(Gdiplus::Color(220, 220, 38, 38), 2.2f);
                closedPen.SetDashStyle(Gdiplus::DashStyleDot);

                for (int u = 0; u < graph.nodeCount(); ++u) {
                    for (const auto& e : graph.edgesFrom(u)) {
                        if (e.from >= e.to) continue;
                        auto p1 = proj.toScreen(graph.node(e.from).lat, graph.node(e.from).lon);
                        auto p2 = proj.toScreen(graph.node(e.to).lat, graph.node(e.to).lon);
                        gr.DrawLine(e.isClosed ? &closedPen : &roadPen, p1, p2);

                        if (!isRealMap) {
                            std::wostringstream roadLbl;
                            roadLbl << toWide(e.roadName) << L" (" << static_cast<int>(e.distanceKm) << L")";
                            Gdiplus::PointF mid((p1.X + p2.X) * 0.5f - 18.0f, (p1.Y + p2.Y) * 0.5f - 11.0f);
                            Gdiplus::SolidBrush mutedText(Gdiplus::Color(255, 100, 116, 139));
                            gr.DrawString(roadLbl.str().c_str(), -1, &smallFont, mid, &mutedText);
                        }
                    }
                }

                // 3. Три кольорові маршрути
                if (resFastest.found) {
                    drawPolylineWithHalo(gr, graph, proj, resFastest.path, Gdiplus::Color(235, 37, 99, 235), 4.8f, -3.8f, false);
                }
                if (resCheapest.found) {
                    drawPolylineWithHalo(gr, graph, proj, resCheapest.path, Gdiplus::Color(235, 22, 163, 74), 4.8f, +3.8f, false);
                }
                if (resAlpha.found) {
                    drawPolylineWithHalo(gr, graph, proj, resAlpha.path, Gdiplus::Color(250, 147, 51, 234), 3.4f, 0.0f, true);
                }

                // 4. Міста + реєстрація інтерактивних точок наведення
                Gdiplus::SolidBrush pillBg(Gdiplus::Color(225, 255, 255, 255));
                Gdiplus::Pen pillBorder(Gdiplus::Color(180, 148, 163, 184), 1.0f);
                Gdiplus::SolidBrush hoverGlow(Gdiplus::Color(85, 37, 99, 235));

                for (const auto& nd : graph.nodes()) {
                    auto p = proj.toScreen(nd.lat, nd.lon);
                    bool isEndpoint = (nd.id == startNode || nd.id == targetNode);
                    bool isHovered = (viewport.tooltip.visible &&
                        viewport.tooltip.kind == HotspotKind::City &&
                        viewport.tooltip.index == nd.id);
                    float r = isEndpoint ? 7.5f : 5.2f;

                    if (isHovered) {
                        gr.FillEllipse(&hoverGlow, p.X - 14.0f, p.Y - 14.0f, 28.0f, 28.0f);
                        viewport.tooltip.anchorX = p.X;
                        viewport.tooltip.anchorY = p.Y;
                    }

                    Gdiplus::SolidBrush nodeFill(
                        nd.id == startNode ? Gdiplus::Color(255, 37, 99, 235) :
                        nd.id == targetNode ? Gdiplus::Color(255, 220, 38, 38) :
                        Gdiplus::Color(255, 255, 255, 255));
                    Gdiplus::Pen nodeStroke(Gdiplus::Color(255, 15, 23, 42), 2.2f);

                    gr.FillEllipse(&nodeFill, p.X - r, p.Y - r, r * 2.0f, r * 2.0f);
                    gr.DrawEllipse(&nodeStroke, p.X - r, p.Y - r, r * 2.0f, r * 2.0f);

                    std::wstring nameW = toWide(nd.name);
                    float dy = (nd.name == "Клевань") ? -20.0f : -8.0f;
                    float dx = (nd.name == "Клевань") ? -14.0f : 9.0f;

                    Gdiplus::RectF tb;
                    gr.MeasureString(nameW.c_str(), -1, &cityFont, { p.X + dx, p.Y + dy }, &tb);
                    tb.Inflate(2.5f, 0.5f);
                    gr.FillRectangle(&pillBg, tb);
                    gr.DrawRectangle(&pillBorder, tb);
                    gr.DrawString(nameW.c_str(), -1, &cityFont, { p.X + dx, p.Y + dy }, &darkText);

                    viewport.hotspots.push_back({ HotspotKind::City, nd.id, p.X, p.Y, 13.0f });
                }

                // 5. Дорожні знаки на обраному маршруті
                Gdiplus::Pen signBorder(Gdiplus::Color(255, 220, 38, 38), 2.3f);
                Gdiplus::SolidBrush signHoverGlow(Gdiplus::Color(90, 220, 38, 38));
                for (int i = 0; i < static_cast<int>(resAlpha.activeSigns.size()); ++i) {
                    const auto& sg = resAlpha.activeSigns[i];
                    if (sg.lat == 0.0 && sg.lon == 0.0) continue;
                    auto p = proj.toScreen(sg.lat, sg.lon);
                    bool isHovered = (viewport.tooltip.visible &&
                        viewport.tooltip.kind == HotspotKind::RoadSign &&
                        viewport.tooltip.index == i);
                    if (isHovered) {
                        gr.FillEllipse(&signHoverGlow, p.X - 13.0f, p.Y - 13.0f, 26.0f, 26.0f);
                        viewport.tooltip.anchorX = p.X;
                        viewport.tooltip.anchorY = p.Y;
                    }
                    gr.FillEllipse(&whiteBrush, p.X - 6.5f, p.Y - 6.5f, 13.0f, 13.0f);
                    gr.DrawEllipse(&signBorder, p.X - 6.5f, p.Y - 6.5f, 13.0f, 13.0f);

                    viewport.hotspots.push_back({ HotspotKind::RoadSign, i, p.X, p.Y, 11.0f });
                }

                // 6. Активні інциденти (ремонт / чистка / ДТП)
                Gdiplus::SolidBrush warnBrush(Gdiplus::Color(255, 245, 158, 11));
                Gdiplus::Pen warnBorder(Gdiplus::Color(255, 154, 52, 18), 1.8f);
                Gdiplus::SolidBrush warnHoverGlow(Gdiplus::Color(95, 245, 158, 11));
                for (int i = 0; i < static_cast<int>(resAlpha.activeIncidents.size()); ++i) {
                    const auto& inc = resAlpha.activeIncidents[i];
                    auto p = proj.toScreen(inc.lat, inc.lon);
                    bool isHovered = (viewport.tooltip.visible &&
                        viewport.tooltip.kind == HotspotKind::Incident &&
                        viewport.tooltip.index == i);
                    if (isHovered) {
                        gr.FillEllipse(&warnHoverGlow, p.X - 14.0f, p.Y - 14.0f, 28.0f, 28.0f);
                        viewport.tooltip.anchorX = p.X;
                        viewport.tooltip.anchorY = p.Y;
                    }
                    Gdiplus::PointF tri[3] = {
                        { p.X, p.Y - 10.0f },
                        { p.X - 9.0f, p.Y + 7.0f },
                        { p.X + 9.0f, p.Y + 7.0f }
                    };
                    gr.FillPolygon(&warnBrush, tri, 3);
                    gr.DrawPolygon(&warnBorder, tri, 3);

                    viewport.hotspots.push_back({ HotspotKind::Incident, i, p.X, p.Y, 13.0f });
                }

                // 7. Зупинки за ПДР
                Gdiplus::SolidBrush pdrBrush(Gdiplus::Color(255, 14, 116, 144));
                Gdiplus::Pen pdrBorder(Gdiplus::Color(255, 255, 255, 255), 1.5f);
                Gdiplus::SolidBrush pdrHoverGlow(Gdiplus::Color(95, 14, 116, 144));
                for (int i = 0; i < static_cast<int>(resAlpha.restStops.size()); ++i) {
                    const auto& st = resAlpha.restStops[i];
                    auto p = proj.toScreen(st.lat, st.lon);
                    float cx = p.X + 16.5f;
                    float cy = p.Y - 13.5f;
                    bool isHovered = (viewport.tooltip.visible &&
                        viewport.tooltip.kind == HotspotKind::PdrStop &&
                        viewport.tooltip.index == i);
                    if (isHovered) {
                        gr.FillEllipse(&pdrHoverGlow, cx - 14.0f, cy - 14.0f, 28.0f, 28.0f);
                        viewport.tooltip.anchorX = cx;
                        viewport.tooltip.anchorY = cy;
                    }
                    gr.FillRectangle(&pdrBrush, p.X + 8.0f, p.Y - 22.0f, 17.0f, 17.0f);
                    gr.DrawRectangle(&pdrBorder, p.X + 8.0f, p.Y - 22.0f, 17.0f, 17.0f);
                    gr.DrawString(L"P", -1, &cityFont, { p.X + 11.5f, p.Y - 22.0f }, &whiteBrush);

                    viewport.hotspots.push_back({ HotspotKind::PdrStop, i, cx, cy, 13.0f });
                }

                if (!resAlpha.found) {
                    Gdiplus::SolidBrush errBg(Gdiplus::Color(240, 254, 226, 226));
                    Gdiplus::Pen errPen(Gdiplus::Color(255, 220, 38, 38), 2.0f);
                    Gdiplus::RectF box(w * 0.14f, h * 0.42f, w * 0.72f, 64.0f);
                    gr.FillRectangle(&errBg, box);
                    gr.DrawRectangle(&errPen, box);
                    Gdiplus::SolidBrush errTxt(Gdiplus::Color(255, 153, 27, 27));
                    gr.DrawString(toWide(resAlpha.errorMessage).c_str(), -1, &cityFont,
                        { box.X + 14.0f, box.Y + 20.0f }, &errTxt);
                }
            }

            // ЛЕГЕНДА У ЛІВОМУ ВЕРХНЬОМУ КУТІ
            float legW = 228.0f, legH = 122.0f;
            Gdiplus::RectF legRect(12.0f, 12.0f, legW, legH);
            Gdiplus::SolidBrush legBg(Gdiplus::Color(235, 255, 255, 255));
            Gdiplus::Pen legBorder(Gdiplus::Color(255, 180, 192, 208), 1.0f);
            gr.FillRectangle(&legBg, legRect);
            gr.DrawRectangle(&legBorder, legRect);

            auto drawLegLine = [&](float y, Gdiplus::Color col, bool dashed, const wchar_t* text) {
                Gdiplus::Pen p(col, 3.2f);
                if (dashed) p.SetDashStyle(Gdiplus::DashStyleDash);
                gr.DrawLine(&p, legRect.X + 10.0f, y + 6.0f, legRect.X + 36.0f, y + 6.0f);
                gr.DrawString(text, -1, &smallFont, { legRect.X + 44.0f, y - 1.0f }, &darkText);
                };

            drawLegLine(legRect.Y + 10.0f, Gdiplus::Color(255, 37, 99, 235), false, L"Найшвидший (α = 1.0)");
            drawLegLine(legRect.Y + 28.0f, Gdiplus::Color(255, 22, 163, 74), false, L"Найдешевший (α = 0.0)");
            drawLegLine(legRect.Y + 46.0f, Gdiplus::Color(255, 147, 51, 234), true, L"Обраний за поточним α");

            Gdiplus::Pen signLeg(Gdiplus::Color(255, 220, 38, 38), 2.0f);
            gr.DrawEllipse(&signLeg, legRect.X + 17.0f, legRect.Y + 65.0f, 10.0f, 10.0f);
            gr.DrawString(L"Дорожній знак / обмеження", -1, &smallFont, { legRect.X + 44.0f, legRect.Y + 63.0f }, &darkText);

            Gdiplus::SolidBrush warnLeg(Gdiplus::Color(255, 245, 158, 11));
            Gdiplus::PointF tLeg[3] = {
                { legRect.X + 22.0f, legRect.Y + 82.0f },
                { legRect.X + 16.0f, legRect.Y + 93.0f },
                { legRect.X + 28.0f, legRect.Y + 93.0f }
            };
            gr.FillPolygon(&warnLeg, tLeg, 3);
            gr.DrawString(L"Ремонт / чистка / ДТП", -1, &smallFont, { legRect.X + 44.0f, legRect.Y + 81.0f }, &darkText);

            Gdiplus::SolidBrush pdrLeg(Gdiplus::Color(255, 14, 116, 144));
            gr.FillRectangle(&pdrLeg, legRect.X + 16.0f, legRect.Y + 100.0f, 12.0f, 12.0f);
            gr.DrawString(L"Зупинка за ПДР (відпочинок)", -1, &smallFont, { legRect.X + 44.0f, legRect.Y + 99.0f }, &darkText);

            // Підказка керування та копірайт
            std::wstring footer = std::wstring(L"Наведи на місто/знак для деталей • Колесо: масштаб • ЛКМ: зсув  |  ")
                + MapTileService::attributionText(provider);
            Gdiplus::RectF ftRect;
            gr.MeasureString(footer.c_str(), -1, &smallFont, { 0.0f, 0.0f }, &ftRect);
            Gdiplus::RectF ftBox(w - ftRect.Width - 18.0f, h - ftRect.Height - 10.0f, ftRect.Width + 10.0f, ftRect.Height + 4.0f);
            gr.FillRectangle(&legBg, ftBox);
            gr.DrawString(footer.c_str(), -1, &smallFont, { ftBox.X + 5.0f, ftBox.Y + 2.0f }, &darkText);

            // Спливаюча картка-підказка (поверх усіх елементів)
            if (viewport.tooltip.visible) {
                drawTooltipCard(gr, viewport.tooltip, tipTitleFont, tipBodyFont, static_cast<float>(w), static_cast<float>(h));
            }

            Gdiplus::Pen outerPen(Gdiplus::Color(255, 180, 192, 208), 1.0f);
            gr.DrawRectangle(&outerPen, 0, 0, w - 1, h - 1);

            Gdiplus::Graphics screenGr(hdc);
            screenGr.DrawImage(&backBuffer, 0, 0);
            EndPaint(hwnd, &ps);
        }

    private:
        static std::wstring toWide(const std::string& s) {
            if (s.empty()) return L"";
            int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring res(len, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), res.data(), len);
            return res;
        }

        static void drawTooltipCard(
            Gdiplus::Graphics& gr, const HoverTooltip& tip,
            Gdiplus::Font& titleFont, Gdiplus::Font& bodyFont,
            float canvasW, float canvasH) {
            const float padX = 10.0f;
            const float padY = 8.0f;
            const float lineGap = 3.0f;

            Gdiplus::RectF titleRc;
            gr.MeasureString(tip.title.c_str(), -1, &titleFont, { 0.0f, 0.0f }, &titleRc);
            float maxW = titleRc.Width;
            float totalH = titleRc.Height;

            std::vector<float> lineHeights;
            lineHeights.reserve(tip.lines.size());
            for (const auto& ln : tip.lines) {
                Gdiplus::RectF rc;
                gr.MeasureString(ln.c_str(), -1, &bodyFont, { 0.0f, 0.0f }, &rc);
                maxW = (std::max)(maxW, rc.Width);
                lineHeights.push_back(rc.Height);
                totalH += lineGap + rc.Height;
            }

            float boxW = maxW + padX * 2.0f + 4.0f;
            float boxH = totalH + padY * 2.0f + (tip.lines.empty() ? 0.0f : 4.0f);

            // Позиціонування біля точки наведення з автоматичним відступом від країв вікна
            float bx = tip.anchorX + 16.0f;
            float by = tip.anchorY - boxH - 12.0f;
            if (bx + boxW > canvasW - 10.0f) bx = tip.anchorX - boxW - 16.0f;
            if (bx < 10.0f) bx = 10.0f;
            if (by < 10.0f) by = tip.anchorY + 18.0f;
            if (by + boxH > canvasH - 10.0f) by = canvasH - boxH - 10.0f;

            // Тінь і темна контрастна картка
            Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(70, 15, 23, 42));
            gr.FillRectangle(&shadowBrush, bx + 3.0f, by + 3.0f, boxW, boxH);

            Gdiplus::SolidBrush cardBg(Gdiplus::Color(242, 15, 23, 42));
            Gdiplus::Color accentCol =
                tip.kind == HotspotKind::RoadSign ? Gdiplus::Color(255, 239, 68, 68) :
                tip.kind == HotspotKind::Incident ? Gdiplus::Color(255, 245, 158, 11) :
                tip.kind == HotspotKind::PdrStop ? Gdiplus::Color(255, 6, 182, 212) :
                Gdiplus::Color(255, 96, 165, 250);
            Gdiplus::Pen cardBorder(accentCol, 1.5f);

            gr.FillRectangle(&cardBg, bx, by, boxW, boxH);
            gr.DrawRectangle(&cardBorder, bx, by, boxW, boxH);

            // Акцентна смужка ліворуч
            Gdiplus::SolidBrush accentBrush(accentCol);
            gr.FillRectangle(&accentBrush, bx, by, 4.0f, boxH);

            Gdiplus::SolidBrush titleBrush(Gdiplus::Color(255, 255, 255, 255));
            Gdiplus::SolidBrush bodyBrush(Gdiplus::Color(255, 226, 232, 240));

            float curY = by + padY;
            gr.DrawString(tip.title.c_str(), -1, &titleFont, { bx + padX + 2.0f, curY }, &titleBrush);
            curY += titleRc.Height + 4.0f;

            for (size_t i = 0; i < tip.lines.size(); ++i) {
                gr.DrawString(tip.lines[i].c_str(), -1, &bodyFont, { bx + padX + 2.0f, curY }, &bodyBrush);
                curY += lineHeights[i] + lineGap;
            }
        }

        static void drawPolylineWithHalo(
            Gdiplus::Graphics& gr, const RouteCore::RouteGraph& graph, const MercatorProjection& proj,
            const std::vector<int>& path, const Gdiplus::Color& color, float penWidth, float offsetPx, bool dashed) {
            if (path.size() < 2) return;

            Gdiplus::Pen haloPen(Gdiplus::Color(195, 255, 255, 255), penWidth + 3.0f);
            haloPen.SetLineJoin(Gdiplus::LineJoinRound);
            haloPen.SetStartCap(Gdiplus::LineCapRound);
            haloPen.SetEndCap(Gdiplus::LineCapRound);

            Gdiplus::Pen pen(color, penWidth);
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            if (dashed) pen.SetDashStyle(Gdiplus::DashStyleDash);

            for (size_t i = 0; i + 1 < path.size(); ++i) {
                const auto& n1 = graph.node(path[i]);
                const auto& n2 = graph.node(path[i + 1]);
                auto p1 = proj.toScreen(n1.lat, n1.lon);
                auto p2 = proj.toScreen(n2.lat, n2.lon);

                float dx = p2.X - p1.X;
                float dy = p2.Y - p1.Y;
                float len = std::hypot(dx, dy);
                if (len > 0.001f && std::abs(offsetPx) > 0.01f) {
                    float nx = -dy / len * offsetPx;
                    float ny = dx / len * offsetPx;
                    p1.X += nx; p1.Y += ny;
                    p2.X += nx; p2.Y += ny;
                }
                if (!dashed) gr.DrawLine(&haloPen, p1, p2);
                gr.DrawLine(&pen, p1, p2);
            }
        }
    };

} // namespace RouteUI