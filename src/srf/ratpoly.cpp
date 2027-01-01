//-----------------------------------------------------------------------------
// Math on rational polynomial surfaces and curves, typically in Bezier
// form. Evaluate, root-find (by Newton's methods), evaluate derivatives,
// and so on.
//
// Copyright 2008-2013 Jonathan Westhues.
//-----------------------------------------------------------------------------
#include "solvespace.h"

namespace SolveSpace {

// Converge it to better than LENGTH_EPS; we want two points, each
// independently projected into uv and back, to end up equal with the
// LENGTH_EPS. Best case that requires LENGTH_EPS/2, but more is better
// and convergence should be fast by now.
#define RATPOLY_EPS (LENGTH_EPS/(1e2))

// Two directions count as parallel when the sine of the angle between them
// falls below this, whether they are the directions of two straight segments
// or the tangents of two curves at a point. That is the same angle that the
// 1 - cos(angle) test this replaces accepted at 10*RATPOLY_EPS, but written
// linearly in the angle.
#define PARALLEL_EPS (4.5e-4)

static inline double Bernstein(int k, int deg, double t) {
// indexed by [degree][k][exponent]
    static const double bernstein_coeff[4][4][4] = {
    { { 1.0,0.0,0.0,0.0 },  { 1.0,0.0,0.0,0.0 }, { 1.0,0.0,0.0,0.0 }, { 1.0,0.0,0.0,0.0 } },
    { { 1.0,-1.0,0.0,0.0 }, { 0.0,1.0,0.0,0.0 }, { 0.0,0.0,0.0,0.0 }, { 0.0,0.0,0.0,0.0 } },
    { { 1.0,-2.0,1.0,0.0 }, { 0.0,2.0,-2.0,0.0 },{ 0.0,0.0,1.0,0.0 }, { 0.0,0.0,0.0,0.0 } },
    { { 1.0,-3.0,3.0,-1.0 },{ 0.0,3.0,-6.0,3.0 },{ 0.0,0.0,3.0,-3.0}, { 0.0,0.0,0.0,1.0 } } };

    const double *c = bernstein_coeff[deg][k];
    return (((c[3]*t+c[2])*t)+c[1])*t+c[0];
}

static inline double BernsteinDerivative(int k, int deg, double t) {
    static const double bernstein_derivative_coeff[4][4][3] = {
    { { 0.0,0.0,0.0 },  { 0.0,0.0,0.0 }, { 0.0,0.0,0.0 }, { 0.0,0.0,0.0 } },
    { { -1.0,0.0,0.0 }, { 1.0,0.0,0.0 }, { 0.0,0.0,0.0 }, { 0.0,0.0,0.0 } },
    { { -2.0,2.0,0.0 }, { 2.0,-4.0,0.0 },{ 0.0,2.0,0.0 }, { 0.0,0.0,0.0 } },
    { { -3.0,6.0,-3.0 },{ 3.0,-12.0,9.0 },{ 0.0,6.0,-9.0}, { 0.0,0.0,3.0 } } };

    const double *c = bernstein_derivative_coeff[deg][k];
    return ((c[2]*t)+c[1])*t+c[0];
}

static inline double BernsteinSecondDerivative(int k, int deg, double t) {
    static const double bernstein_second_derivative_coeff[4][4][2] = {
    { { 0.0,0.0 },  { 0.0,0.0 },   { 0.0,0.0 },  { 0.0,0.0 } },
    { { 0.0,0.0 },  { 0.0,0.0 },   { 0.0,0.0 },  { 0.0,0.0 } },
    { { 2.0,0.0 },  { -4.0,0.0 },  { 2.0,0.0 },  { 0.0,0.0 } },
    { { 6.0,-6.0 }, { -12.0,18.0 },{ 6.0,-18.0 },{ 0.0,6.0 } } };

    const double *c = bernstein_second_derivative_coeff[deg][k];
    return (c[1]*t)+c[0];
}

Vector SBezier::PointAt(double t) const {
    Vector pt = {};
    double d = 0;

    int i;
    for(i = 0; i <= deg; i++) {
        double B = Bernstein(i, deg, t);
        pt = pt.Plus(ctrl[i].ScaledBy(B*weight[i]));
        d += weight[i]*B;
    }
    pt = pt.ScaledBy(1.0/d);
    return pt;
}

Vector SBezier::TangentAt(double t) const {
    Vector pt = {}, pt_p = {};
    double d = 0, d_p = 0;

    int i;
    for(i = 0; i <= deg; i++) {
        double B  = Bernstein(i, deg, t),
               Bp = BernsteinDerivative(i, deg, t);

        pt = pt.Plus(ctrl[i].ScaledBy(B*weight[i]));
        d += weight[i]*B;

        pt_p = pt_p.Plus(ctrl[i].ScaledBy(Bp*weight[i]));
        d_p += weight[i]*Bp;
    }

    // quotient rule; f(t) = n(t)/d(t), so f' = (n'*d - n*d')/(d^2)
    Vector ret;
    ret = (pt_p.ScaledBy(d)).Minus(pt.ScaledBy(d_p));
    ret = ret.ScaledBy(1.0/(d*d));
    return ret;
}

void SBezier::ClosestPointTo(Vector p, double *t, bool mustConverge) const {
    int i;
    double minDist = VERY_POSITIVE;
    *t = 0;
    double res = (deg <= 2) ? 7.0 : 20.0;
    for(i = 0; i < (int)res; i++) {
        double tryt = (i/res);

        Vector tryp = PointAt(tryt);
        double d = (tryp.Minus(p)).Magnitude();
        if(d < minDist) {
            *t = tryt;
            minDist = d;
        }
    }

    Vector p0;
    for(i = 0; i < (mustConverge ? 15 : 5); i++) {
        p0 = PointAt(*t);
        if(p0.Equals(p, RATPOLY_EPS)) {
            return;
        }

        Vector dp = TangentAt(*t);
        Vector pc = p.ClosestPointOnLine(p0, dp);
        *t += (pc.Minus(p0)).DivProjected(dp);
    }
    if(mustConverge) {
        dbp("didn't converge (closest point on bezier curve)");
    }
}

bool SBezier::PointOnNonparallelCurve(const SBezier *curve, Vector *p) const {
    // Two straight segments running along the same line have no single
    // intersection point to find: either they miss each other entirely, or
    // they are coincident and the iteration below reports whichever point it
    // happened to start from. Reject that pair. Note that being straight is a
    // property of the control points, not of the degree; a Bezier whose
    // control points are collinear is a line whatever its degree, and the
    // edges that EdgeCurveIntersection() hands us carry whatever degree the
    // surface has in that direction, not the degree their shape deserves.
    Vector d1, d2;
    if(IsLine(&d1) && curve->IsLine(&d2)) {
        // The magnitude of the cross product of two unit vectors is the sine
        // of the angle between them. That is zero for parallel and for
        // antiparallel alike, so the direction the edge happens to run in
        // doesn't matter, and it is linear in the angle near zero, unlike
        // 1 - d1.Dot(d2), which is quadratic there and so rejects a cone the
        // square root of the tolerance wide. It is also the quantity that
        // matters: Vector::ClosestPointBetweenLines() divides by its square.
        if(d1.Cross(d2).Magnitude() < PARALLEL_EPS) {
            return false;
        }
    }
    // we will not tail call here because of one more check afterward.
    if(!PointOnThisAndCurve(curve, p)) {
        return false;
    }

    // The test above is global; it rejects a pair of curves that run along
    // each other for their whole length. The same degeneracy arises at a
    // single point, where two genuinely curved edges touch tangentially, and
    // it is just as fatal there. PointOnThisAndCurve() stops as soon as its
    // two points agree to within RATPOLY_EPS, and along a tangency that is
    // already true of the seed it starts from, so it converges immediately and
    // returns that seed. The seed is wherever our caller's subdivision
    // happened to stop, not a feature of either curve; it typically lands a
    // micron or two from a vertex that already exists, which is close enough
    // to be mistaken for that vertex and far enough not to weld to it. So
    // require that the curves really do cross at the point we found.
    //
    // The parameters are recomputed from that point rather than threaded out
    // of PointOnThisAndCurve(), so that this measures the tangents where the
    // answer is, and so that this stays a test on the result and not on the
    // path the iteration took to reach it.
    double ta, tb;
    this->ClosestPointTo(*p, &ta, /*mustConverge=*/false);
    curve->ClosestPointTo(*p, &tb, /*mustConverge=*/false);
    Vector da = this->TangentAt(ta).WithMagnitude(1),
           db = curve->TangentAt(tb).WithMagnitude(1);
    if(da.Cross(db).Magnitude() < PARALLEL_EPS) {
        return false;
    }
    return true;    
}

bool SBezier::PointOnThisAndCurve(const SBezier *sbb, Vector *p) const {
    double ta, tb;
    this->ClosestPointTo(*p, &ta, /*mustConverge=*/false);
    sbb ->ClosestPointTo(*p, &tb, /*mustConverge=*/false);

    int i;
    for(i = 0; i < 20; i++) {
        Vector pa = this->PointAt(ta),
               pb = sbb ->PointAt(tb),
               da = this->TangentAt(ta),
               db = sbb ->TangentAt(tb);

        if(pa.Equals(pb, RATPOLY_EPS)) {
            *p = pa;
            return true;
        }

        double tta, ttb;
        Vector::ClosestPointBetweenLines(pa, da, pb, db, &tta, &ttb);
        ta += tta;
        tb += ttb;
    }
    return false;
}

void SBezier::SplitAt(double t, SBezier *bef, SBezier *aft) const {
    Vector4 ct[4];
    int i;
    for(i = 0; i <= deg; i++) {
        ct[i] = Vector4::From(weight[i], ctrl[i]);
    }

    switch(deg) {
        case 1: {
            Vector4 cts = Vector4::Blend(ct[0], ct[1], t);
            *bef = SBezier::From(ct[0], cts);
            *aft = SBezier::From(cts, ct[1]);
            break;
        }
        case 2: {
            Vector4 ct01 = Vector4::Blend(ct[0], ct[1], t),
                    ct12 = Vector4::Blend(ct[1], ct[2], t),
                    cts  = Vector4::Blend(ct01,  ct12,  t);

            *bef = SBezier::From(ct[0], ct01, cts);
            *aft = SBezier::From(cts, ct12, ct[2]);
            break;
        }
        case 3: {
            Vector4 ct01    = Vector4::Blend(ct[0], ct[1], t),
                    ct12    = Vector4::Blend(ct[1], ct[2], t),
                    ct23    = Vector4::Blend(ct[2], ct[3], t),
                    ct01_12 = Vector4::Blend(ct01,  ct12,  t),
                    ct12_23 = Vector4::Blend(ct12,  ct23,  t),
                    cts     = Vector4::Blend(ct01_12, ct12_23, t);

            *bef = SBezier::From(ct[0], ct01, ct01_12, cts);
            *aft = SBezier::From(cts, ct12_23, ct23, ct[3]);
            break;
        }
        default: ssassert(false, "Unexpected degree of spline");
    }
}

void SBezier::MakePwlInto(SEdgeList *sel, double chordTol, double max_dt) const {
    List<Vector> lv = {};
    MakePwlInto(&lv, chordTol, max_dt);
    int i;
    for(i = 1; i < lv.n; i++) {
        sel->AddEdge(lv[i-1], lv[i]);
    }
    lv.Clear();
}
void SBezier::MakePwlInto(List<SCurvePt> *l, double chordTol, double max_dt) const {
    List<Vector> lv = {};
    MakePwlInto(&lv, chordTol, max_dt);
    int i;
    for(i = 0; i < lv.n; i++) {
        SCurvePt scpt;
        scpt.tag    = 0;
        scpt.p      = lv[i];
        scpt.vertex = (i == 0) || (i == (lv.n - 1));
        l->Add(&scpt);
    }
    lv.Clear();
}
void SBezier::MakePwlInto(SContour *sc, double chordTol, double max_dt) const {
    List<Vector> lv = {};
    MakePwlInto(&lv, chordTol, max_dt);
    int i;
    for(i = 0; i < lv.n; i++) {
        sc->AddPoint(lv[i]);
    }
    lv.Clear();
}
//--------------------------------------------------------------------------------------
// all variants of MakePwlInto come here. Split a rational Bezier into Piecewise Linear
// segments that don't deviate from the actual curve by more than the chordTol distance.
// max_dt allows to force curves to be split into spans of no more than a certain
// length based on t-parameter. RemoveShortSegments() may delete points when dt <= 0.1
//--------------------------------------------------------------------------------------
void SBezier::MakePwlInto(List<Vector> *l, double chordTol, double max_dt) const {
    if(EXACT(chordTol == 0)) {
        // Use the default chord tolerance.
        chordTol = SS.ChordTolMm();
    }
    // Never do fewer than three intermediate points for curves; people seem to get
    // unhappy when their circles turn into squares, but maybe less
    // unhappy with octagons. Now 16-gons.
    if (EXACT(max_dt == 0.0)) {
        max_dt = (deg == 1) ? 1.0 : 0.25;
    }
    l->Add(&(ctrl[0]));
    // don't split first degee (lines) unless asked to by the caller via max_dt
    if((deg == 1) && (max_dt >= 1.0)) {
        l->Add(&(ctrl[1]));
    } else {
        MakePwlInitialWorker(l, 0.0, 0.5, chordTol, max_dt);
        MakePwlInitialWorker(l, 0.5, 1.0, chordTol, max_dt);
    }
}
void SBezier::MakePwlWorker(List<Vector> *l, double ta, double tb, double chordTol, double max_dt) const
{
    Vector pa = PointAt(ta);
    Vector pb = PointAt(tb);

    Vector pm = PointAt((ta + tb) / 2.0);
    double d = pm.DistanceToLine(pa, pb.Minus(pa));

    double step = 1.0/SS.GetMaxSegments();
    if(((tb - ta) < step || d < chordTol) && ((tb-ta) <= max_dt) ) {
        // A previous call has already added the beginning of our interval.
        l->Add(&pb);
    } else {
        double tm = (ta + tb) / 2;
        MakePwlWorker(l, ta, tm, chordTol, max_dt);
        MakePwlWorker(l, tm, tb, chordTol, max_dt);
    }
}
void SBezier::MakePwlInitialWorker(List<Vector> *l, double ta, double tb, double chordTol, double max_dt) const
{
    Vector pa = PointAt(ta);
    Vector pb = PointAt(tb);

    double tm1 = ta + (tb - ta) * 0.25;
    double tm2 = ta + (tb - ta) * 0.5;
    double tm3 = ta + (tb - ta) * 0.75;

    Vector pm1 = PointAt(tm1);
    Vector pm2 = PointAt(tm2);
    Vector pm3 = PointAt(tm3);
    Vector dir = pb.Minus(pa);

    double d = max({
                   pm1.DistanceToLine(pa, dir),
                   pm2.DistanceToLine(pa, dir),
                   pm3.DistanceToLine(pa, dir)
                });

    double step = 1.0/SS.GetMaxSegments();
    if( ((tb - ta) < step || d < chordTol) && ((tb-ta) <= max_dt) ) {
        // A previous call has already added the beginning of our interval.
        l->Add(&pb);
    } else {
        double tm = (ta + tb) / 2;
        MakePwlWorker(l, ta, tm, chordTol, max_dt);
        MakePwlWorker(l, tm, tb, chordTol, max_dt);
    }
}

void SBezier::MakeNonrationalCubicInto(SBezierList *bl, double tolerance, int depth) const {
    Vector t0 = TangentAt(0), t1 = TangentAt(1);
    // The curve is correct, and the first derivatives are correct, at the
    // endpoints.
    SBezier bnr = SBezier::From(
                        Start(),
                        Start().Plus(t0.ScaledBy(1.0/3)),
                        Finish().Minus(t1.ScaledBy(1.0/3)),
                        Finish());

    bool closeEnough = true;
    int i;
    for(i = 1; i <= 3; i++) {
        double t = i/4.0;
        Vector p0 = PointAt(t),
               pn = bnr.PointAt(t);
        double d = (p0.Minus(pn)).Magnitude();
        if(d > tolerance) {
            closeEnough = false;
        }
    }

    if(closeEnough || depth > 3) {
        bl->l.Add(this);
    } else {
        SBezier bef, aft;
        SplitAt(0.5, &bef, &aft);
        bef.MakeNonrationalCubicInto(bl, tolerance, depth+1);
        aft.MakeNonrationalCubicInto(bl, tolerance, depth+1);
    }
}

Vector SSurface::PointAt(Point2d puv) const {
    return PointAt(puv.x, puv.y);
}
Vector SSurface::PointAt(double u, double v) const {
    Vector num = {};
    double den = 0;

    int i, j;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            double Bi = Bernstein(i, degm, u),
                   Bj = Bernstein(j, degn, v);

            num = num.Plus(ctrl[i][j].ScaledBy(Bi*Bj*weight[i][j]));
            den += weight[i][j]*Bi*Bj;
        }
    }
    num = num.ScaledBy(1.0/den);
    return num;
}

