#include "tv/scenario/route.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <stdexcept>

namespace tv::scenario {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMile = 1609.344;
constexpr double kFt = 0.3048;

double mph(double mps) { return mps / kMphToMps; }

std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0) {
    char buf[320];
    std::snprintf(buf, sizeof buf, f, a, b, c, d);
    return buf;
}

// ============================================================================ route data
//
// Profiles are assembled from published figures; where a source gives a range or only an average,
// the segment uses a mean grade plus a steeper pitch (maxGrade). Positions are approximate.

RouteSegment seg(std::string name, std::string hwy, double mp0, double mp1, double grade, glm::dvec2 endLatLon) {
    RouteSegment s;
    s.name = std::move(name);
    s.highway = std::move(hwy);
    s.mpStart = mp0;
    s.mpEnd = mp1;
    s.grade = grade;
    s.endLatLon = endLatLon;
    return s;
}

RouteSegment& curves(RouteSegment& s, double radius, int n, double delta = 25) {
    s.curveRadiusM = radius;
    s.curves = n;
    s.curveDeltaDeg = delta;
    return s;
}

/** Shared I-70 pieces east of the Continental Divide (Georgetown to the Loveland exit). */
std::vector<RouteSegment> i70EastApproach() {
    std::vector<RouteSegment> v;
    {
        auto s = seg("Georgetown Hill climb", "I-70 WB", 228, 221, 0.035, {39.6920, -105.8040});
        curves(s, 450, 6);
        s.maxGrade = 0.06;
        s.notes = "Eastbound this is the Georgetown descent, a known hot-brake area near exit 228.";
        v.push_back(s);
    }
    {
        auto s = seg("Bakerville to Loveland", "I-70 WB", 221, 216, 0.030, {39.6800, -105.8985});
        curves(s, 600, 3);
        s.chainStation = true;
        v.push_back(s);
    }
    return v;
}

/** Shared I-70 pieces west of Silverthorne (Dillon Reservoir to East Vail). */
std::vector<RouteSegment> i70WestOfSilverthorne() {
    std::vector<RouteSegment> v;
    {
        auto s = seg("Silverthorne to Frisco (Dillon Reservoir)", "I-70 WB", 205, 201, 0.012, {39.5800, -106.0950});
        curves(s, 800, 2);
        s.queueLikelihood = 0.10;
        v.push_back(s);
    }
    {
        auto s = seg("Ten Mile Canyon climb", "I-70 WB", 201, 195, 0.021, {39.5010, -106.1520});
        curves(s, 450, 5);
        v.push_back(s);
    }
    {
        auto s = seg("Vail Pass east climb", "I-70 WB", 195, 190.3, 0.039, {39.5310, -106.2170});
        curves(s, 500, 3);
        s.maxGrade = 0.06;
        s.chainStation = true;
        s.notes = "Summit 10,666 ft. Chain law for commercial vehicles is common in winter.";
        v.push_back(s);
    }
    {
        auto s = seg("Vail Pass west descent (upper, The Narrows)", "I-70 WB", 190.3, 185.8, -0.055, {39.5720, -106.2550});
        curves(s, 300, 6, 30);
        s.maxGrade = -0.07;
        s.escapeRampsMp = {185.7};
        s.truckSpeedLimitMph = 45;
        s.notes = "Sharp curves on the downgrade (MP 186-188) with shaded sections that ice early; trucks over 15 tons "
                  "limited to 45 mph.";
        v.push_back(s);
    }
    {
        auto s = seg("Vail Pass short flattening", "I-70 WB", 185.8, 185.3, -0.010, {39.5770, -106.2600});
        v.push_back(s);
    }
    {
        auto s = seg("Vail Pass west descent (lower) to East Vail", "I-70 WB", 185.3, 180.9, -0.040, {39.6260, -106.2950});
        curves(s, 420, 4);
        s.maxGrade = -0.07;
        s.escapeRampsMp = {182.3};
        s.truckSpeedLimitMph = 45;
        s.notes = "Lower escape ramp at MP 182.3 was rebuilt straight in 2021 after trucks overturned in the old curved ramp.";
        v.push_back(s);
    }
    return v;
}

