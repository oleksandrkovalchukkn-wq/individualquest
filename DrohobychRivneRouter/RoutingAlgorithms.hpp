#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>
#include <vector>

#include "GraphModel.hpp"

namespace RouteCore {

    // Власна бінарна мін-купа (без std::priority_queue)
    class BinaryMinHeap {
    public:
        struct Item {
            double priority;
            int vertex;
        };

        void push(double priority, int vertex, AlgoMetrics& m) {
            data_.push_back({ priority, vertex });
            m.heapPushes++;
            siftUp(static_cast<int>(data_.size()) - 1, m);
        }

        Item pop(AlgoMetrics& m) {
            Item top = data_[0];
            data_[0] = data_.back();
            data_.pop_back();
            m.heapPops++;
            if (!data_.empty()) siftDown(0, m);
            return top;
        }

        bool empty() const { return data_.empty(); }

    private:
        std::vector<Item> data_;

        void siftUp(int idx, AlgoMetrics& m) {
            while (idx > 0) {
                int parent = (idx - 1) / 2;
                m.comparisons++;
                if (data_[idx].priority < data_[parent].priority) {
                    std::swap(data_[idx], data_[parent]);
                    idx = parent;
                }
                else {
                    break;
                }
            }
        }

        void siftDown(int idx, AlgoMetrics& m) {
            int n = static_cast<int>(data_.size());
            while (true) {
                int left = 2 * idx + 1;
                int right = 2 * idx + 2;
                int smallest = idx;

                if (left < n) {
                    m.comparisons++;
                    if (data_[left].priority < data_[smallest].priority) smallest = left;
                }
                if (right < n) {
                    m.comparisons++;
                    if (data_[right].priority < data_[smallest].priority) smallest = right;
                }
                if (smallest != idx) {
                    std::swap(data_[idx], data_[smallest]);
                    idx = smallest;
                }
                else {
                    break;
                }
            }
        }
    };