void SSurface::TangentsAt(double u, double v, Vector *tu, Vector *tv, bool retry) const {
    Vector num   = {},
           num_u = {},
           num_v = {};
    double den   = 0,
           den_u = 0,
           den_v = 0;

    int i, j;
    for(i = 0; i <= degm; i++) {
        for(j = 0; j <= degn; j++) {
            double Bi  = Bernstein(i, degm, u),
                   Bj  = Bernstein(j, degn, v),
                   Bip = BernsteinDerivative(i, degm, u),
                   Bjp = BernsteinDerivative(j, degn, v);

            num = num.Plus(ctrl[i][j].ScaledBy(Bi*Bj*weight[i][j]));
            den += weight[i][j]*Bi*Bj;

            num_u = num_u.Plus(ctrl[i][j].ScaledBy(Bip*Bj*weight[i][j]));
            den_u += weight[i][j]*Bip*Bj;

            num_v = num_v.Plus(ctrl[i][j].ScaledBy(Bi*Bjp*weight[i][j]));
            den_v += weight[i][j]*Bi*Bjp;
        }
    }
    // quotient rule; f(t) = n(t)/d(t), so f' = (n'*d - n*d')/(d^2)
    *tu = ((num_u.ScaledBy(den)).Minus(num.ScaledBy(den_u)));
    *tu = tu->ScaledBy(1.0/(den*den));

    *tv = ((num_v.ScaledBy(den)).Minus(num.ScaledBy(den_v)));
    *tv = tv->ScaledBy(1.0/(den*den));
    
    // Tangent is zero at sungularities like the north pole. Move away a bit and retry. 
    if(tv->Equals({0, 0, 0}) && retry)
        TangentsAt(u+(0.5-u)*0.00001, v, tu, tv, false);
    if(tu->Equals({0, 0, 0}) && retry)
        TangentsAt(u, v+(0.5-v)*0.00001, tu, tv, false);
}