Route i70Wb() {
    Route r;
    r.id = "i70-wb-eisenhower-vail";
    r.name = "I-70 westbound: Georgetown to Vail via the Eisenhower Tunnel";
    r.region = "Colorado";
    r.highway = "I-70";
    r.direction = "WB";
    r.vertical = "mountain-grade";
    r.hazmatAlternativeId = "i70-wb-hazmat-loveland";
    r.summary = "Climbs to the Eisenhower Tunnel (11,158 ft west portal), drops 5.5 miles at 7% down Straight Creek to "
                "Silverthorne, then crosses Vail Pass (10,666 ft) and descends to East Vail.";
    r.sources = {
        "Eisenhower Tunnel: 1.693 mi westbound bore, 1.64% grade, 11,013 ft east / 11,158 ft west portal; hazmat "
        "prohibited, must use US-6 Loveland Pass (Wikipedia, Eisenhower Tunnel)",
        "Straight Creek: 5.5 miles of 7% downgrade toward Silverthorne; escape ramps at MP 212 and MP 209, the most "
        "used in the U.S. (Colorado Sun, Dec 2023; Summit Daily; CDOT freight fact sheet)",
        "Vail Pass westbound: 2,267 ft over 9.4 mi, reported 7% for 7 mi, trucks over 15 tons 45 mph; ramps at MP "
        "185.7 and 182.3 (crashforensics.com; Town of Vail milepost map; CDOT West Vail Pass project)",
    };
    r.startElevationM = 8500 * kFt;
    r.startLatLon = {39.7075, -105.6970};
    r.segments = i70EastApproach();
    {
        auto s = seg("Eisenhower Tunnel approach", "I-70 WB", 216, 214.4, 0.049, {39.6797, -105.9135});
        curves(s, 500, 2);
        s.queueLikelihood = 0.15;
        s.notes = "Exit 216 is the last exit for hazmat loads, which must take US-6 over Loveland Pass.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Eisenhower Tunnel (westbound bore)", "I-70 WB", 214.4, 212.7, 0.0164, {39.6800, -105.9450});
        s.tunnel = true;
        s.hazmatProhibited = true;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Straight Creek descent", "I-70 WB", 212.7, 207.2, -0.070, {39.6420, -106.0300});
        curves(s, 500, 4);
        s.escapeRampsMp = {212.0, 209.0};
        s.notes = "Continuous 7% from the west portal; most-used runaway ramps in the country.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Straight Creek run-out to Silverthorne", "I-70 WB", 207.2, 205, -0.030, {39.6300, -106.0700});
        curves(s, 450, 2);
        s.queueLikelihood = 0.20;
        s.notes = "Hot brakes are common here, just east of exit 205.";
        r.segments.push_back(s);
    }
    auto west = i70WestOfSilverthorne();
    r.segments.insert(r.segments.end(), west.begin(), west.end());
    return r;
}

Route i70WbHazmat() {
    Route r;
    r.id = "i70-wb-hazmat-loveland";
    r.name = "I-70 westbound for hazmat: US-6 over Loveland Pass, then Vail Pass";
    r.region = "Colorado";
    r.highway = "I-70 / US-6";
    r.direction = "WB";
    r.vertical = "hazmat-tanker";
    r.summary = "Hazmat loads leave I-70 at exit 216 and climb US-6 to Loveland Pass (11,992 ft): hairpins, 6-7% "
                "grades both sides, then rejoin I-70 at Silverthorne (exit 205).";
    r.sources = {
        "Hazmat carriers prohibited from the Eisenhower Tunnel; Loveland Pass is longer, steeper and 834 ft higher at "
        "11,992 ft (Wikipedia, Eisenhower Tunnel)",
        "Loveland Pass: 180-degree bends, 7% grades, 9.5-mile crossing (Transport Topics)",
        "US-6 segment F: 21.24 mi between I-70 exits 205 and 216 (AARoads)",
    };
    r.startElevationM = 8500 * kFt;
    r.startLatLon = {39.7075, -105.6970};
    r.segments = i70EastApproach();
    // US-6 has its own mileposts; positions on it are shown as miles from exit 216 (216 - n).
    {
        auto s = seg("Loveland Pass east climb (US-6)", "US-6 WB", 216, 211.6, 0.060, {39.6636, -105.8794});
        curves(s, 40, 4, 160);
        s.maxGrade = 0.067;
        s.chainStation = true;
        s.truckSpeedLimitMph = 25;
        s.notes = "Hairpins; summit 11,992 ft.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Loveland Pass west descent to Keystone (US-6)", "US-6 WB", 211.6, 203.6, -0.067, {39.6050, -105.9520});
        curves(s, 45, 5, 150);
        s.maxGrade = -0.07;
        s.truckSpeedLimitMph = 25;
        s.notes = "Hairpins on a 6-7% downgrade with steep drop-offs; strong gusts at the summit.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Keystone to Silverthorne (US-6)", "US-6 WB", 203.6, 194.8, -0.008, {39.6300, -106.0700});
        curves(s, 350, 3);
        s.queueLikelihood = 0.15;
        r.segments.push_back(s);
    }
    // Back on I-70 at exit 205. The milepost scale jumps back to I-70's.
    auto west = i70WestOfSilverthorne();
    r.segments.insert(r.segments.end(), west.begin(), west.end());
    return r;
}

Route i5Grapevine() {
    Route r;
    r.id = "i5-nb-grapevine";
    r.name = "I-5 northbound: Tejon Pass and the Grapevine";
    r.region = "California";
    r.highway = "I-5";
    r.direction = "NB";
    r.vertical = "mountain-grade";
    r.milepostLabel = "mile";
    r.milepostSuffix = "past Tejon Summit";
    r.summary = "From Tejon Summit (4,144 ft) a steep first stretch, a brake-check area, then Grapevine Hill: 6% for 5 "
                "miles down to the San Joaquin Valley.";
    r.sources = {
        "Northbound from Tejon Summit: 2,613 ft over 11.6 mi; steep first 2-3 mi, uphill brake check area, then "
        "Grapevine Hill 6% for 5 mi with escape ramps 3.3 mi (right) and 3.6 mi (left) from its top "
        "(crashforensics.com, Tejon Pass)",
        "Grapevine 6% for 5 miles (Caltrans, Operation Snowflake guide)",
    };
    r.startElevationM = 4144 * kFt;
    r.startLatLon = {34.8003, -118.8768};
    {
        auto s = seg("Tejon Summit to Lebec", "I-5 NB", 0, 2.5, -0.050, {34.8419, -118.8648});
        curves(s, 900, 2, 15);
        s.truckSpeedLimitMph = 55;
        s.notes = "Snow and ice closures at the summit several times a winter; high crosswinds.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Lebec to Fort Tejon", "I-5 NB", 2.5, 5.5, -0.016, {34.8740, -118.8930});
        curves(s, 900, 2, 15);
        s.truckSpeedLimitMph = 55;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Brake check area rise", "I-5 NB", 5.5, 6.5, 0.005, {34.8830, -118.9000});
        s.brakeCheckArea = true;
        s.truckSpeedLimitMph = 55;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Grapevine Hill", "I-5 NB", 6.5, 11.5, -0.060, {34.9350, -118.9270});
        curves(s, 600, 4, 25);
        s.escapeRampsMp = {9.8, 10.1};
        s.truckSpeedLimitMph = 55;
        s.notes = "Runaways historically ended in the curves near the bottom before the escape ramps were built.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Grapevine to Wheeler Ridge", "I-5 NB", 11.5, 15.5, -0.004, {34.9950, -118.9500});
        s.queueLikelihood = 0.10;
        s.truckSpeedLimitMph = 55;
        r.segments.push_back(s);
    }
    return r;
}

