#pragma once

#include <limits>
#include <string>
#include <vector>

namespace RouteCore {

    constexpr double INF = std::numeric_limits<double>::infinity();

    enum class TransportMode {
        Car = 0,
        Bus = 1,
        Marshrutka = 2,
        Bicycle = 3,
        Walking = 4,
        AirplaneSim = 5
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

    // Конфігурація профілю транспорту (легко змінювати тарифи та швидкість в одному місці)
    struct VehicleProfile {
        std::string displayName;
        double fixedSpeedKmh = 0.0;       // 0 = береться обмеження траси за знаками
        double maxSpeedCapKmh = 130.0;    // Конструктивне обмеження швидкості
        double speedEfficiency = 1.0;     // Коефіцієнт середньої швидкості (зупинки рейсового транспорту)
        bool usesPublicFare = false;      // Чи використовує фіксований тариф квитка
        double fareMultiplier = 1.0;      // Множник квитка (автобус vs маршрутка)
        double perKmRateUah = 0.0;        // Пряма вартість за 1 км (для велосипеда/пішки/літака)
        bool affectedByIncidents = true;
    };

    // Норми відпочинку водія за ПДР України (п. 2.9 «б» та режим праці/відпочинку)
    struct PdrRegulations {
        double dayDriveLimitMin = 145.0;       // Вдень перерва кожні ~2.5 год
        double nightDriveLimitMin = 85.0;      // Вночі (22:00–06:00) перерва кожні ~1.5 год
        double mandatoryBreakAtMin = 270.0;    // Обов'язкова велика перерва після 4.5 год
        int dayBreakDurationMin = 15;
        int nightBreakDurationMin = 25;
        int mandatoryBreakDurationMin = 45;
    };

    struct RoadSign {
        std::string code;
        std::string description;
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
        double urbanRatio = 0.2;
        double baseTicketFareUah = 0.0;
        IncidentType baseIncident = IncidentType::None;
        double baseIncidentDelayMin = 0.0;
        bool isClosed = false;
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
        PdrRegulations pdr;

        // Динамічні перемикачі дорожньої ситуації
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
        double totalTimeMin = 0.0;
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

} // namespace RouteCore