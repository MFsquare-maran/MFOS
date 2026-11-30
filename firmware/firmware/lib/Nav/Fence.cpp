#include "Fence.h"
#include <algorithm>
#include <limits>

namespace nav {

static const double INF = std::numeric_limits<double>::infinity();

const char* Fence::errText(Err e) {
    switch (e) {
        case Err::OK: return "ok";
        case Err::FEW: return "Das Fahrgebiet braucht mindestens 3 Punkte";
        case Err::MANY: return "Zu viele Punkte";
        case Err::SELF: return "Das Fahrgebiet ueberschneidet sich selbst";
        case Err::SMALL: return "Das Fahrgebiet ist zu klein (unter 100 m2)";
        case Err::ZONES: return "Zu viele Sperrflaechen";
        case Err::ZONE_PTS: return "Sperrflaeche: 3 bis 24 Punkte";
        case Err::ZONE_SELF: return "Eine Sperrflaeche ueberschneidet sich selbst";
        case Err::ZONE_OUT: return "Eine Sperrflaeche liegt nicht ganz im Fahrgebiet";
        case Err::HOME_OUT: return "Home liegt nicht im Fahrgebiet";
        case Err::HOME_ZONE: return "Home liegt in einer Sperrflaeche";
    }
    return "";
}

// ---- Hilfen (Ebene, Meter) ----
static bool pip(const std::vector<XY>& poly, double x, double y) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        double xi = poly[i].x, yi = poly[i].y, xj = poly[j].x, yj = poly[j].y;
        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}
static double area(const std::vector<XY>& p) {
    double a = 0;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) a += p[j].x * p[i].y - p[i].x * p[j].y;
    return a / 2;
}
static bool ccw(XY a, XY b, XY c) { return (c.y - a.y) * (b.x - a.x) > (b.y - a.y) * (c.x - a.x); }
static bool inter(XY a, XY b, XY c, XY d) { return ccw(a, c, d) != ccw(b, c, d) && ccw(a, b, c) != ccw(a, b, d); }
static bool selfIntersects(const std::vector<XY>& pts) {
    size_t n = pts.size();
    for (size_t i = 0; i < n; i++)
        for (size_t j = i + 2; j < n; j++) {
            if (i == 0 && j == n - 1) continue;
            if (inter(pts[i], pts[(i + 1) % n], pts[j], pts[(j + 1) % n])) return true;
        }
    return false;
}
static double segDist(double px, double py, XY a, XY b) {
    double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    double t = l > 0 ? std::max(0.0, std::min(1.0, ((px - a.x) * dx + (py - a.y) * dy) / l)) : 0;
    return std::hypot(px - (a.x + t * dx), py - (a.y + t * dy));
}
static double segSegDist(XY a, XY b, XY c, XY d) {
    if (inter(a, b, c, d)) return 0;
    return std::min(std::min(segDist(a.x, a.y, c, d), segDist(b.x, b.y, c, d)), std::min(segDist(c.x, c.y, a, b), segDist(d.x, d.y, a, b)));
}

XY Fence::toXY(const LL& p) const { XY r; r.x = (p.lon - origin_.lon) * kx_; r.y = (p.lat - origin_.lat) * ky_; return r; }
LL Fence::toLL(const XY& q) const { LL r; r.lat = origin_.lat + q.y / ky_; r.lon = origin_.lon + q.x / kx_; return r; }

Fence::Err Fence::set(const std::vector<LL>& poly, const std::vector<Zone>& zones, const LL* home) {
    if (poly.size() < 3) return Err::FEW;
    if ((int)poly.size() > MAX_POLY) return Err::MANY;
    if ((int)zones.size() > MAX_ZONES) return Err::ZONES;
    LL org = poly[0];
    double kx = std::cos(org.lat * DEG2RAD) * 111320.0, ky = 111320.0;
    auto loc = [&](const LL& p) { XY r; r.x = (p.lon - org.lon) * kx; r.y = (p.lat - org.lat) * ky; return r; };
    std::vector<XY> P;
    for (auto& p : poly) P.push_back(loc(p));
    if (selfIntersects(P)) return Err::SELF;
    if (std::fabs(area(P)) < 100) return Err::SMALL;
    std::vector<std::vector<XY>> Z;
    for (auto& z : zones) {
        if (z.pts.size() < 3 || (int)z.pts.size() > MAX_ZONE_PTS) return Err::ZONE_PTS;
        std::vector<XY> q;
        for (auto& p : z.pts) q.push_back(loc(p));
        if (selfIntersects(q)) return Err::ZONE_SELF;
        for (auto& pt : q) if (!pip(P, pt.x, pt.y)) return Err::ZONE_OUT;
        Z.push_back(q);
    }
    if (home) {
        XY h = loc(*home);
        if (!pip(P, h.x, h.y)) return Err::HOME_OUT;
        for (auto& q : Z) if (pip(q, h.x, h.y)) return Err::HOME_ZONE;
    }
    poly_ = poly; zones_ = zones; origin_ = org; kx_ = kx; ky_ = ky;
    P_ = P; Z_ = Z;
    return Err::OK;
}

bool Fence::allowedXY(double x, double y) const {
    if (!pip(P_, x, y)) return false;
    for (auto& z : Z_) if (pip(z, x, y)) return false;
    return true;
}

bool Fence::inside(const LL& p) const {
    if (!isSet()) return false;
    XY q = toXY(p);
    return allowedXY(q.x, q.y);
}

