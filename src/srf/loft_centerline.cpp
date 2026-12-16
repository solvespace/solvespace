//-----------------------------------------------------------------------------
// Bishop Rotation-Minimizing Frame (Wang et al. 2008 Double Reflection)
// centerline-guided lofting for SolveSpace native rational Bezier SShell.
//-----------------------------------------------------------------------------
#include "srf/loft.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace SolveSpace {
namespace Loft {

namespace {

static const double MIN_RATIONAL_WEIGHT = 1e-6;
static const double MONOTONIC_ARC_EPS   = 1e-4;
static const int    N_RMF_SAMPLES       = 256;

inline double ClampDouble(double v, double lo, double hi) {
    if(v < lo) return lo;
    if(v > hi) return hi;
    return v;
}

inline void CopyBezierMeta(const SBezier &src, SBezier *dst) {
    dst->tag    = src.tag;
    dst->auxA   = src.auxA;
    dst->auxB   = src.auxB;
    dst->entity = src.entity;
}

//-----------------------------------------------------------------------------
// Evaluate position on a Bezier spine at arc length s in [0, totalLen].
//-----------------------------------------------------------------------------
static Vector EvalSpinePosAtArcLen(const std::vector<SBezier> &spine,
                                   const std::vector<double> &spineCumLen,
                                   double totalLen, double s) {
    if(spine.empty()) return Vector::From(0.0, 0.0, 0.0);
    if(totalLen <= 1e-15 || spineCumLen.size() != spine.size() + 1) {
        return spine.front().Start();
    }
    if(s <= 0.0) return spine.front().Start();
    if(s >= totalLen) return spine.back().Finish();

    std::vector<double>::const_iterator it =
        std::upper_bound(spineCumLen.begin(), spineCumLen.end(), s);
    size_t idx = (it == spineCumLen.begin()) ? 0 : (size_t)(it - spineCumLen.begin()) - 1;
    if(idx >= spine.size()) idx = spine.size() - 1;

    double segLen = spineCumLen[idx + 1] - spineCumLen[idx];
    double localTarget = s - spineCumLen[idx];
    double t = ParameterAtArcLength(spine[idx], localTarget, segLen);
    return spine[idx].PointAt(t);
}

//-----------------------------------------------------------------------------
// Evaluate exact position and unit tangent on a Bezier spine at arc length s,
// with a finite-difference fallback when TangentAt(t) vanishes at an endpoint.
//-----------------------------------------------------------------------------
static void EvalSpineAtArcLen(const std::vector<SBezier> &spine,
                              const std::vector<double> &spineCumLen,
                              double totalLen, double s,
                              Vector *pos, Vector *tan) {
    if(spine.empty()) {
        *pos = Vector::From(0.0, 0.0, 0.0);
        *tan = Vector::From(0.0, 0.0, 1.0);
        return;
    }

    double sc = ClampDouble(s, 0.0, totalLen);
    size_t idx = 0;
    double t = 0.0;

    if(totalLen <= 1e-15 || spineCumLen.size() != spine.size() + 1) {
        idx = 0;
        t = 0.0;
    } else if(sc <= 0.0) {
        idx = 0;
        t = 0.0;
        while(idx + 1 < spine.size() &&
              (spineCumLen[idx + 1] - spineCumLen[idx]) <= 1e-15) {
            idx++;
        }
    } else if(sc >= totalLen) {
        idx = spine.size() - 1;
        t = 1.0;
        while(idx > 0 &&
              (spineCumLen[idx + 1] - spineCumLen[idx]) <= 1e-15) {
            idx--;
        }
    } else {
        std::vector<double>::const_iterator it =
            std::upper_bound(spineCumLen.begin(), spineCumLen.end(), sc);
        idx = (it == spineCumLen.begin()) ? 0 : (size_t)(it - spineCumLen.begin()) - 1;
        if(idx >= spine.size()) idx = spine.size() - 1;
        double segLen = spineCumLen[idx + 1] - spineCumLen[idx];
        t = ParameterAtArcLength(spine[idx], sc - spineCumLen[idx], segLen);
    }

    *pos = spine[idx].PointAt(t);

    Vector d = spine[idx].TangentAt(t);
    if(d.MagSquared() <= 1e-18) {
        double ds = std::min(1e-4 * totalLen, 1e-3);
        if(ds < 1e-9) ds = std::min(1e-9, 0.25 * totalLen);
        if(ds > 0.0) {
            double sLo = std::max(0.0, sc - ds);
            double sHi = std::min(totalLen, sc + ds);
            if(sHi > sLo) {
                Vector pLo = EvalSpinePosAtArcLen(spine, spineCumLen, totalLen, sLo);
                Vector pHi = EvalSpinePosAtArcLen(spine, spineCumLen, totalLen, sHi);
                d = pHi.Minus(pLo);
            }
        }
    }
    if(d.MagSquared() <= 1e-18) {
        double ds = 1e-2 * totalLen;
        if(ds > 0.0) {
            double sLo = std::max(0.0, sc - ds);
            double sHi = std::min(totalLen, sc + ds);
            if(sHi > sLo) {
                Vector pLo = EvalSpinePosAtArcLen(spine, spineCumLen, totalLen, sLo);
                Vector pHi = EvalSpinePosAtArcLen(spine, spineCumLen, totalLen, sHi);
                d = pHi.Minus(pLo);
            }
        }
    }
    if(d.MagSquared() <= 1e-18) {
        d = spine[idx].Finish().Minus(spine[idx].Start());
    }
    if(d.MagSquared() <= 1e-18) {
        d = Vector::From(0.0, 0.0, 1.0);
    }

    *tan = d.WithMagnitude(1.0);
}

//-----------------------------------------------------------------------------
// Register a sketch station onto the spine:
// 1. Intersect spine with station plane (P(s) - planePoint) . planeNormal == 0,
//    picking the crossing closest to the station's outer-loop centroid.
// 2. Fallback: project centroid onto spine via 128-sample search + golden
//    section refinement.
//-----------------------------------------------------------------------------
static double RegisterStationOnSpine(const std::vector<SBezier> &spine,
                                     const std::vector<double> &spineCumLen,
                                     double totalSpineLen,
                                     const StationData &station) {
    Vector centroid = station.outerLoops.empty()
        ? station.planePoint
        : station.outerLoops[0].centroid;
    Vector planePt = station.planePoint;
    Vector planeN  = station.planeNormal;
    bool hasValidPlane = (planeN.MagSquared() > 1e-24);
    if(hasValidPlane) {
        planeN = planeN.WithMagnitude(1.0);
    }

    bool foundCrossing = false;
    double bestDist2   = std::numeric_limits<double>::max();
    double bestS       = 0.0;

    if(hasValidPlane) {
        static const int N_SEG_SUB   = 32;
        static const double PLANE_EPS = 1e-4;

        for(size_t segIdx = 0; segIdx < spine.size(); segIdx++) {
            const SBezier &sb = spine[segIdx];
            double prevT = 0.0;
            Vector prevP = sb.PointAt(0.0);
            double prevF = prevP.Minus(planePt).Dot(planeN);

            if(std::fabs(prevF) <= PLANE_EPS) {
                double d2 = prevP.Minus(centroid).MagSquared();
                if(d2 < bestDist2) {
                    bestDist2 = d2;
                    bestS = spineCumLen[segIdx];
                    foundCrossing = true;
                }
            }

            for(int j = 1; j <= N_SEG_SUB; j++) {
                double currT = (double)j / (double)N_SEG_SUB;
                Vector currP = sb.PointAt(currT);
                double currF = currP.Minus(planePt).Dot(planeN);

                if(std::fabs(currF) <= PLANE_EPS) {
                    double d2 = currP.Minus(centroid).MagSquared();
                    if(d2 < bestDist2) {
                        bestDist2 = d2;
                        bestS = spineCumLen[segIdx] + ComputeBezierArcLength(sb, 0.0, currT);
                        foundCrossing = true;
                    }
                } else if((prevF < 0.0 && currF > 0.0) || (prevF > 0.0 && currF < 0.0)) {
                    double loT = prevT;
                    double hiT = currT;
                    double loF = prevF;
                    for(int iter = 0; iter < 50; iter++) {
                        double midT = 0.5 * (loT + hiT);
                        double midF = sb.PointAt(midT).Minus(planePt).Dot(planeN);
                        if(std::fabs(midF) <= 1e-12) {
                            loT = hiT = midT;
                            break;
                        }
                        if((loF < 0.0 && midF < 0.0) || (loF > 0.0 && midF > 0.0)) {
                            loT = midT;
                            loF = midF;
                        } else {
                            hiT = midT;
                        }
                    }
                    double rootT = 0.5 * (loT + hiT);
                    Vector rootP = sb.PointAt(rootT);
                    double d2 = rootP.Minus(centroid).MagSquared();
                    if(d2 < bestDist2) {
                        bestDist2 = d2;
                        bestS = spineCumLen[segIdx] + ComputeBezierArcLength(sb, 0.0, rootT);
                        foundCrossing = true;
                    }
                }

                prevT = currT;
                prevP = currP;
                prevF = currF;
            }
        }
    }

    if(foundCrossing) {
        return ClampDouble(bestS, 0.0, totalSpineLen);
    }

    // Fallback: dense 128-sample closest-point search + golden-section refinement.
    static const int N_DENSE = 128;
    int bestIdx = 0;
    double minD2 = std::numeric_limits<double>::max();
    for(int j = 0; j <= N_DENSE; j++) {
        double sVal = totalSpineLen * ((double)j / (double)N_DENSE);
        Vector p = EvalSpinePosAtArcLen(spine, spineCumLen, totalSpineLen, sVal);
        double d2 = p.Minus(centroid).MagSquared();
        if(d2 < minD2) {
            minD2 = d2;
            bestIdx = j;
        }
    }

    double sLo = (bestIdx > 0)
        ? (totalSpineLen * ((double)(bestIdx - 1) / (double)N_DENSE))
        : 0.0;
    double sHi = (bestIdx < N_DENSE)
        ? (totalSpineLen * ((double)(bestIdx + 1) / (double)N_DENSE))
        : totalSpineLen;

    static const double INV_PHI = 0.6180339887498948482; // (sqrt(5) - 1) / 2
    double c = sHi - INV_PHI * (sHi - sLo);
    double d = sLo + INV_PHI * (sHi - sLo);
    double fc = EvalSpinePosAtArcLen(spine, spineCumLen, totalSpineLen, c)
                    .Minus(centroid).MagSquared();
    double fd = EvalSpinePosAtArcLen(spine, spineCumLen, totalSpineLen, d)
                    .Minus(centroid).MagSquared();

    for(int iter = 0; iter < 50; iter++) {
        if(sHi - sLo <= 1e-12 * std::max(1.0, totalSpineLen)) {
            break;
        }
        if(fc < fd) {
            sHi = d;
            d = c;
            fd = fc;
            c = sHi - INV_PHI * (sHi - sLo);
            fc = EvalSpinePosAtArcLen(spine, spineCumLen, totalSpineLen, c)
                     .Minus(centroid).MagSquared();
        } else {
            sLo = c;
            c = d;
            fc = fd;
            d = sLo + INV_PHI * (sHi - sLo);
            fd = EvalSpinePosAtArcLen(spine, spineCumLen, totalSpineLen, d)
                     .Minus(centroid).MagSquared();
        }
    }

    return ClampDouble(0.5 * (sLo + sHi), 0.0, totalSpineLen);
}

//-----------------------------------------------------------------------------
// Wang et al. 2008 Double-Reflection Bishop RMF Frame Table.
//-----------------------------------------------------------------------------
struct RMFTable {
    double              sStart;
    double              sEnd;
    double              holonomyAngle;
    std::vector<Vector> x;
    std::vector<Vector> t;
    std::vector<Vector> r;
    std::vector<Vector> sVec;
};

static void BuildRMFTable(const std::vector<SBezier> &spine,
                          const std::vector<double> &spineCumLen,
                          double totalSpineLen,
                          double sStart, double sEnd,
                          const StationData &firstStation,
                          bool closedLoop,
                          RMFTable *rmf) {
    rmf->sStart        = sStart;
    rmf->sEnd          = sEnd;
    rmf->holonomyAngle = 0.0;
    rmf->x.resize((size_t)N_RMF_SAMPLES);
    rmf->t.resize((size_t)N_RMF_SAMPLES);
    rmf->r.resize((size_t)N_RMF_SAMPLES);
    rmf->sVec.resize((size_t)N_RMF_SAMPLES);

    double span = sEnd - sStart;
    for(int i = 0; i < N_RMF_SAMPLES; i++) {
        double si = sStart + span * ((double)i / (double)(N_RMF_SAMPLES - 1));
        EvalSpineAtArcLen(spine, spineCumLen, totalSpineLen, si, &rmf->x[i], &rmf->t[i]);
    }

    // Choose initial reference vector r[0] perpendicular to t[0] from station 0.
    Vector r0 = Vector::From(0.0, 0.0, 0.0);
    if(!firstStation.outerLoops.empty() && !firstStation.outerLoops[0].segs.empty()) {
        Vector cand = firstStation.outerLoops[0].segs[0].Start()
                          .Minus(firstStation.outerLoops[0].centroid);
        cand = cand.Minus(rmf->t[0].ScaledBy(cand.Dot(rmf->t[0])));
        if(cand.MagSquared() > 1e-12) {
            r0 = cand.WithMagnitude(1.0);
        }
    }
    if(r0.MagSquared() <= 1e-12) {
        Vector cand = rmf->t[0].Normal(0);
        cand = cand.Minus(rmf->t[0].ScaledBy(cand.Dot(rmf->t[0])));
        if(cand.MagSquared() <= 1e-12) {
            cand = rmf->t[0].Normal(1);
        }
        r0 = cand.WithMagnitude(1.0);
    }

    rmf->r[0]    = r0;
    rmf->sVec[0] = rmf->t[0].Cross(r0).WithMagnitude(1.0);

    // Double-reflection propagation (Wang et al. 2008).
    for(int i = 0; i < N_RMF_SAMPLES - 1; i++) {
        Vector v1 = rmf->x[i + 1].Minus(rmf->x[i]);
        double c1 = v1.MagSquared();
        if(c1 < 1e-24) {
            Vector rNext = rmf->r[i].Minus(rmf->t[i + 1].ScaledBy(rmf->r[i].Dot(rmf->t[i + 1])));
            if(rNext.MagSquared() < 1e-24) {
                rNext = rmf->t[i + 1].Normal(0);
            }
            rmf->r[i + 1]    = rNext.WithMagnitude(1.0);
            rmf->sVec[i + 1] = rmf->t[i + 1].Cross(rmf->r[i + 1]).WithMagnitude(1.0);
            continue;
        }

        // First reflection across bisector plane of chord v1.
        Vector rL = rmf->r[i].Minus(v1.ScaledBy((2.0 / c1) * v1.Dot(rmf->r[i])));
        Vector tL = rmf->t[i].Minus(v1.ScaledBy((2.0 / c1) * v1.Dot(rmf->t[i])));

        // Second reflection aligning tL with t[i + 1].
        Vector v2 = rmf->t[i + 1].Minus(tL);
        double c2 = v2.MagSquared();
        Vector rNext = (c2 > 1e-24)
            ? rL.Minus(v2.ScaledBy((2.0 / c2) * v2.Dot(rL)))
            : rL;

        // Re-orthonormalize strictly against t[i + 1].
        rNext = rNext.Minus(rmf->t[i + 1].ScaledBy(rNext.Dot(rmf->t[i + 1])));
        if(rNext.MagSquared() < 1e-24) {
            rNext = rmf->t[i + 1].Normal(0);
        }
        rmf->r[i + 1]    = rNext.WithMagnitude(1.0);
        rmf->sVec[i + 1] = rmf->t[i + 1].Cross(rmf->r[i + 1]).WithMagnitude(1.0);
    }

    // For a closed spine loop, compute net holonomy twist so the frame closes smoothly.
    if(closedLoop) {
        Vector rEndProj = rmf->r[N_RMF_SAMPLES - 1]
                              .Minus(rmf->t[0].ScaledBy(rmf->r[N_RMF_SAMPLES - 1].Dot(rmf->t[0])));
        if(rEndProj.MagSquared() > 1e-18) {
            rEndProj = rEndProj.WithMagnitude(1.0);
            double cosA = ClampDouble(rEndProj.Dot(rmf->r[0]), -1.0, 1.0);
            double sinA = rEndProj.Dot(rmf->sVec[0]);
            rmf->holonomyAngle = std::atan2(sinA, cosA);
        }
    }
}

static void EvalRMFAt(const std::vector<SBezier> &spine,
                      const std::vector<double> &spineCumLen,
                      double totalSpineLen,
                      const RMFTable &rmf,
                      double s,
                      Vector *pos, Vector *T, Vector *R, Vector *S) {
    EvalSpineAtArcLen(spine, spineCumLen, totalSpineLen, s, pos, T);

    double span = rmf.sEnd - rmf.sStart;
    double u = (span > 1e-15) ? ClampDouble((s - rmf.sStart) / span, 0.0, 1.0) : 0.0;

    size_t maxIdx = rmf.r.size() - 1;
    double fIdx = u * (double)maxIdx;
    size_t idx0 = (size_t)fIdx;
    if(idx0 >= maxIdx) idx0 = maxIdx - 1;
    double alpha = ClampDouble(fIdx - (double)idx0, 0.0, 1.0);

    Vector rInterp = rmf.r[idx0].ScaledBy(1.0 - alpha)
                         .Plus(rmf.r[idx0 + 1].ScaledBy(alpha));
    rInterp = rInterp.Minus(T->ScaledBy(rInterp.Dot(*T)));
    if(rInterp.MagSquared() < 1e-24) {
        rInterp = T->Normal(0);
    }
    *R = rInterp.WithMagnitude(1.0);
    *S = T->Cross(*R).WithMagnitude(1.0);

    if(std::fabs(rmf.holonomyAngle) > 1e-12) {
        double phi = -rmf.holonomyAngle * u;
        double c = std::cos(phi);
        double sn = std::sin(phi);
        Vector rRot = R->ScaledBy(c).Plus(S->ScaledBy(sn));
        rRot = rRot.Minus(T->ScaledBy(rRot.Dot(*T)));
        *R = rRot.WithMagnitude(1.0);
        *S = T->Cross(*R).WithMagnitude(1.0);
    }
}

//-----------------------------------------------------------------------------
// Transform a chain of rational Bezier segments into local RMF coordinates
// (lx, ly, lz) = ((P - pos).R, (P - pos).S, (P - pos).T), preserving exact
// rational weights and metadata.
//-----------------------------------------------------------------------------
static std::vector<SBezier> ChainWorldToLocalRMF(const std::vector<SBezier> &worldChain,
                                                 Vector pos, Vector R, Vector S, Vector T) {
    std::vector<SBezier> localChain(worldChain.size());
    for(size_t i = 0; i < worldChain.size(); i++) {
        const SBezier &src = worldChain[i];
        SBezier dst = {};
        dst.deg = src.deg;
        CopyBezierMeta(src, &dst);
        for(int c = 0; c <= src.deg; c++) {
            Vector d = src.ctrl[c].Minus(pos);
            dst.ctrl[c]   = Vector::From(d.Dot(R), d.Dot(S), d.Dot(T));
            dst.weight[c] = src.weight[c];
        }
        localChain[i] = dst;
    }
    return localChain;
}

//-----------------------------------------------------------------------------
// Evaluate 1D cubic Hermite on [0, 1] with span length h.
//-----------------------------------------------------------------------------
inline double EvalCubicHermite(double y0, double y1, double dy0, double dy1,
                               double h, double u) {
    double u2 = u * u;
    double u3 = u2 * u;
    double h00 =  2.0 * u3 - 3.0 * u2 + 1.0;
    double h10 =        u3 - 2.0 * u2 + u;
    double h01 = -2.0 * u3 + 3.0 * u2;
    double h11 =        u3 -       u2;
    return h00 * y0 + h10 * h * dy0 + h01 * y1 + h11 * h * dy1;
}

} // namespace

//-----------------------------------------------------------------------------
// Build a watertight SShell lofted along Group::loftCenterline using a
// twist-free Wang et al. 2008 Double-Reflection Bishop RMF frame.
//-----------------------------------------------------------------------------
bool BuildCenterlineLoftShell(SShell *sh, Sketch *sketch, Group *group,
                              const std::vector<StationData> &stations) {
    if(!sh || !sketch || !group) {
        return false;
    }

    // 1. Spine chaining and validation.
    std::vector<SBezier> spine;
    Vector errPt = Vector::From(0.0, 0.0, 0.0);
    if(group->loftCenterline.empty() ||
       !ChainCurveEntities(sketch, group->loftCenterline, &spine, &errPt) ||
       spine.empty()) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Centerline entities do not form a continuous chain.",
                     true, errPt);
        return false;
    }

    std::vector<double> spineCumLen;
    double totalSpineLen = ComputeLoopArcLength(spine, &spineCumLen);
    if(totalSpineLen < LENGTH_EPS) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Centerline path has zero length.",
                     true, spine.front().Start());
        return false;
    }

    // Extract non-apex sketch stations and validate mode compatibility.
    bool hasApex = false;
    std::vector<const StationData *> sketchStations;
    for(size_t i = 0; i < stations.size(); i++) {
        if(stations[i].isApex) {
            hasApex = true;
        } else {
            sketchStations.push_back(&stations[i]);
        }
    }

    if(hasApex) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Centerline loft does not support apex stations.");
        return false;
    }

    size_t K = sketchStations.size();
    if(K < 2) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Centerline loft requires at least two sketch profiles.");
        return false;
    }
    if(sketchStations[0]->outerLoops.empty()) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Centerline loft profiles contain no closed loops.");
        return false;
    }

    bool closedLoft = group->loftClosed;
    bool spineIsClosed = spine.front().Start().Equals(spine.back().Finish());
    if(closedLoft && !spineIsClosed) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Closed centerline loft requires a closed centerline path.",
                     true, spine.back().Finish());
        return false;
    }

    // 2. Monotonic profile registration on the spine.
    std::vector<double> stationS(K, 0.0);
    for(size_t k = 0; k < K; k++) {
        stationS[k] = RegisterStationOnSpine(spine, spineCumLen, totalSpineLen,
                                             *sketchStations[k]);
    }

    if(closedLoft) {
        // Rotate closed spine so station 0 lies at arc length 0.
        double s0 = stationS[0];
        if(s0 > LENGTH_EPS && s0 < totalSpineLen - LENGTH_EPS) {
            std::vector<SBezier> rotatedSpine;
            RotateClosedLoopToParam(spine, s0 / totalSpineLen, &rotatedSpine);
            spine = rotatedSpine;
            totalSpineLen = ComputeLoopArcLength(spine, &spineCumLen);
            for(size_t k = 0; k < K; k++) {
                double shifted = std::fmod(stationS[k] - s0, totalSpineLen);
                if(shifted < 0.0) shifted += totalSpineLen;
                stationS[k] = shifted;
            }
        }
        stationS[0] = 0.0;

        // Check if stations 1..K-1 decrease monotonically around the closed spine.
        bool strictlyDec = true;
        for(size_t k = 1; k + 1 < K; k++) {
            if(stationS[k] <= stationS[k + 1] + MONOTONIC_ARC_EPS) {
                strictlyDec = false;
                break;
            }
        }
        if(strictlyDec && K >= 2 &&
           stationS[1] < totalSpineLen - MONOTONIC_ARC_EPS &&
           stationS[K - 1] > MONOTONIC_ARC_EPS) {
            ReverseBezierChain(&spine);
            totalSpineLen = ComputeLoopArcLength(spine, &spineCumLen);
            for(size_t k = 1; k < K; k++) {
                stationS[k] = totalSpineLen - stationS[k];
            }
            stationS[0] = 0.0;
        }

        // Verify strict monotonicity around the loop.
        for(size_t k = 0; k + 1 < K; k++) {
            if(stationS[k + 1] <= stationS[k] + MONOTONIC_ARC_EPS) {
                SetLoftError(group, LoftError::CENTERLINE_INVALID,
                             "Loft profiles do not lie monotonically along the centerline.",
                             true, sketchStations[k + 1]->outerLoops[0].centroid);
                return false;
            }
        }
        if(totalSpineLen - stationS[K - 1] <= MONOTONIC_ARC_EPS) {
            SetLoftError(group, LoftError::CENTERLINE_INVALID,
                         "Loft profiles do not lie monotonically along the centerline.",
                         true, sketchStations[K - 1]->outerLoops[0].centroid);
            return false;
        }
    } else {
        // Open loft: reverse spine if stations are strictly decreasing along it.
        bool strictlyDec = true;
        for(size_t k = 0; k + 1 < K; k++) {
            if(stationS[k] <= stationS[k + 1] + MONOTONIC_ARC_EPS) {
                strictlyDec = false;
                break;
            }
        }
        if(strictlyDec) {
            ReverseBezierChain(&spine);
            totalSpineLen = ComputeLoopArcLength(spine, &spineCumLen);
            for(size_t k = 0; k < K; k++) {
                stationS[k] = ClampDouble(totalSpineLen - stationS[k], 0.0, totalSpineLen);
            }
        }

        // Verify strictly increasing order along the spine.
        for(size_t k = 0; k + 1 < K; k++) {
            if(stationS[k + 1] <= stationS[k] + MONOTONIC_ARC_EPS) {
                SetLoftError(group, LoftError::CENTERLINE_INVALID,
                             "Loft profiles do not lie monotonically along the centerline.",
                             true, sketchStations[k + 1]->outerLoops[0].centroid);
                return false;
            }
        }
    }

    double sStart = closedLoft ? 0.0 : stationS[0];
    double sEnd   = closedLoft ? totalSpineLen : stationS[K - 1];
    double activeSpan = sEnd - sStart;
    if(activeSpan < LENGTH_EPS) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Centerline span between loft profiles is too short.");
        return false;
    }

    // 3. Build Wang et al. 2008 Double-Reflection Bishop RMF table.
    RMFTable rmf;
    BuildRMFTable(spine, spineCumLen, totalSpineLen, sStart, sEnd,
                  *sketchStations[0], closedLoft, &rmf);

    // 4. Adaptive or manual sampling station count per interval.
    size_t numIntervals = closedLoft ? K : (K - 1);
    std::vector<int> intervalSubDiv(numIntervals, 4);

    if(group->loftCenterlineSections > 0) {
        int targetTotal = std::max(2, std::min(group->loftCenterlineSections, 64));
        int desiredSpans = closedLoft ? targetTotal : (targetTotal - 1);
        if(desiredSpans < (int)numIntervals) {
            desiredSpans = (int)numIntervals;
        }

        // Start with at least 1 sub-interval per user interval, then distribute
        // remaining spans proportionally to interval arc length.
        intervalSubDiv.assign(numIntervals, 1);
        int remaining = desiredSpans - (int)numIntervals;
        if(remaining > 0) {
            std::vector<double> frac(numIntervals, 0.0);
            int assigned = 0;
            for(size_t k = 0; k < numIntervals; k++) {
                double sA = stationS[k];
                double sB = (k + 1 < K) ? stationS[k + 1] : sEnd;
                double exact = (double)remaining * ((sB - sA) / activeSpan);
                int add = (int)std::floor(exact);
                intervalSubDiv[k] += add;
                frac[k] = exact - (double)add;
                assigned += add;
            }
            int leftover = remaining - assigned;
            for(int r = 0; r < leftover; r++) {
                size_t bestK = 0;
                double bestFrac = -1.0;
                for(size_t k = 0; k < numIntervals; k++) {
                    if(frac[k] > bestFrac) {
                        bestFrac = frac[k];
                        bestK = k;
                    }
                }
                intervalSubDiv[bestK]++;
                frac[bestK] = -2.0;
            }
        }
    } else {
        // Automatic adaptive subdivision based on integrated tangent turning angle
        // and geometric chord deviation across 32 probe points per interval.
        static const int N_PROBE = 32;
        for(size_t k = 0; k < numIntervals; k++) {
            double sA = stationS[k];
            double sB = (k + 1 < K) ? stationS[k + 1] : sEnd;
            double intLen = sB - sA;

            std::vector<Vector> probeP((size_t)(N_PROBE + 1));
            std::vector<Vector> probeT((size_t)(N_PROBE + 1));
            for(int j = 0; j <= N_PROBE; j++) {
                double sj = sA + intLen * ((double)j / (double)N_PROBE);
                EvalSpineAtArcLen(spine, spineCumLen, totalSpineLen, sj,
                                  &probeP[j], &probeT[j]);
            }

            double totalAngle = 0.0;
            for(int j = 0; j < N_PROBE; j++) {
                double cosAng = ClampDouble(probeT[j].Dot(probeT[j + 1]), -1.0, 1.0);
                totalAngle += std::acos(cosAng);
            }

            Vector chord = probeP[N_PROBE].Minus(probeP[0]);
            double chordLen2 = chord.MagSquared();
            double maxChordErr = 0.0;
            for(int j = 1; j < N_PROBE; j++) {
                Vector rel = probeP[j].Minus(probeP[0]);
                double dev = 0.0;
                if(chordLen2 > 1e-24) {
                    double tau = ClampDouble(rel.Dot(chord) / chordLen2, 0.0, 1.0);
                    dev = rel.Minus(chord.ScaledBy(tau)).Magnitude();
                } else {
                    dev = rel.Magnitude();
                }
                if(dev > maxChordErr) {
                    maxChordErr = dev;
                }
            }

            int subDiv = std::max(4, (int)std::ceil(totalAngle / (15.0 * PI / 180.0)));
            double errThreshold = 0.005 * intLen;
            if(maxChordErr > errThreshold && intLen > LENGTH_EPS) {
                int chordSub = (int)std::ceil(std::sqrt(maxChordErr / (0.002 * intLen)));
                if(chordSub > subDiv) subDiv = chordSub;
                if(subDiv < 6) subDiv = 6;
            }
            if(totalAngle > 1e-3 && subDiv < 6) {
                // Ensure even gently curved S-curves track the spine accurately.
                subDiv = 6;
            }
            intervalSubDiv[k] = std::max(4, std::min(subDiv, 24));
        }
    }

    // Build sorted unique sampled arc-length stations, keeping exact user station indices.
    std::vector<double> sampleS;
    std::vector<size_t> sampleInterval;
    std::vector<double> sampleFrac;
    std::vector<size_t> userIdx(K, 0);

    for(size_t k = 0; k < numIntervals; k++) {
        userIdx[k] = sampleS.size();
        double sA = stationS[k];
        double sB = (k + 1 < K) ? stationS[k + 1] : sEnd;
        int sd = intervalSubDiv[k];
        for(int j = 0; j < sd; j++) {
            double frac = (double)j / (double)sd;
            sampleS.push_back(sA + (sB - sA) * frac);
            sampleInterval.push_back(k);
            sampleFrac.push_back(frac);
        }
    }
    if(!closedLoft) {
        userIdx[K - 1] = sampleS.size();
        sampleS.push_back(stationS[K - 1]);
        sampleInterval.push_back(K - 2);
        sampleFrac.push_back(1.0);
    }

    size_t M = sampleS.size();
    if(M < 2) {
        SetLoftError(group, LoftError::CENTERLINE_INVALID,
                     "Failed to sample centerline stations.");
        return false;
    }

    // Pre-evaluate exact RMF frames at every sampled station m = 0..M-1.
    std::vector<Vector> samplePos(M);
    std::vector<Vector> sampleT(M);
    std::vector<Vector> sampleR(M);
    std::vector<Vector> sampleSvec(M);
    for(size_t m = 0; m < M; m++) {
        EvalRMFAt(spine, spineCumLen, totalSpineLen, rmf, sampleS[m],
                  &samplePos[m], &sampleT[m], &sampleR[m], &sampleSvec[m]);
    }

    // Ensure each user station's effective normal aligns with the forward spine
    // tangent T_k so 180-degree U-bends never invert loop winding or end caps.
    std::vector<Vector> effNormal(K);
    std::vector<bool>   flippedStation(K, false);
    for(size_t k = 0; k < K; k++) {
        Vector n = sketchStations[k]->planeNormal;
        if(n.MagSquared() > 1e-24) {
            n = n.WithMagnitude(1.0);
        } else {
            n = sampleT[userIdx[k]];
        }
        if(n.Dot(sampleT[userIdx[k]]) < -1e-6) {
            effNormal[k] = n.Negated();
            flippedStation[k] = true;
        } else {
            effNormal[k] = n;
            flippedStation[k] = false;
        }
    }

    // Normalized spine arc-length parameterization of user stations.
    std::vector<double> vUser;
    vUser.reserve(closedLoft ? (K + 1) : K);
    for(size_t k = 0; k < K; k++) {
        vUser.push_back((stationS[k] - sStart) / activeSpan);
    }
    if(closedLoft) {
        vUser.push_back(1.0);
    }

    bool ruled = (group->subtype == Group::Subtype::LOFT_RULED);
    bool smoothInterp = !ruled && ((closedLoft && K >= 2) || (!closedLoft && K >= 3));

    hEntity startFace = group->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_START);
    hEntity endFace   = group->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_END);
    if(sketch->entity.FindByIdNoOops(startFace) == NULL) startFace = Entity::NO_ENTITY;
    if(sketch->entity.FindByIdNoOops(endFace)   == NULL) endFace   = Entity::NO_ENTITY;

    // 5. Local-RMF profile transport & watertight shell construction.
    size_t numOuters = sketchStations[0]->outerLoops.size();
    for(size_t oi = 0; oi < numOuters; oi++) {
        size_t numHoles = sketchStations[0]->innerHoles[oi].size();

        std::vector<std::vector<SBezier>>   startCapBeziers, endCapBeziers;
        std::vector<std::vector<hSCurve>>   startCapCurves,  endCapCurves;
        std::vector<std::vector<hSSurface>> startCapAdj,     endCapAdj;

        for(size_t loopKind = 0; loopKind <= numHoles; loopKind++) {
            bool isHole = (loopKind > 0);
            std::vector<std::vector<SBezier>> localUserChains(K);

            for(size_t k = 0; k < K; k++) {
                std::vector<SBezier> worldChain = isHole
                    ? sketchStations[k]->innerHoles[oi][loopKind - 1].segs
                    : sketchStations[k]->outerLoops[oi].segs;
                if(flippedStation[k]) {
                    ReverseBezierChain(&worldChain);
                }
                size_t uk = userIdx[k];
                localUserChains[k] = ChainWorldToLocalRMF(
                    worldChain, samplePos[uk], sampleR[uk], sampleSvec[uk], sampleT[uk]);
            }

            // Minimize twist between consecutive stations in local RMF coordinates
            // (eliminating world-space twist artifacts on 90/180-degree bends).
            for(size_t k = 1; k < K; k++) {
                AlignChainToPrevious(localUserChains[k - 1], &localUserChains[k],
                                     sketchStations[k]->seamShift, /*reverse=*/false);
            }

            MakeChainsCompatible(&localUserChains, /*closedLoop=*/true);

            size_t numSegs = localUserChains[0].size();
            if(numSegs == 0) continue;

            // Pre-allocate M sampled 3D chains.
            std::vector<std::vector<SBezier>> sampledChains(M, std::vector<SBezier>(numSegs));
            for(size_t m = 0; m < M; m++) {
                for(size_t s = 0; s < numSegs; s++) {
                    SBezier sb = {};
                    sb.deg = localUserChains[0][s].deg;
                    CopyBezierMeta(localUserChains[0][s], &sb);
                    sampledChains[m][s] = sb;
                }
            }

            // Interpolate every local control point & rational weight across user stations
            // and map back into 3D via the RMF frame at each sampled station m = 0..M-1.
            for(size_t s = 0; s < numSegs; s++) {
                int deg = localUserChains[0][s].deg;
                for(int c = 0; c <= deg; c++) {
                    std::vector<double> lx(K), ly(K), lz(K), lw(K);
                    for(size_t k = 0; k < K; k++) {
                        lx[k] = localUserChains[k][s].ctrl[c].x;
                        ly[k] = localUserChains[k][s].ctrl[c].y;
                        lz[k] = localUserChains[k][s].ctrl[c].z;
                        lw[k] = localUserChains[k][s].weight[c];
                    }

                    std::vector<double> dlx, dly, dlz, dlw;
                    if(smoothInterp) {
                        if(closedLoft) {
                            SolvePeriodicCubicSpline1D(vUser, lx, &dlx);
                            SolvePeriodicCubicSpline1D(vUser, ly, &dly);
                            SolvePeriodicCubicSpline1D(vUser, lz, &dlz);
                        } else {
                            SolveCubicSpline1D(vUser, lx, false, 0.0, false, 0.0, &dlx);
                            SolveCubicSpline1D(vUser, ly, false, 0.0, false, 0.0, &dly);
                            SolveCubicSpline1D(vUser, lz, false, 0.0, false, 0.0, &dlz);
                        }
                        ComputeMonotoneHermiteSlopes(vUser, lw, closedLoft, &dlw);
                    }

                    for(size_t m = 0; m < M; m++) {
                        size_t k0 = sampleInterval[m];
                        size_t k1 = closedLoft ? ((k0 + 1) % K) : (k0 + 1);
                        double u  = sampleFrac[m];

                        double xVal = 0.0, yVal = 0.0, zVal = 0.0, wVal = 1.0;
                        if(u <= 0.0) {
                            xVal = lx[k0];
                            yVal = ly[k0];
                            zVal = lz[k0];
                            wVal = lw[k0];
                        } else if(u >= 1.0) {
                            xVal = lx[k1];
                            yVal = ly[k1];
                            zVal = lz[k1];
                            wVal = lw[k1];
                        } else if(smoothInterp) {
                            double h = std::max(vUser[k0 + 1] - vUser[k0], 1e-12);
                            xVal = EvalCubicHermite(lx[k0], lx[k1], dlx[k0], dlx[k1], h, u);
                            yVal = EvalCubicHermite(ly[k0], ly[k1], dly[k0], dly[k1], h, u);
                            zVal = EvalCubicHermite(lz[k0], lz[k1], dlz[k0], dlz[k1], h, u);
                            wVal = EvalCubicHermite(lw[k0], lw[k1], dlw[k0], dlw[k1], h, u);
                            double minW = std::max(MIN_RATIONAL_WEIGHT,
                                                   std::min(lw[k0], lw[k1]) * 0.5);
                            if(wVal < minW) wVal = minW;
                        } else {
                            double oneMinusU = 1.0 - u;
                            xVal = oneMinusU * lx[k0] + u * lx[k1];
                            yVal = oneMinusU * ly[k0] + u * ly[k1];
                            zVal = oneMinusU * lz[k0] + u * lz[k1];
                            wVal = oneMinusU * lw[k0] + u * lw[k1];
                            if(wVal < MIN_RATIONAL_WEIGHT) wVal = MIN_RATIONAL_WEIGHT;
                        }

                        Vector p3d = samplePos[m]
                                         .Plus(sampleR[m].ScaledBy(xVal))
                                         .Plus(sampleSvec[m].ScaledBy(yVal))
                                         .Plus(sampleT[m].ScaledBy(zVal));
                        sampledChains[m][s].ctrl[c]   = p3d;
                        sampledChains[m][s].weight[c] = wVal;
                    }
                }
            }

            EndTangentSpec startTan = {};
            EndTangentSpec endTan   = {};
            std::vector<hSCurve>   sCurves, eCurves;
            std::vector<hSSurface> sAdj, eAdj;

            BuildSkinnedTube(sh, sampledChains, closedLoft, ruled,
                             startTan, endTan,
                             /*hasStartApex=*/false, Vector::From(0.0, 0.0, 0.0),
                             /*hasEndApex=*/false,   Vector::From(0.0, 0.0, 0.0),
                             group->color, isHole, group, sketch,
                             closedLoft ? NULL : &sCurves,
                             closedLoft ? NULL : &eCurves,
                             closedLoft ? NULL : &sAdj,
                             closedLoft ? NULL : &eAdj);

            if(!closedLoft) {
                startCapBeziers.push_back(sampledChains.front());
                startCapCurves.push_back(sCurves);
                startCapAdj.push_back(sAdj);

                endCapBeziers.push_back(sampledChains.back());
                endCapCurves.push_back(eCurves);
                endCapAdj.push_back(eAdj);
            }
        }

        if(!closedLoft && !startCapCurves.empty()) {
            Vector startOutN = effNormal[0].ScaledBy(-1.0);
            AddPlanarCapToShell(sh, startCapBeziers, startCapCurves, startCapAdj,
                                startOutN, /*isStartCap=*/true, group->color, startFace);
        }
        if(!closedLoft && !endCapCurves.empty()) {
            Vector endOutN = effNormal[K - 1];
            AddPlanarCapToShell(sh, endCapBeziers, endCapCurves, endCapAdj,
                                endOutN, /*isStartCap=*/false, group->color, endFace);
        }
    }

    // Populate connector preview with the sampled 3D spine polyline.
    std::vector<Vector> spinePreview;
    spinePreview.reserve(M + (closedLoft ? 1 : 0));
    for(size_t m = 0; m < M; m++) {
        spinePreview.push_back(samplePos[m]);
    }
    if(closedLoft && !samplePos.empty()) {
        spinePreview.push_back(samplePos[0]);
    }
    group->loftConnectorPreview.clear();
    group->loftConnectorPreview.push_back(spinePreview);

    return true;
}

} // namespace Loft
} // namespace SolveSpace
