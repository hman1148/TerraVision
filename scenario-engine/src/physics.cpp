// Crash-mechanism physics for a tractor-semitrailer.
//
// Each mechanism compares a physical demand with the available capacity along the road ahead:
//   rollover     lateral acceleration in a curve vs the static rollover threshold
//   run-off-road lateral acceleration vs tyre-road friction (the truck slides before it tips)
//   jackknife    combined braking + cornering demand vs friction, worse with an empty trailer
//   runaway      brake temperature on long downgrades (fade) vs the speed needed for the next curve
//   rear-end     stopping distance vs the distance at which a queue / braking vehicle becomes visible
// The ratio demand/capacity is mapped to a 0..1 likelihood with a logistic curve. These are
// physics-based scores, not probabilities fitted to crash data; see the README.

#include "tv/scenario/physics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <numeric>

namespace tv::scenario {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kAirBrakeLagS = 0.5;
constexpr double kSlope = 6.0;  // steepness of demand-ratio -> likelihood

double logistic(double x) { return 1.0 / (1.0 + std::exp(-x)); }
double ratioToLikelihood(double r) { return logistic(kSlope * (r - 1.0)); }
double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }

double reactionTime(const DriverBehavior& d) {
    return d.perceptionReactionS + kAirBrakeLagS + (d.fatigued ? 0.5 : 0) + (d.distracted ? 1.0 : 0);
}

/** printf for numbers only: every conversion must be a floating-point one (%f/%g/%e). */
std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0) {
    for (const char* p = f; *p; ++p)
        if (*p == '%' && p[1] == '%') {
            ++p;  // literal percent sign
        } else if (*p == '%') {
            const char* q = p + 1;
            while (*q && std::strchr("0123456789.-+ #", *q)) ++q;
            if (!std::strchr("fFgGeE", *q)) throw std::logic_error(std::string("fmt: non-numeric conversion in ") + f);
            p = q;
        }
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a, b, c, d);
    return buf;
}

double mph(double mps) { return mps / kMphToMps; }

/** Speed and brake temperature along the road for a truck holding its planned speed on grades. */
struct RunawayProfile {
    std::vector<double> s, v, tempC;
    double at(const std::vector<double>& col, double st) const {
        if (s.empty()) return 0;
        const double h = s.size() > 1 ? s[1] - s[0] : 1;
        const size_t i = std::min(static_cast<size_t>(std::max(0.0, st - s[0]) / h), s.size() - 1);
        return col[i];
    }
};

RunawayProfile runawayProfile(const Road& road, const ScenarioInput& in) {
    RunawayProfile p;
    const double m = in.truck.grossMassKg();
    const double thermalMass = 10 * 45.0 * 460.0;  // 10 drum brakes x 45 kg cast iron x c_p, J/K
    const double retarderW = in.driver.usesEngineBrake ? 300e3 : 0;  // ~400 hp engine brake
    const double step = 10;
    double v = plannedSpeed(road, in, in.startStationM);
    double temp = in.initialBrakeTempC;  // 60 C = warm brakes
    const double end = std::min(road.length(), in.startStationM + in.horizonM);
    for (double s = in.startStationM; s <= end; s += step) {
        const RoadPoint rp = road.at(s);
        const double target = plannedSpeed(road, in, s);
        const double resist = m * kG * 0.007 + 0.5 * 1.2 * 6.0 * v * v;  // rolling + aero, N
        const double gravity = -m * kG * rp.grade;                       // + when going downhill
        const double brakeForce = std::max(0.0, gravity - resist - retarderW / std::max(v, 5.0));
        const double dt = step / std::max(v, 1.0);
        // Convective cooling of 10 drums (~0.3 m^2 each, h ~ 20 + 2.7 v W/m^2K): ~270 W/K at 60 mph.
        const double cooling = (60 + 8 * v) * (temp - 20);  // W
        temp += (brakeForce * v - cooling) / thermalMass * dt;
        temp = std::max(temp, 20.0);
        // Fade: friction falls off above ~300 C (drums), most of it gone by ~550 C.
        const double fade = clamp01((temp - 300) / 250);
        const double maxBrake = (1 - 0.75 * fade) * brakingDecel(in, rp.grade) * m;
        if (gravity - resist - retarderW / std::max(v, 5.0) > maxBrake * 0.35 && fade > 0.4) {
            // Can no longer hold speed: accelerate with the unbalanced force.
            const double a = (gravity - resist - retarderW / std::max(v, 5.0) - maxBrake * 0.35) / m;
            v = std::sqrt(std::max(1.0, v * v + 2 * a * step));
        } else {
            v = target;
        }
        p.s.push_back(s);
        p.v.push_back(v);
        p.tempC.push_back(temp);
    }
    return p;
}

}  // namespace