double Fence::ringDist(double x, double y) const {
    double best = INF;
    auto ring = [&](const std::vector<XY>& R) {
        for (size_t i = 0; i < R.size(); i++) best = std::min(best, segDist(x, y, R[i], R[(i + 1) % R.size()]));
    };
    ring(P_);
    for (auto& z : Z_) ring(z);
    return best;
}

double Fence::distToEdge(const LL& p) const {
    if (!isSet()) return 0;
    XY q = toXY(p);
    return ringDist(q.x, q.y);
}

bool Fence::insideHyst(const LL& p, bool& wasOutside) const {
    bool in = inside(p);
    if (wasOutside) {
        if (in && distToEdge(p) >= HYST_M) wasOutside = false;     // erst 3 m innerhalb gilt es wieder als drin
        return !wasOutside;
    }
    if (!in) wasOutside = true;
    return in;
}

bool Fence::legOutside(const LL& a, const LL& b) const {
    if (!isSet()) return true;
    XY pa = toXY(a), pb = toXY(b);
    double len = std::hypot(pb.x - pa.x, pb.y - pa.y);
    int n = std::max(2, (int)std::ceil(len / 3.0));
    for (int k = 0; k <= n; k++) {
        double f = (double)k / n;
        if (!allowedXY(pa.x + (pb.x - pa.x) * f, pa.y + (pb.y - pa.y) * f)) return true;
    }
    return false;
}

// Strecke A-B frei? Keine Kante wird gekreuzt, die Mitte liegt im erlaubten Bereich, und (ausser an Start/Ziel) bleibt ein Mindestabstand zum Rand.
bool Fence::segFree(const XY& A, const XY& B, bool ends) const {
    auto edgesOk = [&](const std::vector<XY>& R) {
        for (size_t i = 0; i < R.size(); i++) {
            XY c = R[i], d = R[(i + 1) % R.size()];
            if (inter(A, B, c, d)) return false;
            if (!ends && segSegDist(A, B, c, d) < MARGIN * 0.45) return false;
        }
        return true;
    };
    if (!edgesOk(P_)) return false;
    for (auto& z : Z_) if (!edgesOk(z)) return false;
    return allowedXY((A.x + B.x) / 2, (A.y + B.y) / 2);
}

bool Fence::route(const LL& from, const LL& to, std::vector<LL>& out, double* lenM) const {
    out.clear();
    if (!isSet()) return false;
    std::vector<XY> nodes;
    nodes.push_back(toXY(from));
    nodes.push_back(toXY(to));
    if (!allowedXY(nodes[0].x, nodes[0].y) || !allowedXY(nodes[1].x, nodes[1].y)) return false;
    auto addRing = [&](const std::vector<XY>& R) {
        size_t n = R.size();
        for (size_t i = 0; i < n; i++) {
            XY a = R[(i + n - 1) % n], b = R[i], d = R[(i + 1) % n];
            double e1x = b.x - a.x, e1y = b.y - a.y, e2x = d.x - b.x, e2y = d.y - b.y;
            double l1 = std::hypot(e1x, e1y), l2 = std::hypot(e2x, e2y);
            if (l1 == 0) l1 = 1;
            if (l2 == 0) l2 = 1;
            double n1x = -e1y / l1, n1y = e1x / l1, n2x = -e2y / l2, n2y = e2x / l2;
            double bx = n1x + n2x, by = n1y + n2y, bl = std::hypot(bx, by);
            if (bl < 1e-6) continue;
            bx /= bl; by /= bl;
            double k = MARGIN / std::max(0.35, std::fabs(bx * n1x + by * n1y));
            double cand[2][2] = {{b.x + bx * k, b.y + by * k}, {b.x - bx * k, b.y - by * k}};
            for (auto& q : cand)
                if (allowedXY(q[0], q[1]) && ringDist(q[0], q[1]) >= MARGIN * 0.8) { XY nn; nn.x = q[0]; nn.y = q[1]; nodes.push_back(nn); }
        }
    };
    addRing(P_);
    for (auto& z : Z_) addRing(z);

    size_t N = nodes.size();
    std::vector<double> dist(N, INF);
    std::vector<int> prev(N, -1);
    std::vector<char> done(N, 0);
    dist[0] = 0;
    for (size_t it = 0; it < N; it++) {
        int u = -1;
        for (size_t i = 0; i < N; i++) if (!done[i] && (u < 0 || dist[i] < dist[u])) u = (int)i;
        if (u < 0 || dist[u] == INF) break;
        done[u] = 1;
        if (u == 1) break;
        for (size_t v = 0; v < N; v++) {
            if (done[v]) continue;
            double d = std::hypot(nodes[v].x - nodes[u].x, nodes[v].y - nodes[u].y);
            if (dist[u] + d < dist[v] && segFree(nodes[u], nodes[v], u == 0 || v == 1)) { dist[v] = dist[u] + d; prev[v] = u; }
        }
    }
    if (dist[1] == INF) return false;
    std::vector<int> idx;
    for (int v = 1; v >= 0; v = prev[v]) { idx.push_back(v); if (v == 0) break; }
    std::reverse(idx.begin(), idx.end());
    for (int v : idx) out.push_back(toLL(nodes[v]));
    if (lenM) *lenM = dist[1];
    return true;
}

}  // namespace nav
