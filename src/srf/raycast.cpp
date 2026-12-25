//-----------------------------------------------------------------------------
// Routines for ray-casting: intersecting a line segment or an infinite line
// with a surface or shell. Ray-casting against a shell is used for point-in-
// shell testing, and the intersection of edge line segments against surfaces
// is used to get rough surface-curve intersections, which are later refined
// numerically.
//
// Copyright 2008-2013 Jonathan Westhues.
//-----------------------------------------------------------------------------
#include "solvespace.h"

namespace SolveSpace {

// Dot product tolerance for perpendicular; this is on the direction cosine,
// so it's about 0.001 degrees.
const double SShell::DOTP_TOL = 1e-5;

extern int FLAG;


double SSurface::DepartureFromCoplanar() const {
    int i, j;
    int ia, ja, ib = 0, jb = 0, ic = 0, jc = 0;
    double best;

    // Grab three points to define a plane; first choose (0, 0) arbitrarily.
    ia = ja = 0;
    // Then the point farthest from pt a.
    best = VERY_NEGATIVE;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            if(i == ia && j == ja) continue;

            double dist = (ctrl[i][j]).Minus(ctrl[ia][ja]).Magnitude();
            if(dist > best) {
                best = dist;
                ib = i;
                jb = j;
            }
        }
    }
    // Then biggest magnitude of ab cross ac.
    best = VERY_NEGATIVE;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            if(i == ia && j == ja) continue;
            if(i == ib && j == jb) continue;

            double mag =
                ((ctrl[ia][ja].Minus(ctrl[ib][jb]))).Cross(
                 (ctrl[ia][ja].Minus(ctrl[i ][j ]))).Magnitude();
            if(mag > best) {
                best = mag;
                ic = i;
                jc = j;
            }
        }
    }

    Vector n = ((ctrl[ia][ja].Minus(ctrl[ib][jb]))).Cross(
                (ctrl[ia][ja].Minus(ctrl[ic][jc])));
    if(n.Magnitude() < LENGTH_EPS * LENGTH_EPS) {
        return 0.0;
    }
    n = n.WithMagnitude(1);
    double d = (ctrl[ia][ja]).Dot(n);

    // Finally, calculate the deviation from each point to the plane.
    double farthest = VERY_NEGATIVE;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            double dist = fabs(n.Dot(ctrl[i][j]) - d);
            if(dist > farthest) {
                farthest = dist;
            }
        }
    }
    return farthest;
}

bool SSurface::IsPlanar() const {
    if(degm != 1 || degn != 1) return false;
    Vector orig = ctrl[0][0],
           bu   = ctrl[1][0].Minus(orig),
           bv   = ctrl[0][1].Minus(orig);
    // SolveSpace's planar fast paths (UV trim projection, ClosestPointTo,
    // plane-plane clipping, and UV ear-clipping) require an affine (u, v) map,
    // i.e., a parallelogram control net. Non-planar hyperbolic paraboloids and
    // non-affine bilinear trapezoids must use the general curved-surface paths.
    if(!ctrl[1][1].Equals(orig.Plus(bu).Plus(bv))) return false;
    return bu.Cross(bv).Magnitude() > LENGTH_EPS * LENGTH_EPS;
}