Vector SSurface::NormalAt(Point2d puv) const {
    return NormalAt(puv.x, puv.y);
}

Vector SSurface::NormalAt(double u, double v) const {
    Vector tu, tv;
    TangentsAt(u, v, &tu, &tv);
    return tu.Cross(tv);
}

//-----------------------------------------------------------------------------
// The second partial derivatives of the surface at (u, v), exactly: the
// numerator n and denominator d of the rational surface are polynomials, and
// with s = n/d, n = d*s; differentiating that twice gives each one in terms of
// the lower derivatives.
//-----------------------------------------------------------------------------
void SSurface::SecondDerivativesAt(double u, double v,
                                   Vector *suu, Vector *suv, Vector *svv) const
{
    Vector n   = {}, n_u  = {}, n_v  = {},
           n_uu = {}, n_uv = {}, n_vv = {};
    double d   = 0, d_u  = 0, d_v  = 0,
           d_uu = 0, d_uv = 0, d_vv = 0;

    for(int i = 0; i <= degm; i++) {
        for(int j = 0; j <= degn; j++) {
            double Bi   = Bernstein(i, degm, u),
                   Bip  = BernsteinDerivative(i, degm, u),
                   Bipp = BernsteinSecondDerivative(i, degm, u),
                   Bj   = Bernstein(j, degn, v),
                   Bjp  = BernsteinDerivative(j, degn, v),
                   Bjpp = BernsteinSecondDerivative(j, degn, v);
            double w = weight[i][j];
            Vector p = ctrl[i][j];

            n    = n.Plus(p.ScaledBy(w*Bi*Bj));
            n_u  = n_u.Plus(p.ScaledBy(w*Bip*Bj));
            n_v  = n_v.Plus(p.ScaledBy(w*Bi*Bjp));
            n_uu = n_uu.Plus(p.ScaledBy(w*Bipp*Bj));
            n_uv = n_uv.Plus(p.ScaledBy(w*Bip*Bjp));
            n_vv = n_vv.Plus(p.ScaledBy(w*Bi*Bjpp));

            d    += w*Bi*Bj;
            d_u  += w*Bip*Bj;
            d_v  += w*Bi*Bjp;
            d_uu += w*Bipp*Bj;
            d_uv += w*Bip*Bjp;
            d_vv += w*Bi*Bjpp;
        }
    }

    Vector s   = n.ScaledBy(1.0/d),
           s_u = (n_u.Minus(s.ScaledBy(d_u))).ScaledBy(1.0/d),
           s_v = (n_v.Minus(s.ScaledBy(d_v))).ScaledBy(1.0/d);

    *suu = (n_uu.Minus(s_u.ScaledBy(2*d_u)).Minus(s.ScaledBy(d_uu))).ScaledBy(1.0/d);
    *suv = (n_uv.Minus(s_v.ScaledBy(d_u)).Minus(s_u.ScaledBy(d_v))
                .Minus(s.ScaledBy(d_uv))).ScaledBy(1.0/d);
    *svv = (n_vv.Minus(s_v.ScaledBy(2*d_v)).Minus(s.ScaledBy(d_vv))).ScaledBy(1.0/d);
}

