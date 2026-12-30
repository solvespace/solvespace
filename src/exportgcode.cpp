//-----------------------------------------------------------------------------
// G code output: tool paths along lines and circular arcs, with the cutter
// radius offset applied to closed paths.
//
// Copyright 2008-2013 Jonathan Westhues.
//-----------------------------------------------------------------------------
#include "solvespace.h"

namespace SolveSpace {

//-----------------------------------------------------------------------------
// Routines for G Code output. Slightly complicated by our ability to generate
// multiple passes, and to specify the feeds and depth; those parameters get
// set in the configuration screen. The paths are recorded as they come in and
// written at the end, once for each pass. Lines are written as G01 moves and
// circular arcs as G02 or G03 moves; other curves are broken into G01 moves.
//-----------------------------------------------------------------------------
static bool GCodeInInches() {
    return SS.viewUnits == Unit::INCHES || SS.viewUnits == Unit::FEET_INCHES;
}

// A length in the file's units (G20 inches or G21 mm), with a fixed number of
// digits, since the end point and center of an arc must agree closely.
std::string GCodeFileWriter::Number(double mm) const {
    int digits = 4;
    double v = mm;
    if(GCodeInInches()) {
        v = mm / 25.4;
        digits = 5;
    }
    double scale = pow(10.0, digits);
    v = round(v * scale) / scale;
    if(v == 0.0) v = 0.0; // and not -0.0
    return ssprintf("%.*f", digits, v);
}

void GCodeFileWriter::StartFile() {
    paths.clear();
}
void GCodeFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                                bool filled, RgbaColor fillRgb, hStyle hs)
{
    paths.push_back(Path());
}
void GCodeFileWriter::Background(RgbaColor color) {
}
void GCodeFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
    if(!paths.empty()) paths.back().closed = closed;
}
void GCodeFileWriter::Triangle(STriangle *tr) {
}

void GCodeFileWriter::Bezier(SBezier *sb) {
    if(paths.empty()) paths.push_back(Path());
    paths.back().beziers.push_back(*sb);
}

// Points closer than this are taken as the same point when joining up the
// offset moves; it is far finer than any machine can cut.
static const double GCODE_TOL = 1e-4;

typedef GCodeFileWriter::Move GCodeMove;

static GCodeMove GCodeLine(Vector a, Vector b) {
    GCodeMove m = {};
    m.arc = false;
    m.a = a;
    m.b = b;
    return m;
}

static GCodeMove GCodeArc(Vector a, Vector b, Vector c, bool ccw) {
    GCodeMove m = {};
    m.arc = true;
    m.ccw = ccw;
    m.a = a;
    m.b = b;
    m.c = c;
    return m;
}

// The unit tangent of a move at its start or end, in the direction of travel.
static Vector GCodeTangent(const GCodeMove &m, bool atEnd) {
    if(!m.arc) return (m.b.Minus(m.a)).WithMagnitude(1);
    Vector r = (atEnd ? m.b : m.a).Minus(m.c);
    Vector t = Vector::From(-r.y, r.x, 0);
    if(!m.ccw) t = t.ScaledBy(-1);
    return t.WithMagnitude(1);
}

// The angle an arc turns through from its start to its end, in [0, 2*pi).
static double GCodeSweep(const GCodeMove &m) {
    double ta = atan2(m.a.y - m.c.y, m.a.x - m.c.x),
           tb = atan2(m.b.y - m.c.y, m.b.x - m.c.x);
    double sweep = m.ccw ? (tb - ta) : (ta - tb);
    while(sweep < 0) sweep += 2*PI;
    while(sweep >= 2*PI) sweep -= 2*PI;
    return sweep;
}

// Where the line through m meets the circle with center c and radius r: the
// number of points, 0 or 2, in p and q.
static int GCodeLineCircle(const GCodeMove &m, Vector c, double r, Vector *p, Vector *q) {
    Vector u = (m.b.Minus(m.a)).WithMagnitude(1);
    Vector w = m.a.Minus(c);
    double b = w.Dot(u),
           disc = b*b - (w.Dot(w) - r*r);
    if(disc < 0) return 0;
    double root = sqrt(disc);
    *p = m.a.Plus(u.ScaledBy(-b + root));
    *q = m.a.Plus(u.ScaledBy(-b - root));
    return 2;
}