Route i80Donner() {
    Route r;
    r.id = "i80-wb-donner";
    r.name = "I-80 westbound: Truckee over Donner Summit to Alta";
    r.region = "California";
    r.highway = "I-80";
    r.direction = "WB";
    r.vertical = "winter-chain-control";
    r.milepostLabel = "mile";
    r.milepostSuffix = "from Truckee";
    r.summary = "Climb from Truckee to Donner Summit (7,239 ft), then 3-6% down the west slope for about 30 miles "
                "through the Kingvale, Cisco and Nyack chain areas.";
    r.sources = {
        "Grade 3-6% for 30 miles (Wikipedia, Interstate 80 in California; Caltrans Operation Snowflake guide)",
        "Chain installation areas at Boca, Truckee, Donner Lake Interchange, Kingvale, Cisco, Nyack, Drum Forebay, "
        "Baxter, Alta (CHP Donner Pass CVEF)",
        "Donner Summit 7,239 ft (westbound I-80)",
    };
    r.startElevationM = 5820 * kFt;
    r.startLatLon = {39.3280, -120.1830};
    {
        auto s = seg("Truckee to Donner Lake Interchange", "I-80 WB", 0, 2.5, 0.014, {39.3240, -120.2310});
        s.chainStation = true;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Donner Summit climb", "I-80 WB", 2.5, 10, 0.031, {39.3390, -120.3440});
        curves(s, 400, 6);
        s.maxGrade = 0.06;
        s.chainStation = true;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Summit to Kingvale descent", "I-80 WB", 10, 16, -0.036, {39.3200, -120.4390});
        curves(s, 420, 5, 28);
        s.maxGrade = -0.06;
        s.chainStation = true;
        s.queueLikelihood = 0.15;
        s.notes = "Shaded curves; spinouts and jackknifes close the westbound side in storms.";
        r.segments.push_back(s);
    }
    {
        auto s = seg("Kingvale to Cisco Grove", "I-80 WB", 16, 20, -0.019, {39.3100, -120.5400});
        curves(s, 500, 3);
        s.chainStation = true;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Cisco Grove to Yuba Gap", "I-80 WB", 20, 23, -0.006, {39.3170, -120.6000});
        curves(s, 600, 2);
        r.segments.push_back(s);
    }
    {
        auto s = seg("Yuba Gap to Nyack", "I-80 WB", 23, 27, -0.038, {39.2970, -120.6820});
        curves(s, 450, 4);
        s.maxGrade = -0.06;
        s.chainStation = true;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Nyack to Baxter", "I-80 WB", 27, 33, -0.028, {39.2190, -120.7800});
        curves(s, 450, 5);
        s.maxGrade = -0.06;
        s.chainStation = true;
        r.segments.push_back(s);
    }
    {
        auto s = seg("Baxter to Alta", "I-80 WB", 33, 36, -0.019, {39.2000, -120.8100});
        curves(s, 500, 2);
        s.chainStation = true;
        r.segments.push_back(s);
    }
    return r;
}

// ============================================================================ building

void buildRoute(Route& r) {
    std::vector<AlignmentElement> al;
    std::vector<std::pair<double, double>> gradeBreaks;  // (station, grade)
    double st = 0;
    r.segStartM.clear();
    for (const auto& s : r.segments) {
        const double L = s.lengthM();
        r.segStartM.push_back(st);
        // Horizontal: tangents between `curves` arcs of alternating direction.
        if (s.curves > 0 && s.curveRadiusM > 0) {
            const double arcLen = s.curveRadiusM * s.curveDeltaDeg * kPi / 180.0;
            const double totalArc = std::min(arcLen * s.curves, 0.8 * L);
            const double eachArc = totalArc / s.curves;
            const double delta = eachArc / s.curveRadiusM * 180.0 / kPi;
            const double tangent = (L - totalArc) / (s.curves + 1);
            for (int i = 0; i < s.curves; ++i) {
                al.push_back({tangent, 0, 0});
                al.push_back({0, s.curveRadiusM, (i % 2 ? -1.0 : 1.0) * delta});
            }
            al.push_back({tangent, 0, 0});
        } else {
            al.push_back({L, 0, 0});
        }
        // Vertical: a uniform grade, or alternating pitches at maxGrade with gentler runs that keep the
        // segment's total rise/fall equal to grade x length.
        if (s.maxGrade != 0 && std::abs(s.maxGrade) > std::abs(s.grade)) {
            const double gentle = 2 * s.grade - s.maxGrade;  // pitches and runs of equal length average to grade
            for (int k = 0; k < 4; ++k) gradeBreaks.push_back({st + k * L / 4, k % 2 ? gentle : s.maxGrade});
        } else {
            gradeBreaks.push_back({st, s.grade});
        }
        st += L;
    }
    const double z0 = r.startElevationM;
    auto elevation = [z0, gradeBreaks](double s) {
        // Integrate the piecewise grade, blending over 120 m at each break (a vertical curve).
        double z = z0;
        for (size_t i = 0; i < gradeBreaks.size(); ++i) {
            const double a = gradeBreaks[i].first;
            const double b = i + 1 < gradeBreaks.size() ? gradeBreaks[i + 1].first : 1e12;
            if (s <= a) break;
            z += gradeBreaks[i].second * (std::min(s, b) - a);
        }
        return z;
    };
    // Smooth the profile with a moving average so grade changes are vertical curves, not kinks.
    auto smooth = [elevation](double s) {
        const double h = 60;
        return (elevation(s - h) + 2 * elevation(s) + elevation(s + h)) / 4;
    };
    Road road = buildRoadFromAlignment(r.name, {0, 0}, 0.0, al, smooth, 5.0);
    road.roadClass = RoadClass::RuralInterstate;
    road.speedLimitMps = 65 * kMphToMps;
    r.road = std::make_shared<const Road>(std::move(road));
}

}  // namespace