//-----------------------------------------------------------------------------
// The second fundamental form of the surface at (u, v), in the orthonormal
// basis e1, e2 of its tangent plane. A small step x1*e1 + x2*e2 along the
// tangent plane meets the surface at a height of
//     (h11*x1*x1 + 2*h12*x1*x2 + h22*x2*x2)/2
// along the unit normal, NormalAt(u, v), so that's positive where the surface
// curves toward the normal; and the curvature in the unit direction
// c*e1 + s*e2 is h11*c*c + 2*h12*c*s + h22*s*s.
//-----------------------------------------------------------------------------
void SSurface::CurvatureFormAt(double u, double v, Vector e1, Vector e2,
                               double *h11, double *h12, double *h22) const
{
    Vector tu, tv, suu, suv, svv;
    TangentsAt(u, v, &tu, &tv);
    SecondDerivativesAt(u, v, &suu, &suv, &svv);
    Vector n = (tu.Cross(tv)).WithMagnitude(1);

    // In (u, v), the height is (L*du*du + 2*M*du*dv + N*dv*dv)/2.
    double L = suu.Dot(n),
           M = suv.Dot(n),
           N = svv.Dot(n);

    // A step (du, dv) moves (x1, x2) = J*(du, dv) in the tangent plane, so
    // (du, dv) = Ji*(x1, x2), and the form in (x1, x2) is Ji^T * [L M; M N] * Ji.
    double a = tu.Dot(e1), b = tv.Dot(e1),
           c = tu.Dot(e2), d = tv.Dot(e2);
    double det = a*d - b*c;
    double ji11 =  d/det, ji12 = -b/det,
           ji21 = -c/det, ji22 =  a/det;

    double p11 = L*ji11 + M*ji21, p12 = L*ji12 + M*ji22,
           p21 = M*ji11 + N*ji21, p22 = M*ji12 + N*ji22;
    *h11 = ji11*p11 + ji21*p21;
    *h12 = ji11*p12 + ji21*p22;
    *h22 = ji12*p12 + ji22*p22;
}