void SSurface::WeightControlPoints() {
    int i, j;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            ctrl[i][j] = (ctrl[i][j]).ScaledBy(weight[i][j]);
        }
    }
}
void SSurface::UnWeightControlPoints() {
    int i, j;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            ctrl[i][j] = (ctrl[i][j]).ScaledBy(1.0/weight[i][j]);
        }
    }
}
void SSurface::CopyRowOrCol(bool row, int this_ij, SSurface *src, int src_ij) {
    if(row) {
        int j;
        for(j = 0; j <= degn; j++) {
            ctrl  [this_ij][j] = src->ctrl  [src_ij][j];
            weight[this_ij][j] = src->weight[src_ij][j];
        }
    } else {
        int i;
        for(i = 0; i <= degm; i++) {
            ctrl  [i][this_ij] = src->ctrl  [i][src_ij];
            weight[i][this_ij] = src->weight[i][src_ij];
        }
    }
}
void SSurface::BlendRowOrCol(bool row, int this_ij, SSurface *a, int a_ij,
                                                    SSurface *b, int b_ij)
{
    if(row) {
        int j;
        for(j = 0; j <= degn; j++) {
            Vector c = (a->ctrl  [a_ij][j]).Plus(b->ctrl  [b_ij][j]);
            double w = (a->weight[a_ij][j]   +   b->weight[b_ij][j]);
            ctrl  [this_ij][j] = c.ScaledBy(0.5);
            weight[this_ij][j] = w / 2;
        }
    } else {
        int i;
        for(i = 0; i <= degm; i++) {
            Vector c = (a->ctrl  [i][a_ij]).Plus(b->ctrl  [i][b_ij]);
            double w = (a->weight[i][a_ij]   +   b->weight[i][b_ij]);
            ctrl  [i][this_ij] = c.ScaledBy(0.5);
            weight[i][this_ij] = w / 2;
        }
    }
}
void SSurface::SplitInHalf(bool byU, SSurface *sa, SSurface *sb) {
    sa->degm = sb->degm = degm;
    sa->degn = sb->degn = degn;

    // by de Casteljau's algorithm in a projective space; so we must work
    // on points (w*x, w*y, w*z, w) so create a temporary copy
    SSurface st;
    st = *this;
    st.WeightControlPoints();

    switch(byU ? degm : degn) {
        case 1:
            sa->CopyRowOrCol (byU, 0, &st, 0);
            sb->CopyRowOrCol (byU, 1, &st, 1);

            sa->BlendRowOrCol(byU, 1, &st, 0, &st, 1);
            sb->BlendRowOrCol(byU, 0, &st, 0, &st, 1);
            break;

        case 2:
            sa->CopyRowOrCol (byU, 0, &st, 0);
            sb->CopyRowOrCol (byU, 2, &st, 2);

            sa->BlendRowOrCol(byU, 1, &st, 0, &st, 1);
            sb->BlendRowOrCol(byU, 1, &st, 1, &st, 2);

            sa->BlendRowOrCol(byU, 2, sa,   1, sb,   1);
            sb->BlendRowOrCol(byU, 0, sa,   1, sb,   1);
            break;

        case 3: {
            sa->CopyRowOrCol (byU, 0, &st, 0);
            sb->CopyRowOrCol (byU, 3, &st, 3);

            sa->BlendRowOrCol(byU, 1, &st, 0, &st, 1);
            sb->BlendRowOrCol(byU, 2, &st, 2, &st, 3);
            st. BlendRowOrCol(byU, 0, &st, 1, &st, 2); // use row/col 0 as scratch

            sa->BlendRowOrCol(byU, 2, sa,   1, &st,  0);
            sb->BlendRowOrCol(byU, 1, sb,   2, &st,  0);

            sa->BlendRowOrCol(byU, 3, sa,   2, sb,   1);
            sb->BlendRowOrCol(byU, 0, sa,   2, sb,   1);
            break;
        }

        default: ssassert(false, "Unexpected degree of spline");
    }

    sa->UnWeightControlPoints();
    sb->UnWeightControlPoints();
}

//-----------------------------------------------------------------------------
// Find all points where the indicated finite (if segment) or infinite (if not
// segment) line intersects our surface. Report them in uv space in the list.
// We first do a bounding box check; if the line doesn't intersect, then we're
// done. If it does, then we check how small our surface is. If it's big,
// then we subdivide into quarters and recurse. If it's small, then we refine
// by Newton's method and record the point.
//-----------------------------------------------------------------------------
void SSurface::AllPointsIntersectingUntrimmed(Vector a, Vector b,
                                              int *cnt, int *level,
                                              List<Inter> *l, bool asSegment,
                                              SSurface *sorig)
{
    // Test if the line intersects our axis-aligned bounding box; if no, then
    // no possibility of an intersection
    if(LineEntirelyOutsideBbox(a, b, asSegment)) return;

    if(*cnt > 2000) {
        dbp("!!! too many subdivisions (level=%d)!", *level);
        dbp("degm = %d degn = %d", degm, degn);
        return;
    }
    (*cnt)++;

    // If we might intersect, and the surface is small, then switch to Newton
    // iterations.
    if(DepartureFromCoplanar() < 0.2*SS.ChordTolMm()) {
        Vector p = (ctrl[0   ][0   ]).Plus(
                    ctrl[0   ][degn]).Plus(
                    ctrl[degm][0   ]).Plus(
                    ctrl[degm][degn]).ScaledBy(0.25);
        Inter inter;
        sorig->ClosestPointTo(p, &(inter.p.x), &(inter.p.y), /*mustConverge=*/false);
        if(sorig->PointIntersectingLine(a, b, &(inter.p.x), &(inter.p.y))) {
            Vector p = sorig->PointAt(inter.p.x, inter.p.y);
            // Debug check, verify that the point lies in both surfaces
            // (which it ought to, since the surfaces should be coincident)
            double u, v;
            ClosestPointTo(p, &u, &v);
            l->Add(&inter);
        } else {
            // Might not converge if line is almost tangent to surface...
            dbp("AllPointsIntersectingUntrimmed failed");
        }
        return;
    }

    // But the surface is big, so split it, alternating by u and v
    SSurface surf0, surf1;
    SplitInHalf((*level & 1) == 0, &surf0, &surf1);

    int nextLevel = (*level) + 1;
    (*level) = nextLevel;
    surf0.AllPointsIntersectingUntrimmed(a, b, cnt, level, l, asSegment, sorig);
    (*level) = nextLevel;
    surf1.AllPointsIntersectingUntrimmed(a, b, cnt, level, l, asSegment, sorig);
}