BrakeProfile brakeProfile(const Road& road, const ScenarioInput& in) {
    const RunawayProfile p = runawayProfile(road, in);
    return {p.s, p.v, p.tempC};
}

namespace {
double sampleAt(const std::vector<double>& st, const std::vector<double>& col, double s) {
    if (st.empty()) return 0;
    const double h = st.size() > 1 ? st[1] - st[0] : 1;
    const size_t i = std::min(static_cast<size_t>(std::max(0.0, s - st[0]) / h), st.size() - 1);
    return col[i];
}
}  // namespace

double BrakeProfile::tempAt(double s) const { return sampleAt(stationM, tempC, s); }
double BrakeProfile::speedAt(double s) const { return sampleAt(stationM, speedMps, s); }

double TruckConfig::grossMassKg() const {
    const double lf = cargo == CargoType::Empty ? 0 : clamp01(loadFraction);
    return 15'000 + 21'287 * lf;  // 33,000 lb empty combination to 80,000 lb gross
}

double TruckConfig::rolloverThresholdG() const {
    double loaded = 0.35;
    switch (cargo) {
        case CargoType::DryVan: loaded = 0.35; break;
        case CargoType::Reefer: loaded = 0.36; break;
        case CargoType::Flatbed: loaded = 0.45; break;  // dense, low loads
        case CargoType::Tanker:
        case CargoType::HazmatTanker: loaded = 0.33; break;  // high CG plus liquid surge
        case CargoType::Empty: loaded = 0.55; break;
    }
    const double lf = cargo == CargoType::Empty ? 0 : clamp01(loadFraction);
    return 0.55 - (0.55 - loaded) * lf;
}

double TruckConfig::brakeEfficiency() const {
    const double lf = cargo == CargoType::Empty ? 0 : clamp01(loadFraction);
    return 0.48 + 0.07 * lf;  // lightly loaded axles lock up earlier
}

double brakingDecel(const ScenarioInput& in, double grade) {
    const double a = in.truck.brakeEfficiency() * in.conditions.friction() * kG + kG * grade;
    return std::max(a, 0.3);
}

double plannedSpeed(const Road& road, const ScenarioInput& in, double s) {
    const double v = in.driver.speedMps;
    // Drivers slow for curves they can see ~150 m ahead; comfortable truck lateral accel ~0.12 g.
    double minComfort = v;
    for (double a = 0; a <= 150; a += 25) {
        const RoadPoint rp = road.at(s + a);
        const double k = std::abs(rp.curvature);
        if (k < 1e-5) continue;
        minComfort = std::min(minComfort, std::sqrt((0.12 + rp.superelevation) * kG / k));
    }
    // Low friction: cautious drivers also slow down; compliance scales both.
    const double mu = in.conditions.friction();
    const double weatherTarget = mu < 0.3 ? v * (0.6 + mu) : v;
    const double target = std::min(minComfort, weatherTarget);
    return v - clamp01(in.driver.curveSpeedCompliance) * (v - target);
}