void SSurface::ClosestPointTo(Vector p, Point2d *puv, bool mustConverge) {
    ClosestPointTo(p, &(puv->x), &(puv->y), mustConverge);
}

void SSurface::ClosestPointTo(Vector p, double *u, double *v, bool mustConverge) {
    // A few special cases first; when control points are coincident the
    // derivative goes to zero at the control points, and would result in
    // nonconvergence. We avoid that here, and also guarantee a consistent
    // (u, v) (of the infinitely many possible in one parameter).
    if(p.Equals(ctrl[0]   [0]   )) { *u = 0; *v = 0; return; }
    if(p.Equals(ctrl[degm][0]   )) { *u = 1; *v = 0; return; }
    if(p.Equals(ctrl[degm][degn])) { *u = 1; *v = 1; return; }
    if(p.Equals(ctrl[0]   [degn])) { *u = 0; *v = 1; return; }

    // And planes are trivial, so don't waste time iterating over those.
    if(degm == 1 && degn == 1) {
        Vector orig =  ctrl[0][0],
               bu   = (ctrl[1][0]).Minus(orig),
               bv   = (ctrl[0][1]).Minus(orig);
        if((ctrl[1][1]).Equals(orig.Plus(bu).Plus(bv))) {

            Vector n = bu.Cross(bv);
            Vector ty = n.Cross(bu).ScaledBy(1.0/bu.MagSquared());
            Vector tx = bv.Cross(n).ScaledBy(1.0/bv.MagSquared());

            // tx/|tx|^2 and ty/|ty|^2 are the dual basis of (bu, bv): each
            // picks out its own coordinate and ignores the other, even when
            // bu and bv aren't perpendicular (a skewed parallelogram).
            Vector dp = p.Minus(orig);
            *u = dp.Dot(tx) / tx.MagSquared();
            *v = dp.Dot(ty) / ty.MagSquared();
            return;
        }
    }

    // Try whatever the previous guess was. This is likely to do something
    // good if we're working our way along a curve or something else where
    // we project successive points that are close to each other; something
    // like a 20% speedup empirically.
    if(mustConverge) {
        double ut = cached.x, vt = cached.y;
        if(ClosestPointNewton(p, &ut, &vt, mustConverge)) {
            cached.x = *u = ut;
            cached.y = *v = vt;
            return;
        }
    }

    // Search for a reasonable initial guess
    int i, j;
    double minDist = VERY_POSITIVE;
    int res = (max(degm, degn) == 2) ? 7 : 20;
    for(i = 0; i < res; i++) {
        for(j = 0; j < res; j++) {
            double tryu = (i + 0.5)/res, tryv = (j + 0.5)/res;

            Vector tryp = PointAt(tryu, tryv);
            double d = (tryp.Minus(p)).Magnitude();
            if(d < minDist) {
                *u = tryu;
                *v = tryv;
                minDist = d;
            }
        }
    }

    if(ClosestPointNewton(p, u, v, mustConverge)) {
        cached.x = *u;
        cached.y = *v;
        return;
    }

    // If we failed to converge, then at least don't return NaN.
    if(mustConverge) {
// This is expected not to converge when the target point is not on the surface but nearby.
// let's not pollute the output window for normal use.
//        Vector p0 = PointAt(*u, *v);
//        dbp("didn't converge");
//        dbp("have %.3f %.3f %.3f", CO(p0));
//        dbp("want %.3f %.3f %.3f", CO(p));
//        dbp("distance = %g", (p.Minus(p0)).Magnitude());
    }
    if(IsReasonable(*u) || IsReasonable(*v)) {
        *u = *v = 0;
    }
}