// Where the line or circle that move A lies on meets the one that move B lies
// on: the number of points, 0 to 2, in p and q.
static int GCodeIntersect(const GCodeMove &A, const GCodeMove &B, Vector *p, Vector *q) {
    if(!A.arc && !B.arc) {
        Vector u = A.b.Minus(A.a),
               v = B.b.Minus(B.a);
        double den = u.x*v.y - u.y*v.x;
        if(fabs(den) < 1e-12*u.Magnitude()*v.Magnitude()) return 0;
        Vector w = B.a.Minus(A.a);
        double t = (w.x*v.y - w.y*v.x) / den;
        *p = A.a.Plus(u.ScaledBy(t));
        return 1;
    } else if(!A.arc) {
        return GCodeLineCircle(A, B.c, B.a.Minus(B.c).Magnitude(), p, q);
    } else if(!B.arc) {
        return GCodeLineCircle(B, A.c, A.a.Minus(A.c).Magnitude(), p, q);
    } else {
        double ra = A.a.Minus(A.c).Magnitude(),
               rb = B.a.Minus(B.c).Magnitude();
        Vector dc = B.c.Minus(A.c);
        double dist = dc.Magnitude();
        if(dist < LENGTH_EPS) return 0;
        if(dist > ra + rb || dist < fabs(ra - rb)) return 0;
        double along = (ra*ra - rb*rb + dist*dist) / (2*dist),
               h = sqrt(max(0.0, ra*ra - along*along));
        Vector ud = dc.ScaledBy(1/dist),
               mid = A.c.Plus(ud.ScaledBy(along)),
               perp = Vector::From(-ud.y, ud.x, 0);
        *p = mid.Plus(perp.ScaledBy(h));
        *q = mid.Minus(perp.ScaledBy(h));
        return 2;
    }
}

// The distance from p to the arc m.
static double GCodeDistanceToArc(const GCodeMove &m, Vector p) {
    GCodeMove toP = m;
    toP.b = p;
    if(p.Minus(m.c).Magnitude() > LENGTH_EPS && GCodeSweep(toP) <= GCodeSweep(m)) {
        return fabs(p.Minus(m.c).Magnitude() - m.a.Minus(m.c).Magnitude());
    }
    return min(p.Minus(m.a).Magnitude(), p.Minus(m.b).Magnitude());
}

// Whether the outline turns away from the offset side, from direction tin to
// direction tout, so the tool must go around the corner.
static bool GCodeOutsideCorner(Vector tin, Vector tout, double d) {
    double cross = tin.x*tout.y - tin.y*tout.x;
    return (cross*d > 0) || (fabs(cross) < 1e-9 && tin.Dot(tout) < 0);
}

// The point a fraction t of the way along a move.
static Vector GCodePointOn(const GCodeMove &m, double t) {
    if(!m.arc) return m.a.Plus((m.b.Minus(m.a)).ScaledBy(t));
    double r  = m.a.Minus(m.c).Magnitude(),
           th = atan2(m.a.y - m.c.y, m.a.x - m.c.x) +
                    (m.ccw ? 1 : -1)*GCodeSweep(m)*t;
    return m.c.Plus(Vector::From(r*cos(th), r*sin(th), 0));
}

// The distance from p to a move.
static double GCodeDistanceTo(const GCodeMove &m, Vector p) {
    if(m.arc) return GCodeDistanceToArc(m, p);
    Vector dm = m.b.Minus(m.a);
    double t = (p.Minus(m.a)).Dot(dm) / dm.Dot(dm);
    t = max(0.0, min(1.0, t));
    return p.Minus(m.a.Plus(dm.ScaledBy(t))).Magnitude();
}