// ============================================================================ Route members

double RouteSegment::lengthM() const { return std::max(50.0, std::abs(mpEnd - mpStart) * kMile); }

int Route::segmentAt(double s) const {
    if (segStartM.empty()) return 0;
    const auto it = std::upper_bound(segStartM.begin(), segStartM.end(), s);
    return std::max(0, static_cast<int>(it - segStartM.begin()) - 1);
}

double Route::milepostAt(double s) const {
    const int i = segmentAt(s);
    const auto& sg = segments[i];
    const double u = std::clamp((s - segStartM[i]) / sg.lengthM(), 0.0, 1.0);
    return sg.mpStart + (sg.mpEnd - sg.mpStart) * u;
}

double Route::stationAtMilepost(double mp) const {
    for (size_t i = 0; i < segments.size(); ++i) {
        const auto& sg = segments[i];
        const double lo = std::min(sg.mpStart, sg.mpEnd), hi = std::max(sg.mpStart, sg.mpEnd);
        if (mp >= lo - 1e-9 && mp <= hi + 1e-9) return segStartM[i] + (mp - sg.mpStart) / (sg.mpEnd - sg.mpStart) * sg.lengthM();
    }
    return -1;
}

glm::dvec2 Route::latLonAt(double s) const {
    const int i = segmentAt(s);
    const glm::dvec2 a = i == 0 ? startLatLon : segments[i - 1].endLatLon;
    const glm::dvec2 b = segments[i].endLatLon;
    const double u = std::clamp((s - segStartM[i]) / segments[i].lengthM(), 0.0, 1.0);
    return a + (b - a) * u;
}

double Route::elevationAt(double s) const { return road ? road->at(s).p.z : 0; }

std::string Route::position(double mp) const {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s %.1f", milepostLabel.c_str(), mp);
    return milepostSuffix.empty() ? std::string(buf) : std::string(buf) + " " + milepostSuffix;
}

std::vector<std::string> routeIds() {
    return {"i70-wb-eisenhower-vail", "i70-wb-hazmat-loveland", "i5-nb-grapevine", "i80-wb-donner"};
}

std::shared_ptr<const Route> loadRoute(const std::string& id) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<const Route>> cache;
    std::lock_guard<std::mutex> lk(mu);
    if (auto it = cache.find(id); it != cache.end()) return it->second;
    Route r;
    if (id == "i70-wb-eisenhower-vail") r = i70Wb();
    else if (id == "i70-wb-hazmat-loveland") r = i70WbHazmat();
    else if (id == "i5-nb-grapevine") r = i5Grapevine();
    else if (id == "i80-wb-donner") r = i80Donner();
    else throw std::out_of_range("unknown route: " + id);
    buildRoute(r);
    auto ptr = std::make_shared<const Route>(std::move(r));
    cache[id] = ptr;
    return ptr;
}

RouteFix locateOnRoute(const Route& route, double lat, double lon) {
    RouteFix best;
    const double mLat = 111'320.0, mLon = 111'320.0 * std::cos(lat * kPi / 180.0);
    for (size_t i = 0; i < route.segments.size(); ++i) {
        const glm::dvec2 a = i == 0 ? route.startLatLon : route.segments[i - 1].endLatLon;
        const glm::dvec2 b = route.segments[i].endLatLon;
        const glm::dvec2 A{0, 0}, B{(b.y - a.y) * mLon, (b.x - a.x) * mLat}, P{(lon - a.y) * mLon, (lat - a.x) * mLat};
        const glm::dvec2 AB = B - A;
        const double u = std::clamp(glm::dot(P - A, AB) / std::max(1.0, glm::dot(AB, AB)), 0.0, 1.0);
        const double d = glm::length(P - (A + AB * u));
        if (d < best.offsetM) {
            best.offsetM = d;
            best.segment = static_cast<int>(i);
            best.stationM = route.segStartM[i] + u * route.segments[i].lengthM();
        }
    }
    best.milepost = route.milepostAt(best.stationM);
    return best;
}

// ============================================================================ road ahead