    class RoutingEngine {
    public:
        // ОСНОВНИЙ АЛГОРИТМ: власна реалізація Дейкстри на бінарній купі
        static RouteResult findRouteDijkstra(
            const RouteGraph& g, int start, int target, double alpha, const TripContext& ctx) {
            RouteResult res;
            int n = g.nodeCount();
            if (n == 0 || start < 0 || start >= n || target < 0 || target >= n) {
                res.errorMessage = "Некоректні початкова або кінцева вершини графа.";
                return res;
            }
            if (alpha < 0.0 || alpha > 1.0) {
                res.errorMessage = "Параметр переваги alpha має належати [0, 1].";
                return res;
            }

            auto tStart = std::chrono::steady_clock::now();
            auto [maxT, maxC] = g.computeMaxWeights(ctx);

            std::vector<double> dist(n, INF);
            std::vector<int> parent(n, -1);
            std::vector<const Edge*> parentEdge(n, nullptr);
            std::vector<bool> visited(n, false);

            BinaryMinHeap heap;
            dist[start] = 0.0;
            heap.push(0.0, start, res.metrics);

            while (!heap.empty()) {
                auto cur = heap.pop(res.metrics);
                int u = cur.vertex;
                if (visited[u]) continue;
                visited[u] = true;
                if (u == target) break;

                for (const auto& e : g.edgesFrom(u)) {
                    if (e.isClosed && ctx.mode != TransportMode::AirplaneSim) continue;
                    auto [tEdge, cEdge] = g.evaluateEdge(e, ctx);
                    double w = alpha * (tEdge / maxT) + (1.0 - alpha) * (cEdge / maxC);

                    res.metrics.comparisons++;
                    if (dist[u] + w < dist[e.to]) {
                        dist[e.to] = dist[u] + w;
                        parent[e.to] = u;
                        parentEdge[e.to] = &e;
                        res.metrics.relaxations++;
                        heap.push(dist[e.to], e.to, res.metrics);
                    }
                }
            }

            auto tEnd = std::chrono::steady_clock::now();
            res.metrics.elapsedMicroseconds =
                std::chrono::duration<double, std::micro>(tEnd - tStart).count();

            if (dist[target] == INF) {
                res.errorMessage = "Маршрут між обраними пунктами не існує (дороги перекриті або граф незв'язний).";
                return res;
            }

            res.found = true;
            res.objectiveValue = dist[target];

            std::vector<const Edge*> usedEdges;
            for (int v = target; v != -1; v = parent[v]) {
                res.path.push_back(v);
                if (parentEdge[v] != nullptr) usedEdges.push_back(parentEdge[v]);
            }
            std::reverse(res.path.begin(), res.path.end());
            std::reverse(usedEdges.begin(), usedEdges.end());

            double continuousDriveMin = 0.0;
            int currentMinuteOfDay = ctx.departureHour * 60 + ctx.departureMinute;

            for (const Edge* e : usedEdges) {
                auto [tEdge, cEdge] = g.evaluateEdge(*e, ctx);
                res.drivingTimeMin += tEdge;
                res.totalCostUah += cEdge;
                res.totalDistanceKm += e->distanceKm;
                continuousDriveMin += tEdge;
                currentMinuteOfDay = (currentMinuteOfDay + static_cast<int>(std::round(tEdge))) % 1440;

                for (const auto& sign : e->signs) {
                    res.activeSigns.push_back(sign);
                }

                auto [incDelay, incDesc] = g.evaluateIncident(*e, ctx);
                if (incDelay > 0.0) {
                    double midLat = 0.5 * (g.node(e->from).lat + g.node(e->to).lat);
                    double midLon = 0.5 * (g.node(e->from).lon + g.node(e->to).lon);
                    res.activeIncidents.push_back({ e->roadName, incDesc, midLat, midLon, incDelay });
                }

                // Перевірка зупинок відпочинку за ПДР України (п. 2.9 «б»)
                if (ctx.enablePdrStops && ctx.mode != TransportMode::AirplaneSim && e->to != target) {
                    int curHour = currentMinuteOfDay / 60;
                    bool isNightOrDawn = (curHour >= 22 || curHour < 6);
                    double limitMin = isNightOrDawn ? ctx.pdr.nightDriveLimitMin : ctx.pdr.dayDriveLimitMin;
                    int restDuration = isNightOrDawn ? ctx.pdr.nightBreakDurationMin : ctx.pdr.dayBreakDurationMin;

                    if (continuousDriveMin >= ctx.pdr.mandatoryBreakAtMin) {
                        restDuration = ctx.pdr.mandatoryBreakDurationMin;
                    }

                    if (continuousDriveMin >= limitMin) {
                        const auto& stopCity = g.node(e->to);
                        res.restStops.push_back({
                            stopCity.name,
                            stopCity.lat,
                            stopCity.lon,
                            currentMinuteOfDay,
                            restDuration,
                            isNightOrDawn
                                ? "ПДР п.2.9(б): нічна/ранкова сонливість — обов'язковий відпочинок"
                                : "ПДР / режим праці водія: профілактична перерва"
                            });
                        currentMinuteOfDay = (currentMinuteOfDay + restDuration) % 1440;
                        continuousDriveMin = 0.0;
                    }
                }
            }

            double totalRestMin = 0.0;
            for (const auto& s : res.restStops) totalRestMin += s.durationMin;
            res.totalTimeMin = res.drivingTimeMin + totalRestMin;
            return res;
        }