Severity severityFor(IncidentType type, double v, const TruckConfig& truck) {
    // Illustrative curves: shape and ordering follow crash-severity literature (speed is the main
    // driver; rollovers and runaways are severe even at moderate speed; hazmat adds fire/exposure).
    // Replace with fitted values from the fleet's claims and police-report data.
    const double vm = mph(v);
    double pf = 0, pi = 0;
    switch (type) {
        case IncidentType::None: break;
        case IncidentType::RearEnd:
            pf = 0.55 * logistic((vm - 50) / 8);
            pi = 0.85 * logistic((vm - 12) / 5);
            break;
        case IncidentType::Rollover:
            pf = 0.04 + 0.10 * logistic((vm - 55) / 8);
            pi = 0.55;
            break;
        case IncidentType::RunOffRoad:
            pf = 0.02 + 0.15 * logistic((vm - 60) / 8);
            pi = 0.35 + 0.20 * logistic((vm - 45) / 8);
            break;
        case IncidentType::Jackknife:
            pf = 0.03 + 0.08 * logistic((vm - 50) / 8);
            pi = 0.35;
            break;
        case IncidentType::Runaway:
            pf = 0.12 + 0.20 * logistic((vm - 60) / 8);
            pi = 0.55;
            break;
    }
    if (truck.hazmat() && type != IncidentType::None) pf = std::min(1.0, pf * 1.4 + 0.02);
    pi = std::min(pi, 1.0 - pf);
    return {pf, pi, 1.0 - pf - pi};
}

