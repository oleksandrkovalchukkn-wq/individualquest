#pragma once

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "DomainTypes.hpp"

namespace RouteCore {

    class RouteGraph {
    public:
        void clear() {
            nodes_.clear();
            adj_.clear();
            nameToId_.clear();
        }

        int addNode(const Node& node) {
            int id = static_cast<int>(nodes_.size());
            Node copy = node;
            copy.id = id;
            nodes_.push_back(copy);
            adj_.emplace_back();
            nameToId_[copy.name] = id;
            return id;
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

        int findNodeIdByName(const std::string& name, int fallback = 0) const {
            auto it = nameToId_.find(name);
            return (it != nameToId_.end()) ? it->second : fallback;
        }

        // Таблиця характеристик транспорту (замість громіздких switch-блоків)
        static VehicleProfile getVehicleProfile(TransportMode mode) {
            switch (mode) {
            case TransportMode::Car:
                return { "Автомобіль", 0.0, 130.0, 1.00, false, 0.0, 0.0, true };
            case TransportMode::Bus:
                return { "Автобус", 0.0, 80.0, 0.88, true, 1.00, 0.0, true };
            case TransportMode::Marshrutka:
                return { "Маршрутка", 0.0, 85.0, 0.94, true, 1.12, 0.0, true };
            case TransportMode::Bicycle:
                return { "Велосипед", 17.5, 25.0, 1.00, false, 0.0, 0.45, true };
            case TransportMode::Walking:
                return { "Пішки", 4.8, 6.0, 1.00, false, 0.0, 0.80, true };
            case TransportMode::AirplaneSim:
                return { "Літак (симуляція)", 520.0, 850.0, 1.00, false, 0.0, 38.0, false };
            }
            return { "Автомобіль", 0.0, 130.0, 1.00, false, 0.0, 0.0, true };
        }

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

        std::pair<double, std::string> evaluateIncident(const Edge& e, const TripContext& ctx) const {
            if (!getVehicleProfile(ctx.mode).affectedByIncidents) return { 0.0, "" };

            double delay = 0.0;
            std::string desc;

            if (e.baseIncident != IncidentType::None && e.baseIncidentDelayMin > 0.0) {
                delay += e.baseIncidentDelayMin;
                if (e.baseIncident == IncidentType::Roadworks) desc = "Ремонт дороги";
                else if (e.baseIncident == IncidentType::SnowCleaning) desc = "Чистка дороги спецтехнікою";
                else if (e.baseIncident == IncidentType::Accident) desc = "ДТП на ділянці";
            }

            const std::string& fromName = nodes_[e.from].name;
            const std::string& toName = nodes_[e.to].name;
            auto isSegment = [&](const std::string& a, const std::string& b) {
                return (fromName == a && toName == b) || (fromName == b && toName == a);
                };

            if (ctx.roadworksM06 && e.roadName == "М06" && isSegment("Буськ", "Броди")) {
                delay += 42.0;
                desc = "Ремонт покриття на трасі М06 біля Бродів (реверсивний рух)";
            }
            if (ctx.snowCleaningN17 && e.roadName == "Н17" && isSegment("Радехів", "Горохів")) {
                delay += 25.0;
                desc = "Снігоприбиральна техніка на Н17 (обмеження обгону)";
            }
            if (ctx.accidentT1416 && e.roadName == "Т1416" && isSegment("Дрогобич", "Меденичі")) {
                delay += 35.0;
                desc = "ДТП на ділянці Т1416 біля Меденичів";
            }
            return { delay, desc };
        }

        // Обчислення двох невід'ємних ваг ребра: {час (хв), вартість (грн)}
        std::pair<double, double> evaluateEdge(const Edge& e, const TripContext& ctx) const {
            VehicleProfile vp = getVehicleProfile(ctx.mode);
            double kWeather = (ctx.mode == TransportMode::AirplaneSim) ? 1.0 : weatherSpeedFactor(ctx.weather);
            double kTraffic = (vp.fixedSpeedKmh > 0.0) ? 1.0 : trafficFactor(ctx.departureHour, e.urbanRatio);

            double baseSpeed = 0.0;
            if (vp.fixedSpeedKmh > 0.0) {
                baseSpeed = (std::max)(2.5, vp.fixedSpeedKmh * kWeather);
            }
            else {
                double signedAvgSpeed = e.speedLimitKmh * (1.0 - e.urbanRatio) + 50.0 * e.urbanRatio;
                signedAvgSpeed = (std::min)(signedAvgSpeed, vp.maxSpeedCapKmh);
                baseSpeed = (std::max)(15.0, signedAvgSpeed * vp.speedEfficiency * kWeather * kTraffic);
            }

            double cost = 0.0;
            if (ctx.mode == TransportMode::Car) {
                double speedFuelMult = 1.0;
                if (baseSpeed > 85.0) speedFuelMult += 0.009 * (baseSpeed - 85.0);
                else if (baseSpeed < 45.0) speedFuelMult += 0.12;
                if (ctx.weather == WeatherType::Snow || ctx.weather == WeatherType::Ice) speedFuelMult += 0.10;

                double liters = (e.distanceKm / 100.0) * ctx.baseFuelLPer100Km * speedFuelMult;
                cost = liters * ctx.fuelPriceUahPerL + e.distanceKm * ctx.wearUahPerKm;
            }
            else if (vp.usesPublicFare) {
                cost = e.baseTicketFareUah * vp.fareMultiplier;
            }
            else {
                cost = e.distanceKm * vp.perKmRateUah;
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
                    double dummyMarshrutka = 0.0;
                    if (!(iss >> e.from >> e.to >> e.distanceKm >> e.speedLimitKmh
                        >> e.urbanRatio >> e.baseTicketFareUah >> dummyMarshrutka >> e.roadName)) {
                        errOut = "Помилка формату EDGE у рядку " + std::to_string(lineNum);
                        return false;
                    }
                    if (e.distanceKm < 0 || e.baseTicketFareUah < 0 ||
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
        std::unordered_map<std::string, int> nameToId_;
    };

    // Зручний конструктор графа за назвами міст (щоб не плутатися в числових індексах)
    class GraphBuilder {
    public:
        GraphBuilder& addCity(const std::string& name, double lat, double lon) {
            graph_.addNode({ 0, name, lat, lon });
            return *this;
        }

        GraphBuilder& connect(
            const std::string& cityA, const std::string& cityB,
            double distanceKm, double speedLimitKmh, double urbanRatio,
            double baseTicketFareUah, const std::string& roadName,
            const std::vector<RoadSign>& signs = {}) {
            int u = graph_.findNodeIdByName(cityA, -1);
            int v = graph_.findNodeIdByName(cityB, -1);
            if (u < 0 || v < 0) {
                throw std::invalid_argument("Невідоме місто у GraphBuilder: " + cityA + " або " + cityB);
            }
            Edge e;
            e.from = u;
            e.to = v;
            e.distanceKm = distanceKm;
            e.speedLimitKmh = speedLimitKmh;
            e.urbanRatio = urbanRatio;
            e.baseTicketFareUah = baseTicketFareUah;
            e.roadName = roadName;
            e.signs = signs;
            graph_.addUndirectedEdge(e);
            return *this;
        }

        RouteGraph build() { return std::move(graph_); }

    private:
        RouteGraph graph_;
    };

} // namespace RouteCore