bool SSurface::ClosestPointNewton(Vector p, double *u, double *v, bool mustConverge) const
{
    // Initial guess is in u, v; refine by Newton iteration.
    Vector p0 = {};
    for(int i = 0; i < (mustConverge ? 25 : 5); i++) {
        p0 = PointAt(*u, *v);
        if(mustConverge) {
            if(p0.Equals(p, RATPOLY_EPS)) {
                // Where control points are coincident the derivative goes to
                // zero, so a (u, v) that's some way inside the patch may be
                // this close to a point on its border. Return the border then,
                // so that an edge there is straight in the uv plane.
                double ub = (*u < 0.5) ? 0 : 1;
                double vb = (*v < 0.5) ? 0 : 1;
                if(fabs(*u - ub) < 1e-3 && PointAt(ub, *v).Equals(p, RATPOLY_EPS)) *u = ub;
                if(fabs(*v - vb) < 1e-3 && PointAt(*u, vb).Equals(p, RATPOLY_EPS)) *v = vb;
                return true;
            }
        }

        Vector tu, tv, tx, ty;
        TangentsAt(*u, *v, &tu, &tv);
        Vector n = tu.Cross(tv);
        // since tu and tv may not be orthogonal, use y in place of v.
        // |y| = |v|sin(theta) where theta is the angle between tu and tv.
        ty = n.Cross(tu).ScaledBy(1.0/tu.MagSquared());
        tx = tv.Cross(n).ScaledBy(1.0/tv.MagSquared());

        // Project the point into a plane through p0, with basis tu, tv; a
        // second-order thing would converge faster but needs second
        // derivatives.
        Vector dp = p.Minus(p0);
        double du = dp.Dot(tx),
               dv = dp.Dot(ty);
        *u += du / (tx.MagSquared());
        *v += dv / (ty.MagSquared());

        if (*u < 0.0) *u = 0.0;
        else if (*u > 1.0) *u = 1.0;
        if (*v < 0.0) *v = 0.0;
        else if (*v > 1.0) *v = 1.0;

    }

    return false;
}