        // ПЕРЕВІРКА РЕЗУЛЬТАТУ: незалежний алгоритм Беллмана–Форда (Вимога №1)
        static std::pair<double, AlgoMetrics> verifyWithBellmanFord(
            const RouteGraph& g, int start, int target, double alpha, const TripContext& ctx) {
            AlgoMetrics m;
            int n = g.nodeCount();
            auto tStart = std::chrono::steady_clock::now();
            auto [maxT, maxC] = g.computeMaxWeights(ctx);

            std::vector<double> dist(n, INF);
            dist[start] = 0.0;

            for (int iter = 0; iter < n - 1; ++iter) {
                bool updated = false;
                for (int u = 0; u < n; ++u) {
                    if (dist[u] == INF) continue;
                    for (const auto& e : g.edgesFrom(u)) {
                        if (e.isClosed && ctx.mode != TransportMode::AirplaneSim) continue;
                        auto [tEdge, cEdge] = g.evaluateEdge(e, ctx);
                        double w = alpha * (tEdge / maxT) + (1.0 - alpha) * (cEdge / maxC);
                        m.comparisons++;
                        if (dist[u] + w < dist[e.to]) {
                            dist[e.to] = dist[u] + w;
                            m.relaxations++;
                            updated = true;
                        }
                    }
                }
                if (!updated) break;
            }

            auto tEnd = std::chrono::steady_clock::now();
            m.elapsedMicroseconds = std::chrono::duration<double, std::micro>(tEnd - tStart).count();
            return { dist[target], m };
        }

        // УСКЛАДНЕННЯ: пошук порогових значень alpha*, де змінюється оптимальний маршрут
        static std::vector<AlphaBreakpoint> analyzeAlphaSensitivity(
            const RouteGraph& g, int start, int target, const TripContext& ctx, int gridSteps = 100) {
            std::vector<AlphaBreakpoint> breakpoints;
            auto firstRes = findRouteDijkstra(g, start, target, 0.0, ctx);
            if (!firstRes.found) return breakpoints;

            auto prevRoute = firstRes.path;
            for (int i = 1; i <= gridSteps; ++i) {
                double aLeft = static_cast<double>(i - 1) / gridSteps;
                double aRight = static_cast<double>(i) / gridSteps;
                auto curRoute = findRouteDijkstra(g, start, target, aRight, ctx).path;

                if (curRoute != prevRoute) {
                    double lo = aLeft, hi = aRight;
                    for (int it = 0; it < 16; ++it) {
                        double mid = 0.5 * (lo + hi);
                        auto midRoute = findRouteDijkstra(g, start, target, mid, ctx).path;
                        if (midRoute == prevRoute) lo = mid;
                        else hi = mid;
                    }
                    breakpoints.push_back({ 0.5 * (lo + hi), prevRoute, curRoute });
                    prevRoute = curRoute;
                }
            }
            return breakpoints;
        }

        // ДОСЛІДЖЕННЯ (Вимога №5): серія запусків та медіана часу
        static BenchmarkSummary runBenchmark(
            const RouteGraph& g, int start, int target, double alpha, const TripContext& ctx, int runs = 100) {
            BenchmarkSummary s;
            s.runs = runs;
            std::vector<double> dTimes, bfTimes;
            dTimes.reserve(runs);
            bfTimes.reserve(runs);

            for (int i = 0; i < runs; ++i) {
                auto dRes = findRouteDijkstra(g, start, target, alpha, ctx);
                auto [bfObj, bfM] = verifyWithBellmanFord(g, start, target, alpha, ctx);
                dTimes.push_back(dRes.metrics.elapsedMicroseconds);
                bfTimes.push_back(bfM.elapsedMicroseconds);
                if (i == 0) {
                    s.dijkstraOps = dRes.metrics.comparisons + dRes.metrics.relaxations;
                    s.bellmanOps = bfM.comparisons + bfM.relaxations;
                }
                if (dRes.found && std::isfinite(bfObj)) {
                    s.maxDiff = (std::max)(s.maxDiff, std::abs(dRes.objectiveValue - bfObj));
                }
            }
            std::sort(dTimes.begin(), dTimes.end());
            std::sort(bfTimes.begin(), bfTimes.end());
            s.dijkstraMedianUs = dTimes[runs / 2];
            s.bellmanMedianUs = bfTimes[runs / 2];
            return s;
        }
    };

} // namespace RouteCore