const char* mechanismPhrase(IncidentType t) {
    switch (t) {
        case IncidentType::Runaway: return "brake fade and a runaway";
        case IncidentType::Rollover: return "a rollover";
        case IncidentType::RunOffRoad: return "sliding out of a curve";
        case IncidentType::Jackknife: return "a jackknife";
        case IncidentType::RearEnd: return "a rear-end into stopped traffic";
        case IncidentType::None: return "no incident";
    }
    return "";
}

namespace {

Conditions conditionsFor(const Route& route, const RouteSegment& s, double s0, double s1, const RouteConditions& rc) {
    Conditions c;
    c.visibilityM = rc.visibilityM;
    c.night = rc.night;
    c.surface = rc.surface;
    if (rc.snowLineM > 0 && std::max(route.elevationAt(s0), route.elevationAt(s1)) >= rc.snowLineM) {
        // Above the snow line: the worse of the two surfaces.
        c.surface = static_cast<int>(rc.aboveSnowLine) > static_cast<int>(rc.surface) ? rc.aboveSnowLine : rc.surface;
    }
    if (s.tunnel) {
        c.surface = Surface::Dry;
        c.visibilityM = 10000;
    }
    return c;
}

struct WindowEval {
    std::vector<SegmentRisk> segs;
    double tempOut = 60;
};

/** Scores each segment in [from, to], carrying brake temperature and speed from one to the next. */
WindowEval evaluateWindow(const Route& route, const AheadRequest& req, double from, double to, int onlyThrough = -1) {
    WindowEval w;
    const Road& road = *route.road;
    double temp = req.base.initialBrakeTempC;
    const int i0 = route.segmentAt(from), i1 = route.segmentAt(std::max(from, to - 1));
    for (int i = i0; i <= i1 && (onlyThrough < 0 || i <= onlyThrough); ++i) {
        const auto& sg = route.segments[i];
        const double s0 = std::max(from, route.segStartM[i]);
        const double s1 = std::min({to, route.segStartM[i] + sg.lengthM(), road.length() - 1});
        if (s1 - s0 < 20) continue;
        ScenarioInput in = req.base;
        in.startStationM = s0;
        in.horizonM = std::max(200.0, s1 - s0);
        in.conditions = conditionsFor(route, sg, s0, s1, req.conditions);
        in.initialBrakeTempC = temp;
        // Posted truck limits: drivers follow them as closely as they follow curve advisories.
        if (sg.truckSpeedLimitMph > 0 && in.driver.speedMps > sg.truckSpeedLimitMph * kMphToMps)
            in.driver.speedMps -= std::clamp(in.driver.curveSpeedCompliance, 0.0, 1.0) *
                                  (in.driver.speedMps - sg.truckSpeedLimitMph * kMphToMps);
        in.traffic.clear();
        if (sg.queueLikelihood > 0)
            in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, std::max(s0 + 50, s1 - 300), sg.curves ? 260.0 : 600.0,
                                  sg.queueLikelihood});
        // Background sudden-stop rate scales with the segment's share of an hour of driving (evaluate does this).
        const ScenarioResult r = evaluate(road, in);
        const BrakeProfile bp = brakeProfile(road, in);

        SegmentRisk sr;
        sr.index = i;
        sr.name = sg.name;
        sr.highway = sg.highway;
        sr.startStationM = s0;
        sr.endStationM = s1;
        sr.mpStart = route.milepostAt(s0);
        sr.mpEnd = route.milepostAt(s1);
        sr.grade = sg.grade;
        sr.maxGrade = sg.maxGrade != 0 ? sg.maxGrade : sg.grade;
        sr.minRadiusM = road.minRadius(s0, s1);
        sr.elevationStartM = route.elevationAt(s0);
        sr.elevationEndM = route.elevationAt(s1);
        sr.surface = in.conditions.surface;
        sr.brakeTempInC = temp;
        sr.brakeTempPeakC = temp;
        for (double t : bp.tempC) sr.brakeTempPeakC = std::max(sr.brakeTempPeakC, t);
        sr.plannedSpeedMps = plannedSpeed(road, in, 0.5 * (s0 + s1));
        sr.mechanisms = r.mechanisms;
        sr.top = r.mechanisms.front();
        sr.crashLikelihood = r.crashLikelihood;
        w.segs.push_back(sr);
        temp = bp.tempC.empty() ? temp : bp.tempC.back();
    }
    w.tempOut = temp;
    return w;
}

double segmentLikelihood(const Route& route, const AheadRequest& req, double from, int segIndex) {
    const double to = route.segStartM[segIndex] + route.segments[segIndex].lengthM();
    const WindowEval w = evaluateWindow(route, req, from, to, segIndex);
    for (const auto& s : w.segs)
        if (s.index == segIndex) return s.top.likelihood;
    return 0;
}