ScenarioResult evaluate(const Road& road, const ScenarioInput& in) {
    ScenarioResult r;
    const double mu = in.conditions.friction();
    const double thr = in.truck.rolloverThresholdG() * kG;
    const double slideCap = 0.8 * mu * kG;  // lateral friction available while cornering
    const double tr = reactionTime(in.driver);
    const bool empty = in.truck.cargo == CargoType::Empty || in.truck.loadFraction < 0.25;
    const RunawayProfile run = runawayProfile(road, in);
    const double end = std::min(road.length() - 1, in.startStationM + in.horizonM);

    auto mech = [](IncidentType t) {
        MechanismScore m;
        m.type = t;
        return m;
    };
    MechanismScore roll = mech(IncidentType::Rollover), slide = mech(IncidentType::RunOffRoad),
                   jack = mech(IncidentType::Jackknife), runaway = mech(IncidentType::Runaway),
                   rear = mech(IncidentType::RearEnd);

    auto keep = [](MechanismScore& m, double lik, double s, double ratio, double v, std::string why) {
        if (lik > m.likelihood) {
            m.likelihood = lik;
            m.stationM = s;
            m.demandRatio = ratio;
            m.speedAtEventMps = v;
            m.reason = std::move(why);
        }
    };

    double peakTemp = 0, peakTempS = in.startStationM;
    for (double s = in.startStationM; s <= end; s += 10) {
        const RoadPoint rp = road.at(s);
        const double vPlan = plannedSpeed(road, in, s);
        const double vRun = run.at(run.v, s);
        const double v = std::max(vPlan, vRun);
        const double k = std::abs(rp.curvature);
        const double temp = run.at(run.tempC, s);
        if (temp > peakTemp) {
            peakTemp = temp;
            peakTempS = s;
        }

        if (k > 1e-5) {
            const double radius = 1 / k;
            const double aLat = std::max(0.0, v * v * k - kG * rp.superelevation);
            const double rollRatio = 1.15 * aLat / thr;  // 1.15: rearward amplification in the trailer
            const double slideRatio = aLat / slideCap;
            const bool tipsFirst = thr < slideCap;
            const bool runawayHere = vRun > vPlan + 2;

            const double lr = ratioToLikelihood(rollRatio) * (tipsFirst ? 1.0 : 0.35);
            const double ls = ratioToLikelihood(slideRatio) * (tipsFirst ? 0.35 : 1.0);
            keep(runawayHere ? runaway : roll, lr, s, rollRatio, v,
                 fmt("%.0f m radius curve at %.0f mph needs %.2f g; rollover threshold is %.2f g", radius, mph(v),
                     aLat * 1.15 / kG, thr / kG));
            keep(runawayHere ? runaway : slide, ls, s, slideRatio, v,
                 fmt("%.0f m radius curve at %.0f mph needs %.2f g of grip; ", radius, mph(v), aLat / kG) +
                     toString(in.conditions.surface) + fmt(" surface offers about %.2f g", slideCap / kG));

            // Jackknife: braking while cornering on a slippery surface.
            if (mu < 0.45) {
                const double aBrake = in.driver.brakesInCurves ? 0.25 * kG : 0.12 * kG;
                const double combined = std::hypot(aLat, aBrake) / slideCap * (empty ? 1.25 : 1.0);
                const double lj = ratioToLikelihood(combined) * (in.driver.brakesInCurves ? 1.0 : 0.45);
                keep(jack, lj, s, combined, v,
                     fmt("braking at %.2f g in a %.0f m curve on a %.2f-friction surface", aBrake / kG, radius, mu) +
                         (empty ? " with a light trailer" : ""));
            }
        }

        // Runaway on its own: brakes past fade on a continuing downgrade.
        if (rp.grade < -0.03) {
            const double ratio = temp / 450.0;
            keep(runaway, ratioToLikelihood(ratio) * 0.9, s, ratio, v,
                 fmt("brake temperature reaches about %.0f C on a %.1f%% downgrade (fade begins near 300 C)", temp,
                     -rp.grade * 100));
        }
    }

    // Rear-end: explicit hazards (queues, hard braking) plus a background rate of sudden stops.
    for (const auto& h : in.traffic) {
        if (h.kind == TrafficHazard::Kind::StoppedQueue) {
            if (h.stationM < in.startStationM || h.stationM > end + 2000) continue;
            const double vis = std::min(h.sightDistanceM, in.conditions.visibilityM * (in.conditions.night ? 0.6 : 1));
            const double sDetect = std::max(in.startStationM, h.stationM - vis);
            const double v = plannedSpeed(road, in, sDetect);
            const double a = brakingDecel(in, road.at(h.stationM).grade);
            const double need = v * tr + v * v / (2 * a);
            const double ratio = need / std::max(vis, 1.0);
            keep(rear, ratioToLikelihood(ratio) * h.likelihood, h.stationM, ratio, v,
                 fmt("stopped traffic becomes visible %.0f m ahead; stopping from %.0f mph takes %.0f m", vis, mph(v),
                     need));
        } else {
            const double v = plannedSpeed(road, in, h.stationM);
            const double gap = std::max(in.driver.headwayS * v, 2.0);
            const double aT = brakingDecel(in, road.at(h.stationM).grade);
            const double aL = std::min(0.8, mu * 1.1) * kG;
            const double ratio = (v * tr + v * v / (2 * aT) - v * v / (2 * aL)) / gap;
            keep(rear, ratioToLikelihood(ratio) * h.likelihood, h.stationM, ratio, v,
                 fmt("vehicle ahead brakes hard; %.1f s gap at %.0f mph is %.0f m, truck needs %.0f m more than the car",
                     in.driver.headwayS, mph(v), gap, v * tr + v * v / (2 * aT) - v * v / (2 * aL)));
        }
    }
    {
        const double sMid = std::min(end, in.startStationM + 0.5 * in.horizonM);
        const double v = plannedSpeed(road, in, sMid);
        const double hours = in.horizonM / std::max(v, 1.0) / 3600.0;
        const double pEvent = 1 - std::exp(-in.leadHardBrakeRatePerHour * hours);
        const double gap = std::max(in.driver.headwayS * v, 2.0);
        const double aT = brakingDecel(in, 0);
        const double aL = std::min(0.8, mu * 1.1) * kG;
        const double ratio = (v * tr + v * v / (2 * aT) - v * v / (2 * aL)) / gap;
        keep(rear, ratioToLikelihood(ratio) * pEvent, sMid, ratio, v,
             fmt("following at %.1f s (%.0f m) at %.0f mph; a sudden stop ahead needs %.0f m more than the gap allows",
                 in.driver.headwayS, gap, mph(v), std::max(0.0, v * tr + v * v / (2 * aT) - v * v / (2 * aL) - gap)));
    }

    if (!runaway.reason.empty() && runaway.reason.find("brake temperature") == std::string::npos)
        runaway.reason += fmt("; brakes reached about %.0f C on the descent", peakTemp);
    (void)peakTempS;

    r.mechanisms = {rear, roll, slide, jack, runaway};
    std::sort(r.mechanisms.begin(), r.mechanisms.end(),
              [](const MechanismScore& a, const MechanismScore& b) { return a.likelihood > b.likelihood; });
    double none = 1;
    for (const auto& m : r.mechanisms) none *= 1 - m.likelihood;
    r.crashLikelihood = 1 - none;
    r.mostLikely = r.mechanisms.front();
    if (r.mostLikely.likelihood < 0.02) {
        r.mostLikely.type = IncidentType::None;
        r.notes.push_back("No mechanism comes close to its physical limit on this stretch.");
    }

    // Time to the event at planned speed.
    double t = 0;
    for (double s = in.startStationM; s < r.mostLikely.stationM; s += 10)
        t += 10 / std::max(1.0, std::max(plannedSpeed(road, in, s), run.at(run.v, s)));
    r.timeToEventS = t;
    r.impactSpeedMps = r.mostLikely.speedAtEventMps;
    r.severity = severityFor(r.mostLikely.type, r.impactSpeedMps, in.truck);
    r.notes.push_back(
        "Likelihoods are physics-based scores (demand vs capacity), not probabilities fitted to crash history.");
    return r;
}