//-----------------------------------------------------------------------------
// Find all points where a line through a and b intersects our surface, and
// add them to the list. If seg is true then report only intersections that
// lie within the finite line segment (not including the endpoints); otherwise
// we work along the infinite line. And we report either just intersections
// inside the trim curve, or any intersection with u, v in [0, 1]. And we
// either disregard or report tangent points.
//-----------------------------------------------------------------------------
void SSurface::AllPointsIntersecting(Vector a, Vector b,
                                     List<SInter> *l,
                                     bool asSegment, bool trimmed, bool inclTangent,
                                     bool nearMiss)
{
    if(LineEntirelyOutsideBbox(a, b, asSegment)) return;

    Vector ba = b.Minus(a);
    double bam = ba.Magnitude();

    List<Inter> inters = {};

    // All the intersections between the line and the surface; either special
    // cases that we can quickly solve in closed form, or general numerical.
    Vector center, axis, start, finish;
    double radius;
    if(IsPlanar()) {
        // Against a plane, easy.
        Vector n = NormalAt(0.5, 0.5).WithMagnitude(1);
        double d = n.Dot(PointAt(0.5, 0.5));
        // Trim to line segment now if requested, don't generate points that
        // would just get discarded later.
        if(!asSegment ||
           (n.Dot(a) > d + LENGTH_EPS && n.Dot(b) < d - LENGTH_EPS) ||
           (n.Dot(b) > d + LENGTH_EPS && n.Dot(a) < d - LENGTH_EPS))
        {
            Vector p = Vector::AtIntersectionOfPlaneAndLine(n, d, a, b, NULL);
            Inter inter;
            ClosestPointTo(p, &(inter.p.x), &(inter.p.y));
            inters.Add(&inter);
        }
    } else if(IsCylinder(&axis, &center, &radius, &start, &finish)) {
        // This one can be solved in closed form too.
        Vector ab = b.Minus(a);
        if(axis.Cross(ab).Magnitude() < LENGTH_EPS) {
            // edge is parallel to axis of cylinder, no intersection points
            return;
        }
        // A coordinate system centered at the center of the circle, with
        // the edge under test horizontal
        Vector u, v, n = axis.WithMagnitude(1);
        u = (ab.Minus(n.ScaledBy(ab.Dot(n)))).WithMagnitude(1);
        v = n.Cross(u);
        Point2d ap = (a.Minus(center)).DotInToCsys(u, v, n).ProjectXy(),
                bp = (b.Minus(center)).DotInToCsys(u, v, n).ProjectXy(),
                sp = (start. Minus(center)).DotInToCsys(u, v, n).ProjectXy(),
                fp = (finish.Minus(center)).DotInToCsys(u, v, n).ProjectXy();

        double thetas = atan2(sp.y, sp.x), thetaf = atan2(fp.y, fp.x);

        Point2d ip[2];
        int ip_n = 0;
        // A line within LENGTH_EPS of the radius may still cross the circle
        // at two points much farther apart than that, since the half-chord is
        // sqrt(2*radius*(radius - distance)); e.g. 0.01 mm apart for a radius
        // of 50 mm. So decide on the half-chord, not on the distance.
        double xint = (fabs(ap.y) < radius) ? sqrt(radius*radius - ap.y*ap.y) : 0;
        if(xint > LENGTH_EPS) {
            // two intersections
            ip[0] = Point2d::From(-xint, ap.y);
            ip[1] = Point2d::From( xint, ap.y);
            ip_n = 2;
        } else if(fabs(fabs(ap.y) - radius) < LENGTH_EPS) {
            // tangent
            if(inclTangent) {
                ip[0] = Point2d::From(0, ap.y);
                ip_n = 1;
            }
        }
        int i;
        for(i = 0; i < ip_n; i++) {
            double t = (ip[i].Minus(ap)).DivProjected(bp.Minus(ap));
            // This is a point on the circle; but is it on the arc?
            Point2d pp = ap.Plus((bp.Minus(ap)).ScaledBy(t));
            double theta = atan2(pp.y, pp.x);
            double dp = WRAP_SYMMETRIC(theta  - thetas, 2*PI),
                   df = WRAP_SYMMETRIC(thetaf - thetas, 2*PI);
            double tol = LENGTH_EPS/radius;

            if((df > 0 && ((dp < -tol) || (dp > df + tol))) ||
               (df < 0 && ((dp >  tol) || (dp < df - tol))))
            {
                continue;
            }

            Vector p = a.Plus((b.Minus(a)).ScaledBy(t));

            Inter inter;
            ClosestPointTo(p, &(inter.p.x), &(inter.p.y));
            inters.Add(&inter);
        }
    } else {
        // General numerical solution by subdivision, fallback
        int cnt = 0, level = 0;
        AllPointsIntersectingUntrimmed(a, b, &cnt, &level, &inters, asSegment, this);
    }

    // Remove duplicate intersection points
    inters.ClearTags();
    int i, j;
    for(i = 0; i < inters.n; i++) {
        for(j = i + 1; j < inters.n; j++) {
            if(inters[i].p.Equals(inters[j].p)) {
                inters[j].tag = 1;
            }
        }
    }
    inters.RemoveTagged();

    for(i = 0; i < inters.n; i++) {
        Point2d puv = inters[i].p;

        // Make sure the point lies within the finite line segment
        Vector pxyz = PointAt(puv.x, puv.y);
        double t = (pxyz.Minus(a)).DivProjected(ba);
        if(asSegment && (t > 1 - LENGTH_EPS/bam || t < LENGTH_EPS/bam)) {
            continue;
        }
        // And that it's really on the line. ClosestPointTo() keeps (u, v) on
        // the patch, so where the line passes beyond the end of a cylinder we
        // got a point on its rim instead. Allow the chord tolerance, since the
        // face that meets us at the rim is trimmed by a pwl curve, and a ray
        // might go between that and the rim.
        if(pxyz.DistanceToLine(a, ba) > SS.ChordTolMm() + LENGTH_EPS) continue;

        // And that it lies inside our trim region
        Point2d dummy = { 0, 0 };
        SBspUv::Class c = (bsp) ? bsp->ClassifyPoint(puv, dummy, this) : SBspUv::Class::OUTSIDE;
        bool miss = (trimmed && c == SBspUv::Class::OUTSIDE);
        if(miss) {
            // A curved trim is approximated by its PWL version, which lies
            // inside the curve by up to chord tolerance; but a face that meets
            // it there may be exact, and a ray can pass between them and miss
            // the face where it should hit. A flag allows us to report those
            // near misses as a point on an edge.
            if(!nearMiss || !bsp ||
               bsp->MinimumDistanceToEdge(puv, this) > SS.ChordTolMm())
            {
                continue;
            }
        }

        // It does, so generate the intersection
        SInter si;
        si.p = pxyz;
        si.surfNormal = NormalAt(puv.x, puv.y);
        si.pinter = puv;
        si.srf = this;
        si.onEdge = (c != SBspUv::Class::INSIDE);
        si.nearMiss = miss;
        l->Add(&si);
    }

    inters.Clear();
}