// This checks the nearest edge of our surface for intersection with curve.
// It is common for curve/surface intersection to fail because the curve
// is tangent to the surface at the intersection point, which is often on
// the edge of the surface - that's just how people design things...
bool SSurface::EdgeCurveIntersection(double *u, double *v, SBezier *curve) const
{
    SBezier edge = {};
    // we already have a starting point in space
    Vector p = PointAt(*u, *v);
    if(fabs(*u - 0.5) > fabs(*v - 0.5)) {
    // u is closer to 0 or 1 than v
      if(*u < 0.5) {
        for(int n=0;n<4;n++) { edge.ctrl[n]=ctrl[0][n]; edge.weight[n]=weight[0][n]; }
        edge.deg = degn;
        if (edge.PointOnNonparallelCurve(curve, &p)) {
            edge.ClosestPointTo(p, v); *u=0.0;
            dbp("found U=0.0, V=%g point=(%.3f %.3f %.3f)", *v, CO(p) );
            return true;
        }
      }
      else { // u > 0.5
        for(int n=0;n<4;n++) { edge.ctrl[n]=ctrl[degm][n]; edge.weight[n]=weight[degm][n]; }
        edge.deg = degn;              
        if (edge.PointOnNonparallelCurve(curve, &p)) {
            edge.ClosestPointTo(p, v); *u=1.0;
            dbp("found U=1.0, V=%g point=(%.3f %.3f %.3f)", *v, CO(p) );
            return true;
        }
      }
    } else {
    // v is closer to 0 or 1
      if(*v < 0.5) {
        for(int n=0;n<4;n++) { edge.ctrl[n]=ctrl[n][0]; edge.weight[n]=weight[n][0]; }
        edge.deg = degm;
        if (edge.PointOnNonparallelCurve(curve, &p)) {
            edge.ClosestPointTo(p, u); *v=0.0;
            dbp("found U=%g, V=0.0 point=(%.3f %.3f %.3f)", *u, CO(p));
            return true;
        }      
      } else { // v > 0.5
        for(int n=0;n<4;n++) { edge.ctrl[n]=ctrl[n][degn]; edge.weight[n]=weight[n][degn]; }
        edge.deg = degm;
        if (edge.PointOnNonparallelCurve(curve, &p)) {
            edge.ClosestPointTo(p, u); *v=1.0;
            dbp("found U=%g, V=1.0 point=(%.3f %.3f %.3f)", *u, CO(p));
            return true;
        }            
      }
    }
    return false;
}
bool SSurface::PointIntersectingLine(Vector p0, Vector p1, double *u, double *v) const
{
    int i;
    for(i = 0; i < 20; i++) {
        Vector pi, p, tu, tv;
        p = PointAt(*u, *v);
        TangentsAt(*u, *v, &tu, &tv);

        Vector n = (tu.Cross(tv)).WithMagnitude(1);
        double d = p.Dot(n);

        bool parallel;
        pi = Vector::AtIntersectionOfPlaneAndLine(n, d, p0, p1, &parallel);
        if(parallel) {
            dbp("parallel (surface intersecting line)");
            break;
        }

        // Check for convergence - success exits
        if(pi.Equals(p, RATPOLY_EPS)) return true;

        n = tu.Cross(tv);
        Vector ty = n.Cross(tu).ScaledBy(1.0/tu.MagSquared());
        Vector tx = tv.Cross(n).ScaledBy(1.0/tv.MagSquared());

        // Adjust our guess and iterate
        Vector dp = pi.Minus(p);
        double du = dp.Dot(tx), dv = dp.Dot(ty);
        *u += du / tx.MagSquared();
        *v += dv / ty.MagSquared();
    }
    // Lets try the edge of the surface against the line before giving up
    SBezier curve = {};
    curve.ctrl[0] = p0; curve.weight[0] = 1.0;
    curve.ctrl[1] = p1; curve.weight[1] = 1.0;
    curve.deg = 1;
    if (EdgeCurveIntersection(u,v, &curve)) {
      return true;
    }
    dbp("didn't converge (surface intersecting line)");
    return false;
}

Vector SSurface::ClosestPointOnThisAndSurface(SSurface *srf2, Vector p) {
    // This is untested.
    int i, j;
    Point2d puv[2];
    SSurface *srf[2] = { this, srf2 };

    for(j = 0; j < 2; j++) {
        (srf[j])->ClosestPointTo(p, &(puv[j]), /*mustConverge=*/false);
    }

    for(i = 0; i < 10; i++) {
        Vector tu[2], tv[2], cp[2], n[2];
        double d[2];

        for(j = 0; j < 2; j++) {
            (srf[j])->TangentsAt(puv[j].x, puv[j].y, &(tu[j]), &(tv[j]));

            cp[j] = (srf[j])->PointAt(puv[j]);

            n[j] = ((tu[j]).Cross(tv[j])).WithMagnitude(1);
            d[j] = (n[j]).Dot(cp[j]);
        }

        if((cp[0]).Equals(cp[1], RATPOLY_EPS)) break;

        Vector p0 = Vector::AtIntersectionOfPlanes(n[0], d[0], n[1], d[1]),
               dp = (n[0]).Cross(n[1]);

        Vector pc = p.ClosestPointOnLine(p0, dp);

        // Adjust our guess and iterate
        for(j = 0; j < 2; j++) {
            Vector n = tu[j].Cross(tv[j]);
            Vector ty = n.Cross(tu[j]).ScaledBy(1.0/tu[j].MagSquared());
            Vector tx = tv[j].Cross(n).ScaledBy(1.0/tv[j].MagSquared());

            Vector dc = pc.Minus(cp[j]);
            double du = dc.Dot(tx), dv = dc.Dot(ty);
            puv[j].x += du / tx.MagSquared();
            puv[j].y += dv / ty.MagSquared();
        }
    }
    if(i >= 10) {
        dbp("this and srf, didn't converge, d=%g",
            (puv[0].Minus(puv[1])).Magnitude());
    }

    // If this converged, then the two points are actually equal.
    return ((srf[0])->PointAt(puv[0])).Plus(
           ((srf[1])->PointAt(puv[1]))).ScaledBy(0.5);
}