ScenarioResult predict(const Road& road, const ScenarioInput& in) {
    ScenarioResult r = evaluate(road, in);
    r.actors = simulate(road, in, r.mostLikely, r.eventTimeS, r.impactSpeedMps);
    r.severity = severityFor(r.mostLikely.type, r.impactSpeedMps, in.truck);
    if (!r.actors.empty() && !r.actors[0].poses.empty()) {
        const auto& poses = r.actors[0].poses;
        const auto it = std::min_element(poses.begin(), poses.end(), [&](const Pose& a, const Pose& b) {
            return std::abs(a.t - r.eventTimeS) < std::abs(b.t - r.eventTimeS);
        });
        r.eventPos = it->pos;
    }
    return r;
}

// ============================================================================ trajectory simulation

namespace {

struct Kin {
    double s = 0, d = 0, v = 0;
    // Free-body state once the truck has left the road's control.
    bool free = false;
    glm::dvec2 xy{0};
    double yaw = 0, z = 0;
    double roll = 0, art = 0;  // articulation: trailer yaw relative to tractor
};

Pose poseOnRoad(const Road& road, const Kin& k, double t) {
    Pose p;
    p.t = t;
    p.speedMps = k.v;
    if (!k.free) {
        p.pos = road.surfacePoint(k.s, k.d);
        const RoadPoint rp = road.at(k.s);
        p.yaw = rp.heading;
        p.pitch = std::atan(rp.grade);
        const RoadPoint tr = road.at(k.s - 9.0);  // trailer centre ~9 m behind the tractor axle
        p.trailerYaw = tr.heading + k.art;
    } else {
        p.pos = {k.xy.x, k.xy.y, k.z};
        p.yaw = k.yaw;
        p.trailerYaw = k.yaw + k.art;
    }
    p.roll = k.roll;
    p.trailerRoll = k.roll;
    return p;
}

void goFree(const Road& road, Kin& k) {
    if (k.free) return;
    const glm::dvec3 p = road.surfacePoint(k.s, k.d);
    k.xy = {p.x, p.y};
    k.z = p.z;
    k.yaw = road.at(k.s).heading;
    k.free = true;
}

void stepFree(Kin& k, double curvature, double decel, double dt) {
    k.v = std::max(0.0, k.v - decel * dt);
    k.yaw += k.v * curvature * dt;
    k.xy += glm::dvec2(std::cos(k.yaw), std::sin(k.yaw)) * (k.v * dt);
}

double smoothstep(double e0, double e1, double x) {
    const double t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3 - 2 * t);
}

}  // namespace

