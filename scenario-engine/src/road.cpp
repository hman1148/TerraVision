#include "tv/scenario/road.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace tv::scenario {

namespace {

constexpr double kPi = 3.14159265358979323846;

double wrapAngle(double a) {
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}

/** Centripetal Catmull-Rom between p1 and p2 (alpha = 0.5 avoids cusps and overshoot). */
glm::dvec2 catmullRom(const glm::dvec2& p0, const glm::dvec2& p1, const glm::dvec2& p2, const glm::dvec2& p3,
                      double t) {
    auto tj = [](double ti, const glm::dvec2& a, const glm::dvec2& b) {
        return ti + std::sqrt(std::max(glm::length(b - a), 1e-6));
    };
    const double t0 = 0, t1 = tj(t0, p0, p1), t2 = tj(t1, p1, p2), t3 = tj(t2, p2, p3);
    const double u = t1 + (t2 - t1) * t;
    const glm::dvec2 a1 = (t1 - u) / (t1 - t0) * p0 + (u - t0) / (t1 - t0) * p1;
    const glm::dvec2 a2 = (t2 - u) / (t2 - t1) * p1 + (u - t1) / (t2 - t1) * p2;
    const glm::dvec2 a3 = (t3 - u) / (t3 - t2) * p2 + (u - t2) / (t3 - t2) * p3;
    const glm::dvec2 b1 = (t2 - u) / (t2 - t0) * a1 + (u - t0) / (t2 - t0) * a2;
    const glm::dvec2 b2 = (t3 - u) / (t3 - t1) * a2 + (u - t1) / (t3 - t1) * a3;
    return (t2 - u) / (t2 - t1) * b1 + (u - t1) / (t2 - t1) * b2;
}

}  // namespace

RoadPoint Road::at(double s) const {
    if (points.empty()) throw std::logic_error("empty road");
    if (s <= 0) return points.front();
    if (s >= length()) return points.back();
    const double h = spacing();
    const size_t i = std::min(static_cast<size_t>(s / h), points.size() - 2);
    const double f = (s - points[i].s) / h;
    const RoadPoint& a = points[i];
    const RoadPoint& b = points[i + 1];
    RoadPoint r;
    r.s = s;
    r.p = glm::mix(a.p, b.p, f);
    r.heading = a.heading + wrapAngle(b.heading - a.heading) * f;
    r.grade = a.grade + (b.grade - a.grade) * f;
    r.curvature = a.curvature + (b.curvature - a.curvature) * f;
    r.superelevation = a.superelevation + (b.superelevation - a.superelevation) * f;
    r.bridge = f < 0.5 ? a.bridge : b.bridge;
    return r;
}

glm::dvec3 Road::left(double s) const {
    const double h = at(s).heading;
    return {-std::sin(h), std::cos(h), 0};
}

glm::dvec3 Road::surfacePoint(double s, double d) const {
    const RoadPoint rp = at(s);
    glm::dvec3 p = rp.p + left(s) * d;
    // Banked curves: the outside edge sits higher. Curvature sign gives the inside.
    const double side = rp.curvature >= 0 ? -1.0 : 1.0;
    p.z += side * d * rp.superelevation * (rp.curvature != 0 ? 1.0 : 0.0);
    return p;
}

double Road::minRadius(double s0, double s1) const {
    double maxK = 0;
    for (const auto& p : points)
        if (p.s >= s0 && p.s <= s1) maxK = std::max(maxK, std::abs(p.curvature));
    return maxK > 1e-6 ? 1.0 / maxK : std::numeric_limits<double>::infinity();
}

Road buildRoad(const std::string& name, const std::vector<glm::dvec2>& control,
               const std::function<double(double)>& elevation, double spacing, double maxE) {
    if (control.size() < 2) throw std::invalid_argument("need at least two control points");

    // Pad the ends so the spline passes through the first and last control points.
    std::vector<glm::dvec2> c;
    c.push_back(control[0] * 2.0 - control[1]);
    c.insert(c.end(), control.begin(), control.end());
    c.push_back(control.back() * 2.0 - control[control.size() - 2]);

    // Dense polyline.
    std::vector<glm::dvec2> dense;
    for (size_t i = 1; i + 2 < c.size(); ++i) {
        const int steps = std::max(8, static_cast<int>(glm::length(c[i + 1] - c[i]) / 0.5));
        for (int k = 0; k < steps; ++k) dense.push_back(catmullRom(c[i - 1], c[i], c[i + 1], c[i + 2], double(k) / steps));
    }
    dense.push_back(control.back());

    // Resample by arc length.
    std::vector<glm::dvec2> xy{dense[0]};
    double carry = 0;
    for (size_t i = 1; i < dense.size(); ++i) {
        glm::dvec2 a = dense[i - 1];
        const glm::dvec2 b = dense[i];
        double seg = glm::length(b - a);
        while (carry + seg >= spacing) {
            const double t = (spacing - carry) / seg;
            a = a + (b - a) * t;
            xy.push_back(a);
            seg = glm::length(b - a);
            carry = 0;
        }
        carry += seg;
    }

    Road road;
    road.name = name;
    const size_t n = xy.size();
    road.points.resize(n);
    for (size_t i = 0; i < n; ++i) {
        road.points[i].s = i * spacing;
        road.points[i].p = {xy[i].x, xy[i].y, elevation(i * spacing)};
    }
    for (size_t i = 0; i < n; ++i) {
        const size_t a = i == 0 ? 0 : i - 1, b = std::min(i + 1, n - 1);
        const glm::dvec3 d = road.points[b].p - road.points[a].p;
        road.points[i].heading = std::atan2(d.y, d.x);
        const double ds = (b - a) * spacing;
        road.points[i].grade = ds > 0 ? d.z / ds : 0;
    }
    // Curvature from heading change, smoothed over ~20 m to suppress spline ripple.
    std::vector<double> k(n, 0);
    for (size_t i = 1; i + 1 < n; ++i)
        k[i] = wrapAngle(road.points[i + 1].heading - road.points[i - 1].heading) / (2 * spacing);
    const int win = std::max(1, static_cast<int>(10 / spacing));
    for (size_t i = 0; i < n; ++i) {
        double sum = 0;
        int cnt = 0;
        for (int j = -win; j <= win; ++j) {
            const long idx = static_cast<long>(i) + j;
            if (idx >= 0 && idx < static_cast<long>(n)) {
                sum += k[idx];
                ++cnt;
            }
        }
        road.points[i].curvature = sum / cnt;
        // AASHTO-style superelevation: proportional to curvature, capped at maxE.
        const double r = std::abs(road.points[i].curvature) > 1e-6 ? 1 / std::abs(road.points[i].curvature) : 1e9;
        road.points[i].superelevation = r < 2000 ? std::min(maxE, 120.0 / r * 0.06) : 0;
    }
    return road;
}

}  // namespace tv::scenario
