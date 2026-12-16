//-----------------------------------------------------------------------------
// Native rational Bezier lofting (skinning) for SolveSpace SShell.
// Builds watertight shells of degree (1..3, 1..3) rational Bezier patches
// stitched along exact shared SCurves.
//-----------------------------------------------------------------------------
#include "srf/loft.h"

#include <algorithm>
#include <cmath>

namespace SolveSpace {
namespace Loft {

//-----------------------------------------------------------------------------
// Centripetal parameterization across stations (averaged over all matched
// control points), preventing cusps/overshoot on unevenly spaced profiles.
// For closed loops, returns K+1 entries with v[0] = 0 and v[K] = 1.
// For open loops, returns K entries with v[0] = 0 and v[K-1] = 1.
//-----------------------------------------------------------------------------
void ComputeCentripetalParams(const std::vector<std::vector<SBezier>> &chains,
                              bool closedLoop, std::vector<double> *vParams) {
    vParams->clear();
    size_t K = chains.size();
    if(K < 2) {
        vParams->push_back(0.0);
        return;
    }
    size_t numSpans = closedLoop ? K : (K - 1);
    std::vector<double> dv(numSpans, 0.0);
    double total = 0.0;

    for(size_t k = 0; k < numSpans; k++) {
        size_t kn = (k + 1) % K;
        double sumDist = 0.0;
        int count = 0;
        for(size_t s = 0; s < chains[k].size(); s++) {
            const SBezier &ba = chains[k][s];
            const SBezier &bb = chains[kn][s];
            int deg = std::min(ba.deg, bb.deg);
            for(int c = 0; c <= deg; c++) {
                sumDist += bb.ctrl[c].Minus(ba.ctrl[c]).Magnitude();
                count++;
            }
        }
        double avgDist = (count > 0) ? (sumDist / count) : 1.0;
        double step = sqrt(std::max(avgDist, 1e-6));
        dv[k] = step;
        total += step;
    }

    if(total < 1e-12) {
        for(size_t k = 0; k <= numSpans; k++) {
            vParams->push_back((double)k / (double)numSpans);
        }
        return;
    }

    vParams->reserve(numSpans + 1);
    double acc = 0.0;
    vParams->push_back(0.0);
    for(size_t k = 0; k < numSpans; k++) {
        acc += dv[k];
        vParams->push_back((k + 1 == numSpans) ? 1.0 : (acc / total));
    }
}

//-----------------------------------------------------------------------------
// Standard O(N) Thomas algorithm for a tridiagonal system:
//   a[i]*x[i-1] + b[i]*x[i] + c[i]*x[i+1] = rhs[i], i = 0..n-1
//-----------------------------------------------------------------------------
static void SolveTridiagonal(const std::vector<double> &a,
                             const std::vector<double> &b,
                             const std::vector<double> &c,
                             const std::vector<double> &rhs,
                             std::vector<double> *x) {
    size_t n = b.size();
    x->assign(n, 0.0);
    if(n == 0) return;
    if(n == 1) {
        (*x)[0] = (fabs(b[0]) > 1e-15) ? (rhs[0] / b[0]) : 0.0;
        return;
    }
    std::vector<double> cp(n, 0.0);
    std::vector<double> dp(n, 0.0);
    double denom = b[0];
    if(fabs(denom) < 1e-15) denom = 1e-15;
    cp[0] = c[0] / denom;
    dp[0] = rhs[0] / denom;
    for(size_t i = 1; i < n; i++) {
        denom = b[i] - a[i] * cp[i - 1];
        if(fabs(denom) < 1e-15) denom = 1e-15;
        cp[i] = (i + 1 < n) ? (c[i] / denom) : 0.0;
        dp[i] = (rhs[i] - a[i] * dp[i - 1]) / denom;
    }
    (*x)[n - 1] = dp[n - 1];
    for(size_t i = n - 1; i-- > 0;) {
        (*x)[i] = dp[i] - cp[i] * (*x)[i + 1];
    }
}

//-----------------------------------------------------------------------------
// C2 cubic spline derivative solver for open curves.
// Uses clamped boundary derivatives when requested; otherwise Not-a-Knot for
// K >= 4 and Natural (y'' = 0) for K <= 3.
//-----------------------------------------------------------------------------
void SolveCubicSpline1D(const std::vector<double> &v, const std::vector<double> &y,
                        bool clampStart, double dyStart,
                        bool clampEnd, double dyEnd,
                        std::vector<double> *dyOut) {
    size_t K = y.size();
    dyOut->assign(K, 0.0);
    if(K < 2) return;

    if(K == 2) {
        double h0 = std::max(v[1] - v[0], 1e-12);
        double slope = (y[1] - y[0]) / h0;
        if(clampStart && clampEnd) {
            (*dyOut)[0] = dyStart;
            (*dyOut)[1] = dyEnd;
        } else if(clampStart) {
            (*dyOut)[0] = dyStart;
            // Natural at v[1]: 2*d1 + d0 = 3*slope -> d1 = (3*slope - d0)/2
            (*dyOut)[1] = 0.5 * (3.0 * slope - dyStart);
        } else if(clampEnd) {
            (*dyOut)[1] = dyEnd;
            (*dyOut)[0] = 0.5 * (3.0 * slope - dyEnd);
        } else {
            (*dyOut)[0] = slope;
            (*dyOut)[1] = slope;
        }
        return;
    }

    std::vector<double> h(K - 1), delta(K - 1);
    for(size_t k = 0; k + 1 < K; k++) {
        h[k] = std::max(v[k + 1] - v[k], 1e-12);
        delta[k] = (y[k + 1] - y[k]) / h[k];
    }

    std::vector<double> a(K, 0.0), b(K, 0.0), c(K, 0.0), rhs(K, 0.0);

    // Start boundary condition (row 0)
    if(clampStart) {
        b[0] = 1.0;
        c[0] = 0.0;
        rhs[0] = dyStart;
    } else if(K >= 4) {
        // Not-a-knot at v[1]
        double h0 = h[0], h1 = h[1];
        b[0] = h1;
        c[0] = h0 + h1;
        rhs[0] = (h1 * (3.0 * h0 + 2.0 * h1) * delta[0] + h0 * h0 * delta[1]) / (h0 + h1);
    } else {
        // Natural (y''(v0) = 0)
        b[0] = 2.0;
        c[0] = 1.0;
        rhs[0] = 3.0 * delta[0];
    }

    // Interior C2 continuity equations (rows 1..K-2)
    for(size_t k = 1; k + 1 < K; k++) {
        a[k] = 1.0 / h[k - 1];
        b[k] = 2.0 * (1.0 / h[k - 1] + 1.0 / h[k]);
        c[k] = 1.0 / h[k];
        rhs[k] = 3.0 * (delta[k - 1] / h[k - 1] + delta[k] / h[k]);
    }

    // End boundary condition (row K-1)
    if(clampEnd) {
        a[K - 1] = 0.0;
        b[K - 1] = 1.0;
        rhs[K - 1] = dyEnd;
    } else if(K >= 4) {
        // Not-a-knot at v[K-2]
        double ha = h[K - 3], hb = h[K - 2];
        a[K - 1] = ha + hb;
        b[K - 1] = ha;
        rhs[K - 1] = (hb * hb * delta[K - 3] + ha * (3.0 * hb + 2.0 * ha) * delta[K - 2]) /
                     (ha + hb);
    } else {
        // Natural (y''(v_{K-1}) = 0)
        a[K - 1] = 1.0;
        b[K - 1] = 2.0;
        rhs[K - 1] = 3.0 * delta[K - 2];
    }

    SolveTridiagonal(a, b, c, rhs, dyOut);
}

//-----------------------------------------------------------------------------
// Periodic C2 cubic spline derivative solver via Sherman-Morrison cyclic
// tridiagonal reduction (O(K), strictly diagonally dominant, zero seam cusp!).
// v has size K+1 (with v[0]=0, v[K]=1), y has size K (wrapping y[K]=y[0]).
//-----------------------------------------------------------------------------
void SolvePeriodicCubicSpline1D(const std::vector<double> &v, const std::vector<double> &y,
                                std::vector<double> *dyOut) {
    size_t K = y.size();
    dyOut->assign(K, 0.0);
    if(K < 2) return;

    std::vector<double> h(K), delta(K);
    for(size_t k = 0; k < K; k++) {
        size_t kn = (k + 1) % K;
        h[k] = std::max(v[k + 1] - v[k], 1e-12);
        delta[k] = (y[kn] - y[k]) / h[k];
    }

    std::vector<double> a(K, 0.0), b(K, 0.0), c(K, 0.0), rhs(K, 0.0);
    for(size_t k = 0; k < K; k++) {
        size_t kp = (k + K - 1) % K;
        a[k] = 1.0 / h[kp];
        b[k] = 2.0 * (1.0 / h[kp] + 1.0 / h[k]);
        c[k] = 1.0 / h[k];
        rhs[k] = 3.0 * (delta[kp] / h[kp] + delta[k] / h[k]);
    }

    if(K == 2) {
        // 2x2 cyclic: (b0) d0 + (a0+c0) d1 = rhs0; (a1+c1) d0 + (b1) d1 = rhs1
        double m00 = b[0], m01 = a[0] + c[0];
        double m10 = a[1] + c[1], m11 = b[1];
        double det = m00 * m11 - m01 * m10;
        if(fabs(det) > 1e-15) {
            (*dyOut)[0] = (m11 * rhs[0] - m01 * rhs[1]) / det;
            (*dyOut)[1] = (-m10 * rhs[0] + m00 * rhs[1]) / det;
        }
        return;
    }

    // Sherman-Morrison cyclic tridiagonal solve:
    // Off-diagonal wrap terms: alpha = c[K-1] (top-right? No: row K-1, col 0),
    // beta = a[0] (row 0, col K-1).
    double alpha = c[K - 1];
    double beta  = a[0];
    double gamma = -b[0];

    std::vector<double> bb = b;
    bb[0]     = b[0] - gamma;
    bb[K - 1] = b[K - 1] - (alpha * beta) / gamma;

    std::vector<double> aa = a;
    std::vector<double> cc = c;
    aa[0]     = 0.0;
    cc[K - 1] = 0.0;

    std::vector<double> z;
    SolveTridiagonal(aa, bb, cc, rhs, &z);

    std::vector<double> u(K, 0.0);
    u[0]     = gamma;
    u[K - 1] = alpha;
    std::vector<double> q;
    SolveTridiagonal(aa, bb, cc, u, &q);

    double fact = (z[0] + (beta / gamma) * z[K - 1]) /
                  (1.0 + q[0] + (beta / gamma) * q[K - 1]);
    for(size_t k = 0; k < K; k++) {
        (*dyOut)[k] = z[k] - fact * q[k];
    }
}

//-----------------------------------------------------------------------------
// Fritsch-Carlson monotone cubic Hermite slopes for rational weight channel.
// Guarantees w(v) stays strictly within [min(w), max(w)] > 0 with no poles!
//-----------------------------------------------------------------------------
void ComputeMonotoneHermiteSlopes(const std::vector<double> &v, const std::vector<double> &w,
                                  bool closedLoop, std::vector<double> *dwOut) {
    size_t K = w.size();
    dwOut->assign(K, 0.0);
    if(K < 2) return;

    size_t numSpans = closedLoop ? K : (K - 1);
    std::vector<double> h(numSpans), d(numSpans);
    for(size_t k = 0; k < numSpans; k++) {
        size_t kn = (k + 1) % K;
        h[k] = std::max(v[k + 1] - v[k], 1e-12);
        d[k] = (w[kn] - w[k]) / h[k];
    }

    for(size_t k = 0; k < K; k++) {
        if(!closedLoop && k == 0) {
            (*dwOut)[0] = d[0];
        } else if(!closedLoop && k == K - 1) {
            (*dwOut)[K - 1] = d[K - 2];
        } else {
            size_t kp = (k + numSpans - 1) % numSpans;
            double dPrev = d[kp], dNext = d[k];
            if(dPrev * dNext <= 0.0) {
                (*dwOut)[k] = 0.0;
            } else {
                // Weighted harmonic mean
                double w1 = 2.0 * h[k] + h[kp];
                double w2 = h[k] + 2.0 * h[kp];
                (*dwOut)[k] = (w1 + w2) / (w1 / dPrev + w2 / dNext);
            }
        }
    }

    // Clamp slope magnitudes per span so cubic Hermite stays strictly monotone.
    for(size_t k = 0; k < numSpans; k++) {
        size_t kn = (k + 1) % K;
        if(fabs(d[k]) < 1e-12) {
            (*dwOut)[k] = 0.0;
            (*dwOut)[kn] = 0.0;
            continue;
        }
        double a = (*dwOut)[k] / d[k];
        double b = (*dwOut)[kn] / d[k];
        double mag2 = a * a + b * b;
        if(mag2 > 9.0) {
            double tau = 3.0 / sqrt(mag2);
            (*dwOut)[k]  = tau * a * d[k];
            (*dwOut)[kn] = tau * b * d[k];
        }
    }
}

//-----------------------------------------------------------------------------
// Build a single ruled (degn = 1) rational Bezier patch between c0 and c1
// in homogeneous 4D coordinates. If the resulting (1, 1) patch is coplanar
// (e.g. a frustum trapezoid), wrap it in an affine plane matching SolveSpace's
// planar invariant while keeping exact outward normal.
//-----------------------------------------------------------------------------
static SSurface BuildRuledPatch(const SBezier &c0, const SBezier &c1, bool *wasMadeAffinePlane) {
    if(wasMadeAffinePlane) *wasMadeAffinePlane = false;
    SSurface s = {};
    int deg = std::max(c0.deg, c1.deg);
    SBezier b0 = ElevateDegreeTo(c0, deg);
    SBezier b1 = ElevateDegreeTo(c1, deg);

    s.degm = deg;
    s.degn = 1;
    for(int i = 0; i <= deg; i++) {
        s.ctrl[i][0]   = b0.ctrl[i];
        s.weight[i][0] = b0.weight[i];
        s.ctrl[i][1]   = b1.ctrl[i];
        s.weight[i][1] = b1.weight[i];
    }

    // If this is a coplanar degree-(1,1) quad that isn't already a parallelogram
    // (for example, a tapered frustum trapezoid), reparameterize it as an
    // affine FromPlane patch so SolveSpace's planar trims & booleans are exact.
    if(s.degm == 1 && s.degn == 1 && !s.IsPlanar() &&
       s.DepartureFromCoplanar() < LENGTH_EPS)
    {
        Vector n = s.NormalAt(0.5, 0.5);
        if(n.Magnitude() > LENGTH_EPS * LENGTH_EPS) {
            std::vector<Vector> pts;
            pts.push_back(s.ctrl[0][0]);
            pts.push_back(s.ctrl[1][0]);
            pts.push_back(s.ctrl[0][1]);
            pts.push_back(s.ctrl[1][1]);
            SSurface affine = MakeAffinePlanarSurface(pts, n.WithMagnitude(1.0));
            if(wasMadeAffinePlane) *wasMadeAffinePlane = true;
            return affine;
        }
    }
    return s;
}

//-----------------------------------------------------------------------------
// Add a planar end cap surface to the shell, trimmed by the boundary curves of
// one outer loop plus its optional inner hole loops.
//-----------------------------------------------------------------------------
void AddPlanarCapToShell(SShell *sh,
                         const std::vector<std::vector<SBezier>> &loopBeziers,
                         const std::vector<std::vector<hSCurve>> &capCurves,
                         const std::vector<std::vector<hSSurface>> &adjSurfs,
                         Vector outwardNormal,
                         bool isStartCap,
                         RgbaColor color,
                         hEntity faceEntity) {
    std::vector<Vector> allPts;
    for(size_t l = 0; l < loopBeziers.size(); l++) {
        for(size_t i = 0; i < loopBeziers[l].size(); i++) {
            const SBezier &sb = loopBeziers[l][i];
            for(int c = 0; c <= sb.deg; c++) {
                allPts.push_back(sb.ctrl[c]);
            }
        }
    }
    if(allPts.size() < 3) return;

    SSurface cap = MakeAffinePlanarSurface(allPts, outwardNormal);
    cap.color = color;
    cap.face = faceEntity.v;
    hSSurface hCap = sh->surface.AddAndAssignId(&cap);

    for(size_t l = 0; l < capCurves.size(); l++) {
        for(size_t i = 0; i < capCurves[l].size(); i++) {
            hSCurve hc = capCurves[l][i];
            SCurve *sc = sh->curve.FindById(hc);
            // Wire the cap surface handle into the curve's open slot.
            if(isStartCap) {
                sc->surfA = hCap;
                sc->surfB = adjSurfs[l][i];
            } else {
                sc->surfA = hCap;
                sc->surfB = adjSurfs[l][i];
            }
            // Start cap (normal -loftDir): outer CCW curves trim with backwards=false.
            // End cap   (normal +loftDir): outer CCW curves trim with backwards=true.
            STrimBy stb = STrimBy::EntireCurve(sh, hc, /*backwards=*/!isStartCap);
            sh->surface.FindById(hCap)->trim.Add(&stb);
        }
    }
}

//-----------------------------------------------------------------------------
// Core watertight tube builder for a single matched loop chain across K stations.
//-----------------------------------------------------------------------------
void BuildSkinnedTube(SShell *sh,
                      const std::vector<std::vector<SBezier>> &compatChains,
                      bool closedLoop,
                      bool ruled,
                      const EndTangentSpec &startTan,
                      const EndTangentSpec &endTan,
                      bool hasStartApex, Vector startApex,
                      bool hasEndApex, Vector endApex,
                      RgbaColor color,
                      bool isHole,
                      Group *group,
                      Sketch *sketch,
                      std::vector<hSCurve> *startCapCurves,
                      std::vector<hSCurve> *endCapCurves,
                      std::vector<hSSurface> *startCapAdjSurfs,
                      std::vector<hSSurface> *endCapAdjSurfs) {
    (void)isHole;
    size_t K = compatChains.size();
    if(K == 0) return;
    size_t numSegs = compatChains[0].size();
    if(numSegs == 0) return;

    // Build augmented chain list if start or end apex is present.
    // Apex stations are handled via collapsed pole patches at the first/last span.
    bool useRuled = ruled;
    if(!closedLoop && K == 2 && !startTan.clamped && !endTan.clamped &&
       !hasStartApex && !hasEndApex)
    {
        useRuled = true;
    }

    size_t numSketchSpans = closedLoop ? K : (K > 1 ? (K - 1) : 0);
    size_t totalSpans = numSketchSpans + (hasStartApex ? 1 : 0) + (hasEndApex ? 1 : 0);
    if(totalSpans == 0) return;

    // Precompute cubic spline derivatives across sketch stations if smooth & K >= 2.
    std::vector<double> vParams;
    // derivs[seg][ctrl][station] -> Vector derivative dP/dv
    // wDerivs[seg][ctrl][station] -> double derivative dw/dv
    std::vector<std::vector<std::vector<Vector>>> derivs;
    std::vector<std::vector<std::vector<double>>> wDerivs;

    if(!useRuled && K >= 2) {
        ComputeCentripetalParams(compatChains, closedLoop, &vParams);
        derivs.resize(numSegs);
        wDerivs.resize(numSegs);

        for(size_t s = 0; s < numSegs; s++) {
            int deg = compatChains[0][s].deg;
            derivs[s].resize(deg + 1);
            wDerivs[s].resize(deg + 1);

            for(int c = 0; c <= deg; c++) {
                std::vector<double> px(K), py(K), pz(K), pw(K);
                for(size_t k = 0; k < K; k++) {
                    px[k] = compatChains[k][s].ctrl[c].x;
                    py[k] = compatChains[k][s].ctrl[c].y;
                    pz[k] = compatChains[k][s].ctrl[c].z;
                    pw[k] = compatChains[k][s].weight[c];
                }

                std::vector<double> dx, dy, dz, dw;
                if(closedLoop) {
                    SolvePeriodicCubicSpline1D(vParams, px, &dx);
                    SolvePeriodicCubicSpline1D(vParams, py, &dy);
                    SolvePeriodicCubicSpline1D(vParams, pz, &dz);
                } else {
                    bool cS = startTan.clamped && s < startTan.tangents.size() &&
                              c < (int)startTan.tangents[s].size();
                    bool cE = endTan.clamped && s < endTan.tangents.size() &&
                              c < (int)endTan.tangents[s].size();
                    Vector tS = cS ? startTan.tangents[s][c] : Vector{0, 0, 0};
                    Vector tE = cE ? endTan.tangents[s][c] : Vector{0, 0, 0};
                    // Convert geometric tangent per unit span to d/dv by scaling
                    // with the local parameter span dv when clamped.
                    double dvStart = std::max(vParams[1] - vParams[0], 1e-12);
                    double dvEnd   = std::max(vParams[K - 1] - vParams[K - 2], 1e-12);
                    SolveCubicSpline1D(vParams, px, cS, tS.x / dvStart, cE, tE.x / dvEnd, &dx);
                    SolveCubicSpline1D(vParams, py, cS, tS.y / dvStart, cE, tE.y / dvEnd, &dy);
                    SolveCubicSpline1D(vParams, pz, cS, tS.z / dvStart, cE, tE.z / dvEnd, &dz);
                }
                ComputeMonotoneHermiteSlopes(vParams, pw, closedLoop, &dw);

                derivs[s][c].resize(K);
                wDerivs[s][c].resize(K);
                for(size_t k = 0; k < K; k++) {
                    derivs[s][c][k] = { dx[k], dy[k], dz[k] };
                    wDerivs[s][c][k] = dw[k];
                }
            }
        }
    }

    // 1. Create all side SSurface patches: surfs[seg][span]
    //    Also keep exact longitudinal boundary curve for each patch's u=0 edge
    //    (captured BEFORE affine-plane reparameterization!).
    std::vector<std::vector<hSSurface>> surfs(numSegs, std::vector<hSSurface>(totalSpans));
    std::vector<std::vector<SBezier>>   longSeamBeziers(numSegs, std::vector<SBezier>(totalSpans));
    std::vector<std::vector<bool>>      patchIsPlanar(numSegs, std::vector<bool>(totalSpans, false));

    size_t spanOffset = hasStartApex ? 1 : 0;

    // Optional start apex span (span 0)
    if(hasStartApex) {
        for(size_t s = 0; s < numSegs; s++) {
            std::vector<Vector> splineTan;
            const std::vector<Vector> *adjT = NULL;
            double vSpanApex = 1.0;
            if(!useRuled) {
                if(K >= 2 && s < derivs.size()) {
                    int deg = compatChains[0][s].deg;
                    splineTan.resize(deg + 1);
                    for(int c = 0; c <= deg; c++) {
                        splineTan[c] = derivs[s][c][0];
                    }
                    adjT = &splineTan;
                    vSpanApex = (vParams.size() > 1) ? std::max(vParams[1] - vParams[0], 1e-6) : 1.0;
                } else if(K == 1 && endTan.clamped && s < endTan.tangents.size()) {
                    adjT = &endTan.tangents[s];
                    vSpanApex = 1.0;
                }
            }
            SSurface ss = BuildApexPatch(compatChains[0][s], startApex, /*apexAtStart=*/true,
                                         !useRuled, adjT, vSpanApex);
            ss.color = color;
            // Longitudinal u=0 seam runs from apex to compatChains[0][s].Start()
            SBezier seam = {};
            seam.deg = ss.degn;
            for(int j = 0; j <= ss.degn; j++) {
                seam.ctrl[j] = ss.ctrl[0][j];
                seam.weight[j] = ss.weight[0][j];
            }
            longSeamBeziers[s][0] = seam;

            // If ruled planar triangle, wrap in affine plane for exact planar booleans.
            if(ss.degm == 1 && ss.degn == 1 && ss.DepartureFromCoplanar() < LENGTH_EPS) {
                Vector n = ss.NormalAt(0.5, 0.5);
                if(n.Magnitude() > LENGTH_EPS * LENGTH_EPS) {
                    std::vector<Vector> pts;
                    pts.push_back(startApex);
                    pts.push_back(compatChains[0][s].ctrl[0]);
                    pts.push_back(compatChains[0][s].ctrl[1]);
                    ss = MakeAffinePlanarSurface(pts, n.WithMagnitude(1.0));
                    ss.color = color;
                }
            }
            patchIsPlanar[s][0] = ss.IsPlanar();
            surfs[s][0] = sh->surface.AddAndAssignId(&ss);
        }
    }

    // Sketch-to-sketch spans
    for(size_t k = 0; k < numSketchSpans; k++) {
        size_t kn = (k + 1) % K;
        size_t spIdx = spanOffset + k;
        double dv = (!useRuled && vParams.size() > k + 1) ? (vParams[k + 1] - vParams[k]) : 1.0;

        for(size_t s = 0; s < numSegs; s++) {
            const SBezier &b0 = compatChains[k][s];
            const SBezier &b1 = compatChains[kn][s];
            SSurface ss = {};
            SBezier seam = {};

            if(useRuled) {
                seam = SBezier::From(b0.ctrl[0], b1.ctrl[0]);
                bool madeAffine = false;
                ss = BuildRuledPatch(b0, b1, &madeAffine);
                ss.color = color;
                // Bind selectable planar side face entity if created in Group::Generate().
                if(ss.IsPlanar() && group != NULL && sketch != NULL && b0.entity != 0) {
                    hEntity srcEnt = { b0.entity };
                    hEntity hface = group->Remap(srcEnt,
                        Group::REMAP_LOFT_SIDE_FACE + (int)spIdx * 10000);
                    if(sketch->entity.FindByIdNoOops(hface) != NULL) {
                        ss.face = hface.v;
                    }
                }
            } else {
                int deg = b0.deg;
                ss.degm = deg;
                ss.degn = 3;
                for(int c = 0; c <= deg; c++) {
                    Vector p0 = b0.ctrl[c];
                    Vector p3 = b1.ctrl[c];
                    Vector p1 = p0.Plus(derivs[s][c][k].ScaledBy(dv / 3.0));
                    Vector p2 = p3.Minus(derivs[s][c][kn].ScaledBy(dv / 3.0));

                    double w0 = b0.weight[c];
                    double w3 = b1.weight[c];
                    double w1 = w0 + wDerivs[s][c][k] * (dv / 3.0);
                    double w2 = w3 - wDerivs[s][c][kn] * (dv / 3.0);
                    // Safety clamp: keep weights strictly positive.
                    double minW = std::min(w0, w3) * 0.5;
                    if(w1 < minW) w1 = minW;
                    if(w2 < minW) w2 = minW;

                    ss.ctrl[c][0] = p0; ss.weight[c][0] = w0;
                    ss.ctrl[c][1] = p1; ss.weight[c][1] = w1;
                    ss.ctrl[c][2] = p2; ss.weight[c][2] = w2;
                    ss.ctrl[c][3] = p3; ss.weight[c][3] = w3;
                }
                ss.color = color;
                seam.deg = 3;
                for(int j = 0; j <= 3; j++) {
                    seam.ctrl[j] = ss.ctrl[0][j];
                    seam.weight[j] = ss.weight[0][j];
                }
            }

            longSeamBeziers[s][spIdx] = seam;
            patchIsPlanar[s][spIdx] = ss.IsPlanar();
            surfs[s][spIdx] = sh->surface.AddAndAssignId(&ss);
        }
    }

    // Optional end apex span (last span)
    if(hasEndApex) {
        size_t spIdx = totalSpans - 1;
        for(size_t s = 0; s < numSegs; s++) {
            std::vector<Vector> splineTan;
            const std::vector<Vector> *adjT = NULL;
            double vSpanApex = 1.0;
            if(!useRuled) {
                if(K >= 2 && s < derivs.size()) {
                    int deg = compatChains[K - 1][s].deg;
                    splineTan.resize(deg + 1);
                    for(int c = 0; c <= deg; c++) {
                        splineTan[c] = derivs[s][c][K - 1];
                    }
                    adjT = &splineTan;
                    vSpanApex = (vParams.size() >= K)
                        ? std::max(vParams[K - 1] - vParams[K - 2], 1e-6)
                        : 1.0;
                } else if(K == 1 && startTan.clamped && s < startTan.tangents.size()) {
                    adjT = &startTan.tangents[s];
                    vSpanApex = 1.0;
                }
            }
            SSurface ss = BuildApexPatch(compatChains[K - 1][s], endApex, /*apexAtStart=*/false,
                                         !useRuled, adjT, vSpanApex);
            ss.color = color;
            SBezier seam = {};
            seam.deg = ss.degn;
            for(int j = 0; j <= ss.degn; j++) {
                seam.ctrl[j] = ss.ctrl[0][j];
                seam.weight[j] = ss.weight[0][j];
            }
            longSeamBeziers[s][spIdx] = seam;

            if(ss.degm == 1 && ss.degn == 1 && ss.DepartureFromCoplanar() < LENGTH_EPS) {
                Vector n = ss.NormalAt(0.5, 0.5);
                if(n.Magnitude() > LENGTH_EPS * LENGTH_EPS) {
                    std::vector<Vector> pts;
                    pts.push_back(compatChains[K - 1][s].ctrl[0]);
                    pts.push_back(compatChains[K - 1][s].ctrl[1]);
                    pts.push_back(endApex);
                    ss = MakeAffinePlanarSurface(pts, n.WithMagnitude(1.0));
                    ss.color = color;
                }
            }
            patchIsPlanar[s][spIdx] = ss.IsPlanar();
            surfs[s][spIdx] = sh->surface.AddAndAssignId(&ss);
        }
    }

    // 2. Create station (cross-sectional) SCurves and wire trims.
    //    For each sketch station k = 0..K-1:
    //      - If closedLoop: station k sits between span (k-1 mod K) and span k.
    //      - If open:
    //          station k has prevSpan = (k == 0 && !hasStartApex) ? NONE : (spanOffset + k - 1)
    //          station k has nextSpan = (k == K-1 && !hasEndApex) ? NONE : (spanOffset + k)
    if(startCapCurves) { startCapCurves->clear(); startCapAdjSurfs->clear(); }
    if(endCapCurves)   { endCapCurves->clear();   endCapAdjSurfs->clear(); }

    for(size_t k = 0; k < K; k++) {
        for(size_t s = 0; s < numSegs; s++) {
            SCurve sc = {};
            sc.isExact = true;
            sc.exact = compatChains[k][s];
            double maxDt = (sc.exact.deg > 1) ? 0.125 : 1.0;
            sc.exact.MakePwlInto(&sc.pts, 0.0, maxDt);

            bool hasPrev = closedLoop || (k > 0) || hasStartApex;
            bool hasNext = closedLoop || (k + 1 < K) || hasEndApex;

            size_t prevSpan = closedLoop ? ((k + K - 1) % K) : (spanOffset + k - 1);
            size_t nextSpan = closedLoop ? k : (spanOffset + k);

            hSSurface hPrev = hasPrev ? surfs[s][prevSpan] : hSSurface{ 0 };
            hSSurface hNext = hasNext ? surfs[s][nextSpan] : hSSurface{ 0 };

            sc.surfA = hasPrev ? hPrev : hSSurface{ 0 };
            sc.surfB = hasNext ? hNext : hSSurface{ 0 };
            hSCurve hc = sh->curve.AddAndAssignId(&sc);

            if(hasPrev) {
                // Top boundary (v = 1) of prevSpan: backwards = false
                STrimBy stb = STrimBy::EntireCurve(sh, hc, /*backwards=*/false);
                sh->surface.FindById(hPrev)->trim.Add(&stb);
            } else if(startCapCurves) {
                startCapCurves->push_back(hc);
                startCapAdjSurfs->push_back(hNext);
            }

            if(hasNext) {
                // Bottom boundary (v = 0) of nextSpan: backwards = true
                STrimBy stb = STrimBy::EntireCurve(sh, hc, /*backwards=*/true);
                sh->surface.FindById(hNext)->trim.Add(&stb);
            } else if(endCapCurves) {
                endCapCurves->push_back(hc);
                endCapAdjSurfs->push_back(hPrev);
            }
        }
    }

    // 3. Create longitudinal seam SCurves along u = 0 of every patch[s][sp],
    //    shared with patch[s - 1][sp]'s u = 1 edge.
    for(size_t sp = 0; sp < totalSpans; sp++) {
        for(size_t s = 0; s < numSegs; s++) {
            size_t sPrev = (s + numSegs - 1) % numSegs;
            const SBezier &seam = longSeamBeziers[s][sp];
            if(seam.Start().Equals(seam.Finish()) && seam.deg == 1) {
                continue;
            }
            SCurve sc = {};
            sc.isExact = true;
            sc.exact = seam;
            bool isApexSpan = (hasStartApex && sp == 0) ||
                              (hasEndApex && sp == totalSpans - 1);
            double maxDt = 1.0;
            if(isApexSpan && (!patchIsPlanar[s][sp] || !patchIsPlanar[sPrev][sp])) {
                // Curved degenerate pole patch: ClosestPointTo(apex) maps the pole
                // to a single UV corner, so fine seam sampling keeps the UV trim
                // boundary tight to the pole without shaving the cone/dome tip.
                maxDt = 0.0625;
            } else if(sc.exact.deg > 1) {
                maxDt = 0.125;
            } else if(!patchIsPlanar[s][sp] || !patchIsPlanar[sPrev][sp]) {
                // Twisted non-planar (1,1) patch: match grid subdivision density.
                maxDt = 0.25;
            }
            sc.exact.MakePwlInto(&sc.pts, 0.0, maxDt);

            hSSurface hCurr = surfs[s][sp];
            hSSurface hPrev = surfs[sPrev][sp];
            sc.surfA = hCurr;
            sc.surfB = hPrev;
            hSCurve hc = sh->curve.AddAndAssignId(&sc);

            // Left edge (u = 0) of patch s: backwards = false
            STrimBy stbA = STrimBy::EntireCurve(sh, hc, /*backwards=*/false);
            sh->surface.FindById(hCurr)->trim.Add(&stbA);
            // Right edge (u = 1) of patch sPrev: backwards = true
            STrimBy stbB = STrimBy::EntireCurve(sh, hc, /*backwards=*/true);
            sh->surface.FindById(hPrev)->trim.Add(&stbB);
        }
    }
}

//-----------------------------------------------------------------------------
// Commit 3 default stubs for E4 extension points (replaced by dedicated
// modules loft_rails.cpp and loft_centerline.cpp in Commit 4).
//-----------------------------------------------------------------------------
#ifndef SOLVESPACE_LOFT_HAS_E4
bool BuildGuidedLoftShell(SShell *sh, Sketch *sketch, Group *group,
                          const std::vector<StationData> &stations) {
    (void)sh; (void)sketch; (void)stations;
    SetLoftError(group, LoftError::RAIL_INVALID_CHAIN, "Guide rails not yet enabled.");
    return false;
}

bool BuildCenterlineLoftShell(SShell *sh, Sketch *sketch, Group *group,
                              const std::vector<StationData> &stations) {
    (void)sh; (void)sketch; (void)stations;
    SetLoftError(group, LoftError::CENTERLINE_INVALID, "Centerline path not yet enabled.");
    return false;
}
#endif

} // namespace Loft

//-----------------------------------------------------------------------------
// Top-level SShell::MakeFromLoftOf entry point called from Group::GenerateShellAndMesh.
//-----------------------------------------------------------------------------
void SShell::MakeFromLoftOf(Sketch *sketch, Group *group) {
    using namespace Loft;

    group->loftError = {};
    group->loftConnectorPreview.clear();

    std::vector<StationData> stations;
    if(!ExtractAndAlignStations(sketch, group, &stations)) {
        return;
    }

    // Dispatch to Guide Rails or Centerline builders when requested.
    if(group->loftPathMode == LoftPathMode::GUIDE_RAILS && !group->loftGuides.empty()) {
        if(!BuildGuidedLoftShell(this, sketch, group, stations)) {
            Clear();
        }
        return;
    }
    if(group->loftPathMode == LoftPathMode::CENTERLINE && !group->loftCenterline.empty()) {
        if(!BuildCenterlineLoftShell(this, sketch, group, stations)) {
            Clear();
        }
        return;
    }

    bool hasStartApex = stations.front().isApex;
    bool hasEndApex   = stations.back().isApex;
    Vector startApex  = hasStartApex ? stations.front().apex : Vector{0, 0, 0};
    Vector endApex    = hasEndApex   ? stations.back().apex  : Vector{0, 0, 0};

    std::vector<const StationData *> sketchStations;
    for(size_t i = 0; i < stations.size(); i++) {
        if(!stations[i].isApex) {
            sketchStations.push_back(&stations[i]);
        }
    }
    if(sketchStations.empty()) {
        SetLoftError(group, LoftError::INVALID_SECTION, "Loft requires at least one sketch profile.");
        return;
    }

    bool ruled = (group->subtype == Group::Subtype::LOFT_RULED);
    bool closed = group->loftClosed;
    size_t numOuters = sketchStations[0]->outerLoops.size();
    size_t K = sketchStations.size();

    hEntity startFace = group->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_START);
    hEntity endFace   = group->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_END);
    if(sketch->entity.FindByIdNoOops(startFace) == NULL) startFace = Entity::NO_ENTITY;
    if(sketch->entity.FindByIdNoOops(endFace)   == NULL) endFace   = Entity::NO_ENTITY;

    for(size_t oi = 0; oi < numOuters; oi++) {
        size_t numHoles = sketchStations[0]->innerHoles[oi].size();

        // Collect outer + inner hole cap curves for this outer contour set.
        std::vector<std::vector<SBezier>>   startCapBeziers, endCapBeziers;
        std::vector<std::vector<hSCurve>>   startCapCurves,  endCapCurves;
        std::vector<std::vector<hSSurface>> startCapAdj,     endCapAdj;

        for(size_t loopKind = 0; loopKind <= numHoles; loopKind++) {
            bool isHole = (loopKind > 0);
            std::vector<std::vector<SBezier>> chains(K);
            for(size_t k = 0; k < K; k++) {
                chains[k] = isHole ? sketchStations[k]->innerHoles[oi][loopKind - 1].segs
                                   : sketchStations[k]->outerLoops[oi].segs;
            }

            // Apply explicit Match Connectors on outer loop if configured.
            bool usedConnectors = false;
            if(!isHole && oi == 0 && !group->loftConnectors.empty() && K >= 2) {
                std::vector<std::vector<SBezier>> connCompat;
                if(PartitionLoopsByConnectors(sketch, group, chains, &connCompat,
                                              &group->loftConnectorPreview)) {
                    chains = connCompat;
                    usedConnectors = true;
                } else if(group->loftError.how != LoftError::NONE) {
                    Clear();
                    return;
                }
            }

            if(!usedConnectors) {
                MakeChainsCompatible(&chains, /*closedLoop=*/true);
            }

            // Record default seam preview polyline for the outer loop when active.
            if(!isHole && group->loftConnectorPreview.empty() && K >= 2) {
                std::vector<Vector> seamLine;
                if(hasStartApex) seamLine.push_back(startApex);
                for(size_t k = 0; k < K; k++) {
                    seamLine.push_back(chains[k][0].Start());
                }
                if(hasEndApex) seamLine.push_back(endApex);
                if(closed) seamLine.push_back(chains[0][0].Start());
                group->loftConnectorPreview.push_back(seamLine);
            }

            // Compute Start & End continuity tangents when open and smooth.
            EndTangentSpec startTan = {};
            EndTangentSpec endTan   = {};
            if(!closed && !ruled) {
                Vector startNormal = sketchStations.front()->planeNormal;
                Vector endNormal   = sketchStations.back()->planeNormal;
                Vector startDir = (K >= 2)
                    ? sketchStations[1]->outerLoops[oi].centroid.Minus(
                          sketchStations[0]->outerLoops[oi].centroid)
                    : (hasEndApex ? endApex.Minus(sketchStations[0]->outerLoops[oi].centroid)
                                  : sketchStations[0]->outerLoops[oi].centroid.Minus(startApex));
                Vector endDir = (K >= 2)
                    ? sketchStations[K - 1]->outerLoops[oi].centroid.Minus(
                          sketchStations[K - 2]->outerLoops[oi].centroid)
                    : startDir;

                if(!hasStartApex && (K >= 2 || hasEndApex)) {
                    const std::vector<SBezier> &nbr = (K >= 2) ? chains[1] : chains[0];
                    startTan = ComputeEndTangents(sketch, group, /*isStart=*/true,
                                                  chains[0], nbr, startNormal, startDir);
                    if(group->loftError.how != LoftError::NONE) {
                        Clear();
                        return;
                    }
                }
                if(!hasEndApex && (K >= 2 || hasStartApex)) {
                    const std::vector<SBezier> &nbr = (K >= 2) ? chains[K - 2] : chains[0];
                    endTan = ComputeEndTangents(sketch, group, /*isStart=*/false,
                                                chains[K - 1], nbr, endNormal, endDir);
                    if(group->loftError.how != LoftError::NONE) {
                        Clear();
                        return;
                    }
                }
            }

            std::vector<hSCurve>   sCurves, eCurves;
            std::vector<hSSurface> sAdj, eAdj;
            BuildSkinnedTube(this, chains, closed, ruled, startTan, endTan,
                             hasStartApex, startApex, hasEndApex, endApex,
                             group->color, isHole, group, sketch,
                             (!closed && !hasStartApex) ? &sCurves : NULL,
                             (!closed && !hasEndApex)   ? &eCurves : NULL,
                             (!closed && !hasStartApex) ? &sAdj : NULL,
                             (!closed && !hasEndApex)   ? &eAdj : NULL);

            if(!closed && !hasStartApex) {
                startCapBeziers.push_back(chains.front());
                startCapCurves.push_back(sCurves);
                startCapAdj.push_back(sAdj);
            }
            if(!closed && !hasEndApex) {
                endCapBeziers.push_back(chains.back());
                endCapCurves.push_back(eCurves);
                endCapAdj.push_back(eAdj);
            }
        }

        if(!closed && !hasStartApex && !startCapCurves.empty()) {
            Vector outN = sketchStations.front()->planeNormal.ScaledBy(-1.0);
            AddPlanarCapToShell(this, startCapBeziers, startCapCurves, startCapAdj,
                                outN, /*isStartCap=*/true, group->color, startFace);
        }
        if(!closed && !hasEndApex && !endCapCurves.empty()) {
            Vector outN = sketchStations.back()->planeNormal;
            AddPlanarCapToShell(this, endCapBeziers, endCapCurves, endCapAdj,
                                outN, /*isStartCap=*/false, group->color, endFace);
        }
    }
}

} // namespace SolveSpace