Advice adviseFor(const Route& route, const AheadRequest& req, double from, const SegmentRisk& hz, double target = 0.15) {
    Advice a;
    const auto& sg = route.segments[hz.index];
    const double current = req.base.driver.speedMps;
    // Least intrusive change first: the engine brake at the current speed (if it was off), then
    // falling speeds with the driver's own engine-brake habit, then falling speeds with it on.
    struct Option {
        double mph;
        bool engineBrake;
    };
    std::vector<Option> options;
    const double top = std::floor(mph(current) / 5) * 5;
    const bool ebOff = !req.base.driver.usesEngineBrake;
    if (ebOff) options.push_back({mph(current), true});
    for (double v = top >= mph(current) - 0.5 ? top - 5 : top; v >= 15; v -= 5) options.push_back({v, false});
    if (ebOff)
        for (double v = top >= mph(current) - 0.5 ? top - 5 : top; v >= 15; v -= 5) options.push_back({v, true});
    // Braking inside curves on a slippery road: smooth braking before the curve is the fix.
    const bool coachBraking = req.base.driver.brakesInCurves;
    const size_t plain = options.size();
    if (coachBraking)
        for (size_t i = 0; i < plain; ++i) options.push_back(options[i]);
    options.insert(options.begin() + static_cast<long>(plain), {mph(current), false});
    for (size_t oi = 0; oi < options.size(); ++oi) {
        const auto& o = options[oi];
        const bool smooth = coachBraking && oi >= plain;
        if (oi == plain && !coachBraking) continue;
        AheadRequest q = req;
        if (smooth) q.base.driver.brakesInCurves = false;
        q.base.driver.speedMps = o.mph * kMphToMps;
        q.base.driver.usesEngineBrake = req.base.driver.usesEngineBrake || o.engineBrake;
        if (o.mph < mph(current) - 0.5)
            q.base.driver.curveSpeedCompliance = std::max(q.base.driver.curveSpeedCompliance, 0.8);
        const double l = segmentLikelihood(route, q, from, hz.index);
        if (l < target) {
            a.maxSpeedMph = std::round(o.mph);
            a.engineBrake = o.engineBrake;
            a.likelihoodAfter = l;
            a.smoothBraking = smooth;
            break;
        }
    }
    if (a.maxSpeedMph > 0 && sg.truckSpeedLimitMph > 0) a.maxSpeedMph = std::min(a.maxSpeedMph, sg.truckSpeedLimitMph);
    const IncidentType t = hz.top.type;
    if (a.smoothBraking)
        a.actions.push_back("Tell the driver to finish braking before the curves, not in them (" + sg.name + ").");
    if (a.maxSpeedMph > 0) {
        if (a.engineBrake)
            a.actions.push_back("Engine brake on" + std::string(t == IncidentType::Runaway ? " and a low gear selected" : "") +
                                " before " + sg.name + ".");
        if (a.maxSpeedMph < mph(current) - 0.5 || (!a.engineBrake && !a.smoothBraking))
            a.actions.push_back(fmt("Hold %.0f mph or less", a.maxSpeedMph) + " through " + sg.name + ".");
    } else {
        a.actions.push_back(t == IncidentType::Jackknife || t == IncidentType::RunOffRoad
                                ? "No speed is safe on this surface: hold the truck until the road is treated or chains are on."
                                : "Slowing down alone doesn't fix this: consider holding the load or rerouting.");
    }
    if (t == IncidentType::Runaway) {
        if (!sg.escapeRampsMp.empty()) {
            std::string ramps;
            for (size_t i = 0; i < sg.escapeRampsMp.size(); ++i)
                ramps += (i ? (i + 1 == sg.escapeRampsMp.size() ? " and " : ", ") : "") + fmt("%g", sg.escapeRampsMp[i]);
            a.actions.push_back(std::string("Brief the driver on the escape ") +
                                (sg.escapeRampsMp.size() > 1 ? "ramps at " : "ramp at ") + route.milepostLabel + " " + ramps +
                                (route.milepostSuffix.empty() ? "" : " " + route.milepostSuffix) + ".");
        }
        const int prev = hz.index - 1;
        if (prev >= 0 && route.segments[prev].brakeCheckArea)
            a.actions.push_back("Stop at the brake check area before the descent.");
        if (hz.brakeTempInC > 200)
            a.actions.push_back(fmt("Brakes arrive warm (about %.0f\u00B0C): take a cool-down stop before the grade.", hz.brakeTempInC));
    }
    if ((t == IncidentType::Jackknife || t == IncidentType::RunOffRoad) && hz.surface >= Surface::Snow)
        a.actions.push_back(sg.chainStation ? "Chain up at the chain station before this segment."
                                            : "Chain up before this segment.");
    if (t == IncidentType::RearEnd) a.actions.push_back("Increase following distance to at least 6 seconds; expect stopped traffic.");
    if (t == IncidentType::Rollover && route.segments[hz.index].curveRadiusM > 0 && route.segments[hz.index].curveRadiusM < 120)
        a.actions.push_back("Take the hairpins at the posted truck speed; liquid loads surge in tight turns.");
    return a;
}

std::string withCommas(double v) {
    std::string d = std::to_string(static_cast<long long>(std::llround(v)));
    for (int i = static_cast<int>(d.size()) - 3; i > 0; i -= 3) d.insert(static_cast<size_t>(i), ",");
    return d;
}

const char* cargoLabel(CargoType c) {
    switch (c) {
        case CargoType::DryVan: return "dry van";
        case CargoType::Reefer: return "reefer";
        case CargoType::Flatbed: return "flatbed";
        case CargoType::Tanker: return "tanker";
        case CargoType::HazmatTanker: return "hazmat tanker";
        case CargoType::Empty: return "empty trailer";
    }
    return "";
}