static double GCodeDistanceTo(const std::vector<GCodeMove> &ms, Vector p) {
    double dist = VERY_POSITIVE;
    for(const GCodeMove &m : ms) {
        dist = min(dist, GCodeDistanceTo(m, p));
    }
    return dist;
}

// Whether cutting the offset move m to new ends turned it around, against the
// direction of the original move orig.
static bool GCodeTurnedAround(const GCodeMove &orig, const GCodeMove &m) {
    if(!m.arc) return (m.b.Minus(m.a)).Dot(orig.b.Minus(orig.a)) <= 0;
    double sweep0 = GCodeSweep(orig);
    return GCodeSweep(m) >= sweep0 + (2*PI - sweep0)/2;
}

// Join the offset moves A and B across the moves that were left out between
// them, because their radius went to zero or the offset turned them around.
// The span is the original of A, the moves left out, and the original of B.
// Where the outline has an outside corner in the span the tool may have to go
// around it, on an arc of radius |d|; so try each set of those corner arcs,
// fewest first, cutting the pieces where they meet, and take the first that
// stays at the offset distance from the span all along. On success gives the
// new end of A, the new start of B and the corner arcs between them.
static bool GCodeJoinAcross(const std::vector<GCodeMove> &span,
                            const GCodeMove &A, const GCodeMove &B, double d,
                            Vector *aEnd, Vector *bStart, std::vector<GCodeMove> *arcs)
{
    const double tol = 10*GCODE_TOL;
    int ns = (int)span.size();
    std::vector<GCodeMove> corner;
    std::vector<int> cornerAt;
    for(int i = 0; i + 1 < ns; i++) {
        if(!GCodeOutsideCorner(GCodeTangent(span[i], true),
                               GCodeTangent(span[i+1], false), d)) continue;
        Vector v = span[i].b,
               onCircle = v.Plus(Vector::From(fabs(d), 0, 0));
        corner.push_back(GCodeArc(onCircle, onCircle, v, d > 0));
        cornerAt.push_back(i);
    }
    int nc = (int)corner.size();
    if(nc > 10) return false;

    for(int count = 0; count <= nc; count++) {
        for(int mask = 0; mask < (1 << nc); mask++) {
            int bits = 0;
            for(int i = 0; i < nc; i++) {
                if(mask & (1 << i)) bits++;
            }
            if(bits != count) continue;

            // The pieces in order, and where each one is at a corner of the span.
            std::vector<GCodeMove> piece;
            std::vector<int> at;
            piece.push_back(A);
            at.push_back(-1);
            for(int i = 0; i < nc; i++) {
                if(!(mask & (1 << i))) continue;
                piece.push_back(corner[i]);
                at.push_back(cornerAt[i]);
            }
            piece.push_back(B);
            at.push_back(-1);
            int np = (int)piece.size();

            // Cut them where each meets the next.
            bool valid = true;
            for(int j = 0; j + 1 < np && valid; j++) {
                Vector p;
                if(j == 0 && at[1] == 0) {
                    // Around the end of A, starting where A' ends.
                    p = A.b;
                } else if(j + 2 == np && at[j] == ns - 2) {
                    // Around the start of B, ending where B' starts.
                    p = B.a;
                } else {
                    Vector p1, p2;
                    int ni = GCodeIntersect(piece[j], piece[j+1], &p1, &p2);
                    if(ni == 0) {
                        valid = false;
                        break;
                    }
                    p = p1;
                    if(ni == 2 && GCodeDistanceTo(span, p2) > GCodeDistanceTo(span, p1)) {
                        p = p2;
                    }
                }
                piece[j].b = p;
                piece[j+1].a = p;
            }
            if(!valid) continue;

            // Check that A and B weren't turned around, that the corner arcs
            // go less than a half turn, and that the tool stays at the offset
            // distance from the span.
            if(GCodeTurnedAround(span[0], piece[0]) ||
               GCodeTurnedAround(span[ns-1], piece[np-1])) continue;
            for(int j = 1; j + 1 < np && valid; j++) {
                if(GCodeSweep(piece[j]) > PI + 1e-6) valid = false;
            }
            for(int j = 0; j < np && valid; j++) {
                for(int k = 0; k <= 8; k++) {
                    double dist = GCodeDistanceTo(span, GCodePointOn(piece[j], k / 8.0));
                    if(fabs(dist - fabs(d)) > tol) {
                        valid = false;
                        break;
                    }
                }
            }
            if(!valid) continue;

            *aEnd = piece[0].b;
            *bStart = piece[np-1].a;
            for(int j = 1; j + 1 < np; j++) {
                if(piece[j].b.Minus(piece[j].a).Magnitude() < GCODE_TOL) continue;
                arcs->push_back(piece[j]);
            }
            return true;
        }
    }
    return false;
}

