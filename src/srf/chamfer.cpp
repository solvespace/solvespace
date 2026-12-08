//-----------------------------------------------------------------------------
// Algorithm for adding fillets and chamfers to an existing NURBS shell
// To create these features, edges are split into 2 new edges joined by
// a new surface which can be flat (chamfer) or round (fillet).
// Old: surfA, edge, surfB
// New: surfA, edge1, surfC, edge2, surfB
//
// Copyright 2024 Paul H Kahler.
//-----------------------------------------------------------------------------
//
// DESIGN
// ======
//
// Scope
// -----
// - Edges are picked by SShell::GetEdgeModifier(). It returns 0 for no
//   change, r for a fillet of radius r, or -r for a chamfer whose edges sit
//   where the fillet of radius r would meet the faces. For now it picks
//   none, and Group::GenerateShellAndMesh() doesn't call ModifyEdges(),
//   until edges can be picked in the user interface.
// - Edges meeting at a vertex all have the same radius. Differing radii are
//   not supported.
// - Edges are pieces: a range of an exact curve with a trim on each of its
//   two faces (Booleans split curves, and may give each face its own
//   coincident copy). Curves that are only points (not exact) are not
//   handled, and won't be.
// - Corner patches (3 fillets at a vertex): a flat triangle for chamfers; for
//   fillets a triangle on the ball's sphere, made of three bands without any
//   collapsed edge (sphere_patch.cpp).
// - All new code goes in this file and sphere_patch.cpp, except general
//   curve tools such as SBezier reparameterization, which go in ratpoly.cpp.
//
// Facts about the shell that drive the design
// -------------------------------------------
// - SSurface::trim is an unordered list of STrimBy. Loops are not stored.
//   Corners are found by matching trim start/finish points within a surface.
// - Trim start/finish must exactly equal points in the curve's pts list
//   (SSurface::MakeTrimEdgesInto walks pts and switches on Equals()). So any
//   trim that gets clipped or extended needs a new SCurve whose end points
//   are the new trim end points: rebuild the SBezier, then MakePwlInto().
// - Every curve is used by two trims, one per surface, running in opposite
//   directions. Knowing one trim's direction gives the other's backwards
//   flag.
// - Face interior: per SSurface::EdgeNormalsWithinSurface(), for a trim
//   running from start to finish with tangent t, the interior of the face is
//   on the side of (t x surface normal).
// - A surface or curve can be evaluated outside [0,1], but ClosestPointTo,
//   the uv BSP and triangulation assume [0,1]. Never rely on parameters
//   outside that range in the finished shell.
//
// Geometry for one edge e between faces A and B
// ---------------------------------------------
// - The rolling ball. In the cross-section plane at a point of e, each face
//   is a line or a circle (GetFaceSection()). Both offset by r toward the
//   ball meet at its center; the contacts are where it touches each face
//   (SolveBallSection()). Convex edge: the ball is in the material, and the
//   fillet removes material. Concave: it is in the air, and the fillet adds
//   material.
// - The section is solved at the start of e and carried along it
//   (FollowEdge()): moved along a line, turned about an arc's axis, or offset
//   in the plane of a flat polynomial curve (Tiller and Hanson, exact at the
//   ends and approximate between; such an edge is first split into
//   POLY_PIECES pieces, each offset on its own). The section solved at the
//   end of e must agree. Carried this way: off[0] and off[1] (eA and eB, the contacts),
//   mid (where the tangents at the contacts cross) and spine (the center).
// - Fillet surface: 3 rows of control points, degn = 2
//     row 0 = eA, row 1 = mid (weights times w), row 2 = eB
//   w is the cosine of half the section's arc angle, cos(45) at a square
//   edge. Exact for line and arc edges. Chamfer surface: rows eA and eB
//   only, degn = 1. degm = degree of e. Color is the default gray, face = 0.
// - Orientation: at the middle of the surface, its normal must point along
//   roughly (nA + nB), for convex and concave edges alike. If not,
//   SSurface::Reverse().
// - Matching parameters: the rows share e's parameterization, so they line
//   up point for point. When the ends move, all of them are extended or
//   shrunk to the same new range [t0, t1] using
//       SBezier::Reparameterized(t0, t1)   (new, in ratpoly.cpp)
//   which works for lines, arcs and cubics, in homogeneous form for
//   rational curves. It refuses to extend an arc to 180 degrees or more.
//   The surface uses the combined range covering both ends' cut points.
//   Each new trim curve is built separately over its own range, ending
//   exactly at its cut points. Trims work in xyz, so trim curves don't need
//   to share the surface's parameters.
//
// Vertices
// --------
// At each end of an edge, its neighbor in each face is found (a Piece), and
// the vertex is classified by which neighbors are also modified. Offsets
// meet within the neighbors at a convex corner of a face, so the neighbors
// get shortened; at a reflex corner (over 180 degrees inside the face) they
// meet past the vertex, so the neighbors get extended.
//
// Vertex cases:
// 1. END_FACE: neither neighbor is modified. f (between A and end face C)
//    and g (between B and C) are re-cut where eA and eB meet them. The end
//    curve, where the fillet meets C, is:
//      C perpendicular to e:  a cross-section of the fillet
//      C a plane at an angle: (straight edges) the cross-section projected
//                             along the edge onto C, an ellipse arc
//      otherwise:             marched from one cut to the other. Kept as
//                             points, not exact.
// 2. TANGENT: the neighbor is tangent to e and also modified (rounded
//    rectangle, or a circle split into arcs). Test for tangency first;
//    intersecting tangent curves is unreliable. The offset curves already
//    share an end point, so there is nothing to clip. Joins that are tangent
//    only to within the test (font outlines) are snapped together.
// 3. MITER: two modified edges e and f sharing face S meet at a corner (two
//    top edges of the cube). Their offsets in S meet at the miter's start;
//    the third edge g, between their other faces, is where it ends. The miter
//    is not a parameter line of either fillet surface, so each surface is
//    built a bit longer and trimmed by it. With unequal angles the miter
//    runs from the corner in S until it reaches one fillet's contact with
//    its other face, at X. Past X the other fillet cuts into that face, down
//    to g. So one fillet ends in two pieces (miter, face cut), the other in
//    one (miter), and only the first re-cuts g. With straight edges and flat
//    faces both pieces are exact conics, at convex and reflex corners alike,
//    see ExactMiterEnd(). Otherwise they are marched, see TraceMiterEnd():
//    at convex corners, and at reflex corners when both cross-sections are
//    equal.
// 4. CORNER: three modified edges (cube corner). Not miters: in each of its
//    two faces, e's offset crosses the neighbor's offset, and e's fillet ends
//    at the cross-section through those two points. The three cross-sections
//    bound the corner patch: a sphere triangle centered where the three
//    spines meet, or a flat triangle for chamfers. The chamfer triangle is
//    FromPlane, trimmed by the three end curves, facing the same way as the
//    chamfers. The sphere triangle is split at its incenter into three
//    bands, see sphere_patch.cpp.
//    A mixed corner (fillets only): one edge concave and two convex, as at
//    an L block's inside corner, or the reverse. The two wrap around the
//    odd one's fillet: each ends at the cross-section through its cut on
//    the odd one's face, which contains the odd fillet's straight spine,
//    and the patch is that cross-section turned about the spine to the
//    other's, a piece of a torus. It also adds an arc to the face the two
//    share. See MakeTorusCorner().
// Also JOIN, where a split polynomial edge's pieces meet: handled like a
// tangent end, with the cross-section there as the shared end curve.
// And NOTCH, a sharp reflex corner (as in text) where the two offsets never
// meet, even extended, and g is straight: both fillets end at the vertex,
// their cross-sections in planes through g, and the gap behind the vertex
// is closed by turning one about g to the other, a horn torus (a cone for
// chamfers) with its point where the fillets touch g. g is cut there. See
// MakeNotchCorner().
//
// Steps in ModifyEdges()
// ----------------------
// Compute everything first and change the shell only at the end, so a
// failure leaves the shell untouched. An edge that can't be done is left
// out, and the others are set up again without it (its neighbors may then
// end on faces instead), so one bad corner doesn't stop the rest. Never hold
// pointers into curve or surface across an AddAndAssignId(): the lists can
// reallocate.
// 1. Collect: loop over the original curve.n only. Store an EdgeMod by value
//    for each piece of each curve GetEdgeModifier() picks.
// 2. Sections: the rolling ball along each edge, SetUpSections().
// 3. Ends: SetUpEnd() finds the neighbors at each end, classifies the
//    vertex and finds the cut points. FindPartnerEnd() pairs TANGENT and
//    MITER ends with the neighbor's matching end. ExactMiterEnd() or
//    TraceMiterEnd() builds the miter pieces, and PairTracedMiter() makes
//    the two sides of each miter agree.
// 4. Build: re-cut neighbors (Recut), end curves, the clipped offset curves,
//    the fillet surfaces and the corner patches (Corner).
// 5. Commit: add the new surfaces and curves. Rewrite trims:
//      A: trim on e -> trim on eA; neighbors -> their re-cut copies
//      B: same with eB
//      C (end faces): add the end curve, use re-cut neighbors
//      fillet surface: eA, eB, and at each end its end curve or miter pieces
//    Remove the curves no trim uses any more.
//
// Data structures (plain structs)
// -------------------------------
// Piece: an edge piece. EdgeMod: one edge to modify, indexed by side s ([0]
// face A, [1] face B) and end k ([0] at e.Start(), [1] at e.Finish()).
// Corner: three edges meeting at a corner. Recut: an unmodified neighbor
// that gets shortened or extended. See their definitions below.
//
// Limits
// ------
// Not handled, by decision: curves that are only points (not exact);
// differing radii at a vertex; convex and concave edges meeting at a
// vertex, except at a mixed corner of three fillets (case 4).
// Not handled yet: arcs crossing in different planes; a face that is
// neither a line nor a circle in the cross-section (such as the side wall of
// an extruded Bezier); fillets that would need approximated surfaces (pipes
// around curved spines); miters at reflex corners with curved faces and
// unequal cross-sections; sharp notches (NOTCH) where g isn't straight or
// the cross-sections differ. Not checked: that a notch's patch, which
// reaches r behind the vertex, fits in the face. Edges that can't be done
// are left out and the rest are filleted.
//
//-----------------------------------------------------------------------------
#include "solvespace.h"