std::string headlineFor(const Route& route, const AheadRequest& req, const Hazard& h) {
    const auto& s = h.segment;
    const auto& sg = route.segments[s.index];
    const auto& tr = req.base.truck;
    const double lb = tr.grossMassKg() / 0.45359237;
    std::string feature;
    const double g = s.maxGrade;
    const bool curveMech = s.top.type == IncidentType::Rollover || s.top.type == IncidentType::RunOffRoad ||
                           s.top.type == IncidentType::Jackknife;
    const std::string gradeText =
        std::abs(g) >= 0.025 ? fmt("%.0f%% ", std::abs(g) * 100) + (g < 0 ? "downgrade" : "upgrade") : "";
    if (curveMech && s.minRadiusM < 800)
        feature = fmt(s.minRadiusM < 120 ? "%.0f m hairpins" : "%.0f m curves", s.minRadiusM) +
                  (gradeText.empty() ? "" : " on a " + gradeText);
    else if (!gradeText.empty()) feature = "a " + gradeText;
    else if (s.minRadiusM < 2000) feature = fmt("%.0f m curves", s.minRadiusM);
    else feature = sg.name;
    std::string when;
    if (h.distanceAheadM <= 1) when = "is on " + feature;
    else if (h.distanceAheadM < 1609) when = "reaches " + feature + fmt(" in %.0f ft", h.distanceAheadM / kFt);
    else when = "reaches " + feature + fmt(" in %.1f mi", h.distanceAheadM / kMile);
    std::string mech = mechanismPhrase(s.top.type);
    mech[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(mech[0])));
    std::string out = "This truck (" + withCommas(std::round(lb / 1000) * 1000) + " lb " + cargoLabel(tr.cargo) +
                      fmt(", %.0f mph) ", mph(req.base.driver.speedMps)) + when + " (" + sg.name + ", " + route.position(s.mpStart) + ") on a " + toString(s.surface) + " road. " + mech + " is the likely failure";
    if (s.top.type == IncidentType::Runaway)
        out += fmt(": brakes reach about %.0f\u00B0C by ", s.brakeTempPeakC) + route.position(h.peakMilepost);
    else
        out += " near " + route.position(h.peakMilepost);
    return out + ".";
}

}  // namespace

AheadResult assessRoadAhead(const Route& route, const AheadRequest& req, double threshold) {
    AheadResult out;
    const double from = std::clamp(req.fromStationM, 0.0, std::max(0.0, route.length() - 50));
    const double to = std::min(route.length() - 1, from + std::max(500.0, req.lookaheadM));
    out.fromStationM = from;
    out.toStationM = to;
    out.fromMilepost = route.milepostAt(from);
    // A truck already on the route arrives with brakes heated (or cooled) by the road behind it.
    AheadRequest live = req;
    if (req.warmupM > 0 && from > 50) {
        const WindowEval warm = evaluateWindow(route, req, std::max(0.0, from - req.warmupM), from);
        live.base.initialBrakeTempC = warm.tempOut;
    }
    out.brakeTempNowC = live.base.initialBrakeTempC;
    const AheadRequest& rq = live;
    const WindowEval w = evaluateWindow(route, rq, from, to);
    out.segments = w.segs;

    // Expected arrival times along the window from the brake profile speeds (planned speed, or faster in a runaway).
    auto etaTo = [&](double target) {
        double t = 0;
        for (double s = from; s < target; s += 25) {
            ScenarioInput in = rq.base;
            in.startStationM = s;
            t += 25 / std::max(3.0, plannedSpeed(*route.road, in, s));
        }
        return t;
    };

    double none = 1;
    for (const auto& s : out.segments) {
        none *= 1 - s.crashLikelihood;
        if (s.top.likelihood < threshold || s.top.type == IncidentType::None) continue;
        // The same mechanism continuing into the next segment (a runaway's run-out, a long snowy
        // stretch) is one hazard for the dispatcher, extended to the later segment.
        if (!out.hazards.empty() && out.hazards.back().segment.top.type == s.top.type &&
            out.hazards.back().lastSegmentIndex + 1 == s.index) {
            auto& prev = out.hazards.back();
            prev.lastSegmentIndex = s.index;
            prev.endMilepost = s.mpEnd;
            prev.advice.actions.push_back("The risk continues through " + s.name + ".");
            if (s.top.likelihood > prev.segment.top.likelihood) prev.peakLikelihood = s.top.likelihood;
            continue;
        }
        Hazard h;
        h.segment = s;
        h.lastSegmentIndex = s.index;
        h.endMilepost = s.mpEnd;
        h.peakLikelihood = s.top.likelihood;
        h.distanceAheadM = std::max(0.0, s.startStationM - from);
        h.peakDistanceAheadM = std::max(0.0, s.top.stationM - from);
        h.peakMilepost = route.milepostAt(s.top.stationM);
        h.etaS = etaTo(s.startStationM);
        h.headline = headlineFor(route, rq, h);
        h.advice = adviseFor(route, rq, from, s);
        ScenarioResult sr;
        sr.mostLikely = s.top;
        sr.crashLikelihood = s.top.likelihood;
        sr.impactSpeedMps = s.top.speedAtEventMps;
        sr.severity = severityFor(s.top.type, s.top.speedAtEventMps, rq.base.truck);
        h.severity = sr.severity;
        h.cost = estimateCost(sr, rq.base.truck, rq.cost);
        out.expectedCarrierExposureUsd += h.cost.expectedCarrierExposure;
        // 3D scene: ~4.5 km before the peak to 1.5 km after (the descent that heats the brakes, then the event).
        const double centre = s.top.stationM;
        h.sceneId = routeSceneId(route.id, centre);
        const double sceneStart = std::max(0.0, std::round(centre / 100.0) * 100.0 - 4500.0);
        h.sceneStartStationM = std::max(0.0, std::max(from, s.startStationM - 600.0) - sceneStart);
        // Brake temperature where the truck enters the scene, from the carried profile.
        {
            AheadRequest q = rq;
            const double entry = sceneStart + h.sceneStartStationM;
            const WindowEval pre = evaluateWindow(route, q, from, std::max(from + 21, entry));
            h.sceneInitialBrakeTempC = entry > from + 21 ? pre.tempOut : rq.base.initialBrakeTempC;
        }
        out.hazards.push_back(h);
    }
    out.crashLikelihood = 1 - none;

    // Compliance checks that don't need physics.
    const int i0 = route.segmentAt(from), i1 = route.segmentAt(to);
    for (int i = i0; i <= i1; ++i) {
        const auto& sg = route.segments[i];
        if (sg.hazmatProhibited && req.base.truck.hazmat())
            out.compliance.push_back({"hazmat_tunnel",
                                      "Hazmat loads are prohibited in " + sg.name + "." +
                                          (route.hazmatAlternativeId.empty() ? std::string()
                                                                             : " Use route " + route.hazmatAlternativeId + "."),
                                      sg.mpStart});
        const Conditions c = conditionsFor(route, sg, route.segStartM[i], route.segStartM[i] + sg.lengthM(), req.conditions);
        if (sg.chainStation && c.surface >= Surface::Snow)
            out.compliance.push_back({"chain_law", "Chain law likely in effect at " + sg.name + " (" + toString(c.surface) +
                                                       "). Confirm with the DOT road report.",
                                      sg.mpStart});
        if (sg.truckSpeedLimitMph > 0 && mph(req.base.driver.speedMps) > sg.truckSpeedLimitMph + 2)
            out.compliance.push_back({"truck_speed",
                                      fmt("Truck limit %.0f mph on ", sg.truckSpeedLimitMph) + sg.name +
                                          fmt("; planned %.0f mph.", mph(req.base.driver.speedMps)),
                                      sg.mpStart});
        // Collapse consecutive segments with the same truck limit into one message.
        if (out.compliance.size() >= 2) {
            auto& last = out.compliance.back();
            auto& prev = out.compliance[out.compliance.size() - 2];
            if (last.code == "truck_speed" && prev.code == "truck_speed" && i > i0 &&
                route.segments[i - 1].truckSpeedLimitMph == sg.truckSpeedLimitMph) {
                prev.message = fmt("Truck limit %.0f mph from ", sg.truckSpeedLimitMph) + route.position(prev.milepost) +
                               " to " + route.position(sg.mpEnd) + fmt("; planned %.0f mph.", mph(req.base.driver.speedMps));
                out.compliance.pop_back();
            }
        }
    }
    out.notes.push_back("Route profile is approximate (published grades and mileposts, not a surveyed alignment).");
    out.notes.push_back("Likelihoods are physics-based scores until calibrated against the fleet's own outcomes.");
    return out;
}