// Break a path into lines and circular arcs; other curves become lines, at
// the export chord tolerance.
void GCodeFileWriter::MovesFromPath(const Path &path, std::vector<Move> *moves) const {
    for(const SBezier &sb : path.beziers) {
        Vector c;
        double r;
        if(sb.deg == 1) {
            if(sb.ctrl[0].Equals(sb.ctrl[1])) continue;
            moves->push_back(GCodeLine(sb.ctrl[0], sb.ctrl[1]));
        } else if(sb.IsCircle(Vector::From(0, 0, 1), &c, &r)) {
            Vector p0 = sb.ctrl[0],
                   p1 = sb.ctrl[1],
                   p2 = sb.ctrl[2];
            double turn = ((p1.Minus(p0)).Cross(p2.Minus(p1))).z;
            c.z = 0;
            moves->push_back(GCodeArc(p0, p2, c, turn > 0));
        } else {
            List<Vector> lv = {};
            sb.MakePwlInto(&lv, SS.ExportChordTolMm());
            for(int i = 1; i < lv.n; i++) {
                if(lv[i-1].Equals(lv[i])) continue;
                moves->push_back(GCodeLine(lv[i-1], lv[i]));
            }
            lv.Clear();
        }
    }
}

// Offset a closed loop of moves by d to the right of the direction of travel,
// which is away from the area it encloses, since outer loops come in
// counterclockwise and holes clockwise. Lines stay lines and arcs stay arcs
// about the same center. Where two moves meet at an outside corner they are
// joined by an arc about the corner, and at an inside corner they are cut
// where they cross. An arc whose radius would go to zero is left out, and so
// is a move that the cutting turns around; the moves on either side are then
// joined across it, and the joins worked out again. Returns false if some part
// of the loop could not be offset cleanly, as when the offset is larger than
// a feature of the loop; the moves are still joined up.
bool GCodeFileWriter::OffsetLoop(const std::vector<Move> &in, double d,
                                 std::vector<Move> *out) const
{
    bool ok = true;
    int n = (int)in.size();

    // Offset each move on its own.
    std::vector<Move> off = in;
    std::vector<bool> leftOut(n, false);
    for(int i = 0; i < n; i++) {
        const Move &m = in[i];
        if(!m.arc) {
            Vector t = GCodeTangent(m, false),
                   nrm = Vector::From(t.y, -t.x, 0).ScaledBy(d);
            off[i].a = m.a.Plus(nrm);
            off[i].b = m.b.Plus(nrm);
        } else {
            double r  = m.a.Minus(m.c).Magnitude(),
                   ro = m.ccw ? (r + d) : (r - d);
            if(ro < GCODE_TOL) {
                leftOut[i] = true;
                continue;
            }
            off[i].a = m.c.Plus(m.a.Minus(m.c).ScaledBy(ro / r));
            off[i].b = m.c.Plus(m.b.Minus(m.c).ScaledBy(ro / r));
        }
    }

    std::vector<Move> moves;
    for(int pass = 0; pass <= n; pass++) {
        std::vector<int> kept;
        for(int i = 0; i < n; i++) {
            if(!leftOut[i]) kept.push_back(i);
        }
        int nk = (int)kept.size();
        if(nk == 0) {
            // The whole loop is smaller than the offset.
            return false;
        }

        // Work out each join between a kept move and the next one. The start
        // of kept move k is start[k], its end is end[k], and the moves in
        // after[k] go between it and the next one.
        std::vector<Vector> start(nk), end(nk);
        std::vector<std::vector<Move>> after(nk);
        std::vector<bool> joined(nk, true);
        for(int k = 0; k < nk; k++) {
            start[k] = off[kept[k]].a;
            end[k]   = off[kept[k]].b;
        }
        for(int k = 0; k < nk; k++) {
            int ia = kept[k],
                ib = kept[(k + 1) % nk];
            const Move &A = off[ia],
                       &B = off[ib];

            if(ib != (ia + 1) % n || nk == 1) {
                // Some moves between them were left out.
                std::vector<Move> span;
                span.push_back(in[ia]);
                for(int i = (ia + 1) % n; i != ib; i = (i + 1) % n) {
                    span.push_back(in[i]);
                }
                span.push_back(in[ib]);
                Vector aEnd, bStart;
                if(GCodeJoinAcross(span, A, B, d, &aEnd, &bStart, &(after[k]))) {
                    end[k] = aEnd;
                    start[(k + 1) % nk] = bStart;
                } else {
                    // A straight line will join them below.
                    after[k].clear();
                    joined[k] = false;
                }
                continue;
            }

            if(A.b.Minus(B.a).Magnitude() < GCODE_TOL) {
                // Tangent, so the offset moves already meet.
                start[(k + 1) % nk] = end[k];
                continue;
            }
            Vector corner = in[ia].b;
            if(GCodeOutsideCorner(GCodeTangent(in[ia], true),
                                  GCodeTangent(in[ib], false), d)) {
                // The tool goes around the corner.
                after[k].push_back(GCodeArc(A.b, B.a, corner, d > 0));
                continue;
            }
            // An inside corner; cut both where they cross, nearest the corner.
            Vector p1, p2;
            int ni = GCodeIntersect(A, B, &p1, &p2);
            if(ni == 0) {
                // They don't meet; a straight line will join them below.
                joined[k] = false;
                continue;
            }
            Vector p = p1;
            if(ni == 2 && p2.Minus(corner).Magnitude() < p1.Minus(corner).Magnitude()) {
                p = p2;
            }
            end[k] = p;
            start[(k + 1) % nk] = p;
        }

        // Cut each kept move to its joins. If that turned any around, leave
        // them out and work out the joins again.
        bool turned = false;
        for(int k = 0; k < nk; k++) {
            Move m = off[kept[k]];
            m.a = start[k];
            m.b = end[k];
            if(m.b.Minus(m.a).Magnitude() >= GCODE_TOL &&
               GCodeTurnedAround(in[kept[k]], m))
            {
                leftOut[kept[k]] = true;
                turned = true;
            }
        }
        if(turned && pass < n) continue;

        for(int k = 0; k < nk; k++) {
            if(!joined[k]) ok = false;
            Move m = off[kept[k]];
            m.a = start[k];
            m.b = end[k];
            if(m.b.Minus(m.a).Magnitude() >= GCODE_TOL) {
                if(GCodeTurnedAround(in[kept[k]], m)) {
                    ok = false;
                } else {
                    moves.push_back(m);
                }
            }
            for(const Move &j : after[k]) {
                moves.push_back(j);
            }
        }
        break;
    }

    // And join the moves up, end to start, around the loop.
    int nm = (int)moves.size();
    for(int i = 0; i < nm; i++) {
        Move &m = moves[i];
        out->push_back(m);
        Vector next = moves[(i + 1) % nm].a;
        double gap = m.b.Minus(next).Magnitude();
        if(gap >= GCODE_TOL) {
            out->push_back(GCodeLine(m.b, next));
            ok = false;
        } else if(gap > LENGTH_EPS) {
            moves[(i + 1) % nm].a = m.b;
        }
    }
    // The first move may have been snapped to the last one's end after it
    // was written out.
    if(nm > 0) (*out)[0].a = moves[0].a;
    return ok;
}