void SSurface::PointOnSurfaces(SSurface *s1, SSurface *s2, double *up, double *vp)
{
    double u[3] = { *up, 0, 0 }, v[3] = { *vp, 0, 0 };
    SSurface *srf[3] = { this, s1, s2 };

    // Get initial guesses for (u, v) in the other surfaces
    Vector p = PointAt(*u, *v);
    (srf[1])->ClosestPointTo(p, &(u[1]), &(v[1]), /*mustConverge=*/false);
    (srf[2])->ClosestPointTo(p, &(u[2]), &(v[2]), /*mustConverge=*/false);

    int i, j;
    for(i = 0; i < 20; i++) {
        // Approximate each surface by a plane
        Vector p[3], tu[3], tv[3], n[3];
        double d[3];
        for(j = 0; j < 3; j++) {
            p[j] = (srf[j])->PointAt(u[j], v[j]);
            (srf[j])->TangentsAt(u[j], v[j], &(tu[j]), &(tv[j]));
            n[j] = ((tu[j]).Cross(tv[j])).WithMagnitude(1);
            d[j] = (n[j]).Dot(p[j]);
        }

        // If a = b and b = c, then does a = c? No, it doesn't.
        if((p[0]).Equals(p[1], RATPOLY_EPS) &&
           (p[1]).Equals(p[2], RATPOLY_EPS) &&
           (p[2]).Equals(p[0], RATPOLY_EPS))
        {
            *up = u[0];
            *vp = v[0];
            return;
        }

        bool parallel;
        Vector pi = Vector::AtIntersectionOfPlanes(n[0], d[0],
                                                   n[1], d[1],
                                                   n[2], d[2], &parallel);

        if(parallel) { // lets try something else for parallel planes
            pi = p[0].Plus(p[1]).Plus(p[2]).ScaledBy(1.0/3.0);
        }

        for(j = 0; j < 3; j++) {
            Vector n = tu[j].Cross(tv[j]);
            Vector ty = n.Cross(tu[j]).ScaledBy(1.0/tu[j].MagSquared());
            Vector tx = tv[j].Cross(n).ScaledBy(1.0/tv[j].MagSquared());

            Vector dp = pi.Minus(p[j]);
            double du = dp.Dot(tx), dv = dp.Dot(ty);

            u[j] += du / tx.MagSquared();
            v[j] += dv / ty.MagSquared();
        }
    }
    dbp("didn't converge (three surfaces intersecting)");
}

void SSurface::PointOnCurve(const SBezier *curve, double *up, double *vp)
{
    Vector tu,tv,n;
    double u = *up, v = *vp;
    Vector ps = PointAt(u, v);
    // Get initial guesses for t on the curve
    double tCurve = 0.5;
    curve->ClosestPointTo(ps, &tCurve, /*mustConverge=*/false);
    if(tCurve < 0.0) tCurve = 0.0;
    if(tCurve > 1.0) tCurve = 1.0;

    for(int i = 0; i < 30; i++) {
        // Approximate the surface by a plane
        Vector ps = PointAt(u, v);
        TangentsAt(u, v, &tu, &tv);
        n = tu.Cross(tv).WithMagnitude(1);

        // point on curve and tangent line direction
        Vector pc = curve->PointAt(tCurve);
        Vector tc = curve->TangentAt(tCurve);

        if(ps.Equals(pc, RATPOLY_EPS)) {
            // Converging means the curve is within RATPOLY_EPS of the surface
            // here. If the curve crosses the surface at angle theta, that
            // places us within RATPOLY_EPS/sin(theta) of the intersection
            // along the curve, and the trims that meet there need it within
            // LENGTH_EPS; so for sin(theta) < RATPOLY_EPS/LENGTH_EPS we may
            // be too far off. Where the curve is tangent to the surface we can
            // be much farther off (e.g. 2e-4 mm, for a curve in a plane that
            // an arc blends into). The intersection is then usually on the
            // edge of the surface, where it meets the face it's tangent to;
            // the curve crosses that edge, so intersect them instead.
            if(fabs((tc.WithMagnitude(1)).Dot(n)) < RATPOLY_EPS/LENGTH_EPS) {
                double ue = u, ve = v;
                SBezier sb = *curve;
                // The nearest edge may not be the one the intersection is on,
                // and then this finds some other crossing of that edge. The
                // one we want is within the chord tolerance of where we
                // converged, the same slop that's allowed in deciding whether
                // a split point is on a trim curve.
                if(EdgeCurveIntersection(&ue, &ve, &sb) &&
                   (PointAt(ue, ve).Minus(ps)).Magnitude() < SS.ChordTolMm())
                {
                    u = ue;
                    v = ve;
                }
            }
            *up = u;
            *vp = v;
            return;
        }

        //pi is where the curve tangent line intersects the surface tangent plane
        Vector pi;
        double d = tc.Dot(n);
        if (fabs(d) < 1e-10) { // parallel line and plane, guess the average rather than fail
            pi = pc.Plus(ps).ScaledBy(0.5);
        } else {
            pi = pc.Minus(tc.ScaledBy(pc.Minus(ps).Dot(n)/d));
        }

        // project the point onto the tangent plane and line
        {
            Vector n = tu.Cross(tv);
            Vector ty = n.Cross(tu).ScaledBy(1.0/tu.MagSquared());
            Vector tx = tv.Cross(n).ScaledBy(1.0/tv.MagSquared());

            Vector dp = pi.Minus(ps);
            double du = dp.Dot(tx), dv = dp.Dot(ty);

            u += du / tx.MagSquared();
            v += dv / ty.MagSquared();
        }
        tCurve += pi.Minus(pc).Dot(tc) / tc.MagSquared();
        if(tCurve < 0.0) tCurve = 0.0;
        if(tCurve > 1.0) tCurve = 1.0;
    }
    dbp("didn't converge (surface and curve intersecting)");
}

} // namespace SolveSpace