std::vector<ActorTrack> simulate(const Road& road, const ScenarioInput& in, const MechanismScore& m,
                                 double& eventTime, double& impactSpeed, double fps) {
    const double dt = 1.0 / fps;
    const double laneD = -road.laneWidth / 2;  // right-hand lane
    const RunawayProfile run = runawayProfile(road, in);
    auto cruise = [&](double s) { return std::max(plannedSpeed(road, in, s), run.at(run.v, s)); };

    ActorTrack truck{"truck", {}};
    std::vector<ActorTrack> cars;
    impactSpeed = 0;

    const double sEvent = std::clamp(m.stationM, 0.0, road.length() - 5);
    const double vEvent = std::max(cruise(sEvent), 5.0);
    const double lead = (m.type == IncidentType::RearEnd ? 12.0 : 9.0) * vEvent;
    Kin k;
    k.s = std::clamp(sEvent - lead, 0.0, road.length());
    k.d = laneD;
    k.v = cruise(k.s);
    const double tr = reactionTime(in.driver);
    const double side = road.at(sEvent).curvature >= 0 ? -1.0 : 1.0;  // outside of the curve
    const double mu = in.conditions.friction();

    double t = 0;
    eventTime = -1;
    double eventStart = -1;
    const double maxT = 40;

    if (m.type == IncidentType::RearEnd) {
        // Queue of three stopped cars, or one lead car that brakes hard.
        const bool queue = m.reason.find("stopped traffic") != std::string::npos;
        const double aT = brakingDecel(in, road.at(sEvent).grade);
        const double aL = std::min(0.8, mu * 1.1) * kG;
        std::vector<Kin> c(queue ? 3 : 1);
        if (queue) {
            for (size_t i = 0; i < c.size(); ++i) {
                c[i].s = sEvent + 3 + i * 9.0;
                c[i].d = laneD;
                c[i].v = 0;
            }
        } else {
            c[0].s = k.s + in.driver.headwayS * k.v + 4.5;
            c[0].d = laneD;
            c[0].v = k.v;
        }
        cars.resize(c.size());
        for (auto& ct : cars) ct.kind = "car";

        // Visibility point for the queue.
        double vis = 1e9;
        for (const auto& h : in.traffic)
            if (h.kind == TrafficHazard::Kind::StoppedQueue && std::abs(h.stationM - m.stationM) < 1)
                vis = std::min(h.sightDistanceM, in.conditions.visibilityM * (in.conditions.night ? 0.6 : 1));
        const double sDetect = queue ? sEvent - vis : 0;
        double detectT = queue ? -1 : 6.0;  // lead car brakes 6 s into the clip
        bool contact = false;
        double stopT = -1;
        std::vector<double> spin(c.size(), 0), spinRate(c.size(), 0);

        while (t < maxT) {
            if (!queue && t >= detectT) c[0].v = std::max(0.0, c[0].v - aL * dt);
            if (queue && detectT < 0 && k.s >= sDetect) detectT = t;
            const bool braking = detectT >= 0 && t >= detectT + tr;
            if (!contact) {
                k.v = braking ? std::max(0.0, k.v - aT * dt) : (detectT >= 0 ? k.v : cruise(k.s));
                k.s += k.v * dt;
                const double front = k.s + 6.5;  // tractor front ahead of the reference axle
                if (front >= c[0].s - 2.3 && k.v > c[0].v + 0.5) {
                    contact = true;
                    eventTime = t;
                    impactSpeed = k.v - c[0].v;
                    // Truck vastly outweighs the car: the car leaves at slightly above truck speed.
                    c[0].v = k.v * 1.05;
                    spinRate[0] = 0.9;
                    k.v *= 0.92;
                }
                if (!contact && k.v <= 0.05 && stopT < 0) stopT = t;
            } else {
                k.v = std::max(0.0, k.v - aT * dt);
                k.s += k.v * dt;
                for (size_t i = 0; i < c.size(); ++i) {
                    c[i].v = std::max(0.0, c[i].v - 0.7 * mu * kG * dt);
                    c[i].s += c[i].v * dt;
                    spin[i] += spinRate[i] * dt * (c[i].v > 0.5 ? 1 : 0);
                    c[i].d = laneD + 0.6 * std::sin(spin[i]);
                }
                // Non-penetration: the truck keeps shoving the first car while it is still faster,
                // and each car shoves the next. Car length 4.6 m; tractor front 6.5 m ahead of its axle.
                const double front = k.s + 6.5;
                if (front > c[0].s - 2.3) {
                    c[0].s = front + 2.3;
                    c[0].v = std::max(c[0].v, k.v);
                }
                for (size_t i = 0; i + 1 < c.size(); ++i) {
                    if (c[i].s + 2.3 > c[i + 1].s - 2.3) {
                        if (c[i].v > c[i + 1].v + 0.5 && spinRate[i + 1] == 0) spinRate[i + 1] = 0.6;
                        c[i + 1].s = c[i].s + 4.6;
                        c[i + 1].v = std::max(c[i + 1].v, c[i].v * 0.8);
                    }
                }
            }
            if (!contact && !queue) c[0].s += c[0].v * dt;
            truck.poses.push_back(poseOnRoad(road, k, t));
            for (size_t i = 0; i < c.size(); ++i) {
                Pose p = poseOnRoad(road, c[i], t);
                p.yaw += spin[i];
                p.trailerYaw = p.yaw;
                cars[i].poses.push_back(p);
            }
            t += dt;
            const bool allStopped = k.v < 0.05 && std::all_of(c.begin(), c.end(), [](const Kin& x) { return x.v < 0.05; });
            if ((contact && allStopped && t > eventTime + 2.5) || (stopT >= 0 && t > stopT + 2.5)) break;
        }
        if (eventTime < 0) eventTime = stopT >= 0 ? stopT : t;  // stopped in time
    } else {
        while (t < maxT) {
            const bool past = k.s >= sEvent || k.free;
            if (past && eventStart < 0) {
                eventStart = t;
                eventTime = t;
                impactSpeed = k.v;
            }
            const double te = eventStart < 0 ? -1 : t - eventStart;
            const RoadPoint rp = road.at(k.s);

            switch (m.type) {
                case IncidentType::None:
                    k.v = cruise(k.s);
                    k.s += k.v * dt;
                    break;
                case IncidentType::Rollover:
                    if (te < 0) {
                        k.v = cruise(k.s);
                        k.s += k.v * dt;
                    } else {
                        k.roll = side * -1 * smoothstep(0.0, 1.4, te) * (kPi / 2);  // tips toward the outside
                        k.d += side * 1.2 * dt * (1 - smoothstep(1.0, 3.0, te));
                        const double decel = te > 0.9 ? 0.45 * kG : 0.05 * kG;
                        if (te > 0.9) {
                            goFree(road, k);
                            stepFree(k, rp.curvature * 0.3, decel, dt);
                        } else {
                            k.v = std::max(0.0, k.v - decel * dt);
                            k.s += k.v * dt;
                        }
                    }
                    break;
                case IncidentType::RunOffRoad:
                case IncidentType::Runaway:
                    if (te < 0) {
                        k.v = cruise(k.s);
                        k.s += k.v * dt;
                    } else {
                        goFree(road, k);
                        const bool offRoad = glm::length(k.xy - glm::dvec2(road.surfacePoint(k.s, 0))) > road.halfWidth();
                        // Understeer: the truck only follows ~40% of the curve and drifts out.
                        stepFree(k, rp.curvature * (offRoad ? 0.1 : 0.4), offRoad ? 0.35 * kG : 0.05 * kG, dt);
                        // Keep a road station near the truck for curvature lookups.
                        k.s = std::min(road.length(), k.s + k.v * dt * 0.9);
                        if (offRoad) k.roll = side * -1 * std::min(m.type == IncidentType::Runaway ? kPi / 2 : 0.25,
                                                                   (te - 0.8) * 0.9);
                        k.art = side * 0.15 * smoothstep(0, 2, te);
                    }
                    break;
                case IncidentType::Jackknife:
                    if (te < 0) {
                        k.v = cruise(k.s);
                        k.s += k.v * dt;
                    } else {
                        goFree(road, k);
                        k.art = -side * smoothstep(0.0, 1.8, te) * 1.1;   // trailer swings out ~65 deg
                        stepFree(k, rp.curvature * 0.6, 0.6 * mu * kG + 0.5, dt);
                        // Tractor is pushed round by the trailer: a slow yaw toward the inside.
                        if (te < 2.0) k.yaw += -side * 0.12 * dt;
                        k.s = std::min(road.length(), k.s + k.v * dt);
                    }
                    break;
                case IncidentType::RearEnd:
                    break;
            }
            truck.poses.push_back(poseOnRoad(road, k, t));
            t += dt;
            if (eventStart >= 0 && k.v < 0.05 && t > eventStart + 2.0) break;
            if (m.type == IncidentType::None && t > 12) break;
            if (k.s >= road.length() - 1 && !k.free) break;
        }
        if (eventTime < 0) eventTime = t;
    }

    std::vector<ActorTrack> out{truck};
    out.insert(out.end(), cars.begin(), cars.end());
    return out;
}

}  // namespace tv::scenario