// ============================================================================ scenes

bool isRouteSceneId(const std::string& id) { return id.rfind("route:", 0) == 0; }

std::string routeSceneId(const std::string& routeId, double centre) {
    return "route:" + routeId + ":" + std::to_string(static_cast<long long>(std::round(centre / 100.0) * 100.0));
}

std::shared_ptr<const Scene> loadRouteScene(const std::string& sceneId) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<const Scene>> cache;
    {
        std::lock_guard<std::mutex> lk(mu);
        if (auto it = cache.find(sceneId); it != cache.end()) return it->second;
    }
    const auto c1 = sceneId.find(':'), c2 = sceneId.rfind(':');
    if (c1 == std::string::npos || c2 == c1) throw std::out_of_range("bad route scene id: " + sceneId);
    const auto route = loadRoute(sceneId.substr(c1 + 1, c2 - c1 - 1));
    double centre = 0;
    try {
        centre = std::stod(sceneId.substr(c2 + 1));
    } catch (...) {
        throw std::out_of_range("bad route scene id: " + sceneId);
    }
    const Road& full = *route->road;
    const double s0 = std::max(0.0, centre - 4500), s1 = std::min(full.length(), centre + 1500);
    if (s1 - s0 < 500) throw std::out_of_range("route scene outside the route: " + sceneId);

    // Window of the route road, re-based at the window start (2 m spacing for the renderer).
    Road w;
    w.name = route->name;
    w.roadClass = full.roadClass;
    w.speedLimitMps = full.speedLimitMps;
    const RoadPoint base = full.at(s0);
    for (double s = s0; s <= s1; s += 2.0) {
        RoadPoint p = full.at(s);
        p.s = s - s0;
        p.p -= glm::dvec3(base.p.x, base.p.y, 0);
        w.points.push_back(p);
    }
    const int si = route->segmentAt(centre);
    const auto& sg = route->segments[si];
    const glm::dvec2 ll = route->latLonAt(s0);
    std::string desc = sg.name + " (" + sg.highway + ", " + route->milepostLabel + fmt(" %.1f", route->milepostAt(s0)) +
                       fmt(" to %.1f", route->milepostAt(s1)) + "). Terrain is generated around the route's published grade profile.";
    Scene sc = sceneAroundRoad(sceneId, sg.name, desc, std::move(w), Biome::Alpine, ll.x, ll.y,
                               static_cast<uint32_t>(std::hash<std::string>{}(sceneId) & 0xffff), 3200);
    sc.terrainSource = "synthetic (route profile)";
    sc.defaults.startStationM = 0;
    sc.defaults.horizonM = s1 - s0 - 50;
    auto ptr = std::make_shared<const Scene>(std::move(sc));
    std::lock_guard<std::mutex> lk(mu);
    if (cache.size() > 64) cache.clear();
    cache[sceneId] = ptr;
    return ptr;
}

}  // namespace tv::scenario