void SShell::AllPointsIntersecting(Vector a, Vector b,
                                   List<SInter> *il,
                                   bool asSegment, bool trimmed, bool inclTangent,
                                   bool nearMiss)
{
    for(SSurface &ss : surface) {
        ss.AllPointsIntersecting(a, b, il,
            asSegment, trimmed, inclTangent, nearMiss);
    }
}



SShell::Class SShell::ClassifyRegion(Vector edge_n, Vector inter_surf_n,
                           Vector edge_surf_n) const
{
    double dot = inter_surf_n.DirectionCosineWith(edge_n);
    if(fabs(dot) < DOTP_TOL) {
        // The edge's surface and the edge-on-face surface
        // are coincident. Test the edge's surface normal
        // to see if it's with same or opposite normals.
        if(inter_surf_n.Dot(edge_surf_n) > 0) {
            return Class::SURF_COINC_SAME;
        } else {
            return Class::SURF_COINC_OPP;
        }
    } else if(dot > 0) {
        return Class::SURF_OUTSIDE;
    } else {
        return Class::SURF_INSIDE;
    }
}

//-----------------------------------------------------------------------------
// Does the given point lie on our shell? There are many cases; inside and
// outside are obvious, but then there's all the edge-on-edge and edge-on-face
// possibilities.
//
// To calculate, we intersect a ray through p with our shell, and classify
// using the closest intersection point. If the ray hits a surface on edge,
// then just reattempt in a different random direction.
//-----------------------------------------------------------------------------

// table of vectors in 6 arbitrary directions covering 4 of the 8 octants.
// use overlapping sets of 3 to reduce memory usage.
static const double Random[8] = {1.278, 5.0103, 9.427, -2.331, 7.13, 2.954, 5.034, -4.777};
 
//-----------------------------------------------------------------------------
// A face of our shell meets the surface being classified edge-on, with its
// normal parallel to that surface's normal at p, so the face lies in that
// surface's tangent plane at p. It might be coincident with the surface there,
// or it might merely be tangent to it at the shell's edge and curve away from
// it past that edge. The normals at p can't tell those apart, so probe the
// face's actual geometry a little way in from the shell's edge, and report how
// far it then deviates from the tangent plane (measured along nu, a unit
// normal to the surface at p). The direction we probed in, which points into
// the face perpendicular to the shell's edge, is returned in f.
//-----------------------------------------------------------------------------
static double ProbeTangentFace(SSurface *srf, Vector p, Vector inter_edge_n,
                               Vector nu, Vector *f, bool *flat)
{
    // Probe at a small fraction of the face's own size, so that the deviation
    // of a curved face is well above numerical noise no matter the model's
    // scale.
    Vector c00 = srf->ctrl[0][0],
           cm0 = srf->ctrl[srf->degm][0],
           c0n = srf->ctrl[0][srf->degn],
           cmn = srf->ctrl[srf->degm][srf->degn];
    double size = max(max((cm0.Minus(c00)).Magnitude(),
                          (c0n.Minus(c00)).Magnitude()),
                      (cmn.Minus(c00)).Magnitude());
    // inter_edge_n points out of the face, so negate it to probe into it.
    *f = (inter_edge_n.ScaledBy(-1)).WithMagnitude(max(size / 20, LENGTH_EPS * 100));

    Point2d fuv;
    srf->ClosestPointTo(p.Plus(*f), &fuv, /*mustConverge=*/false);
    double dev = ((srf->PointAt(fuv)).Minus(p)).Dot(nu);
    *flat = fabs(dev) < max(LENGTH_EPS, 1e-3 * f->Magnitude());
    return dev;
}