// Write the cutting move, with the tool already at its start.
void GCodeFileWriter::WriteMove(const Move &m) {
    std::string feed = Number(SS.gCode.feed);
    if(!m.arc) {
        fprintf(f, "G01 X%s Y%s F%s\r\n",
                Number(m.b.x).c_str(), Number(m.b.y).c_str(), feed.c_str());
    } else {
        // Counterclockwise seen from +z is G03, clockwise is G02; I and J
        // are the center relative to the start point.
        fprintf(f, "%s X%s Y%s I%s J%s F%s\r\n",
                m.ccw ? "G03" : "G02",
                Number(m.b.x).c_str(), Number(m.b.y).c_str(),
                Number(m.c.x - m.a.x).c_str(), Number(m.c.y - m.a.y).c_str(),
                feed.c_str());
    }
}

void GCodeFileWriter::FinishAndCloseFile() {
    // The arcs are in the XY plane.
    fprintf(f, "G17\r\n");
    fprintf(f, "%s\r\n", GCodeInInches() ? "G20" : "G21");

    // Break the paths into moves, and apply the cutter radius offset to the
    // closed ones. Open paths are cut along their centerline.
    double offset = SS.exportOffset / SS.exportScale;
    bool offsetOk = true;
    bool openNotOffset = false;
    std::vector<std::vector<Move>> toolPaths;
    for(const Path &path : paths) {
        std::vector<Move> moves;
        MovesFromPath(path, &moves);
        if(moves.empty()) continue;
        if(path.closed && fabs(offset) > LENGTH_EPS) {
            std::vector<Move> offsetMoves;
            if(!OffsetLoop(moves, offset, &offsetMoves)) offsetOk = false;
            moves = offsetMoves;
        } else if(!path.closed && fabs(offset) > LENGTH_EPS) {
            openNotOffset = true;
        }
        toolPaths.push_back(moves);
    }

    // Start at the clearance plane, wherever the tool was left.
    std::string safe = Number(SS.gCode.safeHeight);
    fprintf(f, "G00 Z%s\r\n", safe.c_str());

    for(int i = 0; i < SS.gCode.passes; i++) {
        double depth = (SS.gCode.depth / SS.gCode.passes)*(i+1);

        for(const std::vector<Move> &moves : toolPaths) {
            bool down = false;
            Vector at = {};
            for(const Move &m : moves) {
                if(!down || !m.a.Equals(at)) {
                    // Not continuing from the last move; so move up to the
                    // clearance plane if needed, over the start, and down.
                    if(down) {
                        fprintf(f, "G00 Z%s\r\n", safe.c_str());
                    }
                    fprintf(f, "G00 X%s Y%s\r\n",
                            Number(m.a.x).c_str(), Number(m.a.y).c_str());
                    fprintf(f, "G01 Z%s F%s\r\n",
                            Number(depth).c_str(), Number(SS.gCode.plungeFeed).c_str());
                    down = true;
                }
                WriteMove(m);
                at = m.b;
            }
            if(down) {
                // Move up to a clearance plane above the work.
                fprintf(f, "G00 Z%s\r\n", safe.c_str());
            }
        }
    }

    paths.clear();
    fclose(f);

    std::string warning;
    if(!offsetOk) {
        warning += _("The cutter radius offset is too large for some features of "
                     "the exported paths; the G code may cut into the part there, "
                     "or leave out a closed path that is smaller than the cutter.");
    }
    if(openNotOffset) {
        if(!warning.empty()) warning += "\n\n";
        warning += _("Some of the exported paths are not closed, so the cutter "
                     "radius offset was not applied to them; they are cut along "
                     "their centerline. A closed contour whose edges have "
                     "different styles is exported as open paths.");
    }
    if(!warning.empty()) {
        Message("%s", warning.c_str());
    }
}

} // namespace SolveSpace
