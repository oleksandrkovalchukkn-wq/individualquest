#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace RouteCore {

    constexpr double INF = std::numeric_limits<double>::infinity();

    enum class TransportMode {
        Car = 0,
        Bus = 1,
        Marshrutka = 2,
        Bicycle = 3,
        Walking = 4,
        AirplaneSim = 5 // Теоретична симуляція (реальні рейси відсутні)
    };

    enum class WeatherType {
        Clear = 0,
        Rain = 1,
        Snow = 2,
        Ice = 3
    };

    enum class IncidentType {
        None = 0,
        Roadworks = 1,
        SnowCleaning = 2,
        Accident = 3
    };

    struct RoadSign {
        std::string code;        // Напр.: "3.29 (50)"
        std::string description; // Опис знака чи обмеження
        double lat = 0.0;
        double lon = 0.0;
    };

    struct Node {
        int id = 0;
        std::string name;
        double lat = 0.0;
        double lon = 0.0;
    };

    struct Edge {
        int from = 0;
        int to = 0;
        double distanceKm = 0.0;
        double speedLimitKmh = 90.0;
        double urbanRatio = 0.2;       // Частка населених пунктів (50 км/год)
        double busFareUah = 0.0;
        double marshrutkaFareUah = 0.0;
        IncidentType baseIncident = IncidentType::None;
        double baseIncidentDelayMin = 0.0;
        bool isClosed = false;         // Повне перекриття (для граничного тесту / важкої ДТП)
        std::vector<RoadSign> signs;
        std::string roadName;
    };

    struct TripContext {
        TransportMode mode = TransportMode::Car;
        WeatherType weather = WeatherType::Clear;
        int departureHour = 8;
        int departureMinute = 0;
        double fuelPriceUahPerL = 56.5;
        double baseFuelLPer100Km = 7.2;
        double wearUahPerKm = 1.2;
        bool enablePdrStops = true;

        // Динамічні умови на дорогах (перемикаються з інтерфейсу)
        bool roadworksM06 = false;
        bool snowCleaningN17 = false;
        bool accidentT1416 = false;
    };

    struct PdrRestStop {
        std::string nearCity;
        double lat = 0.0;
        double lon = 0.0;
        int arrivalMinuteOfDay = 0;
        int durationMin = 0;
        std::string reason;
    };

    struct ActiveIncident {
        std::string roadName;
        std::string description;
        double lat = 0.0;
        double lon = 0.0;
        double delayMin = 0.0;
    };

    struct AlgoMetrics {
        long long relaxations = 0;
        long long comparisons = 0;
        long long heapPushes = 0;
        long long heapPops = 0;
        double elapsedMicroseconds = 0.0;
    };

    struct RouteResult {
        bool found = false;
        std::string errorMessage;
        std::vector<int> path;
        double drivingTimeMin = 0.0;
        double totalTimeMin = 0.0;     // Разом із зупинками за ПДР
        double totalCostUah = 0.0;
        double totalDistanceKm = 0.0;
        double objectiveValue = 0.0;
        std::vector<PdrRestStop> restStops;
        std::vector<RoadSign> activeSigns;
        std::vector<ActiveIncident> activeIncidents;
        AlgoMetrics metrics;
    };

    struct AlphaBreakpoint {
        double alpha = 0.0;
        std::vector<int> routeBefore;
        std::vector<int> routeAfter;
    };

    struct BenchmarkSummary {
        int runs = 0;
        double dijkstraMedianUs = 0.0;
        double bellmanMedianUs = 0.0;
        long long dijkstraOps = 0;
        long long bellmanOps = 0;
        double maxDiff = 0.0;
    };

    // Власна бінарна мін-купа без використання std::priority_queue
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

    class RouteGraph {
    public:
        void clear() {
            nodes_.clear();
            adj_.clear();
        }

        void addNode(const Node& node) {
            nodes_.push_back(node);
            adj_.emplace_back();
        }

        void addUndirectedEdge(const Edge& e) {
            adj_[e.from].push_back(e);
            Edge rev = e;
            std::swap(rev.from, rev.to);
            adj_[rev.from].push_back(rev);
        }

        int nodeCount() const { return static_cast<int>(nodes_.size()); }
        const Node& node(int id) const { return nodes_.at(id); }
        const std::vector<Node>& nodes() const { return nodes_; }
        const std::vector<Edge>& edgesFrom(int u) const { return adj_.at(u); }

        static double weatherSpeedFactor(WeatherType w) {
            switch (w) {
            case WeatherType::Clear: return 1.00;
            case WeatherType::Rain:  return 0.85;
            case WeatherType::Snow:  return 0.72;
            case WeatherType::Ice:   return 0.58;
            }
            return 1.0;
        }

        static double trafficFactor(int hour, double urbanRatio) {
            bool rushHour = (hour >= 7 && hour <= 9) || (hour >= 17 && hour <= 19);
            bool night = (hour >= 23 || hour <= 5);
            if (rushHour) return 1.0 - 0.30 * (std::max)(0.25, urbanRatio);
            if (night)    return 1.04;
            return 0.95;
        }

        // Визначення активної затримки від ремонтів/чистки/ДТП на ребрі
        std::pair<double, std::string> evaluateIncident(const Edge& e, const TripContext& ctx) const {
            if (ctx.mode == TransportMode::AirplaneSim) return { 0.0, "" };

            double delay = 0.0;
            std::string desc;

            if (e.baseIncident != IncidentType::None && e.baseIncidentDelayMin > 0.0) {
                delay += e.baseIncidentDelayMin;
                if (e.baseIncident == IncidentType::Roadworks) desc = "Ремонт дороги";
                else if (e.baseIncident == IncidentType::SnowCleaning) desc = "Чистка дороги спецтехнікою";
                else if (e.baseIncident == IncidentType::Accident) desc = "ДТП на ділянці";
            }
            if (ctx.roadworksM06 && e.roadName == "М06" && ((e.from == 2 && e.to == 4) || (e.from == 4 && e.to == 2))) {
                delay += 42.0;
                desc = "Ремонт покриття на трасі М06 (реверсивний рух)";
            }
            if (ctx.snowCleaningN17 && e.roadName == "Н17") {
                delay += 25.0;
                desc = "Снігоприбиральна техніка на Н17 (обмеження обгону)";
            }
            if (ctx.accidentT1416 && e.roadName == "Т1416") {
                delay += 35.0;
                desc = "ДТП на ділянці Т1416 (ускладнений проїзд)";
            }
            return { delay, desc };
        }

        // Дві невід'ємні ваги ребра: {час у хвилинах, вартість у гривнях}
        std::pair<double, double> evaluateEdge(const Edge& e, const TripContext& ctx) const {
            double kWeather = weatherSpeedFactor(ctx.weather);
            double kTraffic = trafficFactor(ctx.departureHour, e.urbanRatio);
            double signedAvgSpeed = e.speedLimitKmh * (1.0 - e.urbanRatio) + 50.0 * e.urbanRatio;

            double baseSpeed = 0.0;
            double cost = 0.0;

            switch (ctx.mode) {
            case TransportMode::Car: {
                baseSpeed = (std::max)(15.0, signedAvgSpeed * kWeather * kTraffic);
                double speedFuelMult = 1.0;
                if (baseSpeed > 85.0) speedFuelMult += 0.009 * (baseSpeed - 85.0);
                else if (baseSpeed < 45.0) speedFuelMult += 0.12;
                if (ctx.weather == WeatherType::Snow || ctx.weather == WeatherType::Ice) speedFuelMult += 0.10;

                double liters = (e.distanceKm / 100.0) * ctx.baseFuelLPer100Km * speedFuelMult;
                cost = liters * ctx.fuelPriceUahPerL + e.distanceKm * ctx.wearUahPerKm;
                break;
            }
            case TransportMode::Bus: {
                baseSpeed = (std::max)(15.0, (std::min)(80.0, signedAvgSpeed) * kWeather * kTraffic * 0.90);
                cost = e.busFareUah;
                break;
            }
            case TransportMode::Marshrutka: {
                baseSpeed = (std::max)(15.0, (std::min)(85.0, signedAvgSpeed) * kWeather * kTraffic * 0.95);
                cost = e.marshrutkaFareUah;
                break;
            }
            case TransportMode::Bicycle: {
                baseSpeed = (std::max)(6.0, 17.5 * kWeather);
                cost = e.distanceKm * 0.45;
                break;
            }
            case TransportMode::Walking: {
                baseSpeed = (std::max)(2.5, 4.8 * kWeather);
                cost = e.distanceKm * 0.80;
                break;
            }
            case TransportMode::AirplaneSim: {
                baseSpeed = 520.0;
                cost = e.distanceKm * 38.0;
                break;
            }
            }

            double timeMin = (e.distanceKm > 0.0) ? ((e.distanceKm / baseSpeed) * 60.0) : 0.0;

            auto [incDelay, incDesc] = evaluateIncident(e, ctx);
            if (incDelay > 0.0) {
                timeMin += incDelay;
                if (ctx.mode == TransportMode::Car) {
                    cost += (incDelay / 60.0) * 0.9 * ctx.fuelPriceUahPerL;
                }
            }

            return { (std::max)(0.0, timeMin), (std::max)(0.0, cost) };
        }

        std::pair<double, double> computeMaxWeights(const TripContext& ctx) const {
            double maxT = 1.0, maxC = 1.0;
            for (int u = 0; u < nodeCount(); ++u) {
                for (const auto& e : adj_[u]) {
                    if (e.isClosed && ctx.mode != TransportMode::AirplaneSim) continue;
                    auto [t, c] = evaluateEdge(e, ctx);
                    maxT = (std::max)(maxT, t);
                    maxC = (std::max)(maxC, c);
                }
            }
            return { maxT, maxC };
        }

        // ОСНОВНИЙ АЛГОРИТМ: власна реалізація Дейкстри на бінарній купі
        RouteResult findRouteDijkstra(int start, int target, double alpha, const TripContext& ctx) const {
            RouteResult res;
            int n = nodeCount();
            if (n == 0 || start < 0 || start >= n || target < 0 || target >= n) {
                res.errorMessage = "Некоректні початкова або кінцева вершини графа.";
                return res;
            }
            if (alpha < 0.0 || alpha > 1.0) {
                res.errorMessage = "Параметр переваги alpha має належати [0, 1].";
                return res;
            }

            auto tStart = std::chrono::steady_clock::now();
            auto [maxT, maxC] = computeMaxWeights(ctx);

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

                for (const auto& e : adj_[u]) {
                    if (e.isClosed && ctx.mode != TransportMode::AirplaneSim) continue;
                    auto [tEdge, cEdge] = evaluateEdge(e, ctx);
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
                auto [tEdge, cEdge] = evaluateEdge(*e, ctx);
                res.drivingTimeMin += tEdge;
                res.totalCostUah += cEdge;
                res.totalDistanceKm += e->distanceKm;
                continuousDriveMin += tEdge;
                currentMinuteOfDay = (currentMinuteOfDay + static_cast<int>(std::round(tEdge))) % 1440;

                for (const auto& sign : e->signs) {
                    res.activeSigns.push_back(sign);
                }

                auto [incDelay, incDesc] = evaluateIncident(*e, ctx);
                if (incDelay > 0.0) {
                    double midLat = 0.5 * (nodes_[e->from].lat + nodes_[e->to].lat);
                    double midLon = 0.5 * (nodes_[e->from].lon + nodes_[e->to].lon);
                    res.activeIncidents.push_back({ e->roadName, incDesc, midLat, midLon, incDelay });
                }

                // Автоматичні зупинки за ПДР України (п. 2.9 «б» — втома / сонливість)
                if (ctx.enablePdrStops && ctx.mode != TransportMode::AirplaneSim && e->to != target) {
                    int curHour = currentMinuteOfDay / 60;
                    bool isNightOrDawn = (curHour >= 22 || curHour < 6);
                    double fatigueLimitMin = isNightOrDawn ? 85.0 : 145.0;
                    int restDuration = isNightOrDawn ? 25 : 15;

                    if (continuousDriveMin >= 270.0) restDuration = 45;

                    if (continuousDriveMin >= fatigueLimitMin) {
                        res.restStops.push_back({
                            nodes_[e->to].name,
                            nodes_[e->to].lat,
                            nodes_[e->to].lon,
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

        // ПЕРЕВІРОЧНИЙ АЛГОРИТМ: Беллман–Форд (Вимога №1 та №5)
        std::pair<double, AlgoMetrics> verifyWithBellmanFord(int start, int target, double alpha, const TripContext& ctx) const {
            AlgoMetrics m;
            int n = nodeCount();
            auto tStart = std::chrono::steady_clock::now();
            auto [maxT, maxC] = computeMaxWeights(ctx);

            std::vector<double> dist(n, INF);
            dist[start] = 0.0;

            for (int iter = 0; iter < n - 1; ++iter) {
                bool updated = false;
                for (int u = 0; u < n; ++u) {
                    if (dist[u] == INF) continue;
                    for (const auto& e : adj_[u]) {
                        if (e.isClosed && ctx.mode != TransportMode::AirplaneSim) continue;
                        auto [tEdge, cEdge] = evaluateEdge(e, ctx);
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

        // УСКЛАДНЕННЯ: пошук точок перемикання вибору маршруту alpha*
        std::vector<AlphaBreakpoint> analyzeAlphaSensitivity(
            int start, int target, const TripContext& ctx, int gridSteps = 100) const {
            std::vector<AlphaBreakpoint> breakpoints;
            auto firstRes = findRouteDijkstra(start, target, 0.0, ctx);
            if (!firstRes.found) return breakpoints;

            auto prevRoute = firstRes.path;
            for (int i = 1; i <= gridSteps; ++i) {
                double aLeft = static_cast<double>(i - 1) / gridSteps;
                double aRight = static_cast<double>(i) / gridSteps;
                auto curRoute = findRouteDijkstra(start, target, aRight, ctx).path;

                if (curRoute != prevRoute) {
                    double lo = aLeft, hi = aRight;
                    for (int it = 0; it < 16; ++it) {
                        double mid = 0.5 * (lo + hi);
                        auto midRoute = findRouteDijkstra(start, target, mid, ctx).path;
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
        BenchmarkSummary runBenchmark(int start, int target, double alpha, const TripContext& ctx, int runs = 50) const {
            BenchmarkSummary s;
            s.runs = runs;
            std::vector<double> dTimes, bfTimes;
            dTimes.reserve(runs);
            bfTimes.reserve(runs);

            for (int i = 0; i < runs; ++i) {
                auto dRes = findRouteDijkstra(start, target, alpha, ctx);
                auto [bfObj, bfM] = verifyWithBellmanFord(start, target, alpha, ctx);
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

        // Завантаження власного графа з простого текстового файлу (Вимога №2)
        bool loadFromFile(const std::string& filename, std::string& errOut) {
            std::ifstream fin(filename);
            if (!fin.is_open()) {
                errOut = "Не вдалося відкрити файл графа.";
                return false;
            }
            RouteGraph temp;
            std::string line;
            int lineNum = 0;
            while (std::getline(fin, line)) {
                lineNum++;
                if (line.empty() || line[0] == '#') continue;
                std::istringstream iss(line);
                std::string tag;
                iss >> tag;
                if (tag == "NODE") {
                    Node nd;
                    if (!(iss >> nd.id >> nd.lat >> nd.lon >> nd.name)) {
                        errOut = "Помилка формату NODE у рядку " + std::to_string(lineNum);
                        return false;
                    }
                    temp.addNode(nd);
                }
                else if (tag == "EDGE") {
                    Edge e;
                    if (!(iss >> e.from >> e.to >> e.distanceKm >> e.speedLimitKmh
                        >> e.urbanRatio >> e.busFareUah >> e.marshrutkaFareUah >> e.roadName)) {
                        errOut = "Помилка формату EDGE у рядку " + std::to_string(lineNum);
                        return false;
                    }
                    if (e.distanceKm < 0 || e.busFareUah < 0 || e.marshrutkaFareUah < 0 ||
                        e.from < 0 || e.from >= temp.nodeCount() || e.to < 0 || e.to >= temp.nodeCount()) {
                        errOut = "Некоректні ваги або індекси вершин у рядку " + std::to_string(lineNum);
                        return false;
                    }
                    temp.addUndirectedEdge(e);
                }
            }
            if (temp.nodeCount() < 2) {
                errOut = "У файлі менше двох вершин.";
                return false;
            }
            *this = std::move(temp);
            return true;
        }

    private:
        std::vector<Node> nodes_;
        std::vector<std::vector<Edge>> adj_;
    };

    // НАБІР 1 (Звичайний): Реальний дорожній граф Дрогобич -> Рівне
    inline RouteGraph buildDrohobychRivneGraph() {
        RouteGraph g;
        g.addNode({ 0, "Дрогобич",  49.3500, 23.5056 });
        g.addNode({ 1, "Стрий",     49.2625, 23.8561 });
        g.addNode({ 2, "Львів",     49.8397, 24.0297 });
        g.addNode({ 3, "Тернопіль", 49.5535, 25.5948 });
        g.addNode({ 4, "Броди",     50.0833, 25.1478 });
        g.addNode({ 5, "Луцьк",     50.7472, 25.3254 });
        g.addNode({ 6, "Дубно",     50.4170, 25.7343 });
        g.addNode({ 7, "Рівне",     50.6199, 26.2516 });

        g.addUndirectedEdge({ 0, 1,  28.0,  90.0, 0.25,  65.0,  75.0, IncidentType::None, 0.0, false,
            { { "3.29 (50)", "Населені пункти на виїзді з Дрогобича", 49.306, 23.680 } }, "Т1402" });

        g.addUndirectedEdge({ 0, 2,  85.0,  80.0, 0.50, 155.0, 170.0, IncidentType::None, 0.0, false,
            { { "3.29 (50)", "Щільна забудова та перехрестя на Т1416", 49.595, 23.768 } }, "Т1416" });

        g.addUndirectedEdge({ 1, 2,  70.0, 110.0, 0.12, 145.0, 160.0, IncidentType::None, 0.0, false,
            { { "5.1 (110)", "Швидкісна ділянка траси М06", 49.551, 23.943 } }, "М06" });

        g.addUndirectedEdge({ 1, 3, 158.0,  90.0, 0.30, 290.0, 320.0, IncidentType::None, 0.0, false,
            { { "1.10", "Нерівна дорога на ділянках М30", 49.408, 24.725 } }, "М30" });

        g.addUndirectedEdge({ 2, 4, 100.0, 110.0, 0.12, 215.0, 240.0, IncidentType::None, 0.0, false,
            { { "3.29 (90)", "Камери автофіксації на М06", 49.961, 24.589 } }, "М06" });

        g.addUndirectedEdge({ 2, 5, 150.0,  90.0, 0.25, 270.0, 295.0, IncidentType::None, 0.0, false,
            { { "3.29 (70)", "Обмеження на трасі Н17", 50.293, 24.677 } }, "Н17" });

        g.addUndirectedEdge({ 2, 3, 128.0,  90.0, 0.28, 240.0, 265.0, IncidentType::None, 0.0, false,
            { { "3.29 (50)", "Обмеження у населених пунктах Н02", 49.696, 24.812 } }, "Н02" });

        g.addUndirectedEdge({ 4, 6,  57.0, 110.0, 0.10, 125.0, 140.0, IncidentType::None, 0.0, false,
            { { "3.29 (110)", "Магістраль М06 Броди–Дубно", 50.250, 25.441 } }, "М06" });

        g.addUndirectedEdge({ 3, 6, 105.0,  90.0, 0.22, 195.0, 220.0, IncidentType::None, 0.0, false,
            { { "1.6", "Крутий підйом/спуск на М19", 49.985, 25.664 } }, "М19" });

        g.addUndirectedEdge({ 5, 7,  72.0,  90.0, 0.20, 145.0, 160.0, IncidentType::None, 0.0, false,
            { { "3.29 (90)", "Траса Н22 Луцьк–Рівне", 50.683, 25.788 } }, "Н22" });

        g.addUndirectedEdge({ 6, 7,  45.0, 110.0, 0.15, 110.0, 125.0, IncidentType::None, 0.0, false,
            { { "3.29 (70)", "Під'їзд до Рівного по М06", 50.518, 25.993 } }, "М06" });

        return g;
    }

    // НАБІР 2 (Граничний): Перекриті під'їзди до Рівного (перевірка обробки помилок)
    inline RouteGraph buildEdgeCaseBlockedGraph() {
        RouteGraph g = buildDrohobychRivneGraph();
        RouteGraph blocked;
        for (const auto& nd : g.nodes()) blocked.addNode(nd);
        for (int u = 0; u < g.nodeCount(); ++u) {
            for (auto e : g.edgesFrom(u)) {
                if (e.from < e.to) {
                    if (e.from == 7 || e.to == 7) e.isClosed = true; // Усі в'їзди в Рівне перекриті
                    blocked.addUndirectedEdge(e);
                }
            }
        }
        return blocked;
    }

    // НАБІР 3 (Складний для ускладнення): 3 виражені альтернативи з кількома перемиканнями alpha*
    inline RouteGraph buildComplexAlphaGraph() {
        RouteGraph g = buildDrohobychRivneGraph();
        // Додаємо швидку, але дорогу об'їзну магістраль для чітких точок перемикання alpha*
        g.addUndirectedEdge({ 1, 6, 175.0, 130.0, 0.05, 520.0, 560.0, IncidentType::None, 0.0, false,
            { { "5.1 (130)", "Швидкісний коридор (умовний тест для ускладнення)", 49.840, 24.800 } }, "Експрес-М" });
        return g;
    }

} // namespace RouteCore