//-----------------------------------------------------------------------------
// Our edge at p is on srf, to within LENGTH_EPS, and c is the class of the
// region of edgeSrf on one side of it, a little way along edge_n, from the
// direction of edge_n relative to srf's normal. That assumes that p is on srf
// exactly, and that neither surface curves much. Near where the surfaces are
// tangent, p may be inside or outside srf by nearly LENGTH_EPS, more than the
// direction of edge_n moves it, or edgeSrf may curve away from srf, so the
// region could be on the other side of srf, or not coincident with it; and
// the two surfaces sharing our edge could then disagree about it. So measure
// where the region actually is: the signed distance of edgeSrf's point there
// from srf, along srf's outward normal. That's well resolved far below
// LENGTH_EPS; only if it's below RATPOLY_EPS too, the tolerance to which we
// refine points onto surfaces, do we keep c.
//-----------------------------------------------------------------------------
static SShell::Class MeasureRegion(SShell::Class c, SSurface *srf,
                                   SSurface *edgeSrf, Vector p, Vector edge_n)
{
    Point2d quv, suv;
    edgeSrf->ClosestPointTo(p.Plus(edge_n), &quv, /*mustConverge=*/false);
    Vector q = edgeSrf->PointAt(quv);
    srf->ClosestPointTo(q, &suv, /*mustConverge=*/false);
    double d = (q.Minus(srf->PointAt(suv))).Dot(srf->NormalAt(suv).WithMagnitude(1));
    if(fabs(d) < LENGTH_EPS/100) return c;
    return (d > 0) ? SShell::Class::SURF_OUTSIDE : SShell::Class::SURF_INSIDE;
}