namespace SolveSpace {

// Vertex cases, see the plan above.
static const int END_FACE = 1;  // case 1: neighbors not modified, end face C
static const int TANGENT  = 2;  // case 2: tangent chain of modified edges
static const int MITER    = 3;  // case 3: two modified edges meet at a corner
static const int CORNER   = 4;  // case 4: three modified edges at a corner
static const int JOIN     = 5;  // a split inside one curved edge
static const int NOTCH    = 6;  // a sharp reflex corner, closed by a turned
                                // cross-section (see MakeNotchCorner())

// Flat quadratic and cubic edges are split into this many pieces, each
// offset on its own: the offset is exact only at a piece's ends.
static const int POLY_PIECES = 2;

// An edge piece: the range of a curve between two vertices, covered by one
// trim on each of the curve's two faces. Booleans split curves, so one curve
// can have several pieces (and run on past them); an unsplit curve is one
// piece. Booleans can also give the two faces separate, coincident copies of
// the curve, so each trim has its own.
struct Piece {
    hSCurve   hc[2];          // the curve each trim is on
    hSSurface face[2];        // the curve's surfA and surfB
    int       trim[2];        // index of the piece's trim in each
    Vector    start, finish;  // ends, in the curve's direction
    SBezier   b;              // the piece's exact geometry
};

// One edge to modify. Stored by value: no pointers into the shell's lists,
// which can reallocate when things are added.
// Index s is the side: [0] is face A (the curve's surfA), [1] is face B.
// Index k is the end:  [0] at e.Start(), [1] at e.Finish().
struct EdgeMod {
    hSCurve   origCurve[2];   // [s] the curve its trim on face[s] uses
    double    r;
    bool      chamfer;
    // The rolling ball, from SetUpSections(). Every cross-section of the
    // fillet is an arc of the ball from off[0] to off[1], with its middle
    // control point on mid and that point's weight w.
    bool      convex;         // ball in the material (rounding), not the air
    SBezier   spine;          // the ball's center
    SBezier   mid;            // where the tangents at the contacts cross
    double    w;              // cos(half the arc angle); cos(45) when square
    SBezier   e;              // the original edge (the piece)
    hSSurface face[2];        // [s]
    int       trim[2];        // [s] index of the edge's trim in face[s]
    SBezier   off[2];         // [s] offset curves eA, eB: where the ball
                              //     touches face[s]
    Vector    vtx[2];         // [k] original vertex
    Piece     nb[2][2];       // [s][k] neighbor piece in face[s] at vtx[k]
    int       nbTrim[2][2];   // [s][k] its trim's index in face[s]
    int       kind[2];        // [k] END_FACE, TANGENT, MITER, CORNER, JOIN or NOTCH
    int       modSide[2];     // [k] TANGENT, MITER: side of the modified neighbor
    hSSurface sC[2];          // [k] END_FACE: end face C. CORNER, NOTCH: the
                              //     corner patch, or 0 if there is none yet
    Vector    cut[2][2];      // [s][k] where off[s] ends
    Vector    endMid[2];      // [k] END_FACE: the end curve's middle control
                              //     point, on the end face
    std::vector<Vector> endPts[2]; // [k] END_FACE on a curved face: the end
                              //     curve as points (not exact)
    // MITER: the end is one or two pieces, in order from cut[0][k] to
    // cut[1][k]: the miter shared with the partner fillet, and maybe a piece
    // where this fillet cuts into the partner's other face. Exact conics
    // (pieceCurve) for straight edges between flat faces, otherwise traced
    // as points (piecePts).
    int       nPiece[2];      // [k]
    std::vector<Vector> piecePts[2][2]; // [k][piece]
    bool      pieceOnFace[2][2]; // [k][piece] on the face, not the partner
    hSSurface pieceFace[2];   // [k] that face
    Vector    xPt[2];         // [k] where the miter meets the face piece, or
                              //     g if there is none
    hSCurve   hPiece[2][2];   // [k][piece]
    bool      pieceExact[2];  // [k] the pieces are exact (pieceCurve), not
                              //     traced (piecePts)
    SBezier   pieceCurve[2][2]; // [k][piece]
    bool      cutsG[2];       // [k] MITER: this fillet ends on g and re-cuts it
    double    tSrf[2];        // [k] ends of the fillet surface, as params on e
    int       partner[2], partnerEnd[2]; // [k] TANGENT, MITER, JOIN: the neighbor's
                              //     EdgeMod
    int       join[2];        // [k] the EdgeMod of the next piece of the same
                              //     edge (POLY_PIECES), or -1
    // Geometry built before the shell is changed
    SBezier   newOff[2], endC[2];
    SSurface  fillet;
    // Handles assigned when the shell is changed
    hSCurve   hNew[2], hEndC[2];
    hSSurface hFillet;
};

// Three fillets or chamfers meeting at a corner (case 4). Chamfers are
// closed by a flat triangle; fillets by three bands on the ball's sphere
// (sphere_patch.cpp), which meet along arcs from each corner to the
// triangle's incenter.
struct Corner {
    Vector    vtx;
    int       n;
    int       mod[3], end[3]; // the EdgeMod ends that meet here
    bool      sphere;
    Vector    p[3];           // the triangle's corners
    int       side[3];        // [member] the patch its end curve borders
    Vector    t;              // sphere: the incenter
    SSurface  patch[3];       // chamfer, torus: patch[0]; sphere: band per side
    SBezier   arc[3];         // sphere: arc[i] from p[i] to t
    hSSurface h[3];
    hSCurve   hArc[3];
    // Torus (a mixed corner): the arc the patch adds to the face shared by
    // the two fillets that wrap around, between their cuts there.
    bool      torus;
    hSSurface topFace;
    Vector    top[2];
    SBezier   topArc;
    hSCurve   hTopArc;
};

// A neighbor piece that gets shortened (or extended) at one or both ends.
struct Recut {
    Piece     pc;
    Vector    start, finish;  // new ends, in the curve's direction
    SBezier   b;
    hSCurve   newh;
    int       mod;            // an EdgeMod that cuts it, to blame on failure
};

// The edge modifier for curve sc: 0 for no change, r for a fillet of radius
// r, or -r for a chamfer whose edges sit where the fillet of radius r would
// meet the faces. Edges will be picked in the user interface; until then,
// none.
double SShell::GetEdgeModifier(SCurve &) {
    return 0.0;
}

static bool SubCurve(const SBezier &b, Vector p0, Vector p1, SBezier *out);

// The piece that trim ti of surface hs covers. On the curve's other face,
// the matching trim runs between the same two points the other way, on the
// same curve or a coincident copy of it. False if a curve isn't exact, or
// there isn't exactly one such trim.
static bool GetPiece(SShell *sh, hSSurface hs, int ti, Piece *pc) {
    STrimBy *stb = &sh->surface.FindById(hs)->trim[ti];
    SCurve *sc = sh->curve.FindById(stb->curve);
    if(!sc->isExact) return false;
    pc->face[0] = sc->surfA;
    pc->face[1] = sc->surfB;
    pc->start   = stb->backwards ? stb->finish : stb->start;
    pc->finish  = stb->backwards ? stb->start  : stb->finish;
    if(pc->start.Equals(sc->exact.Start()) && pc->finish.Equals(sc->exact.Finish())) {
        pc->b = sc->exact;
    } else if(!SubCurve(sc->exact, pc->start, pc->finish, &pc->b)) {
        return false;
    }
    Vector mid = pc->b.PointAt(0.5);
    for(int i = 0; i < 2; i++) {
        if(pc->face[i].v == hs.v) {
            pc->trim[i] = ti;
            pc->hc[i]   = sc->h;
            continue;
        }
        SSurface *f = sh->surface.FindByIdNoOops(pc->face[i]);
        if(f == NULL) return false;
        pc->trim[i] = -1;
        for(int j = 0; j < f->trim.n; j++) {
            STrimBy *t = &f->trim[j];
            if(!t->start.Equals(stb->finish) || !t->finish.Equals(stb->start)) continue;
            // The copy names this face, but its other surface may be a
            // coincident one from the other Boolean operand.
            SCurve *c2 = sh->curve.FindById(t->curve);
            bool onFace = (c2->surfA.v == f->h.v || c2->surfB.v == f->h.v);
            if(!c2->isExact || !onFace) continue;
            double tm;
            c2->exact.ClosestPointTo(mid, &tm, /*mustConverge=*/false);
            if(!c2->exact.PointAt(tm).Equals(mid)) continue;
            if(pc->trim[i] >= 0) return false;
            pc->trim[i] = j;
            pc->hc[i]   = c2->h;
        }
        if(pc->trim[i] < 0) return false;
    }
    return true;
}

static hSSurface OtherFace(const Piece &pc, hSSurface hs) {
    return (pc.face[0].v == hs.v) ? pc.face[1] : pc.face[0];
}

static bool SurfaceIsPlane(SSurface *s, Vector *n, double *d) {
    if(s->degm != 1 || s->degn != 1) return false;
    *n = s->NormalAt(0.5, 0.5).WithMagnitude(1.0);
    *d = n->Dot(s->ctrl[0][0]);
    return s->CoincidentWithPlane(*n, *d);
}

static Vector SurfaceNormalNear(SSurface *s, Vector p) {
    Point2d uv;
    s->ClosestPointTo(p, &uv, /*mustConverge=*/false);
    return s->NormalAt(uv).WithMagnitude(1.0);
}

// Unit vector at e(t), within surface s and perpendicular to e, pointing into
// the face. backwards is the flag of e's trim on s. Per
// SSurface::EdgeNormalsWithinSurface() the interior is on the side of
// (trim direction x surface normal).
static Vector InwardAt(SSurface *s, const SBezier &e, bool backwards, double t) {
    Vector tan = e.TangentAt(t);
    if(backwards) tan = tan.ScaledBy(-1.0);
    Vector n = SurfaceNormalNear(s, e.PointAt(t));
    return tan.Cross(n).WithMagnitude(1.0);
}

// Parameter of point p, which lies on (or on the extension of) curve b.
static double ParamOn(const SBezier &b, Vector p) {
    if(b.deg == 1) {
        Vector d = b.ctrl[1].Minus(b.ctrl[0]);
        return (p.Minus(b.ctrl[0])).Dot(d) / d.MagSquared();
    }
    double t;
    b.ClosestPointTo(p, &t, /*mustConverge=*/false);
    return t;
}

// True if the end of neighbor curve b at vertex v can move to p, which is on
// b or its extension: shortening b (a convex corner of the face) or
// lengthening it past v (a reflex corner), but not past b's other end.
static bool CanMoveEnd(const SBezier &b, Vector v, Vector p) {
    double t = ParamOn(b, p);
    if(!b.PointAt(t).Equals(p)) return false;
    if(b.Start().Equals(v))  return t < 1 - LENGTH_EPS;
    if(b.Finish().Equals(v)) return t > LENGTH_EPS;
    return false;
}

// True if p, on curve b or its extension, lies past b's end at vertex v.
static bool ExtendsPast(const SBezier &b, Vector v, Vector p) {
    double t = ParamOn(b, p);
    if(b.Start().Equals(v))  return t < -LENGTH_EPS;
    if(b.Finish().Equals(v)) return t > 1 + LENGTH_EPS;
    return false;
}

// The circle that arc b lies on: center, radius and unit normal. False if b
// is not a circular arc.
static bool ArcCircle(const SBezier &b, Vector *center, double *rad, Vector *n) {
    if(b.deg != 2) return false;
    *n = (b.ctrl[1].Minus(b.ctrl[0])).Cross(b.ctrl[2].Minus(b.ctrl[1]));
    if(n->Magnitude() < LENGTH_EPS) return false;
    *n = n->WithMagnitude(1.0);
    // IsCircle() looks only at the control points. A circular arc's middle
    // weight (relative to its equal end weights) is the cosine of the angle
    // between the first leg and the chord.
    if(fabs(b.weight[0] - b.weight[2]) > 1e-9) return false;
    Vector leg   = (b.ctrl[1].Minus(b.ctrl[0])).WithMagnitude(1.0),
           chord = (b.ctrl[2].Minus(b.ctrl[0])).WithMagnitude(1.0);
    if(fabs(b.weight[1] / b.weight[0] - leg.Dot(chord)) > 1e-6) return false;
    return b.IsCircle(*n, center, rad);
}

// True if b is a polynomial (not rational) quadratic or cubic, flat, with
// the unit normal of its plane in n.
static bool FlatPolyCurve(const SBezier &b, Vector *n) {
    if(b.deg < 2) return false;
    for(int i = 1; i <= b.deg; i++) {
        if(fabs(b.weight[i] - b.weight[0]) > 1e-9) return false;
    }
    Vector best = Vector::From(0, 0, 0);
    for(int i = 1; i <= b.deg; i++) {
        for(int j = i + 1; j <= b.deg; j++) {
            Vector c = (b.ctrl[i].Minus(b.ctrl[0])).Cross(b.ctrl[j].Minus(b.ctrl[0]));
            if(c.Magnitude() > best.Magnitude()) best = c;
        }
    }
    if(best.Magnitude() < LENGTH_EPS) return false;
    *n = best.WithMagnitude(1.0);
    for(int i = 1; i <= b.deg; i++) {
        if(fabs((b.ctrl[i].Minus(b.ctrl[0])).Dot(*n)) > LENGTH_EPS) return false;
    }
    return true;
}

// Flat polynomial curve b offset in its plane (normal n) by distance a,
// toward n x tangent: each leg of the control polygon moves by a, square to
// itself; the end points move with their legs, and the inner control points
// go where neighboring moved legs cross (Tiller and Hanson). Exact at both
// ends, in position and direction; approximate between. False if a leg is
// degenerate or the offset folds back (a larger than the curvature allows).
static bool OffsetInPlane(const SBezier &b, Vector n, double a, SBezier *out) {
    *out = b;
    if(fabs(a) < LENGTH_EPS) return true;
    Vector ln[3], dir[3];
    for(int i = 0; i < b.deg; i++) {
        dir[i] = b.ctrl[i + 1].Minus(b.ctrl[i]);
        if(dir[i].Magnitude() < LENGTH_EPS) return false;
        ln[i] = n.Cross(dir[i]).WithMagnitude(1.0);
    }
    out->ctrl[0]     = b.ctrl[0].Plus(ln[0].ScaledBy(a));
    out->ctrl[b.deg] = b.ctrl[b.deg].Plus(ln[b.deg - 1].ScaledBy(a));
    for(int j = 1; j < b.deg; j++) {
        Vector p0 = b.ctrl[j - 1].Plus(ln[j - 1].ScaledBy(a)),
               p1 = b.ctrl[j].Plus(ln[j].ScaledBy(a));
        if((dir[j - 1].Cross(dir[j])).Magnitude() < 1e-9 * dir[j].MagSquared()) {
            out->ctrl[j] = p1;
        } else {
            out->ctrl[j] = Vector::AtIntersectionOfLines(p0, p0.Plus(dir[j - 1]),
                                                         p1, p1.Plus(dir[j]),
                                                         NULL, NULL, NULL);
        }
    }
    for(int i = 0; i < b.deg; i++) {
        if((out->ctrl[i + 1].Minus(out->ctrl[i])).Dot(dir[i]) <= 0) return false;
    }
    return true;
}

// Where the line through l0 and l1 meets a circle. A line crossing the
// circle's plane meets it at most once; a line in the plane can meet it
// twice, and then we take the point nearest to near.
static bool LineMeetsCircle(Vector l0, Vector l1, Vector center, double rad,
                            Vector n, Vector near, Vector *p)
{
    Vector dir = l1.Minus(l0);
    double dn = dir.Dot(n);
    if(fabs(dn) > LENGTH_EPS * dir.Magnitude()) {
        double t = (center.Minus(l0)).Dot(n) / dn;
        *p = l0.Plus(dir.ScaledBy(t));
        return fabs((p->Minus(center)).Magnitude() - rad) < LENGTH_EPS;
    }
    if(fabs((l0.Minus(center)).Dot(n)) > LENGTH_EPS) return false;

    Vector m = l0.Minus(center);
    double a = dir.Dot(dir), b = 2*m.Dot(dir), c = m.Dot(m) - rad*rad;
    double disc = b*b - 4*a*c;
    if(disc < -LENGTH_EPS) return false;
    double sq = sqrt(max(0.0, disc));
    Vector p1 = l0.Plus(dir.ScaledBy((-b + sq) / (2*a))),
           p2 = l0.Plus(dir.ScaledBy((-b - sq) / (2*a)));
    *p = ((p1.Minus(near)).Magnitude() < (p2.Minus(near)).Magnitude()) ? p1 : p2;
    return true;
}

// Where two circles in one plane (normal n) meet; of the two points, the one
// nearest to near.
static bool CircleMeetsCircle(Vector c1, double r1, Vector c2, double r2,
                              Vector n, Vector near, Vector *p)
{
    Vector dc = c2.Minus(c1);
    double d = dc.Magnitude();
    if(d < LENGTH_EPS) return false;
    if(d > r1 + r2 + LENGTH_EPS || d < fabs(r1 - r2) - LENGTH_EPS) return false;
    double a = (r1*r1 - r2*r2 + d*d) / (2*d),
           h = sqrt(max(0.0, r1*r1 - a*a));
    Vector u  = dc.ScaledBy(1.0 / d),
           v  = n.Cross(u).WithMagnitude(1.0),
           m  = c1.Plus(u.ScaledBy(a)),
           p1 = m.Plus(v.ScaledBy(h)),
           p2 = m.Minus(v.ScaledBy(h));
    *p = ((p1.Minus(near)).Magnitude() < (p2.Minus(near)).Magnitude()) ? p1 : p2;
    return true;
}

// Where the line through l0 and l1 meets flat curve c (plane normal n),
// extended past its ends if needed. A line crossing the plane meets
// it at one point; a line in the plane is solved along the curve, and of
// several points the one nearest to near is taken.
static bool LineMeetsFlatCurve(Vector l0, Vector l1, const SBezier &c, Vector n,
                               Vector near, Vector *p)
{
    Vector dir = l1.Minus(l0);
    double dn = dir.Dot(n);
    if(fabs(dn) > LENGTH_EPS * dir.Magnitude()) {
        double t = (c.Start().Minus(l0)).Dot(n) / dn;
        *p = l0.Plus(dir.ScaledBy(t));
        double tc;
        c.ClosestPointTo(*p, &tc, /*mustConverge=*/false);
        return (c.PointAt(tc).Minus(*p)).Magnitude() < LENGTH_EPS;
    }
    if(fabs((c.Start().Minus(l0)).Dot(n)) > LENGTH_EPS) return false;
    // In the plane: where the curve crosses the line.
    Vector ln = n.Cross(dir).WithMagnitude(1.0);
    const int N = 800;
    double t0 = -1.5, t1 = 2.5, prevT = t0;
    double prevG = (c.PointAt(t0).Minus(l0)).Dot(ln);
    bool found = false;
    for(int i = 1; i <= N; i++) {
        double t = t0 + (t1 - t0) * i / N,
               g = (c.PointAt(t).Minus(l0)).Dot(ln);
        if((g > 0) != (prevG > 0)) {
            double lo = prevT, hi = t, glo = prevG;
            for(int it = 0; it < 60; it++) {
                double m = (lo + hi) / 2, gm = (c.PointAt(m).Minus(l0)).Dot(ln);
                if((gm > 0) == (glo > 0)) { lo = m; glo = gm; } else { hi = m; }
            }
            Vector q = c.PointAt((lo + hi) / 2);
            if(!found || (q.Minus(near)).Magnitude() < (p->Minus(near)).Magnitude()) {
                *p = q;
                found = true;
            }
        }
        prevT = t;
        prevG = g;
    }
    return found;
}

// Where two curves in one plane (normal n) meet, extended past their ends
// if needed: along a, the side of b it is on changes. Of several
// points, the one nearest to near.
static bool FlatCurvesMeet(const SBezier &a, const SBezier &b, Vector n,
                           Vector near, Vector *p)
{
    // Far past the ends too: at a sharp reflex corner the offsets cross well
    // behind the vertex.
    const int N = 1800;
    double t0 = -4.0, t1 = 5.0;
    // Which side of b the point a(t) is on, and how far from b it is.
    double prevT = t0, prevG = 0, dist;
    bool found = false;
    for(int i = 0; i <= N; i++) {
        double t = t0 + (t1 - t0) * i / N, tb;
        Vector pa = a.PointAt(t);
        b.ClosestPointTo(pa, &tb, /*mustConverge=*/false);
        Vector q = b.PointAt(tb);
        double g = (pa.Minus(q)).Dot(n.Cross(b.TangentAt(tb)));
        if(i > 0 && (g > 0) != (prevG > 0)) {
            double lo = prevT, hi = t, glo = prevG;
            for(int it = 0; it < 60; it++) {
                double m = (lo + hi) / 2, tm;
                Vector pm = a.PointAt(m);
                b.ClosestPointTo(pm, &tm, /*mustConverge=*/false);
                double gm = (pm.Minus(b.PointAt(tm))).Dot(n.Cross(b.TangentAt(tm)));
                if((gm > 0) == (glo > 0)) { lo = m; glo = gm; } else { hi = m; }
            }
            Vector pr = a.PointAt((lo + hi) / 2);
            double tr;
            b.ClosestPointTo(pr, &tr, /*mustConverge=*/false);
            dist = (b.PointAt(tr).Minus(pr)).Magnitude();
            // A real crossing, not a jump of the closest point.
            if(dist < LENGTH_EPS &&
               (!found || (pr.Minus(near)).Magnitude() < (p->Minus(near)).Magnitude()))
            {
                *p = pr;
                found = true;
            }
        }
        prevT = t;
        prevG = g;
    }
    return found;
}

// Where two curves, extended if needed, meet; of several points, the one
// nearest to near (the vertex). Lines, a line with an arc, and two arcs in
// one plane.
static bool IntersectCarriers(const SBezier &a, const SBezier &b, Vector near,
                              Vector *p)
{
    if(a.deg == 1 && b.deg == 1) {
        Vector da = a.ctrl[1].Minus(a.ctrl[0]),
               db = b.ctrl[1].Minus(b.ctrl[0]);
        if((da.Cross(db)).Magnitude() < LENGTH_EPS * da.Magnitude()) return false;
        bool skew;
        *p = Vector::AtIntersectionOfLines(a.ctrl[0], a.ctrl[1],
                                           b.ctrl[0], b.ctrl[1], &skew);
        return !skew;
    }
    if(a.deg != 1 && b.deg != 1) {
        Vector ca, na, cb, nb;
        double ra, rb;
        bool arcA = ArcCircle(a, &ca, &ra, &na),
             arcB = ArcCircle(b, &cb, &rb, &nb);
        if(!arcA && !FlatPolyCurve(a, &na)) return false;
        if(!arcB && !FlatPolyCurve(b, &nb)) return false;
        if((na.Cross(nb)).Magnitude() > 1e-6 ||
           fabs((b.Start().Minus(a.Start())).Dot(na)) > LENGTH_EPS)
        {
            dbp("fillet: curves not in one plane, not supported yet");
            return false;
        }
        if(arcA && arcB) return CircleMeetsCircle(ca, ra, cb, rb, na, near, p);
        return FlatCurvesMeet(a, b, na, near, p);
    }
    const SBezier *line = (a.deg == 1) ? &a : &b,
                  *arc  = (a.deg == 1) ? &b : &a;
    Vector center, n;
    double rad;
    if(line->deg == 1 && FlatPolyCurve(*arc, &n)) {
        return LineMeetsFlatCurve(line->ctrl[0], line->ctrl[1], *arc, n, near, p);
    }
    if(!ArcCircle(*arc, &center, &rad, &n)) return false;
    return LineMeetsCircle(line->ctrl[0], line->ctrl[1], center, rad, n, near, p);
}

// How a face looks in the cross-section plane through an edge point (the
// plane perpendicular to the edge). Two kinds so far:
//   line:   a straight line of the face runs away from the edge, with the
//           same normal along it: a plane, a cylinder cut across its axis
//           (an arc edge on a cylinder wall), or a cone through its axis (an
//           arc edge on a revolved part)
//   circle: a cylinder whose axis runs along the edge
struct FaceSection {
    bool    isCircle;
    Vector  p;          // the edge point
    Vector  dir;        // unit direction into the face, away from the edge
    Vector  n;          // outward unit normal at p
    Vector  center;     // circle: center, in the cross-section plane
    double  rad;        // circle: radius
};

static bool GetFaceSection(SSurface *s, const SBezier &e, bool backwards,
                           double t, FaceSection *fs)
{
    fs->p   = e.PointAt(t);
    fs->dir = InwardAt(s, e, backwards, t);
    fs->n   = SurfaceNormalNear(s, fs->p);
    Vector tan = e.TangentAt(t).WithMagnitude(1.0);

    Vector pn;
    double pd;
    if(SurfaceIsPlane(s, &pn, &pd)) {
        fs->isCircle = false;
        return true;
    }
    Vector axis, center, st, fi;
    double rad;
    if(s->IsCylinder(&axis, &center, &rad, &st, &fi)) {
        axis = axis.WithMagnitude(1.0);
        if(fabs(fabs(axis.Dot(tan)) - 1.0) < 1e-6) {
            fs->isCircle = true;
            fs->center   = center.Plus(axis.ScaledBy((fs->p.Minus(center)).Dot(axis)));
            fs->rad      = rad;
            return true;
        }
        if(fabs(fabs(axis.Dot(fs->dir)) - 1.0) < 1e-6) {
            fs->isCircle = false;
            return true;
        }
    }
    // A face with a straight line running away from the edge, with the same
    // normal all along it (a cone, for an arc edge on a revolved part): in
    // the cross-section that is a line. A surface of degree 1 in u or v is
    // straight in that direction.
    Point2d uv;
    s->ClosestPointTo(fs->p, &uv, /*mustConverge=*/false);
    for(int i = 0; i < 2; i++) {
        if((i == 0) ? (s->degm != 1) : (s->degn != 1)) continue;
        Vector a = (i == 0) ? s->PointAt(0, uv.y) : s->PointAt(uv.x, 0),
               b = (i == 0) ? s->PointAt(1, uv.y) : s->PointAt(uv.x, 1);
        Vector ruling = (b.Minus(a)).WithMagnitude(1.0);
        if(fabs(fabs(ruling.Dot(fs->dir)) - 1.0) > 1e-6) continue;
        // Normals inside the line, since a cone's apex has none.
        Vector na = (i == 0) ? s->NormalAt(0.25, uv.y) : s->NormalAt(uv.x, 0.25),
               nb = (i == 0) ? s->NormalAt(0.75, uv.y) : s->NormalAt(uv.x, 0.75);
        if(!na.WithMagnitude(1.0).Equals(nb.WithMagnitude(1.0), 1e-6)) continue;
        fs->isCircle = false;
        return true;
    }
    return false;
}

// The ball in the cross-section at e(t): its center, where it touches each
// face, where the tangents at those points cross, and the weight for the arc
// between them.
struct BallSection {
    bool    convex;
    Vector  c;
    Vector  contact[2];
    Vector  mid;
    double  w;
};

static bool SolveBallSection(SShell *sh, EdgeMod *em, double t, BallSection *bs) {
    FaceSection fs[2];
    for(int s = 0; s < 2; s++) {
        SSurface *srf = sh->surface.FindById(em->face[s]);
        if(!GetFaceSection(srf, em->e, srf->trim[em->trim[s]].backwards, t, &fs[s])) {
            dbp("fillet: face type not supported yet");
            return false;
        }
    }
    // Convex edge: the ball is in the material, inside both faces. Concave:
    // it is in the air, outside both.
    bool convex = fs[0].dir.Dot(fs[1].n) < 0;
    bs->convex = convex;
    double sg = convex ? -1.0 : 1.0;
    Vector p = fs[0].p,
           tan = em->e.TangentAt(t).WithMagnitude(1.0);
    double r = em->r;

    // Each face offset by r toward the ball; the center is where they meet.
    if(fs[0].isCircle && fs[1].isCircle) {
        double or0 = ((p.Plus(fs[0].n.ScaledBy(sg*r))).Minus(fs[0].center)).Magnitude(),
               or1 = ((p.Plus(fs[1].n.ScaledBy(sg*r))).Minus(fs[1].center)).Magnitude();
        if(!CircleMeetsCircle(fs[0].center, or0, fs[1].center, or1, tan, p, &bs->c)) {
            dbp("fillet: radius too big for this edge");
            return false;
        }
    } else if(!fs[0].isCircle && !fs[1].isCircle) {
        Vector a0 = p.Plus(fs[0].n.ScaledBy(sg*r)),
               b0 = p.Plus(fs[1].n.ScaledBy(sg*r));
        if((fs[0].dir.Cross(fs[1].dir)).Magnitude() < 1e-6) {
            dbp("fillet: faces are nearly flat or folded back");
            return false;
        }
        bool skew;
        bs->c = Vector::AtIntersectionOfLines(a0, a0.Plus(fs[0].dir),
                                              b0, b0.Plus(fs[1].dir), &skew);
        if(skew) return false;
    } else {
        int li = fs[0].isCircle ? 1 : 0, ci = 1 - li;
        Vector l0 = p.Plus(fs[li].n.ScaledBy(sg*r));
        double orad = ((p.Plus(fs[ci].n.ScaledBy(sg*r))).Minus(fs[ci].center)).Magnitude();
        if(!LineMeetsCircle(l0, l0.Plus(fs[li].dir), fs[ci].center, orad, tan,
                            p, &bs->c))
        {
            dbp("fillet: radius too big for this edge");
            return false;
        }
    }

    // Where the ball touches each face, and the tangents there.
    Vector td[2];
    for(int s = 0; s < 2; s++) {
        if(fs[s].isCircle) {
            Vector rc = bs->c.Minus(fs[s].center);
            bs->contact[s] = fs[s].center.Plus(rc.WithMagnitude(fs[s].rad));
        } else {
            bs->contact[s] = bs->c.Minus(fs[s].n.ScaledBy(sg*r));
        }
        td[s] = tan.Cross(bs->c.Minus(bs->contact[s]));
    }
    bool skew;
    bs->mid = Vector::AtIntersectionOfLines(bs->contact[0], bs->contact[0].Plus(td[0]),
                                            bs->contact[1], bs->contact[1].Plus(td[1]),
                                            &skew);
    if(skew) return false;
    Vector r0 = (bs->contact[0].Minus(bs->c)).WithMagnitude(1.0),
           r1 = (bs->contact[1].Minus(bs->c)).WithMagnitude(1.0);
    double theta = acos(max(-1.0, min(1.0, r0.Dot(r1))));
    bs->w = cos(theta / 2);
    return true;
}

// The curve that point q, in the cross-section at e(0), traces when carried
// along e the way every section point is: a translate of e for a line, a
// concentric arc about the same axis for an arc, or for a flat polynomial
// curve the same offset in its plane (approximated, OffsetInPlane()) and
// along its plane's normal.
static bool FollowEdge(const SBezier &e, Vector q, SBezier *out) {
    if(e.deg == 1) {
        *out = e.TransformedBy(q.Minus(e.Start()), Quaternion::IDENTITY, 1.0);
        return true;
    }
    Vector center, n;
    double rad;
    if(FlatPolyCurve(e, &n)) {
        Vector in = n.Cross(e.TangentAt(0.0)).WithMagnitude(1.0),
               dq = q.Minus(e.Start());
        if(!OffsetInPlane(e, n, dq.Dot(in), out)) return false;
        *out = out->TransformedBy(n.ScaledBy(dq.Dot(n)), Quaternion::IDENTITY, 1.0);
        return true;
    }
    if(!ArcCircle(e, &center, &rad, &n)) return false;
    double h = (q.Minus(center)).Dot(n);
    Vector radial = q.Minus(center).Minus(n.ScaledBy(h));
    double rho = radial.Magnitude();
    if(rho < LENGTH_EPS) return false;
    *out = e;
    for(int i = 0; i <= e.deg; i++) {
        out->ctrl[i] = center.Plus(n.ScaledBy(h)).Plus(
            (e.ctrl[i].Minus(center)).ScaledBy(rho / rad));
    }
    return true;
}

// The rolling ball along the whole edge: the offset curves where it touches
// each face, the spine, and the middle row. Solved at the start of the edge
// and carried along; the section at the end must agree, or the faces aren't
// a kind this can do.
static bool SetUpSections(SShell *sh, EdgeMod *em) {
    BallSection b0, b1;
    if(!SolveBallSection(sh, em, 0.0, &b0) || !SolveBallSection(sh, em, 1.0, &b1)) {
        return false;
    }
    if(!FollowEdge(em->e, b0.contact[0], &em->off[0]) ||
       !FollowEdge(em->e, b0.contact[1], &em->off[1]) ||
       !FollowEdge(em->e, b0.c, &em->spine) ||
       !FollowEdge(em->e, b0.mid, &em->mid))
    {
        dbp("fillet: can't carry the cross-section along this edge");
        return false;
    }
    if(!em->off[0].Finish().Equals(b1.contact[0]) ||
       !em->off[1].Finish().Equals(b1.contact[1]) ||
       !em->mid.Finish().Equals(b1.mid) || fabs(b0.w - b1.w) > 1e-6)
    {
        dbp("fillet: cross-section changes along the edge, not supported yet");
        return false;
    }
    em->w      = b0.w;
    em->convex = b0.convex;
    return true;
}

// Index of the one trim in s, other than trim exclude, that starts or
// finishes at v. -1 if there are none or more than one.
static int FindTrimAtVertex(SSurface *s, int exclude, Vector v) {
    int found = -1;
    for(int i = 0; i < s->trim.n; i++) {
        STrimBy *stb = &s->trim[i];
        if(i == exclude) continue;
        if(stb->start.Equals(v) || stb->finish.Equals(v)) {
            if(found >= 0) return -1;
            found = i;
        }
    }
    return found;
}

// The EdgeMod whose piece has trim ti on surface hs, or -1.
static int FindEdgeModAt(const std::vector<EdgeMod> &mods, hSSurface hs, int ti) {
    for(size_t i = 0; i < mods.size(); i++) {
        for(int s = 0; s < 2; s++) {
            if(mods[i].face[s].v == hs.v && mods[i].trim[s] == ti) return (int)i;
        }
    }
    return -1;
}

// The EdgeMod of the neighbor in face s at end k of em, or -1. The pieces of
// a split edge share its trim; take the one that ends at this vertex.
static int NeighborMod(const std::vector<EdgeMod> &mods, const EdgeMod *em, int s, int k) {
    for(size_t i = 0; i < mods.size(); i++) {
        const EdgeMod &m = mods[i];
        for(int fs = 0; fs < 2; fs++) {
            if(m.face[fs].v != em->face[s].v || m.trim[fs] != em->nbTrim[s][k]) continue;
            if(m.e.Start().Equals(em->vtx[k]) || m.e.Finish().Equals(em->vtx[k])) {
                return (int)i;
            }
        }
    }
    return -1;
}

static bool MakeFilletSurface(EdgeMod *em, Vector nA, Vector nB);

// em's fillet surface, built well past its end at vertex v: by 10 radii or a
// quarter of a straight edge, whichever is more, or by 0.3 of an arc's
// parameter.
static bool LongFillet(SShell *sh, const EdgeMod &em, Vector v, SSurface *out) {
    EdgeMod c = em;
    int kv = c.e.Start().Equals(v) ? 0 : 1;
    double half;
    if(c.e.deg == 1) {
        double len = (c.e.Finish().Minus(c.e.Start())).Magnitude();
        half = max(0.25, 10 * c.r / len);
    } else {
        half = 0.3;
    }
    c.tSrf[0] = kv - half;
    c.tSrf[1] = kv + half;
    Vector mid = c.e.PointAt(0.5);
    if(!MakeFilletSurface(&c, SurfaceNormalNear(sh->surface.FindById(c.face[0]), mid),
                              SurfaceNormalNear(sh->surface.FindById(c.face[1]), mid)))
    {
        return false;
    }
    *out = c.fillet;
    return true;
}

// The curve where surfaces srf and other meet, from a to b, as points: the
// march of the Boolean code. toward is the way the curve leaves a; tangent
// says the surfaces are tangent at a.
static bool MarchPiece(SSurface *srf, SSurface *other, Vector a, Vector b,
                       Vector toward, bool tangent, std::vector<Vector> *pts)
{
    List<MarchPoint> ends = {};
    MarchPoint mp = { 0, b, toward, /*tangent=*/false };
    ends.Add(&mp);
    // From a point of tangency the first step goes along startv. Otherwise
    // the march takes the way along the curve with a negative dot product
    // with startv (in Booleans, a trim edge's normal), so pass the reverse.
    Vector startv = tangent ? toward : toward.ScaledBy(-1.0);
    List<SCurvePt> cp = {};
    bool ok = srf->MarchIntersection(other, a, startv, tangent, &ends, &cp);
    if(ok) {
        for(SCurvePt &q : cp) pts->push_back(q.p);
    }
    cp.Clear();
    ends.Clear();
    return ok;
}

// The cross-section of the fillet at the start of the edge, from off[0] to
// off[1]; a point at section parameter s and edge parameter t is
// sec(s) + t*d, d running along the (straight) edge.
static SBezier StartSection(const EdgeMod *em) {
    if(em->chamfer) {
        return SBezier::From(em->off[0].Start(), em->off[1].Start());
    }
    return SBezier::From(Vector4::From(1.0, em->off[0].Start()),
                         Vector4::From(em->w, em->mid.Start()),
                         Vector4::From(1.0, em->off[1].Start()));
}

// Case 1 at end k: neither neighbor is modified. f (in A) and g (in B) share
// end face C. The offsets are cut where they meet f and g, which are
// shortened, or extended past the vertex at a reflex corner. The end curve is
// where the fillet meets C:
//   C perpendicular to e:  a cross-section of the fillet
//   C a plane at an angle: (straight edges) the cross-section projected
//                          along the edge onto C, an ellipse arc
//   otherwise:             where the fillet and C meet, marched from one
//                          cut to the other. Kept as points, not exact.
static bool SetUpEndFace(SShell *sh, EdgeMod *em, int k) {
    const Piece &f = em->nb[0][k], &g = em->nb[1][k];
    hSSurface hc = OtherFace(f, em->face[0]);
    if(hc.v != OtherFace(g, em->face[1]).v) {
        dbp("fillet: neighbors don't share an end face");
        return false;
    }
    SSurface *sc = sh->surface.FindById(hc);
    Vector nc;
    double dc;
    bool plane = SurfaceIsPlane(sc, &nc, &dc);
    Vector tan = em->e.TangentAt((k == 0) ? 0.0 : 1.0).WithMagnitude(1.0);
    if(!plane) nc = SurfaceNormalNear(sc, em->vtx[k]);
    bool perpendicular = plane && fabs(fabs(tan.Dot(nc)) - 1.0) < 1e-6;
    if(fabs(tan.Dot(nc)) < 1e-3) {
        dbp("fillet: edge nearly parallel to its end face");
        return false;
    }
    if(!IntersectCarriers(em->off[0], f.b, em->vtx[k], &em->cut[0][k]) ||
       !IntersectCarriers(em->off[1], g.b, em->vtx[k], &em->cut[1][k]))
    {
        dbp("fillet: offset curve doesn't meet neighbor");
        return false;
    }
    if(!CanMoveEnd(f.b, em->vtx[k], em->cut[0][k]) ||
       !CanMoveEnd(g.b, em->vtx[k], em->cut[1][k]))
    {
        dbp("fillet: neighbor is too short for this radius");
        return false;
    }
    // At a reflex corner the neighbors are extended past the vertex, along
    // C. A curved C stops at the vertex (its surface covers only the face),
    // so it can't take them.
    if(!plane && (ExtendsPast(f.b, em->vtx[k], em->cut[0][k]) ||
                  ExtendsPast(g.b, em->vtx[k], em->cut[1][k])))
    {
        dbp("fillet: reflex corner on a curved end face, not supported");
        return false;
    }
    double t0 = ParamOn(em->off[0], em->cut[0][k]),
           t1 = ParamOn(em->off[1], em->cut[1][k]);
    if(perpendicular) {
        // The end curve is a cross-section, so both cuts are at one
        // parameter.
        if(fabs(t0 - t1) > 1e-6) {
            dbp("fillet: cuts at different parameters");
            return false;
        }
        em->tSrf[k]   = t0;
        em->endMid[k] = em->mid.PointAt(t0);
    } else if(plane && em->e.deg == 1) {
        // A straight fillet is its cross-section swept along the edge, so
        // where it meets the end face is a cross-section projected along the
        // edge onto that plane: an ellipse arc with the same weight. Its
        // middle control point is where the middle row crosses the plane.
        // The curve lies within its control points, so the surface must
        // reach all three.
        bool parallel;
        em->endMid[k] = Vector::AtIntersectionOfPlaneAndLine(nc, dc,
                            em->mid.ctrl[0], em->mid.ctrl[1], &parallel);
        if(parallel) return false;
        double tm = ParamOn(em->mid, em->endMid[k]);
        em->tSrf[k] = (k == 0) ? min(tm, min(t0, t1)) : max(tm, max(t0, t1));
    } else {
        SSurface own;
        std::vector<Vector> pts;
        if(!LongFillet(sh, *em, em->vtx[k], &own) ||
           !MarchPiece(&own, sc, em->cut[0][k], em->cut[1][k],
                       em->cut[1][k].Minus(em->cut[0][k]), /*tangent=*/false, &pts))
        {
            dbp("fillet: can't find where the fillet meets its end face");
            return false;
        }
        double tmin = min(t0, t1), tmax = max(t0, t1);
        for(Vector &q : pts) {
            double t = ParamOn(em->e, q);
            tmin = min(tmin, t);
            tmax = max(tmax, t);
        }
        em->endPts[k] = pts;
        em->tSrf[k]   = (k == 0) ? tmin : tmax;
    }
    em->kind[k] = END_FACE;
    em->sC[k]   = hc;
    return true;
}

// Case 2 at end k: the neighbor in face s is modified and tangent to e. The
// offsets already end where the neighbor's start, so the cuts are just their
// end points. The neighbor g on the other side gets re-cut.
static bool SetUpTangentEnd(SShell *sh, EdgeMod *em, int k, int s) {
    int o = 1 - s;
    const Piece &f = em->nb[s][k], &g = em->nb[o][k];
    // The tangent neighbor's other face must be on the other side of g.
    if(OtherFace(g, em->face[o]).v != OtherFace(f, em->face[s]).v) {
        dbp("fillet: tangent neighbors don't share a face");
        return false;
    }
    em->tSrf[k] = (k == 0) ? 0.0 : 1.0;
    for(int i = 0; i < 2; i++) {
        em->cut[i][k] = (k == 0) ? em->off[i].Start() : em->off[i].Finish();
    }
    if(!CanMoveEnd(g.b, em->vtx[k], em->cut[o][k])) {
        dbp("fillet: offset doesn't land on the neighbor");
        return false;
    }
    em->kind[k]    = TANGENT;
    em->modSide[k] = s;
    return true;
}

// Case 3 at end k: the neighbor f in face s (the shared face S) is modified
// and meets e at a corner. In S the offsets of
// e and f meet each other. On the other side, the offset meets g, the edge
// between e's other face and f's other face. The two fillets meet along the
// miter curve, from the corner in S, through the vertex, to the cut on g.
static bool SetUpMiterEnd(SShell *sh, const std::vector<EdgeMod> &mods,
                          EdgeMod *em, int k, int s)
{
    int o = 1 - s;
    const EdgeMod &fm = mods[NeighborMod(mods, em, s, k)];
    const Piece &f = em->nb[s][k], &g = em->nb[o][k];
    if(fabs(fm.r - em->r) > LENGTH_EPS || fm.chamfer != em->chamfer) {
        dbp("fillet: edges meeting at a corner must have the same radius");
        return false;
    }
    if(fm.convex != em->convex) {
        dbp("fillet: convex and concave edges at one corner, not supported");
        return false;
    }
    if(OtherFace(g, em->face[o]).v != OtherFace(f, em->face[s]).v) {
        dbp("fillet: corner neighbors don't share a face");
        return false;
    }
    int fs = (fm.face[0].v == em->face[s].v) ? 0 : 1;
    SSurface *ss = sh->surface.FindById(em->face[s]);
    // The corner is reflex when f, leaving the vertex, heads out of S as
    // seen from e.
    Vector in = InwardAt(ss, em->e, ss->trim[em->trim[s]].backwards,
                         (k == 0) ? 0.0 : 1.0);
    Vector fAway = fm.e.Start().Equals(em->vtx[k])
                       ? fm.e.TangentAt(0.0)
                       : fm.e.TangentAt(1.0).ScaledBy(-1.0);
    bool reflex = fAway.Dot(in) < 0;
    if(!IntersectCarriers(em->off[s], fm.off[fs], em->vtx[k], &em->cut[s][k])) {
        // At a sharp reflex corner (a notch, as in text) the offsets can
        // miss each other entirely. If g is straight, each fillet ends at
        // the vertex instead, and the gap behind it is closed by turning
        // the end cross-section about g.
        if(reflex && fabs(em->w - fm.w) < 1e-9 && g.b.deg == 1) {
            double tv = (k == 0) ? 0.0 : 1.0;
            em->kind[k]    = NOTCH;
            em->modSide[k] = s;
            em->tSrf[k]    = tv;
            em->cut[s][k]  = em->off[s].PointAt(tv);
            em->cut[o][k]  = em->off[o].PointAt(tv);
            Vector g0 = g.b.Start(), gd = g.b.Finish().Minus(g0);
            if(em->cut[o][k].DistanceToLine(g0, gd) > LENGTH_EPS) {
                dbp("fillet: notch: the fillet doesn't end on g");
                return false;
            }
            em->cut[o][k] = em->cut[o][k].ClosestPointOnLine(g0, gd);
            return true;
        }
        dbp("fillet: offset curves don't meet at the corner");
        return false;
    }
    em->kind[k]    = MITER;
    em->modSide[k] = s;
    em->cutsG[k]   = true;

    // With straight edges and flat faces the miter is exact, see
    // ExactMiterEnd(). Otherwise TraceMiterEnd() finds it. Either runs once
    // every edge is set up.
    Vector pn;
    double pd;
    int fo = 1 - fs;
    if(em->e.deg == 1 && fm.e.deg == 1 &&
       SurfaceIsPlane(ss, &pn, &pd) &&
       SurfaceIsPlane(sh->surface.FindById(em->face[o]), &pn, &pd) &&
       SurfaceIsPlane(sh->surface.FindById(fm.face[fo]), &pn, &pd))
    {
        em->pieceExact[k] = true;
        return true;
    }
    // At a reflex corner of S the offsets cross past the vertex and the
    // fillets run over each other; tracing toward the vertex would hit the
    // partner's other face where that face doesn't exist. With equal
    // cross-sections there is nothing to trace for (no face cut), so that
    // case is fine.
    if(reflex && fabs(em->w - fm.w) > 1e-9) {
        dbp("fillet: miter at a reflex corner with curved faces, not supported yet");
        return false;
    }
    return true;
}

// The arc of the circle about center that starts at center + u0 (|u0| is
// the radius) and turns toward u1, from angle th0 to th1. Less than 180
// degrees.
static SBezier ArcBetween(Vector center, Vector u0, Vector u1, double th0, double th1) {
    double rad = u0.Magnitude();
    Vector a = u0.WithMagnitude(1.0),
           b = (u1.Minus(a.ScaledBy(u1.Dot(a)))).WithMagnitude(1.0);
    double thm = (th0 + th1) / 2, half = (th1 - th0) / 2;
    Vector p0 = center.Plus(a.ScaledBy(rad*cos(th0))).Plus(b.ScaledBy(rad*sin(th0))),
           p2 = center.Plus(a.ScaledBy(rad*cos(th1))).Plus(b.ScaledBy(rad*sin(th1))),
           pm = center.Plus(a.ScaledBy(rad*cos(thm)/cos(half)))
                      .Plus(b.ScaledBy(rad*sin(thm)/cos(half)));
    return SBezier::From(Vector4::From(1.0, p0),
                         Vector4::From(cos(half), pm),
                         Vector4::From(1.0, p2));
}

// Curve b moved along direction d onto the plane n . x = dn. A parallel
// projection, so a conic stays a conic with the same weights.
static bool ProjectAlong(const SBezier &b, Vector d, Vector n, double dn, SBezier *out) {
    if(fabs(n.Dot(d)) < 1e-9 * d.Magnitude()) return false;
    *out = b;
    for(int i = 0; i <= b.deg; i++) {
        double lam = (dn - n.Dot(b.ctrl[i])) / n.Dot(d);
        out->ctrl[i] = b.ctrl[i].Plus(d.ScaledBy(lam));
    }
    return true;
}

// Unit direction along straight edge e toward its end k.
static Vector TowardEnd(const SBezier &e, int k) {
    Vector d = e.Finish().Minus(e.Start());
    return ((k == 1) ? d : d.ScaledBy(-1.0)).WithMagnitude(1.0);
}

// An exact miter at end k of mods[i]: straight edges, flat faces, at a
// convex or reflex corner of the shared face S and with equal or unequal
// angles.
//
// Fillets: both are circular cylinders of radius r whose axes (spines) lie
// in S offset by r, so they cross, at c. Equal cylinders with crossing axes
// meet in the plane through c that bisects the axes; its normal is the
// difference of the edges' directions toward the vertex, and it contains
// P_S, the corner of the offsets in S. Reflecting in that plane swaps the
// fillets and keeps the angle around each axis, so along the miter both are
// at the same angle from S. The fillet with the shorter section arc ends
// when the miter reaches its contact with its other face, at Y; the other
// goes on and cuts into that face, down to g. Each piece is a sub-arc of a
// cross-section projected along its edge onto a plane: an ellipse.
//
// Chamfers: the two chamfer planes meet in a line from P_S, which ends where
// it first reaches either chamfer's other edge, at Y; the other chamfer cuts
// into that face in a line, down to g.
static bool ExactMiterEnd(SShell *sh, std::vector<EdgeMod> &mods, int i, int k) {
    EdgeMod *em = &mods[i];
    int s = em->modSide[k], o = 1 - s;
    const EdgeMod &fm = mods[NeighborMod(mods, em, s, k)];
    int fk = fm.vtx[0].Equals(em->vtx[k]) ? 0 : 1;
    int fs = (fm.face[0].v == em->face[s].v) ? 0 : 1, fo = 1 - fs;
    const Piece &g = em->nb[o][k];
    em->pieceFace[k] = OtherFace(g, em->face[o]);
    Vector fn;
    double fd;
    if(!SurfaceIsPlane(sh->surface.FindById(em->pieceFace[k]), &fn, &fd)) return false;

    Vector P  = em->cut[s][k],
           de = TowardEnd(em->e, k),
           df = TowardEnd(fm.e, fk),
           nm = de.Minus(df);
    if(nm.Magnitude() < 1e-6) return false;
    nm = nm.WithMagnitude(1.0);
    double dm = nm.Dot(P);

    SBezier miter, cutIn;
    bool shorter, equal;
    if(em->chamfer) {
        Vector a0 = em->off[s].Start(), a1 = em->off[o].Start(),
               b0 = fm.off[fs].Start(), b1 = fm.off[fo].Start();
        Vector nE = (a1.Minus(a0)).Cross(de),
               nF = (b1.Minus(b0)).Cross(df),
               m  = nE.Cross(nF);
        if(m.Magnitude() < 1e-9) return false;
        bool skew;
        double lE, lF, dummy;
        Vector::AtIntersectionOfLines(P, P.Plus(m), em->off[o].ctrl[0], em->off[o].ctrl[1],
                                      &skew, &lE, &dummy);
        Vector::AtIntersectionOfLines(P, P.Plus(m), fm.off[fo].ctrl[0], fm.off[fo].ctrl[1],
                                      &skew, &lF, &dummy);
        if(lE * lF <= 0) return false;
        double l = (fabs(lE) < fabs(lF)) ? lE : lF;
        equal   = fabs(fabs(lE) - fabs(lF)) < LENGTH_EPS / m.Magnitude();
        shorter = !equal && fabs(lE) < fabs(lF);
        Vector Y = P.Plus(m.ScaledBy(l));
        miter = SBezier::From(P, Y);
        if(!equal && !shorter) {
            Vector Q;
            if(!IntersectCarriers(em->off[o], g.b, em->vtx[k], &Q)) return false;
            cutIn = SBezier::From(Y, Q);
        }
    } else {
        Vector ce = em->spine.Start(), cf = fm.spine.Start();
        Vector u0 = em->off[s].Start().Minus(ce), u1 = em->off[o].Start().Minus(ce),
               v0 = fm.off[fs].Start().Minus(cf), v1 = fm.off[fo].Start().Minus(cf);
        double Ae = acos(max(-1.0, min(1.0, u0.WithMagnitude(1).Dot(u1.WithMagnitude(1))))),
               Af = acos(max(-1.0, min(1.0, v0.WithMagnitude(1).Dot(v1.WithMagnitude(1)))));
        double thY = min(Ae, Af);
        equal   = fabs(Ae - Af) < 1e-9;
        shorter = !equal && Ae < Af;
        if(!ProjectAlong(ArcBetween(ce, u0, u1, 0, thY), de, nm, dm, &miter)) return false;
        if(!equal && !shorter) {
            if(!ProjectAlong(ArcBetween(ce, u0, u1, thY, Ae), de, fn, fd, &cutIn)) return false;
        }
    }
    // Set the ends exactly.
    miter.ctrl[0] = P;
    Vector Y = miter.Finish();
    em->xPt[k] = Y;
    if(equal || shorter) {
        em->cut[o][k] = Y;
        em->nPiece[k] = 1;
    } else {
        cutIn.ctrl[0] = Y;
        if(!IntersectCarriers(em->off[o], g.b, em->vtx[k], &em->cut[o][k])) return false;
        cutIn.ctrl[cutIn.deg] = em->cut[o][k];
        em->nPiece[k] = 2;
    }
    if(equal || !shorter) {
        if(!CanMoveEnd(g.b, em->vtx[k], em->cut[o][k])) {
            dbp("fillet: neighbor is too short for this radius");
            return false;
        }
    }

    // Pieces in order from cut[0] to cut[1]: from S, the miter then the cut
    // into the face.
    SBezier pc[2];
    int np = em->nPiece[k];
    pc[0] = miter;
    if(np == 2) pc[1] = cutIn;
    for(int n = 0; n < np; n++) {
        int idx = (s == 0) ? n : (np - 1 - n);
        SBezier c = pc[n];
        if(s == 1) c.Reverse();
        em->pieceCurve[k][idx]  = c;
        em->pieceOnFace[k][idx] = (n == 1);
    }

    // The surface must reach the whole end: the curves lie within their
    // control points.
    double tmin = VERY_POSITIVE, tmax = VERY_NEGATIVE;
    for(int n = 0; n < np; n++) {
        for(int j = 0; j <= pc[n].deg; j++) {
            double t = ParamOn(em->mid, pc[n].ctrl[j]);
            tmin = min(tmin, t);
            tmax = max(tmax, t);
        }
    }
    em->tSrf[k]  = (k == 0) ? tmin : tmax;
    em->cutsG[k] = !(shorter);
    return true;
}

// Signed distance from p to surface srf, along the normal at the closest
// point q. dist is |p - q|, and inside says whether q is within the
// surface's (u, v) square.
static double SignedDistTo(SSurface *srf, Vector p, double *dist, bool *inside) {
    Point2d uv;
    srf->ClosestPointTo(p, &uv, /*mustConverge=*/false);
    Vector q = srf->PointAt(uv),
           n = srf->NormalAt(uv).WithMagnitude(1.0);
    *dist   = (p.Minus(q)).Magnitude();
    *inside = uv.x > -1e-6 && uv.x < 1 + 1e-6 && uv.y > -1e-6 && uv.y < 1 + 1e-6;
    return (p.Minus(q)).Dot(n);
}

// What a traced path can stop on: the partner fillet (only within its
// cross-section) and/or a face.
struct PathTargets {
    SSurface *partner;
    SSurface *face;
};

// March along path (a curve on the fillet, carried along the edge) from
// parameter tFrom toward tTo, and find the first point where it crosses the
// partner fillet or the face. which is 0 for the partner, 1 for the face.
static bool FirstPathHit(const PathTargets &pt, const SBezier &path,
                         double tFrom, double tTo, double *t, Vector *p, int *which)
{
    const int N = 200;
    SSurface *srf[2] = { pt.partner, pt.face };
    double prevG[2] = { 0, 0 }, dist;
    bool inside;
    for(int i = 0; i < 2; i++) {
        if(srf[i]) prevG[i] = SignedDistTo(srf[i], path.PointAt(tFrom), &dist, &inside);
    }
    double prevT = tFrom;
    for(int step = 1; step <= N; step++) {
        double tt = tFrom + (tTo - tFrom) * step / N;
        Vector pp = path.PointAt(tt);
        bool found = false;
        for(int i = 0; i < 2; i++) {
            if(!srf[i]) continue;
            double gi = SignedDistTo(srf[i], pp, &dist, &inside);
            if((gi > 0) != (prevG[i] > 0)) {
                double lo = prevT, hi = tt, glo = prevG[i];
                for(int it = 0; it < 60; it++) {
                    double m  = (lo + hi) / 2,
                           gm = SignedDistTo(srf[i], path.PointAt(m), &dist, &inside);
                    if((gm > 0) == (glo > 0)) {
                        lo  = m;
                        glo = gm;
                    } else {
                        hi = m;
                    }
                }
                double tr = (lo + hi) / 2;
                Vector pr = path.PointAt(tr);
                SignedDistTo(srf[i], pr, &dist, &inside);
                // A real crossing, not a jump of the closest point; on the
                // partner, within its cross-section.
                bool real = dist < LENGTH_EPS && (i == 1 || inside);
                if(real && (!found || (tr - *t) * (tTo - tFrom) < 0)) {
                    *t     = tr;
                    *p     = pr;
                    *which = i;
                    found  = true;
                }
            }
            prevG[i] = gi;
        }
        if(found) return true;
        prevT = tt;
    }
    return false;
}

// A traced miter at end k of mods[i]: straight or arc edges, any of the
// supported faces. Carried along e toward the vertex (along a line, or
// around the arc's axis), each point of e's cross-section first crosses
// either the partner's fillet (only within its cross-section) or the
// partner's other face, beyond g. From the shared face S that is the
// partner; it may switch to the face at some point X, where the miter meets
// the partner's contact with that face. Then this fillet ends in two
// pieces, the miter and a cut into the face; otherwise in one, the miter.
// The crossings only find X; the pieces themselves are marched, as Booleans
// march intersection curves. Reads the shell only.
static bool TraceMiterEnd(SShell *sh, std::vector<EdgeMod> &mods, int i, int k) {
    EdgeMod *em = &mods[i];
    int s = em->modSide[k], o = 1 - s;
    const EdgeMod &pm = mods[NeighborMod(mods, em, s, k)];
    const Piece &g = em->nb[o][k];
    em->pieceFace[k] = OtherFace(g, em->face[o]);

    // Both fillets, reaching well past their ends at this vertex.
    SSurface own, partner;
    if(!LongFillet(sh, *em, em->vtx[k], &own) ||
       !LongFillet(sh, pm, em->vtx[k], &partner))
    {
        return false;
    }

    // Equal cross-sections (the same angles, as on a straight extrusion):
    // the two fillets are mirror images about the miter, so it runs from the
    // corner in S straight to g, with no cut into a face.
    if(fabs(em->w - pm.w) < 1e-9) {
        if(!IntersectCarriers(em->off[o], g.b, em->vtx[k], &em->cut[o][k]) ||
           !CanMoveEnd(g.b, em->vtx[k], em->cut[o][k]))
        {
            dbp("fillet: miter can't reach the third edge");
            return false;
        }
        em->xPt[k] = em->cut[o][k];
        std::vector<Vector> miter;
        Vector mStart = em->cut[s][k];
        if(!MarchPiece(&own, &partner, mStart, em->cut[o][k],
                       em->cut[o][k].Minus(mStart), /*tangent=*/true, &miter))
        {
            dbp("fillet: can't trace the miter");
            return false;
        }
        if(s == 1) std::reverse(miter.begin(), miter.end());
        em->nPiece[k]          = 1;
        em->piecePts[k][0]     = miter;
        em->pieceOnFace[k][0]  = false;
        double t0 = ParamOn(em->off[0], em->cut[0][k]),
               t1 = ParamOn(em->off[1], em->cut[1][k]);
        double tmin = min(t0, t1), tmax = max(t0, t1);
        for(Vector &q : miter) {
            double t = ParamOn(em->e, q);
            tmin = min(tmin, t);
            tmax = max(tmax, t);
        }
        em->tSrf[k]  = (k == 0) ? tmin : tmax;
        em->cutsG[k] = true;
        return true;
    }

    PathTargets pt = {};
    pt.partner = &partner;
    pt.face    = sh->surface.FindById(em->pieceFace[k]);
    double ext   = (em->e.deg == 1) ? 0.5 : 0.3,
           tFrom = 0.5,
           tTo   = (k == 0) ? -ext : 1 + ext;
    SBezier sec = StartSection(em);

    // Section parameters at S (where the miter starts) and at the other face.
    double sS = (s == 0) ? 0.0 : 1.0, sO = 1.0 - sS;
    double t;
    Vector p;
    int which;
    SBezier path;
    double sInS = sS + (sO - sS) * 1e-3;
    if(!FollowEdge(em->e, sec.PointAt(sInS), &path) ||
       !FirstPathHit(pt, path, tFrom, tTo, &t, &p, &which) || which != 0)
    {
        dbp("fillet: miter doesn't start on the partner fillet");
        return false;
    }
    Vector nearS = p;
    Vector q;
    bool faceAtO = FollowEdge(em->e, sec.PointAt(sO), &path) &&
                   FirstPathHit(pt, path, tFrom, tTo, &t, &q, &which) && which == 1;
    double sX = sO;
    if(faceAtO) {
        // Bisect for where the path stops hitting the partner.
        double lo = sInS, hi = sO;
        for(int it = 0; it < 50; it++) {
            double m = (lo + hi) / 2;
            if(!FollowEdge(em->e, sec.PointAt(m), &path) ||
               !FirstPathHit(pt, path, tFrom, tTo, &t, &p, &which))
            {
                return false;
            }
            if(which == 0) lo = m; else hi = m;
        }
        sX = (lo + hi) / 2;
        if(fabs(sX - sO) < 1e-6) faceAtO = false;
    }
    // With a face piece, X is where the paths switch from the partner to the
    // face, on the partner's contact with that face. Without one, it is
    // where our own contact with the other face hits the partner.
    int ps = (pm.face[0].v == em->face[s].v) ? 0 : 1, po = 1 - ps;
    if(!FollowEdge(em->e, sec.PointAt(sX), &path) ||
       !FirstPathHit(pt, path, tFrom, tTo, &t, &p, &which))
    {
        return false;
    }
    if(faceAtO) {
        double tc;
        pm.off[po].ClosestPointTo(p, &tc, /*mustConverge=*/false);
        em->xPt[k] = pm.off[po].PointAt(tc);
    } else {
        em->xPt[k] = p;
    }

    if(faceAtO) {
        // This fillet reaches g, and re-cuts it.
        if(!IntersectCarriers(em->off[o], g.b, em->vtx[k], &em->cut[o][k]) ||
           !CanMoveEnd(g.b, em->vtx[k], em->cut[o][k]))
        {
            dbp("fillet: miter can't reach the third edge");
            return false;
        }
    } else {
        em->cut[o][k] = em->xPt[k];
    }

    // March the pieces: the miter from the corner in S (where the two
    // fillets are tangent to each other, both being tangent to S) toward the
    // point found next to it, then any cut into the face from X down to g.
    Vector mStart = em->cut[s][k],
           mEnd   = faceAtO ? em->xPt[k] : em->cut[o][k];
    std::vector<Vector> miter, faceCut;
    if(!MarchPiece(&own, pt.partner, mStart, mEnd, nearS.Minus(mStart), /*tangent=*/true, &miter) ||
       (faceAtO && !MarchPiece(&own, pt.face, em->xPt[k], em->cut[o][k],
                               em->cut[o][k].Minus(em->xPt[k]), /*tangent=*/false, &faceCut)))
    {
        dbp("fillet: can't trace the miter");
        return false;
    }
    // In order from cut[0] to cut[1]; S is at cut[s].
    em->nPiece[k] = faceAtO ? 2 : 1;
    if(s == 1) {
        std::reverse(miter.begin(), miter.end());
        std::reverse(faceCut.begin(), faceCut.end());
    }
    int mi = (s == 0) ? 0 : em->nPiece[k] - 1;
    em->piecePts[k][mi]    = miter;
    em->pieceOnFace[k][mi] = false;
    if(faceAtO) {
        em->piecePts[k][1 - mi]    = faceCut;
        em->pieceOnFace[k][1 - mi] = true;
    }

    // The surface must reach every point of the end.
    double t0 = ParamOn(em->off[0], em->cut[0][k]),
           t1 = ParamOn(em->off[1], em->cut[1][k]);
    double tmin = min(t0, t1), tmax = max(t0, t1);
    for(int n = 0; n < em->nPiece[k]; n++) {
        for(Vector &q : em->piecePts[k][n]) {
            double t = ParamOn(em->e, q);
            tmin = min(tmin, t);
            tmax = max(tmax, t);
        }
    }
    em->tSrf[k]  = (k == 0) ? tmin : tmax;
    em->cutsG[k] = faceAtO;
    return true;
}

// After both ends of a traced miter are traced: at most one of the two
// fillets cuts into a face, and they must agree on X. The one without a face
// piece ends where the other's miter does; snap it there.
static bool PairTracedMiter(std::vector<EdgeMod> &mods, int i, int k) {
    EdgeMod *em = &mods[i], *pm = &mods[em->partner[k]];
    int pk = em->partnerEnd[k];
    bool ef = (em->nPiece[k] == 2), pf = (pm->nPiece[pk] == 2);
    if(ef && pf) {
        dbp("fillet: both fillets at a miter cut into a face");
        return false;
    }
    EdgeMod *owner = ef ? em : (pf ? pm : (i < em->partner[k] ? em : pm));
    EdgeMod *other = (owner == em) ? pm : em;
    int ok_ = (owner == em) ? k : pk, otk = (owner == em) ? pk : k;
    if(!owner->xPt[ok_].Equals(other->xPt[otk], 1e-3)) {
        dbp("fillet: the two sides of a traced miter don't agree");
        return false;
    }
    int oo = 1 - other->modSide[otk];
    other->xPt[otk]     = owner->xPt[ok_];
    other->cut[oo][otk] = owner->xPt[ok_];
    if(!(ef || pf)) {
        // Neither cuts into a face: X is on g, and both re-cut g there.
        int ownO = 1 - owner->modSide[ok_];
        owner->cut[ownO][ok_] = owner->xPt[ok_];
    }
    other->cutsG[otk] = !(ef || pf);
    owner->cutsG[ok_] = true;
    return true;
}

// Case 4 at end k: both neighbors f (in A) and g (in B) are modified, three
// fillets at a corner. In each face the offsets of e and its neighbor cross;
// e's fillet ends at the cross-section through those two points, where the
// corner patch (sphere or flat triangle) attaches. Edges may be lines or
// arcs, as long as the offsets cross where IntersectCarriers() can find it.
static bool SetUpCornerEnd(SShell *sh, const std::vector<EdgeMod> &mods,
                           EdgeMod *em, int k)
{
    const EdgeMod *fms[2];
    bool odd[2];
    for(int s = 0; s < 2; s++) {
        fms[s] = &mods[NeighborMod(mods, em, s, k)];
        odd[s] = (fms[s]->convex != em->convex);
    }
    // A mixed corner: one edge differs from the other two (convex or
    // concave), such as the concave crease at an L block's inside corner.
    // The two wrap around the odd one's fillet, see MakeTorusCorner().
    bool mixed = odd[0] || odd[1];
    if(mixed && (em->chamfer || fms[0]->chamfer || fms[1]->chamfer)) {
        dbp("fillet: chamfers of convex and concave edges at one corner, not supported");
        return false;
    }
    hSSurface other[2];
    for(int s = 0; s < 2; s++) {
        const EdgeMod &fm = *fms[s];
        if(!odd[s] && (fabs(fm.r - em->r) > LENGTH_EPS || fm.chamfer != em->chamfer)) {
            dbp("fillet: edges meeting at a corner must have the same radius");
            return false;
        }
        int fs = (fm.face[0].v == em->face[s].v) ? 0 : 1;
        if(fm.face[fs].v != em->face[s].v) return false;
        other[s] = fm.face[1 - fs];
        // In a mixed corner, one of the two that wrap around doesn't cross
        // the other's offset in the face they share; see below.
        if(mixed && !odd[s] && !(odd[0] && odd[1])) continue;
        if(!IntersectCarriers(em->off[s], fm.off[fs], em->vtx[k], &em->cut[s][k])) {
            dbp("fillet: offset curves don't meet at the corner");
            return false;
        }
    }
    if(other[0].v != other[1].v) {
        dbp("fillet: corner neighbors don't share a face");
        return false;
    }
    if(mixed && odd[0] != odd[1]) {
        // This fillet ends at the cross-section through its cut on the odd
        // one's face, where the odd one's fillet touches that face.
        int so = odd[0] ? 0 : 1;
        double t = ParamOn(em->off[so], em->cut[so][k]);
        em->cut[1 - so][k] = em->off[1 - so].PointAt(t);
    }
    // For a fillet both points are where the corner ball touches e's faces,
    // so they are on one cross-section. A chamfer of a straight edge is
    // planar, so its end line can run across it, as at a miter; the surface
    // must reach both points.
    double t0 = ParamOn(em->off[0], em->cut[0][k]),
           t1 = ParamOn(em->off[1], em->cut[1][k]);
    bool planar = em->chamfer && em->e.deg == 1;
    if(!planar && fabs(t0 - t1) > 1e-6) {
        dbp("fillet: corner cuts not on one cross-section");
        return false;
    }
    em->tSrf[k] = (k == 0) ? min(t0, t1) : max(t0, t1);
    em->kind[k] = CORNER;
    return true;
}

// At a split inside one curved edge (POLY_PIECES) the next piece's fillet
// carries on from this one. Each piece's rows are offset on their own, exact
// at the piece's ends, so they meet; the later piece's are snapped onto the
// earlier one's so the shared points are identical. As at a tangent end, the
// end curve is the cross-section there, shared by both fillets.
static bool SetUpJoinEnd(const std::vector<EdgeMod> &mods, EdgeMod *em, int k) {
    em->kind[k]       = JOIN;
    em->tSrf[k]       = (k == 0) ? 0.0 : 1.0;
    em->partner[k]    = em->join[k];
    em->partnerEnd[k] = 1 - k;
    for(int s = 0; s < 2; s++) {
        em->cut[s][k] = (k == 0) ? em->off[s].Start() : em->off[s].Finish();
    }
    if(k == 1) return true;

    // The earlier piece comes first in mods, so its end 1 is set up.
    const EdgeMod &pm = mods[em->join[0]];
    int pd = pm.e.deg;
    if(fabs(pm.w - em->w) > 1e-6) {
        dbp("fillet: cross-section changes at a split, not supported");
        return false;
    }
    for(int s = 0; s < 2; s++) {
        if(!pm.off[s].Finish().Equals(em->off[s].Start())) {
            dbp("fillet: pieces of a split edge don't meet");
            return false;
        }
        em->off[s].ctrl[0] = pm.off[s].ctrl[pd];
        em->cut[s][0]      = pm.cut[s][1];
    }
    em->mid.ctrl[0]   = pm.mid.ctrl[pd];
    em->spine.ctrl[0] = pm.spine.ctrl[pd];
    return true;
}

// Work out end k of the edge: find the neighbors, classify the vertex, and
// find the cut points. Reads the shell only.
static bool SetUpEnd(SShell *sh, const std::vector<EdgeMod> &mods,
                     EdgeMod *em, int k)
{
    Vector v = (k == 0) ? em->e.Start() : em->e.Finish();
    em->vtx[k] = v;
    if(em->join[k] >= 0) return SetUpJoinEnd(mods, em, k);

    bool modified[2];
    for(int s = 0; s < 2; s++) {
        SSurface *srf = sh->surface.FindById(em->face[s]);
        int i = FindTrimAtVertex(srf, em->trim[s], v);
        if(i < 0) {
            dbp("fillet: no single neighbor at vertex");
            return false;
        }
        if(!GetPiece(sh, em->face[s], i, &em->nb[s][k])) {
            dbp("fillet: neighbor is not an exact edge");
            return false;
        }
        em->nbTrim[s][k] = i;
        modified[s] = (FindEdgeModAt(mods, em->face[s], i) >= 0);
    }
    if(modified[0] && modified[1]) {
        return SetUpCornerEnd(sh, mods, em, k);
    }
    if(!modified[0] && !modified[1]) {
        return SetUpEndFace(sh, em, k);
    }

    int s = modified[0] ? 0 : 1;
    const SBezier &fb = em->nb[s][k].b;
    double tf = fb.Start().Equals(v) ? 0.0 : 1.0;
    Vector te = em->e.TangentAt((k == 0) ? 0.0 : 1.0).WithMagnitude(1.0),
           tn = fb.TangentAt(tf).WithMagnitude(1.0);
    if(fabs(fabs(te.Dot(tn)) - 1.0) < 1e-6) {
        return SetUpTangentEnd(sh, em, k, s);
    } else {
        return SetUpMiterEnd(sh, mods, em, k, s);
    }
}

// For a TANGENT or MITER end, find the neighbor's EdgeMod and which of its
// ends meets ours. They share the end curve, so their cut points must match.
static bool FindPartnerEnd(std::vector<EdgeMod> &mods, int i, int k) {
    EdgeMod *em = &mods[i];
    int j = NeighborMod(mods, em, em->modSide[k], k);
    if(mods[j].convex != em->convex) {
        dbp("fillet: convex and concave edges meet, not supported");
        return false;
    }
    for(int pk = 0; pk < 2; pk++) {
        EdgeMod &pm = mods[j];
        if(pm.kind[pk] != em->kind[k] || !pm.vtx[pk].Equals(em->vtx[k])) {
            continue;
        }
        if(em->kind[k] == MITER) {
            // Only the corner in the shared face is known yet.
            Vector a = em->cut[em->modSide[k]][k],
                   b = pm.cut[pm.modSide[pk]][pk];
            if(!a.Equals(b)) return false;
        } else {
            // A join that is tangent only to within the tangency test (font
            // outlines, with their rounded coordinates) leaves the two
            // offsets ending a little apart; snap the partner's onto ours.
            double tol = (em->kind[k] == TANGENT) ? 1e-3 : LENGTH_EPS;
            bool same    = pm.cut[0][pk].Equals(em->cut[0][k], tol) &&
                           pm.cut[1][pk].Equals(em->cut[1][k], tol),
                 swapped = pm.cut[0][pk].Equals(em->cut[1][k], tol) &&
                           pm.cut[1][pk].Equals(em->cut[0][k], tol);
            if(!same && !swapped) return false;
            pm.cut[0][pk] = same ? em->cut[0][k] : em->cut[1][k];
            pm.cut[1][pk] = same ? em->cut[1][k] : em->cut[0][k];
            // Move the ends of the partner's rows too, so its surface goes
            // through the shared points and end curve exactly.
            int ei = (k == 0) ? 0 : em->e.deg, pi = (pk == 0) ? 0 : pm.e.deg;
            for(int s2 = 0; s2 < 2; s2++) {
                int es = same ? s2 : 1 - s2;
                pm.off[s2].ctrl[pi] = em->off[es].ctrl[ei];
            }
            pm.mid.ctrl[pi]   = em->mid.ctrl[ei];
            pm.spine.ctrl[pi] = em->spine.ctrl[ei];
        }
        em->partner[k]    = j;
        em->partnerEnd[k] = pk;
        return true;
    }
    return false;
}

// The part of curve b from p0 to p1 (both on b or its extension), with the
// ends set exactly so trims match the curve's points.
static bool SubCurve(const SBezier &b, Vector p0, Vector p1, SBezier *out) {
    if(!b.Reparameterized(ParamOn(b, p0), ParamOn(b, p1), out)) return false;
    out->ctrl[0] = p0;
    out->ctrl[out->deg] = p1;
    return true;
}

// Fillet or chamfer surface from rows eA, (mid,) eB over [tSrf[0], tSrf[1]],
// facing outward: roughly along nA + nB.
static bool MakeFilletSurface(EdgeMod *em, Vector nA, Vector nB) {
    SBezier e, a, b;
    double t0 = em->tSrf[0], t1 = em->tSrf[1];
    if(!em->mid.Reparameterized(t0, t1, &e) ||
       !em->off[0].Reparameterized(t0, t1, &a) ||
       !em->off[1].Reparameterized(t0, t1, &b))
    {
        return false;
    }

    SSurface s = {};
    s.degm = e.deg;
    s.degn = em->chamfer ? 1 : 2;
    for(int i = 0; i <= s.degm; i++) {
        s.ctrl[i][0]   = a.ctrl[i];
        s.weight[i][0] = a.weight[i];
        if(!em->chamfer) {
            s.ctrl[i][1]   = e.ctrl[i];
            s.weight[i][1] = e.weight[i] * em->w;
        }
        s.ctrl[i][s.degn]   = b.ctrl[i];
        s.weight[i][s.degn] = b.weight[i];
    }
    if(s.NormalAt(0.5, 0.5).Dot(nA.Plus(nB)) < 0) s.Reverse();
    s.color = RGBi(100, 100, 100);
    em->fillet = s;
    return true;
}

// End curve at end k, from cut[0][k] to cut[1][k]: a line for a chamfer, a
// circular arc of the ball (or, on an end face at an angle, its projection,
// an ellipse) for a fillet. The middle control point is on the middle row.
// Not used at miters, whose ends are pieces.
static void MakeEndCurve(EdgeMod *em, int k) {
    if(em->chamfer) {
        em->endC[k] = SBezier::From(em->cut[0][k], em->cut[1][k]);
    } else {
        Vector mid;
        if(em->kind[k] == END_FACE) {
            mid = em->endMid[k];
        } else {
            mid = em->mid.PointAt(em->tSrf[k]);
        }
        em->endC[k] = SBezier::From(Vector4::From(1.0, em->cut[0][k]),
                                    Vector4::From(em->w, mid),
                                    Vector4::From(1.0, em->cut[1][k]));
    }
}

static int FindOrAddRecut(std::vector<Recut> *rcs, const Piece &pc) {
    for(size_t i = 0; i < rcs->size(); i++) {
        const Piece &q = (*rcs)[i].pc;
        if(q.face[0].v == pc.face[0].v && q.trim[0] == pc.trim[0]) return (int)i;
    }
    Recut rc = {};
    rc.pc     = pc;
    rc.start  = pc.start;
    rc.finish = pc.finish;
    rcs->push_back(rc);
    return (int)rcs->size() - 1;
}

// Move the end of neighbor piece pc that is at vertex v to the cut point.
static bool SetRecutEnd(std::vector<Recut> *rcs, const Piece &pc, Vector v, Vector cut,
                        int mod) {
    Recut *rc = &(*rcs)[FindOrAddRecut(rcs, pc)];
    rc->mod = mod;
    // At a tangent joint or a miter both fillets cut g at the same point.
    if(pc.start.Equals(v)) {
        if(!rc->start.Equals(v) && !rc->start.Equals(cut)) return false;
        rc->start = cut;
    } else if(pc.finish.Equals(v)) {
        if(!rc->finish.Equals(v) && !rc->finish.Equals(cut)) return false;
        rc->finish = cut;
    } else {
        return false;
    }
    return true;
}

// A curve kept as points only, not exact, as Booleans make for intersection
// curves.
static hSCurve AddPwlCurve(SShell *sh, const std::vector<Vector> &pts,
                           hSSurface sa, hSSurface sb)
{
    SCurve sc = {};
    sc.isExact = false;
    for(size_t i = 0; i < pts.size(); i++) {
        SCurvePt pt = {};
        pt.p      = pts[i];
        pt.vertex = (i == 0) || (i == pts.size() - 1);
        sc.pts.Add(&pt);
    }
    sc.surfA  = sa;
    sc.surfB  = sb;
    return sh->curve.AddAndAssignId(&sc);
}

static hSCurve AddCurve(SShell *sh, const SBezier &b, hSSurface sa, hSSurface sb) {
    SCurve sc = {};
    sc.isExact = true;
    sc.exact   = b;
    b.MakePwlInto(&sc.pts);
    sc.surfA  = sa;
    sc.surfB  = sb;
    return sh->curve.AddAndAssignId(&sc);
}

// A trim on curve hc from start to finish, where the curve itself runs from
// curveStart.
static STrimBy MakeTrim(hSCurve hc, Vector start, Vector finish, Vector curveStart) {
    STrimBy stb = {};
    stb.curve     = hc;
    stb.start     = start;
    stb.finish    = finish;
    stb.backwards = !start.Equals(curveStart);
    return stb;
}

// The same edge as seen from the surface on the other side.
static STrimBy ReverseTrim(const STrimBy &t) {
    STrimBy r = t;
    r.start     = t.finish;
    r.finish    = t.start;
    r.backwards = !t.backwards;
    return r;
}

static bool AddToCorner(std::vector<Corner> *corners, Vector v, int i, int k) {
    Corner *c = NULL;
    for(Corner &cc : *corners) {
        if(cc.vtx.Equals(v)) c = &cc;
    }
    if(c == NULL) {
        Corner nc = {};
        nc.vtx = v;
        corners->push_back(nc);
        c = &corners->back();
    }
    if(c->n >= 3) return false;
    c->mod[c->n] = i;
    c->end[c->n] = k;
    c->n++;
    return true;
}

// The corner's three points: the cut points of the three edges, each shared
// by two of them.
static bool CornerPoints(std::vector<EdgeMod> &mods, Corner *c) {
    if(c->n != 3) return false;
    EdgeMod *em0 = &mods[c->mod[0]],
            *em1 = &mods[c->mod[1]];
    int k0 = c->end[0], k1 = c->end[1];
    c->p[0] = em0->cut[0][k0];
    c->p[1] = em0->cut[1][k0];
    if(!em1->cut[0][k1].Equals(c->p[0]) && !em1->cut[0][k1].Equals(c->p[1])) {
        c->p[2] = em1->cut[0][k1];
    } else {
        c->p[2] = em1->cut[1][k1];
    }
    return true;
}

// The flat triangle closing three chamfers at a corner. It faces the same
// way as the chamfers.
static bool MakeChamferCorner(std::vector<EdgeMod> &mods, Corner *c) {
    if(!CornerPoints(mods, c)) return false;
    Vector p0 = c->p[0], p1 = c->p[1], p2 = c->p[2];
    EdgeMod *em0 = &mods[c->mod[0]];
    Vector mid = em0->endC[c->end[0]].PointAt(0.5);
    Vector nChamfer = SurfaceNormalNear(&em0->fillet, mid);
    SSurface srf = SSurface::FromPlane(p0, p1.Minus(p0), p2.Minus(p0));
    if(srf.NormalAt(0.25, 0.25).Dot(nChamfer) < 0) {
        srf = SSurface::FromPlane(p0, p2.Minus(p0), p1.Minus(p0));
    }
    srf.color = RGBi(100, 100, 100);
    c->sphere   = false;
    c->patch[0] = srf;
    for(int m = 0; m < 3; m++) c->side[m] = 0;
    return true;
}

// The sphere patch closing three fillets at a corner. The ball's center is
// on all three spines; the patch faces the same way as the fillets.
static bool MakeSphereCorner(std::vector<EdgeMod> &mods, Corner *c) {
    if(!CornerPoints(mods, c)) return false;
    Vector center = mods[c->mod[0]].spine.PointAt(mods[c->mod[0]].tSrf[c->end[0]]);
    for(int m = 1; m < 3; m++) {
        EdgeMod *em = &mods[c->mod[m]];
        if(!em->spine.PointAt(em->tSrf[c->end[m]]).Equals(center)) {
            dbp("fillet: the three spines don't meet at the corner");
            return false;
        }
    }
    EdgeMod *em0 = &mods[c->mod[0]];
    Vector q  = em0->endC[c->end[0]].PointAt(0.5),
           nf = SurfaceNormalNear(&em0->fillet, q);
    bool outward = nf.Dot(q.Minus(center)) > 0;
    if(!SphereTrianglePatch(center, c->p, outward, c->patch, c->arc, &c->t)) {
        dbp("fillet: can't build the sphere patch");
        return false;
    }
    // Which band each fillet's end curve borders: side i runs p[i] to p[i+1].
    for(int m = 0; m < 3; m++) {
        EdgeMod *em = &mods[c->mod[m]];
        int k = c->end[m];
        c->side[m] = -1;
        for(int i = 0; i < 3; i++) {
            Vector a = c->p[i], b = c->p[(i + 1) % 3];
            if((em->cut[0][k].Equals(a) && em->cut[1][k].Equals(b)) ||
               (em->cut[0][k].Equals(b) && em->cut[1][k].Equals(a)))
            {
                c->side[m] = i;
            }
        }
        if(c->side[m] < 0) return false;
    }
    c->sphere = true;
    return true;
}

// An edge left out after it failed: the piece's trim on its first face.
struct DroppedEdge {
    hSSurface face;
    int       trim;
};

// Step 1: an EdgeMod for each piece of each curve GetEdgeModifier() picks,
// except those dropped. A flat quadratic or cubic gives several.
static void CollectEdges(SShell *sh, const std::vector<DroppedEdge> &dropped,
                         std::vector<EdgeMod> *mods)
{
    // Loop over the original curves only.
    int ncurves = sh->curve.n;
    for(int i = 0; i < ncurves; i++) {
        SCurve *sc = &sh->curve[i];
        double m = sh->GetEdgeModifier(*sc);
        if(fabs(m) < LENGTH_EPS) continue;
        hSCurve hc = sc->h;
        hSSurface hfaces[2] = { sc->surfA, sc->surfB };
        if(!sc->isExact) {
            dbp("fillet: edge is not exact");
            continue;
        }
        // Each trim on this curve is (one side of) one piece of it. The
        // curve may be used on only one face, the other face using a copy.
        for(int fi = 0; fi < 2; fi++) {
        SSurface *sa = sh->surface.FindById(hfaces[fi]);
        for(int ti = 0; ti < sa->trim.n; ti++) {
            if(sa->trim[ti].curve.v != hc.v) continue;
            if(FindEdgeModAt(*mods, hfaces[fi], ti) >= 0) continue;
            Piece pc;
            if(!GetPiece(sh, hfaces[fi], ti, &pc)) {
                dbp("fillet: edge piece isn't trimmed on both faces");
                continue;
            }
            bool skip = false;
            for(const DroppedEdge &d : dropped) {
                if(d.face.v == pc.face[0].v && d.trim == pc.trim[0]) skip = true;
            }
            if(skip) continue;
            EdgeMod em = {};
            em.r       = fabs(m);
            em.chamfer = (m < 0);
            em.e       = pc.b;
            em.face[0] = pc.face[0];
            em.face[1] = pc.face[1];
            em.trim[0] = pc.trim[0];
            em.trim[1] = pc.trim[1];
            em.origCurve[0] = pc.hc[0];
            em.origCurve[1] = pc.hc[1];
            em.join[0] = em.join[1] = -1;
            // A flat quadratic or cubic is offset only approximately, so
            // split it into pieces, each offset on its own. The ends stay
            // exactly at the original vertices.
            Vector pn;
            int np = FlatPolyCurve(pc.b, &pn) ? POLY_PIECES : 1;
            SBezier rest = pc.b;
            for(int p = 0; p < np; p++) {
                SBezier part = rest;
                if(p < np - 1) {
                    SBezier after;
                    rest.SplitAt(1.0 / (np - p), &part, &after);
                    rest = after;
                }
                if(p == 0)      part.ctrl[0]        = pc.b.ctrl[0];
                if(p == np - 1) part.ctrl[part.deg] = pc.b.ctrl[pc.b.deg];
                EdgeMod pe = em;
                pe.e = part;
                if(p > 0) {
                    pe.join[0] = (int)mods->size() - 1;
                    mods->back().join[1] = (int)mods->size();
                }
                mods->push_back(pe);
            }
        }
        }
    }
}

// SetUpEdges() and BuildEdges() run each step for every edge and add the
// index of each EdgeMod that fails to bad. They stop after a step where any
// failed, since the later steps depend on it.

// Steps 2-4: offset curves, vertices and cut points. Read only.
static void SetUpEdges(SShell *sh, std::vector<EdgeMod> &mods, std::vector<int> *bad) {
    for(size_t i = 0; i < mods.size(); i++) {
        if(!SetUpSections(sh, &mods[i])) bad->push_back((int)i);
    }
    if(!bad->empty()) return;
    for(size_t i = 0; i < mods.size(); i++) {
        bool ok0 = SetUpEnd(sh, mods, &mods[i], 0),
             ok1 = SetUpEnd(sh, mods, &mods[i], 1);
        if(!ok0 || !ok1) bad->push_back((int)i);
    }
    if(!bad->empty()) return;
    for(size_t i = 0; i < mods.size(); i++) {
        for(int k = 0; k < 2; k++) {
            if(mods[i].kind[k] == END_FACE || mods[i].kind[k] == CORNER ||
               mods[i].kind[k] == JOIN || mods[i].kind[k] == NOTCH) continue;
            if(!FindPartnerEnd(mods, (int)i, k)) {
                dbp("fillet: modified neighbors don't meet");
                bad->push_back((int)i);
            }
        }
    }
    if(!bad->empty()) return;
    for(size_t i = 0; i < mods.size(); i++) {
        for(int k = 0; k < 2; k++) {
            if(mods[i].kind[k] != MITER) continue;
            bool ok = mods[i].pieceExact[k] ? ExactMiterEnd(sh, mods, (int)i, k)
                                            : TraceMiterEnd(sh, mods, (int)i, k);
            if(!ok) {
                dbp("fillet: can't build the miter");
                bad->push_back((int)i);
            }
        }
    }
    if(!bad->empty()) return;
    for(size_t i = 0; i < mods.size(); i++) {
        for(int k = 0; k < 2; k++) {
            if(mods[i].kind[k] == MITER &&
               mods[i].partner[k] > (int)i && !PairTracedMiter(mods, (int)i, k)) {
                bad->push_back((int)i);
            }
        }
    }
}

// Step 5: build all the new geometry. Still read only. Unmodified neighbors
// are re-cut where the offsets meet them.
// The patch made by turning end curve endA (of fillet surface filletA)
// about the line through pt along axis, until it lands on endB. topA and
// topB are the curves' ends on the face the two fillets share; the patch's
// side between them goes to that face as c->topArc. The patch faces the
// same way as the fillet. Less than 180 degrees.
static bool TurnedPatch(Corner *c, const SBezier &endA, const SBezier &endB,
                        const SSurface &filletA, Vector pt, Vector axis,
                        Vector topA, Vector topB)
{
    // a's end curve must lie in a plane through the axis.
    SBezier prof = endA;
    Vector ua = topA.Minus(topA.ClosestPointOnLine(pt, axis)),
           ub = topB.Minus(topB.ClosestPointOnLine(pt, axis));
    Vector np = (ua.Cross(axis)).WithMagnitude(1.0);
    for(int i = 0; i <= prof.deg; i++) {
        if(fabs((prof.ctrl[i].Minus(pt)).Dot(np)) > LENGTH_EPS) {
            dbp("fillet: turned patch: end cross-section not through the axis");
            return false;
        }
    }
    double cosT = ua.WithMagnitude(1.0).Dot(ub.WithMagnitude(1.0));
    double theta = acos(max(-1.0, min(1.0, cosT)));
    if(theta < 1e-6 || theta > PI - 1e-3) {
        dbp("fillet: turned patch: can't turn through %.1f degrees", theta * 180 / PI);
        return false;
    }
    if(!topA.RotatedAbout(pt, axis, theta).Equals(topB)) theta = -theta;
    for(int i = 0; i <= prof.deg; i += prof.deg) {
        Vector q = prof.ctrl[i].RotatedAbout(pt, axis, theta);
        if(!q.Equals(endB.Start()) && !q.Equals(endB.Finish())) {
            dbp("fillet: turned patch: the turned cross-section misses the other");
            return false;
        }
    }

    // Facing the same way as the fillets.
    Vector q  = prof.PointAt(0.5),
           nf = SurfaceNormalNear((SSurface *)&filletA, q);
    SSurface srf = SSurface::FromRevolutionOf(&prof, pt, axis, 0, theta, 0, 0);
    if(srf.NormalAt(0.5, 0.0).Dot(nf) < 0) {
        prof.Reverse();
        srf = SSurface::FromRevolutionOf(&prof, pt, axis, 0, theta, 0, 0);
    }
    srf.color = RGBi(100, 100, 100);

    // The arc on the shared face is the patch's side at that end of the
    // profile.
    int it = prof.Start().Equals(topA) ? 0 : prof.deg;
    c->topArc = SBezier::From(Vector4::From(srf.weight[it][0], srf.ctrl[it][0]),
                              Vector4::From(srf.weight[it][1], srf.ctrl[it][1]),
                              Vector4::From(srf.weight[it][2], srf.ctrl[it][2]));
    c->topArc.ctrl[0] = topA;
    c->topArc.ctrl[2] = topB;
    c->top[0] = topA;
    c->top[1] = topB;

    c->patch[0] = srf;
    for(int m = 0; m < c->n; m++) c->side[m] = 0;
    c->sphere = false;
    c->torus  = true;
    return true;
}

// Is this corner mixed: one edge convex and two concave, or the reverse?
static int OddCornerMember(const std::vector<EdgeMod> &mods, const Corner *c) {
    for(int m = 0; m < 3; m++) {
        bool cm = mods[c->mod[m]].convex;
        if(mods[c->mod[(m + 1) % 3]].convex != cm &&
           mods[c->mod[(m + 2) % 3]].convex != cm) return m;
    }
    return -1;
}

// The patch closing a mixed corner. The two fillets of one kind (a and b)
// wrap around the odd one's: their end cross-sections lie in planes through
// its spine, a straight line, and the patch turns a's about it to b's, a
// piece of a torus. Its four sides: a's and b's end curves, the odd fillet's
// end curve, and a new arc on the face a and b share.
static bool MakeTorusCorner(std::vector<EdgeMod> &mods, Corner *c) {
    int odd = OddCornerMember(mods, c);
    if(odd < 0) return false;
    int ia = (odd + 1) % 3, ib = (odd + 2) % 3;
    EdgeMod *eo = &mods[c->mod[odd]],
            *ea = &mods[c->mod[ia]],
            *eb = &mods[c->mod[ib]];
    int ko = c->end[odd], ka = c->end[ia], kb = c->end[ib];
    if(eo->spine.deg != 1) {
        dbp("fillet: a mixed corner needs a straight odd edge");
        return false;
    }
    Vector pt   = eo->spine.Start(),
           axis = (eo->spine.Finish().Minus(pt)).WithMagnitude(1.0);

    // Each wrapping fillet's cut not shared with the odd one is on the face
    // a and b share.
    Vector topA = ea->cut[0][ka], topB = eb->cut[0][kb];
    for(int s = 0; s < 2; s++) {
        if(ea->cut[s][ka].Equals(eo->cut[0][ko]) || ea->cut[s][ka].Equals(eo->cut[1][ko])) {
            topA = ea->cut[1 - s][ka];
        }
        if(eb->cut[s][kb].Equals(eo->cut[0][ko]) || eb->cut[s][kb].Equals(eo->cut[1][ko])) {
            topB = eb->cut[1 - s][kb];
        }
    }
    c->topFace.v = 0;
    for(int s = 0; s < 2; s++) {
        if(ea->face[s].v == eb->face[0].v || ea->face[s].v == eb->face[1].v) {
            c->topFace = ea->face[s];
        }
    }
    if(c->topFace.v == 0) return false;

    return TurnedPatch(c, ea->endC[ka], eb->endC[kb], ea->fillet, pt, axis,
                       topA, topB);
}


// Two fillets ending at a notch (NOTCH): a sharp reflex corner where their
// offsets never meet. Both end at the vertex, with cross-sections in planes
// through g, the straight edge between their other faces. Turning one about
// g to the other closes the gap behind the vertex: a horn torus (a cone for
// chamfers) with its point on g, where the two fillets touch g.
static bool MakeNotchCorner(std::vector<EdgeMod> &mods, Corner *c) {
    if(c->n != 2) return false;
    EdgeMod *ea = &mods[c->mod[0]],
            *eb = &mods[c->mod[1]];
    int ka = c->end[0], kb = c->end[1];
    if(eb->kind[kb] != NOTCH) return false;
    int sa = ea->modSide[ka], sb = eb->modSide[kb];
    if(ea->face[sa].v != eb->face[sb].v) return false;
    if(!ea->cut[1 - sa][ka].Equals(eb->cut[1 - sb][kb])) {
        dbp("fillet: notch: the fillets don't meet on g");
        return false;
    }
    const SBezier &g = ea->nb[1 - sa][ka].b;
    Vector pt   = ea->vtx[ka],
           axis = (g.Finish().Minus(g.Start())).WithMagnitude(1.0);
    c->topFace = ea->face[sa];
    return TurnedPatch(c, ea->endC[ka], eb->endC[kb], ea->fillet, pt, axis,
                       ea->cut[sa][ka], eb->cut[sb][kb]);
}

static void BuildEdges(SShell *sh, std::vector<EdgeMod> &mods,
                       std::vector<Recut> *recuts, std::vector<Corner> *corners,
                       std::vector<int> *bad)
{
    for(size_t i = 0; i < mods.size(); i++) {
        EdgeMod &em = mods[i];
        bool ok = true;
        for(int k = 0; k < 2; k++) {
            for(int s = 0; s < 2; s++) {
                if(em.kind[k] == CORNER || em.kind[k] == JOIN) continue;
                if(em.kind[k] != END_FACE && em.modSide[k] == s) continue;
                if(em.kind[k] == MITER && !em.cutsG[k]) continue;
                if(!SetRecutEnd(recuts, em.nb[s][k], em.vtx[k], em.cut[s][k], (int)i)) {
                    dbp("fillet: neighbor cut twice at one end");
                    ok = false;
                }
            }
            if(em.kind[k] != MITER) MakeEndCurve(&em, k);
        }
        Vector mid = em.e.PointAt(0.5);
        Vector n0 = SurfaceNormalNear(sh->surface.FindById(em.face[0]), mid),
               n1 = SurfaceNormalNear(sh->surface.FindById(em.face[1]), mid);
        if(ok && (!SubCurve(em.off[0], em.cut[0][0], em.cut[0][1], &em.newOff[0]) ||
                  !SubCurve(em.off[1], em.cut[1][0], em.cut[1][1], &em.newOff[1]) ||
                  !MakeFilletSurface(&em, n0, n1)))
        {
            dbp("fillet: can't build curves or surface");
            ok = false;
        }
        if(!ok) bad->push_back((int)i);
    }
    if(!bad->empty()) return;
    for(Recut &rc : *recuts) {
        if(!SubCurve(rc.pc.b, rc.start, rc.finish, &rc.b)) {
            dbp("fillet: can't re-cut neighbor");
            bad->push_back(rc.mod);
        }
    }
    if(!bad->empty()) return;
    for(size_t i = 0; i < mods.size(); i++) {
        for(int k = 0; k < 2; k++) {
            if(mods[i].kind[k] != CORNER && mods[i].kind[k] != NOTCH) continue;
            if(!AddToCorner(corners, mods[i].vtx[k], (int)i, k)) {
                dbp("fillet: more than three edges at a corner");
                bad->push_back((int)i);
            }
        }
    }
    if(!bad->empty()) return;
    for(Corner &c : *corners) {
        bool ok;
        if(mods[c.mod[0]].kind[c.end[0]] == NOTCH) {
            ok = MakeNotchCorner(mods, &c);
        } else if(OddCornerMember(mods, &c) >= 0) {
            ok = MakeTorusCorner(mods, &c);
        } else {
            ok = mods[c.mod[0]].chamfer ? MakeChamferCorner(mods, &c)
                                        : MakeSphereCorner(mods, &c);
        }
        if(!ok) {
            dbp("fillet: can't build corner");
            bad->push_back(c.mod[0]);
        }
    }
}

void SShell::ModifyEdges()
{
    // Everything up to step 6 is read only, so the edges that can't be done
    // are left out (with all their pieces) and the rest are set up again
    // from the start: their neighbors were set up expecting them to be
    // modified.
    std::vector<EdgeMod> mods;
    std::vector<Recut> recuts;
    std::vector<Corner> corners;
    std::vector<DroppedEdge> dropped;
    for(;;) {
        mods.clear();
        recuts.clear();
        corners.clear();
        CollectEdges(this, dropped, &mods);
        if(mods.empty()) return;
        std::vector<int> bad;
        SetUpEdges(this, mods, &bad);
        if(bad.empty()) BuildEdges(this, mods, &recuts, &corners, &bad);
        if(bad.empty()) break;
        // At a corner that fails, both edges usually fail; once one is left
        // out the other may work, ending on a face instead. So leave out
        // only one edge at each vertex per pass.
        std::vector<Vector> ends;
        for(int i : bad) {
            const EdgeMod &em = mods[i];
            bool already = false;
            for(const DroppedEdge &d : dropped) {
                if(d.face.v == em.face[0].v && d.trim == em.trim[0]) already = true;
            }
            if(already) continue;
            Vector a = em.e.Start(), b = em.e.Finish();
            bool near = false;
            for(Vector &v : ends) {
                if(v.Equals(a) || v.Equals(b)) near = true;
            }
            if(near) continue;
            ends.push_back(a);
            ends.push_back(b);
            dbp("fillet: leaving out the edge piece from (%.3f, %.3f, %.3f) to "
                "(%.3f, %.3f, %.3f)", a.x, a.y, a.z, b.x, b.y, b.z);
            dropped.push_back({ em.face[0], em.trim[0] });
        }
    }

    // 6. Change the shell. Add surfaces and curves first, then rewrite trims,
    // looking things up by handle each time since the lists can reallocate.
    for(EdgeMod &em : mods) {
        em.hFillet = surface.AddAndAssignId(&em.fillet);
    }
    for(Corner &c : corners) {
        for(int i = 0; i < (c.sphere ? 3 : 1); i++) {
            c.h[i] = surface.AddAndAssignId(&c.patch[i]);
        }
        for(int m = 0; m < c.n; m++) {
            mods[c.mod[m]].sC[c.end[m]] = c.h[c.side[m]];
        }
    }
    for(Recut &rc : recuts) {
        rc.newh = AddCurve(this, rc.b, rc.pc.face[0], rc.pc.face[1]);
    }
    for(EdgeMod &em : mods) {
        for(int s = 0; s < 2; s++) {
            em.hNew[s] = AddCurve(this, em.newOff[s], em.face[s], em.hFillet);
        }
    }
    // End curves. Where two fillets meet they share one, made by the
    // EdgeMod that comes first.
    for(size_t i = 0; i < mods.size(); i++) {
        EdgeMod &em = mods[i];
        for(int k = 0; k < 2; k++) {
            if(em.kind[k] == MITER) {
                // The fillet with the face piece (or the first, if neither
                // has one) makes the shared miter, and its face piece.
                EdgeMod &pm = mods[em.partner[k]];
                int pk = em.partnerEnd[k];
                bool owner = em.nPiece[k] == 2 ||
                             (pm.nPiece[pk] == 1 && em.partner[k] > (int)i);
                if(!owner) continue;
                for(int n = 0; n < em.nPiece[k]; n++) {
                    hSSurface other = em.pieceOnFace[k][n] ? em.pieceFace[k] : pm.hFillet;
                    if(em.pieceExact[k]) {
                        em.hPiece[k][n] = AddCurve(this, em.pieceCurve[k][n],
                                                   em.hFillet, other);
                    } else {
                        em.hPiece[k][n] = AddPwlCurve(this, em.piecePts[k][n],
                                                      em.hFillet, other);
                    }
                    if(!em.pieceOnFace[k][n]) pm.hPiece[pk][0] = em.hPiece[k][n];
                }
            } else if(!em.endPts[k].empty()) {
                em.hEndC[k] = AddPwlCurve(this, em.endPts[k], em.sC[k], em.hFillet);
            } else if(em.kind[k] == END_FACE || em.kind[k] == CORNER ||
                      em.kind[k] == NOTCH) {
                em.hEndC[k] = AddCurve(this, em.endC[k], em.sC[k], em.hFillet);
            } else if(em.partner[k] > (int)i) {
                EdgeMod &pm = mods[em.partner[k]];
                em.hEndC[k] = AddCurve(this, em.endC[k], em.hFillet, pm.hFillet);
                pm.hEndC[em.partnerEnd[k]] = em.hEndC[k];
            }
        }
    }

    for(EdgeMod &em : mods) {
        // A and B: the trim on e moves to the offset curve, same direction.
        // The fillet gets the reverse.
        STrimBy t[2];
        for(int s = 0; s < 2; s++) {
            SSurface *srf = surface.FindById(em.face[s]);
            bool bk = srf->trim[em.trim[s]].backwards;
            Vector p0 = bk ? em.cut[s][1] : em.cut[s][0],
                   p1 = bk ? em.cut[s][0] : em.cut[s][1];
            t[s] = MakeTrim(em.hNew[s], p0, p1, em.cut[s][0]);
            // The pieces of a split edge share its trim: the first takes it
            // over and the others add theirs, in the same direction.
            if(em.join[0] >= 0) {
                srf->trim.Add(&t[s]);
            } else {
                srf->trim[em.trim[s]] = t[s];
            }
            STrimBy rt = ReverseTrim(t[s]);
            surface.FindById(em.hFillet)->trim.Add(&rt);
        }

        // End curves. The fillet's trims form a loop: the reversed trim on
        // side 0 finishes at t[0].start, at one end, so the end trim there
        // runs from cut[0] to cut[1], and the other one from cut[1] to
        // cut[0]. An end face or corner patch gets the reverse; a partner
        // makes its own.
        for(int k = 0; k < 2; k++) {
            bool from0 = t[0].start.Equals(em.cut[0][k]);
            if(em.kind[k] == MITER) {
                // The pieces run from cut[0] to cut[1]; walk them in the
                // loop's direction.
                Vector ends[3];
                int np = em.nPiece[k];
                ends[0]  = em.cut[0][k];
                ends[np] = em.cut[1][k];
                if(np == 2) ends[1] = em.xPt[k];
                for(int m = 0; m < np; m++) {
                    int n = from0 ? m : (np - 1 - m);
                    Vector a = from0 ? ends[n] : ends[n + 1],
                           b = from0 ? ends[n + 1] : ends[n];
                    SCurve *pc = curve.FindById(em.hPiece[k][n]);
                    STrimBy tp = MakeTrim(em.hPiece[k][n], a, b, pc->pts[0].p);
                    surface.FindById(em.hFillet)->trim.Add(&tp);
                    if(em.pieceOnFace[k][n]) {
                        STrimBy tc = ReverseTrim(tp);
                        surface.FindById(em.pieceFace[k])->trim.Add(&tc);
                    }
                }
                continue;
            }
            Vector c0 = from0 ? em.cut[0][k] : em.cut[1][k],
                   c1 = from0 ? em.cut[1][k] : em.cut[0][k];
            SCurve *ec = curve.FindById(em.hEndC[k]);
            STrimBy tf = MakeTrim(em.hEndC[k], c0, c1, ec->pts[0].p);
            surface.FindById(em.hFillet)->trim.Add(&tf);
            if(em.kind[k] == END_FACE || em.kind[k] == CORNER || em.kind[k] == NOTCH) {
                STrimBy tc = ReverseTrim(tf);
                surface.FindById(em.sC[k])->trim.Add(&tc);
            }
        }
    }

    // Torus corners: the arc on the face the wrapping fillets share joins
    // their trims there, running on from the one that ends at it.
    for(Corner &c : corners) {
        if(!c.torus) continue;
        c.hTopArc = AddCurve(this, c.topArc, c.topFace, c.h[0]);
        SSurface *top = surface.FindById(c.topFace);
        bool fromA = false;
        for(STrimBy &stb : top->trim) {
            if(stb.finish.Equals(c.top[0])) fromA = true;
        }
        Vector a = fromA ? c.top[0] : c.top[1],
               b = fromA ? c.top[1] : c.top[0];
        STrimBy t = MakeTrim(c.hTopArc, a, b, c.top[0]);
        top->trim.Add(&t);
        STrimBy rt = ReverseTrim(t);
        surface.FindById(c.h[0])->trim.Add(&rt);
    }

    // Sphere corners: each band now has its side's trim, the reverse of the
    // fillet's. Add the arcs to the incenter, each shared by two bands, and
    // close each band's loop in the direction its side trim runs.
    for(Corner &c : corners) {
        if(!c.sphere) continue;
        for(int i = 0; i < 3; i++) {
            c.hArc[i] = AddCurve(this, c.arc[i], c.h[(i + 2) % 3], c.h[i]);
        }
        for(int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            SSurface *band = surface.FindById(c.h[i]);
            bool forward = band->trim[0].start.Equals(c.p[i]);
            STrimBy t0, t1;
            if(forward) {
                // p[i] -> p[j] -> t -> p[i]
                t0 = MakeTrim(c.hArc[j], c.p[j], c.t, c.p[j]);
                t1 = MakeTrim(c.hArc[i], c.t, c.p[i], c.p[i]);
            } else {
                // p[j] -> p[i] -> t -> p[j]
                t0 = MakeTrim(c.hArc[i], c.p[i], c.t, c.p[i]);
                t1 = MakeTrim(c.hArc[j], c.t, c.p[j], c.p[j]);
            }
            band->trim.Add(&t0);
            band->trim.Add(&t1);
        }
    }

    // Neighbors: point each piece's two trims at its re-cut curve. Other
    // pieces of the same curve keep it.
    for(Recut &rc : recuts) {
        for(int i = 0; i < 2; i++) {
            STrimBy *stb = &surface.FindById(rc.pc.face[i])->trim[rc.pc.trim[i]];
            bool along = stb->start.Equals(rc.pc.start);
            Vector a = along ? rc.start : rc.finish,
                   b = along ? rc.finish : rc.start;
            *stb = MakeTrim(rc.newh, a, b, rc.start);
        }
    }

    // Remove the curves of modified edges and re-cut neighbors that no trim
    // uses any more. Flags are indexed by curve handle, which are small
    // numbers given out in order. SCurve has no tag, so copy the live curves
    // to a new list, which takes over their points.
    uint32_t maxh = 0;
    for(SCurve &sc : curve) maxh = max(maxh, sc.h.v);
    std::vector<char> touched(maxh + 1, 0), used(maxh + 1, 0);
    for(EdgeMod &em : mods) {
        touched[em.origCurve[0].v] = 1;
        touched[em.origCurve[1].v] = 1;
    }
    for(Recut &rc : recuts) {
        touched[rc.pc.hc[0].v] = 1;
        touched[rc.pc.hc[1].v] = 1;
    }
    for(SSurface &srf : surface) {
        for(STrimBy &stb : srf.trim) used[stb.curve.v] = 1;
    }
    IdList<SCurve,hSCurve> kept = {};
    for(SCurve &sc : curve) {
        if(touched[sc.h.v] && !used[sc.h.v]) continue;
        kept.Add(&sc);
        sc.pts = {};
    }
    curve.Clear();
    kept.MoveSelfInto(&curve);
}

} // namespace SolveSpace