bool SShell::ClassifyEdge(Class *indir, Class *outdir,
                          Vector ea, Vector eb,
                          Vector p,
                          Vector edge_n_in, Vector edge_n_out, Vector surf_n,
                          SSurface *edgeSrf)
{
    List<SInter> l = {};

    // First, check for edge-on-edge
    int edge_inters = 0;
    Vector inter_surf_n[2], inter_edge_n[2];
    SSurface *inter_srf[2] = {};
    for(SSurface &srf : surface) {
        if(srf.LineEntirelyOutsideBbox(ea, eb, /*asSegment=*/true)) continue;

        SEdgeList *sel = &(srf.edges);
        SEdge *se;
        for(se = sel->l.First(); se; se = sel->l.NextAfter(se)) {
            // Our edge lies along an edge of the shell. Its midpoint might
            // also lie on an edge of the shell that just crosses it there,
            // but that's not the same thing, so check the directions too.
            bool along = p.OnLineSegment(se->a, se->b) &&
                fabs(((eb.Minus(ea)).DirectionCosineWith((se->b).Minus(se->a)))) > cos(PI/4);
            if((ea.Equals(se->a) && eb.Equals(se->b)) ||
               (eb.Equals(se->a) && ea.Equals(se->b)) ||
                along)
            {
                if(edge_inters < 2) {
                    // Edge-on-edge case
                    Point2d pm;
                    srf.ClosestPointTo(p,  &pm, /*mustConverge=*/false);
                    // A vector normal to the surface, at the intersection point
                    inter_surf_n[edge_inters] = srf.NormalAt(pm);
                    // A vector normal to the intersecting edge (but within the
                    // intersecting surface) at the intersection point, pointing
                    // out.
                    inter_edge_n[edge_inters] =
                      (inter_surf_n[edge_inters]).Cross((se->b).Minus((se->a)));
                    inter_srf[edge_inters] = &srf;
                }

                edge_inters++;
            }
        }
    }

    if(edge_inters == 2) {
        //! @todo make this use the appropriate curved normals
        // edge_n_out is a chord, so where our surface is curved it isn't in
        // our tangent plane, and a face tangent to us here wouldn't look it.
        // Use the direction out of our edge in our tangent plane instead.
        Vector t_out = (eb.Minus(ea)).Cross(surf_n);
        if(t_out.Dot(edge_n_out) < 0) t_out = t_out.ScaledBy(-1);
        double dotp[2];
        for(int i = 0; i < 2; i++) {
            dotp[i] = t_out.DirectionCosineWith(inter_surf_n[i]);
        }

        if(fabs(dotp[1]) < DOTP_TOL) {
            swap(dotp[0],         dotp[1]);
            swap(inter_surf_n[0], inter_surf_n[1]);
            swap(inter_edge_n[0], inter_edge_n[1]);
            swap(inter_srf[0],    inter_srf[1]);
        }

        // The class of the side of our edge that face 0 extends into, when
        // face 0 lies in our tangent plane at p and face 1 does not. That's
        // coincident with the shell if face 0 really is coincident with our
        // surface, but see below for when it's only tangent to it. Our
        // surface may also curve away from face 0, so where this is used,
        // MeasureRegion() checks where that side of our edge really is.
        Class towards_0 =
            (surf_n.Dot(inter_surf_n[0])) > 0 ? Class::SURF_COINC_SAME : Class::SURF_COINC_OPP;

        if(fabs(dotp[0]) < DOTP_TOL && fabs(dotp[1]) >= DOTP_TOL) {
            // Face 0 might be merely tangent to our surface at the shell's
            // edge, curving away from it past that edge, e.g. where the
            // spline face of a cut is tangent to the face it cuts through
            // and the cut's other face crosses that face there (issue
            // #1291). Then the side of our edge towards face 0 is not
            // coincident with the shell at all; it's inside or outside it
            // depending on which way face 0 curves away.
            Vector f;
            bool   flat;
            double dev = ProbeTangentFace(inter_srf[0], p, inter_edge_n[0],
                                          surf_n.WithMagnitude(1), &f, &flat);
            if(!flat) {
                // As in the both-tangent case below: our edge is on the
                // shell's material side of face 0 iff face 0 curves away
                // opposite its own outward normal.
                towards_0 = (dev * surf_n.Dot(inter_surf_n[0]) > 0) ?
                                Class::SURF_INSIDE : Class::SURF_OUTSIDE;
            }
        }

        if(fabs(dotp[0]) < DOTP_TOL && fabs(dotp[1]) < DOTP_TOL) {
            // Both faces meeting at the shell's edge lie in our surface's
            // tangent plane at p. Usually the shell's surface is just
            // split into two pieces joining at our edge, and both sides
            // of our edge are coincident with the shell. But a face may
            // instead be *tangent* to our surface at the shell's edge,
            // curving away from it past that edge (e.g. a fillet cylinder
            // meeting the flat cap it's tangent to, issue #1291); the
            // side of our edge towards such a face is not coincident with
            // the shell. The normals at p can't distinguish these, so
            // probe each face's actual geometry a little way in from the
            // shell's edge.
            Vector f[2];    // points into face i, perpendicular to edge
            double dev[2];  // face i's deviation from our tangent plane
            bool   flat[2]; // does face i lie in our tangent plane?
            Vector nu = surf_n.WithMagnitude(1);
            for(int i = 0; i < 2; i++) {
                dev[i] = ProbeTangentFace(inter_srf[i], p, inter_edge_n[i], nu,
                                          &f[i], &flat[i]);
            }
            Class *dir[2] = { indir, outdir };
            Vector  en[2] = { edge_n_in, edge_n_out };
            for(int s = 0; s < 2; s++) {
                // Of the faces extending into this side of our edge, find
                // the one lying nearest our tangent plane.
                int best = -1;
                for(int i = 0; i < 2; i++) {
                    if(f[i].Dot(en[s]) <= 0) continue;
                    if(best < 0 || fabs(dev[i]) < fabs(dev[best])) best = i;
                }
                if(best >= 0 && flat[best]) {
                    // This side of our edge lies on that face.
                    *dir[s] = (surf_n.Dot(inter_surf_n[best]) > 0) ?
                                Class::SURF_COINC_SAME : Class::SURF_COINC_OPP;
                } else if(best >= 0) {
                    // The nearest face on this side curves away from our
                    // tangent plane, so this side of our edge is not on
                    // the shell; it's on the shell's material side of
                    // that face iff the face curves away opposite the
                    // face's outward normal.
                    *dir[s] = (dev[best] * surf_n.Dot(inter_surf_n[best]) > 0) ?
                                Class::SURF_INSIDE : Class::SURF_OUTSIDE;
                } else {
                    // Both faces fold back to the other side of our edge,
                    // meeting our surface tangentially at the shell's
                    // edge. They enclose a zero-angle wedge, of material
                    // if the farther face lies on the material side of
                    // the nearer one (then this side of our edge is
                    // beyond that material, outside the shell), and of
                    // void cut into material otherwise.
                    int nr = (fabs(dev[0]) < fabs(dev[1])) ? 0 : 1;
                    bool material = (dev[1-nr] - dev[nr]) *
                                        surf_n.Dot(inter_surf_n[nr]) < 0;
                    *dir[s] = material ? Class::SURF_OUTSIDE
                                       : Class::SURF_INSIDE;
                }
            }
        } else if(fabs(dotp[0]) < DOTP_TOL && dotp[1] > DOTP_TOL) {
            if(edge_n_out.Dot(inter_edge_n[0]) > 0) {
                *indir  = MeasureRegion(towards_0, inter_srf[0], edgeSrf, p, edge_n_in);
                *outdir = Class::SURF_OUTSIDE;
            } else {
                *indir  = Class::SURF_INSIDE;
                *outdir = MeasureRegion(towards_0, inter_srf[0], edgeSrf, p, edge_n_out);
            }
        } else if(fabs(dotp[0]) < DOTP_TOL && dotp[1] < -DOTP_TOL) {
            if(edge_n_out.Dot(inter_edge_n[0]) > 0) {
                *indir  = MeasureRegion(towards_0, inter_srf[0], edgeSrf, p, edge_n_in);
                *outdir = Class::SURF_INSIDE;
            } else {
                *indir  = Class::SURF_OUTSIDE;
                *outdir = MeasureRegion(towards_0, inter_srf[0], edgeSrf, p, edge_n_out);
            }
        } else if(dotp[0] > DOTP_TOL && dotp[1] > DOTP_TOL) {
            *indir  = Class::SURF_INSIDE;
            *outdir = Class::SURF_OUTSIDE;
        } else if(dotp[0] < -DOTP_TOL && dotp[1] < -DOTP_TOL) {
            *indir  = Class::SURF_OUTSIDE;
            *outdir = Class::SURF_INSIDE;
        } else {
            // Our edge is tangent to the shell at the shell's edge: the
            // two faces meeting at the shell's edge lie on the same side
            // of our surface, so the regions on both sides of our edge
            // get the same class. That's outside the shell if the shell's
            // edge is convex, and inside if it's concave (reflex).
            // inter_edge_n[i] points away from face i's material, so the
            // shell's edge is convex iff face 1's material direction lies
            // behind face 0's plane.
            Class c = (inter_edge_n[1].Dot(inter_surf_n[0]) > 0) ?
                            Class::SURF_OUTSIDE : Class::SURF_INSIDE;
            *indir  = c;
            *outdir = c;
        }
        return true;
    }

    if(edge_inters >= 4 && edge_inters % 2 == 0) {
        // More than two surfaces of our shell meet edge-on-edge along the
        // given edge: regions of the shell join along a knife edge there
        // (e.g. two prisms sharing a single edge, issue #1091). The faces
        // along the knife edge divide the directions perpendicular to the
        // edge at p into sectors that are alternately inside and outside
        // the shell, so classify each side of our edge against the face
        // that lies angularly closest to it: that face bounds the sector
        // containing it, and its normal points out of that sector iff the
        // sector is outside the shell.
        Vector edge_d = (eb.Minus(ea)).WithMagnitude(1);
        Vector en[2] = { edge_n_in, edge_n_out };
        Vector ep[2];
        double bestdot[2] = { VERY_NEGATIVE, VERY_NEGATIVE };
        Vector bestn[2];
        for(int i = 0; i < 2; i++) {
            ep[i] = (en[i].Minus(edge_d.ScaledBy(en[i].Dot(edge_d))))
                        .WithMagnitude(1);
        }

        for(SSurface &srf : surface) {
            if(srf.LineEntirelyOutsideBbox(ea, eb, /*asSegment=*/true)) continue;

            SEdgeList *sel = &(srf.edges);
            SEdge *se;
            for(se = sel->l.First(); se; se = sel->l.NextAfter(se)) {
                // The same edges as counted above.
                bool along = p.OnLineSegment(se->a, se->b) &&
                    fabs(((eb.Minus(ea)).DirectionCosineWith((se->b).Minus(se->a)))) > cos(PI/4);
                if((ea.Equals(se->a) && eb.Equals(se->b)) ||
                   (eb.Equals(se->a) && ea.Equals(se->b)) ||
                    along)
                {
                    Point2d pm;
                    srf.ClosestPointTo(p, &pm, /*mustConverge=*/false);
                    Vector n = srf.NormalAt(pm);
                    // A vector tangent to the intersecting surface at p,
                    // pointing into that face, perpendicular to our edge.
                    Vector f = ((se->b).Minus(se->a)).Cross(n);
                    f = f.Minus(edge_d.ScaledBy(f.Dot(edge_d)));
                    if(f.Magnitude() < LENGTH_EPS) continue;
                    f = f.WithMagnitude(1);
                    for(int i = 0; i < 2; i++) {
                        double dot = ep[i].Dot(f);
                        if(dot > bestdot[i]) {
                            bestdot[i] = dot;
                            bestn[i]   = n;
                        }
                    }
                }
            }
        }

        Class *dir[2] = { indir, outdir };
        for(int i = 0; i < 2; i++) {
            double dotn = en[i].DirectionCosineWith(bestn[i]);
            if(bestdot[i] > 0 && fabs(dotn) < DOTP_TOL) {
                // This side of our edge lies along the nearest face, so
                // our surface is locally coincident with it there.
                *dir[i] = (surf_n.Dot(bestn[i]) > 0) ? Class::SURF_COINC_SAME
                                                     : Class::SURF_COINC_OPP;
            } else {
                *dir[i] = (dotn > 0) ? Class::SURF_OUTSIDE
                                     : Class::SURF_INSIDE;
            }
        }
        return true;
    }

    if(edge_inters != 0) dbp("bad, edge_inters=%d", edge_inters);

    // Next, check for edge-on-surface. The ray-casting for edge-inside-shell
    // would catch this too, but test separately, for speed (since many edges
    // are on surface) and for numerical stability, so we don't pick up
    // the additional error from the line intersection.

    for(SSurface &srf : surface) {
        if(srf.LineEntirelyOutsideBbox(ea, eb, /*asSegment=*/true)) continue;

        Point2d puv;
        srf.ClosestPointTo(p, &(puv.x), &(puv.y), /*mustConverge=*/false);
        Vector pp = srf.PointAt(puv);

        if((pp.Minus(p)).Magnitude() > LENGTH_EPS) continue;
        Point2d dummy = { 0, 0 };
        SBspUv::Class c = (srf.bsp) ? srf.bsp->ClassifyPoint(puv, dummy, &srf) : SBspUv::Class::OUTSIDE;
        if(c == SBspUv::Class::OUTSIDE) continue;

        // Edge-on-face (unless edge-on-edge above superseded)
        Point2d pin, pout;
        srf.ClosestPointTo(p.Plus(edge_n_in),  &pin,  /*mustConverge=*/false);
        srf.ClosestPointTo(p.Plus(edge_n_out), &pout, /*mustConverge=*/false);

        Vector surf_n_in  = srf.NormalAt(pin),
               surf_n_out = srf.NormalAt(pout);

        *indir  = ClassifyRegion(edge_n_in,  surf_n_in,  surf_n);
        *outdir = ClassifyRegion(edge_n_out, surf_n_out, surf_n);
        *indir  = MeasureRegion(*indir,  &srf, edgeSrf, p, edge_n_in);
        *outdir = MeasureRegion(*outdir, &srf, edgeSrf, p, edge_n_out);
        return true;
    }

    // Edge is not on face or on edge; so it's either inside or outside
    // the shell, and we'll determine which by raycasting.
    int cnt = 0;
    for(;;) {
        // Cast a ray in a random direction (two-sided so that we test if
        // the point lies on a surface, but use only one side for in/out
        // testing)
        Vector ray = {Random[cnt], Random[cnt+1], Random[cnt+2]};

        AllPointsIntersecting(
            p.Minus(ray), p.Plus(ray), &l,
                /*asSegment=*/false, /*trimmed=*/true, /*inclTangent=*/false,
                /*nearMiss=*/true);

        // no intersections means it's outside
        *indir  = Class::SURF_OUTSIDE;
        *outdir = Class::SURF_OUTSIDE;
        double dmin = VERY_POSITIVE;
        bool onEdge = false;
        edge_inters = 0;

        SInter *si;
        for(si = l.First(); si; si = l.NextAfter(si)) {
            double t = ((si->p).Minus(p)).DivProjected(ray);
            if(t*ray.Magnitude() < -LENGTH_EPS) {
                // wrong side, doesn't count
                continue;
            }

            double d = ((si->p).Minus(p)).Magnitude();

            // A near miss where we start says nothing about where the ray
            // goes; we just lie on that face's surface, past its pwl trim.
            // And if every ray we tried had a near miss, give up on them,
            // and go by the faces the last one hit.
            if(si->nearMiss && (d < LENGTH_EPS || cnt == 5)) continue;

            // We actually should never hit this case; it should have been
            // handled above.
            if(d < LENGTH_EPS && si->onEdge) {
                edge_inters++;
            }

            if(d < dmin) {
                dmin = d;
                // Edge does not lie on surface; either strictly inside
                // or strictly outside
                if((si->surfNormal).Dot(ray) > 0) {
                    *indir  = Class::SURF_INSIDE;
                    *outdir = Class::SURF_INSIDE;
                } else {
                    *indir  = Class::SURF_OUTSIDE;
                    *outdir = Class::SURF_OUTSIDE;
                }
                onEdge = si->onEdge;
            }
        }
        l.Clear();

        // If the point being tested lies exactly on an edge of the shell,
        // then our ray always lies on edge, and that's okay. Otherwise
        // try again in a different random direction.
        if(!onEdge) break;
        cnt++;
        if(cnt > 5) {
            dbp("can't find a ray that doesn't hit on edge!");
            dbp("on edge = %d, edge_inters = %d", onEdge, edge_inters);
            SS.nakedEdges.AddEdge(ea, eb);
            break;
        }
    }

    return true;
}

} // namespace SolveSpace
