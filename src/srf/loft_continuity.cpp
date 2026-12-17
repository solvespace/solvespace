//-----------------------------------------------------------------------------
// Start/End continuity tangent calculation (Normal to Profile, Direction
// Vector, and G1 Tangent to Adjacent Solid Face) for native SolveSpace lofting.
//-----------------------------------------------------------------------------
#include "srf/loft.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SolveSpace {
namespace Loft {

//-----------------------------------------------------------------------------
// Characteristic span length for scaling end tangents so weight == 1.0 matches
// natural chord-length derivative scaling for each segment control point.
//-----------------------------------------------------------------------------
static double ComputeSpanLength(const std::vector<SBezier> &endChain,
                                const std::vector<SBezier> &neighborChain,
                                size_t segIdx, int ctrlIdx, double loftLen) {
    double localLen = 0.0;
    if(neighborChain.size() == endChain.size() &&
       neighborChain[segIdx].deg == endChain[segIdx].deg &&
       ctrlIdx <= endChain[segIdx].deg)
    {
        const Vector &pEnd = endChain[segIdx].ctrl[ctrlIdx];
        const Vector &pNbr = neighborChain[segIdx].ctrl[ctrlIdx];
        if(!pNbr.Equals(pEnd)) {
            localLen = pNbr.Minus(pEnd).Magnitude();
        }
    }
    if(localLen <= LENGTH_EPS) {
        localLen = std::max(loftLen, 1.0);
    }
    double minSpan = std::max(loftLen * 0.25, 1e-3);
    return std::max(localLen, minSpan);
}

//-----------------------------------------------------------------------------
// Enforce exact bit-for-bit seam equality at shared corners between adjacent
// segments so BuildSkinnedTube's u=0 seam matches the previous patch's u=1.
//-----------------------------------------------------------------------------
static void EnforceUniformCornerSeams(const std::vector<SBezier> &endChain,
                                      std::vector<std::vector<Vector>> *tangents) {
    size_t numSegs = endChain.size();
    if(numSegs == 0) return;
    for(size_t s = 0; s < numSegs; s++) {
        size_t sPrev = (s + numSegs - 1) % numSegs;
        int degPrev = endChain[sPrev].deg;
        if(endChain[s].Start().Equals(endChain[sPrev].Finish())) {
            Vector avg = (*tangents)[s][0].Plus((*tangents)[sPrev][degPrev]).ScaledBy(0.5);
            (*tangents)[s][0] = avg;
            (*tangents)[sPrev][degPrev] = avg;
        }
    }
}

//-----------------------------------------------------------------------------
// Closest point on a rational Bezier curve with t strictly clamped to [0, 1].
//-----------------------------------------------------------------------------
static void ClosestPointOnBezierClamped(const SBezier &sb, Vector p,
                                        double *outT, double *outDist) {
    double bestT = 0.0;
    double bestDist = std::numeric_limits<double>::max();
    const int samples = 16;
    for(int i = 0; i <= samples; i++) {
        double t = (double)i / (double)samples;
        double d = sb.PointAt(t).Minus(p).Magnitude();
        if(d < bestDist) {
            bestDist = d;
            bestT = t;
        }
    }

    double t = bestT;
    for(int iter = 0; iter < 15; iter++) {
        Vector pt = sb.PointAt(t);
        Vector diff = pt.Minus(p);
        double d = diff.Magnitude();
        if(d < bestDist) {
            bestDist = d;
            bestT = t;
        }
        if(d < LENGTH_EPS * 1e-2) {
            break;
        }
        Vector dp = sb.TangentAt(t);
        double dp2 = dp.MagSquared();
        if(dp2 < LENGTH_EPS * LENGTH_EPS) {
            break;
        }
        double dt = -diff.Dot(dp) / dp2;
        double nextT = t + dt;
        if(nextT < 0.0) nextT = 0.0;
        if(nextT > 1.0) nextT = 1.0;
        if(fabs(nextT - t) < 1e-12) {
            break;
        }
        t = nextT;
    }

    double finalDist = sb.PointAt(t).Minus(p).Magnitude();
    if(finalDist < bestDist) {
        bestDist = finalDist;
        bestT = t;
    }

    *outT = bestT;
    *outDist = bestDist;
}

//-----------------------------------------------------------------------------
// Closest point on a piecewise-linear SCurvePt list, returning distance and
// unit tangent along the closest segment.
//-----------------------------------------------------------------------------
static bool ClosestPointOnPolyline(const List<SCurvePt> &pts, Vector p,
                                   double *outDist, Vector *outTan) {
    if(pts.n < 2) return false;
    double bestDist = std::numeric_limits<double>::max();
    Vector bestTan = Vector::From(0.0, 0.0, 0.0);

    for(int i = 0; i + 1 < pts.n; i++) {
        Vector a = pts[i].p;
        Vector b = pts[i + 1].p;
        Vector ab = b.Minus(a);
        double ab2 = ab.MagSquared();
        Vector q = a;
        if(ab2 > LENGTH_EPS * LENGTH_EPS) {
            double alpha = p.Minus(a).Dot(ab) / ab2;
            if(alpha < 0.0) alpha = 0.0;
            if(alpha > 1.0) alpha = 1.0;
            q = a.Plus(ab.ScaledBy(alpha));
        }
        double d = p.Minus(q).Magnitude();
        if(d < bestDist) {
            bestDist = d;
            if(ab2 > LENGTH_EPS * LENGTH_EPS) {
                bestTan = ab.WithMagnitude(1.0);
            }
        }
    }

    *outDist = bestDist;
    *outTan = bestTan;
    return true;
}

//-----------------------------------------------------------------------------
// Check whether a point lies inside the padded axis-aligned bounding box of a
// polyline (used to reject distant collinear curves/planes).
//-----------------------------------------------------------------------------
static bool PointWithinPolylineBbox(const List<SCurvePt> &pts, Vector p, double minPad) {
    if(pts.n == 0) return true;
    Vector ptMin = pts[0].p;
    Vector ptMax = pts[0].p;
    for(int i = 1; i < pts.n; i++) {
        const Vector &q = pts[i].p;
        if(q.x < ptMin.x) ptMin.x = q.x;
        if(q.y < ptMin.y) ptMin.y = q.y;
        if(q.z < ptMin.z) ptMin.z = q.z;
        if(q.x > ptMax.x) ptMax.x = q.x;
        if(q.y > ptMax.y) ptMax.y = q.y;
        if(q.z > ptMax.z) ptMax.z = q.z;
    }
    double diag = ptMax.Minus(ptMin).Magnitude();
    double pad = std::max(0.05 * diag, minPad);
    return (p.x >= ptMin.x - pad && p.x <= ptMax.x + pad &&
            p.y >= ptMin.y - pad && p.y <= ptMax.y + pad &&
            p.z >= ptMin.z - pad && p.z <= ptMax.z + pad);
}

//-----------------------------------------------------------------------------
// Check whether a point lies inside the padded bounding box of a surface's
// trim curves (handles both curved NURBS patches and FromPlane surfaces).
//-----------------------------------------------------------------------------
static bool PointWithinSurfaceTrimBbox(SShell *shell, const SSurface &srf,
                                       Vector p, double minPad) {
    if(srf.trim.n == 0) return true;
    bool hasPt = false;
    Vector ptMin = Vector::From(0.0, 0.0, 0.0);
    Vector ptMax = Vector::From(0.0, 0.0, 0.0);

    for(int i = 0; i < srf.trim.n; i++) {
        const STrimBy &stb = srf.trim[i];
        Vector ends[2];
        ends[0] = stb.start;
        ends[1] = stb.finish;
        for(int k = 0; k < 2; k++) {
            const Vector &q = ends[k];
            if(!hasPt) {
                ptMin = q;
                ptMax = q;
                hasPt = true;
            } else {
                if(q.x < ptMin.x) ptMin.x = q.x;
                if(q.y < ptMin.y) ptMin.y = q.y;
                if(q.z < ptMin.z) ptMin.z = q.z;
                if(q.x > ptMax.x) ptMax.x = q.x;
                if(q.y > ptMax.y) ptMax.y = q.y;
                if(q.z > ptMax.z) ptMax.z = q.z;
            }
        }
        SCurve *sc = shell->curve.FindByIdNoOops(stb.curve);
        if(sc != NULL) {
            for(int j = 0; j < sc->pts.n; j++) {
                const Vector &q = sc->pts[j].p;
                if(q.x < ptMin.x) ptMin.x = q.x;
                if(q.y < ptMin.y) ptMin.y = q.y;
                if(q.z < ptMin.z) ptMin.z = q.z;
                if(q.x > ptMax.x) ptMax.x = q.x;
                if(q.y > ptMax.y) ptMax.y = q.y;
                if(q.z > ptMax.z) ptMax.z = q.z;
            }
        }
    }

    if(!hasPt) return true;
    double diag = ptMax.Minus(ptMin).Magnitude();
    double pad = std::max(0.05 * diag, minPad);
    return (p.x >= ptMin.x - pad && p.x <= ptMax.x + pad &&
            p.y >= ptMin.y - pad && p.y <= ptMax.y + pad &&
            p.z >= ptMin.z - pad && p.z <= ptMax.z + pad);
}

//-----------------------------------------------------------------------------
// Evaluate the closest point distance and unit surface normal of srf at pt.
//-----------------------------------------------------------------------------
static bool EvaluateSurfaceNormalAt(SSurface *srf, Vector pt,
                                    double *outDist, Vector *outNormal) {
    if(srf == NULL) return false;
    double u = 0.5, v = 0.5;
    srf->ClosestPointTo(pt, &u, &v, /*mustConverge=*/true);
    Vector proj = srf->PointAt(u, v);
    double dist = proj.Minus(pt).Magnitude();
    Vector nRaw = srf->NormalAt(u, v);
    if(nRaw.MagSquared() <= LENGTH_EPS * LENGTH_EPS) {
        return false;
    }
    *outDist = dist;
    *outNormal = nRaw.WithMagnitude(1.0);
    return true;
}

//-----------------------------------------------------------------------------
// Find the nearest earlier group in sketch->groupOrder with a non-empty
// runningShell (matching how Group::GenerateShellAndMesh locates prevg).
//-----------------------------------------------------------------------------
static Group *FindPreviousSolidGroup(Sketch *sketch, Group *group) {
    int myIdx = -1;
    for(int i = 0; i < sketch->groupOrder.n; i++) {
        if(sketch->groupOrder[i] == group->h) {
            myIdx = i;
            break;
        }
    }
    int startIdx = (myIdx >= 0) ? (myIdx - 1) : (sketch->groupOrder.n - 1);
    for(int i = startIdx; i >= 0; i--) {
        Group *g = sketch->group.FindByIdNoOops(sketch->groupOrder[i]);
        if(g != NULL && g != group && !g->runningShell.IsEmpty()) {
            return g;
        }
    }
    return NULL;
}

//-----------------------------------------------------------------------------
// Locate the adjacent side surface (not coplanar with planeUnit) in shell that
// borders segment seg. Searches shell->curve first, then falls back to scanning
// all surfaces in shell->surface.
//-----------------------------------------------------------------------------
static SSurface *FindAdjacentSideSurface(SShell *shell, const SBezier &seg,
                                         Vector planeUnit) {
    const double tol = 1e-3;
    Vector pMid = seg.PointAt(0.5);
    Vector tCurveRaw = seg.TangentAt(0.5);
    bool hasCurveTan = (tCurveRaw.MagSquared() > LENGTH_EPS * LENGTH_EPS);
    Vector tCurve = hasCurveTan ? tCurveRaw.WithMagnitude(1.0)
                                : Vector::From(0.0, 0.0, 0.0);

    // 1. Primary search via topological edges (SCurve) of the previous shell.
    SSurface *bestSrf = NULL;
    double bestScore = std::numeric_limits<double>::max();

    for(int i = 0; i < shell->curve.n; i++) {
        SCurve &sc = shell->curve[i];
        double curveDist = std::numeric_limits<double>::max();
        Vector curveTan = Vector::From(0.0, 0.0, 0.0);
        bool matched = false;

        if(sc.isExact) {
            if(PointWithinPolylineBbox(sc.pts, pMid, 1e-2)) {
                double tSc = 0.5;
                ClosestPointOnBezierClamped(sc.exact, pMid, &tSc, &curveDist);
                if(curveDist < tol) {
                    Vector dt = sc.exact.TangentAt(tSc);
                    if(dt.MagSquared() > LENGTH_EPS * LENGTH_EPS) {
                        curveTan = dt.WithMagnitude(1.0);
                    }
                    matched = true;
                }
            }
        }
        if(!matched && sc.pts.n >= 2) {
            if(ClosestPointOnPolyline(sc.pts, pMid, &curveDist, &curveTan) &&
               curveDist < tol)
            {
                matched = true;
            }
        }
        if(!matched) continue;

        if(hasCurveTan && curveTan.MagSquared() > LENGTH_EPS * LENGTH_EPS) {
            if(fabs(curveTan.Dot(tCurve)) < 0.85) {
                continue;
            }
        }

        hSSurface candHandles[2];
        candHandles[0] = sc.surfA;
        candHandles[1] = sc.surfB;
        for(int k = 0; k < 2; k++) {
            if(candHandles[k].v == 0) continue;
            SSurface *cand = shell->surface.FindByIdNoOops(candHandles[k]);
            if(cand == NULL) continue;

            double sDist = 0.0;
            Vector nSrf = Vector::From(0.0, 0.0, 0.0);
            if(!EvaluateSurfaceNormalAt(cand, pMid, &sDist, &nSrf)) continue;
            if(sDist >= tol) continue;
            if(fabs(nSrf.Dot(planeUnit)) >= 0.99) continue;

            double score = curveDist + sDist;
            if(score < bestScore) {
                bestScore = score;
                bestSrf = cand;
            }
        }
    }

    if(bestSrf != NULL) {
        return bestSrf;
    }

    // 2. Fallback: scan all surfaces in shell->surface.
    double bestFallbackDist = std::numeric_limits<double>::max();
    for(int i = 0; i < shell->surface.n; i++) {
        SSurface &srf = shell->surface[i];
        if(!PointWithinSurfaceTrimBbox(shell, srf, pMid, 1e-2)) {
            continue;
        }
        double sDist = 0.0;
        Vector nSrf = Vector::From(0.0, 0.0, 0.0);
        if(!EvaluateSurfaceNormalAt(&srf, pMid, &sDist, &nSrf)) continue;
        if(sDist >= tol) continue;
        if(fabs(nSrf.Dot(planeUnit)) >= 0.99) continue;
        if(hasCurveTan && fabs(tCurve.Dot(nSrf)) > 0.15) continue;

        if(sDist < bestFallbackDist) {
            bestFallbackDist = sDist;
            bestSrf = &srf;
        }
    }

    return bestSrf;
}

//-----------------------------------------------------------------------------
// Evaluate unit surface normal on srf at curve parameter tParam, nudging
// slightly toward the segment interior if a corner/pole normal is degenerate.
//-----------------------------------------------------------------------------
static Vector SampleSideNormalOnSegment(SSurface *srf, const SBezier &seg,
                                        double tParam) {
    Vector pt = (tParam <= 0.0) ? seg.Start()
              : (tParam >= 1.0) ? seg.Finish()
                                : seg.PointAt(tParam);
    double dist = 0.0;
    Vector nSrf = Vector::From(0.0, 0.0, 0.0);
    if(EvaluateSurfaceNormalAt(srf, pt, &dist, &nSrf)) {
        return nSrf;
    }
    double tNudge = tParam + (0.5 - tParam) * 1e-3;
    if(EvaluateSurfaceNormalAt(srf, seg.PointAt(tNudge), &dist, &nSrf)) {
        return nSrf;
    }
    if(EvaluateSurfaceNormalAt(srf, seg.PointAt(0.5), &dist, &nSrf)) {
        return nSrf;
    }
    return Vector::From(0.0, 0.0, 1.0);
}

//-----------------------------------------------------------------------------
// Project baseDir onto the tangent plane of nSrf, re-orthogonalize to machine
// precision (|g1 . nSrf| < 1e-12), and orient along dirSign.
//-----------------------------------------------------------------------------
static Vector ProjectOntoTangentPlane(Vector baseDir, Vector nSrf, Vector dirSign) {
    Vector g1 = baseDir.Minus(nSrf.ScaledBy(baseDir.Dot(nSrf)));
    if(g1.MagSquared() <= LENGTH_EPS * LENGTH_EPS) {
        g1 = dirSign.Minus(nSrf.ScaledBy(dirSign.Dot(nSrf)));
    }
    if(g1.MagSquared() <= LENGTH_EPS * LENGTH_EPS) {
        return baseDir;
    }
    g1 = g1.WithMagnitude(1.0);
    // One re-orthogonalization pass guarantees |g1.Dot(nSrf)| < 1e-12.
    g1 = g1.Minus(nSrf.ScaledBy(g1.Dot(nSrf)));
    if(g1.MagSquared() > LENGTH_EPS * LENGTH_EPS) {
        g1 = g1.WithMagnitude(1.0);
    }
    double dSign = g1.Dot(dirSign);
    if(dSign < -LENGTH_EPS) {
        g1 = g1.ScaledBy(-1.0);
    } else if(fabs(dSign) <= LENGTH_EPS && g1.Dot(baseDir) < 0.0) {
        g1 = g1.ScaledBy(-1.0);
    }
    return g1;
}

//-----------------------------------------------------------------------------
// Compute a single consistent corner tangent direction shared by two adjacent
// side faces: intersection line of their tangent planes when meeting at a
// crease, or normalized average when smooth.
//-----------------------------------------------------------------------------
static Vector ComputeCornerDirection(Vector nPrev, Vector nCurr,
                                     Vector g1Prev, Vector g1Curr,
                                     Vector baseDir, Vector dirSign) {
    Vector cross = nPrev.Cross(nCurr);
    double crossMag = cross.Magnitude();
    if(crossMag >= 1e-4) {
        Vector dir = cross.ScaledBy(1.0 / crossMag);
        double dSign = dir.Dot(dirSign);
        if(dSign < -LENGTH_EPS) {
            dir = dir.ScaledBy(-1.0);
        } else if(fabs(dSign) <= LENGTH_EPS && dir.Dot(baseDir) < 0.0) {
            dir = dir.ScaledBy(-1.0);
        }
        if(fabs(dir.Dot(baseDir)) >= 1e-3 || fabs(dir.Dot(dirSign)) >= 1e-3) {
            return dir;
        }
    }
    Vector avg = g1Prev.Plus(g1Curr);
    if(avg.MagSquared() > LENGTH_EPS * LENGTH_EPS) {
        avg = avg.WithMagnitude(1.0);
        double dSign = avg.Dot(dirSign);
        if(dSign < -LENGTH_EPS) {
            avg = avg.ScaledBy(-1.0);
        } else if(fabs(dSign) <= LENGTH_EPS && avg.Dot(baseDir) < 0.0) {
            avg = avg.ScaledBy(-1.0);
        }
        return avg;
    }
    return g1Curr;
}

//-----------------------------------------------------------------------------
// Compute start or end continuity tangents for an open smooth loft profile.
//-----------------------------------------------------------------------------
EndTangentSpec ComputeEndTangents(Sketch *sketch, Group *group, bool isStart,
                                  const std::vector<SBezier> &endChain,
                                  const std::vector<SBezier> &neighborChain,
                                  Vector planeNormal, Vector loftDir) {
    EndTangentSpec spec;
    spec.clamped = false;

    if(sketch == NULL || group == NULL || endChain.empty()) {
        return spec;
    }

    LoftEndCondition cond = isStart ? group->loftStartCond   : group->loftEndCond;
    hEntity dirEnt        = isStart ? group->loftStartDir    : group->loftEndDir;
    double weight         = isStart ? group->loftStartWeight : group->loftEndWeight;
    if(weight <= 0.0) {
        weight = 1.0;
    }

    if(cond == LoftEndCondition::FREE) {
        return spec;
    }

    Vector planeUnit = (planeNormal.MagSquared() > LENGTH_EPS * LENGTH_EPS)
        ? planeNormal.WithMagnitude(1.0)
        : Vector::From(0.0, 0.0, 1.0);
    double loftLen = loftDir.Magnitude();
    Vector dirSign = (loftDir.MagSquared() > LENGTH_EPS * LENGTH_EPS)
        ? loftDir.WithMagnitude(1.0)
        : planeUnit;

    size_t numSegs = endChain.size();

    if(cond == LoftEndCondition::NORMAL_TO_PROFILE) {
        Vector n = planeUnit;
        if(n.Dot(dirSign) < 0.0) {
            n = n.ScaledBy(-1.0);
        }
        spec.tangents.resize(numSegs);
        for(size_t s = 0; s < numSegs; s++) {
            int deg = endChain[s].deg;
            spec.tangents[s].resize((size_t)(deg + 1));
            for(int c = 0; c <= deg; c++) {
                double spanLen = ComputeSpanLength(endChain, neighborChain, s, c, loftLen);
                spec.tangents[s][c] = n.ScaledBy(weight * spanLen);
            }
        }
        EnforceUniformCornerSeams(endChain, &spec.tangents);
        spec.clamped = true;
        return spec;
    }

    if(cond == LoftEndCondition::DIRECTION_VECTOR) {
        Entity *e = sketch->entity.FindByIdNoOops(dirEnt);
        if(e == NULL) {
            // NOTE: LoftError::INVALID_END_COND is not yet in sketch.h; using INVALID_SECTION.
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "Missing direction entity for loft end condition.");
            return spec;
        }

        Vector d = Vector::From(0.0, 0.0, 0.0);
        if(e->type == Entity::Type::LINE_SEGMENT) {
            Entity *ep0 = sketch->entity.FindByIdNoOops(e->point[0]);
            Entity *ep1 = sketch->entity.FindByIdNoOops(e->point[1]);
            if(ep0 == NULL || ep1 == NULL) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Invalid line segment endpoints for loft direction vector.");
                return spec;
            }
            d = ep1->PointGetNum().Minus(ep0->PointGetNum());
        } else if(e->IsNormal()) {
            d = e->NormalN();
        } else if(e->IsFace()) {
            d = e->FaceGetNormalNum();
        } else if(e->IsWorkplane()) {
            Entity *ne = sketch->entity.FindByIdNoOops(e->normal);
            if(ne == NULL) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Invalid workplane normal for loft direction vector.");
                return spec;
            }
            d = ne->NormalN();
        } else {
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "Unsupported direction entity for loft end condition.");
            return spec;
        }

        if(d.Magnitude() < LENGTH_EPS) {
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "Degenerate direction entity for loft end condition.");
            return spec;
        }

        d = d.WithMagnitude(1.0);
        if(d.Dot(dirSign) < 0.0) {
            d = d.ScaledBy(-1.0);
        }

        spec.tangents.resize(numSegs);
        for(size_t s = 0; s < numSegs; s++) {
            int deg = endChain[s].deg;
            spec.tangents[s].resize((size_t)(deg + 1));
            for(int c = 0; c <= deg; c++) {
                double spanLen = ComputeSpanLength(endChain, neighborChain, s, c, loftLen);
                spec.tangents[s][c] = d.ScaledBy(weight * spanLen);
            }
        }
        EnforceUniformCornerSeams(endChain, &spec.tangents);
        spec.clamped = true;
        return spec;
    }

    if(cond == LoftEndCondition::TANGENT_TO_FACE) {
        Group *prevg = FindPreviousSolidGroup(sketch, group);
        if(prevg == NULL) {
            // NOTE: LoftError::NO_ADJACENT_FACE is not yet in sketch.h; using INVALID_SECTION.
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "No adjacent solid face found bordering the loft profile for Tangent-to-Face continuity.");
            return spec;
        }

        SShell *prevShell = &prevg->runningShell;
        std::vector<SSurface *> segSurfs(numSegs, NULL);
        for(size_t s = 0; s < numSegs; s++) {
            segSurfs[s] = FindAdjacentSideSurface(prevShell, endChain[s], planeUnit);
            if(segSurfs[s] == NULL) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "No adjacent solid face found bordering the loft profile for Tangent-to-Face continuity.");
                return spec;
            }
        }

        Vector baseDir = planeUnit;
        if(baseDir.Dot(dirSign) < 0.0) {
            baseDir = baseDir.ScaledBy(-1.0);
        }

        // First compute per-segment surface normals and unit G1 directions at every
        // control point.
        std::vector<std::vector<Vector>> segNormals(numSegs);
        std::vector<std::vector<Vector>> segDirs(numSegs);
        for(size_t s = 0; s < numSegs; s++) {
            int deg = endChain[s].deg;
            segNormals[s].resize((size_t)(deg + 1));
            segDirs[s].resize((size_t)(deg + 1));
            for(int c = 0; c <= deg; c++) {
                double tParam = (deg > 0) ? ((double)c / (double)deg) : 0.0;
                Vector nSrf = SampleSideNormalOnSegment(segSurfs[s], endChain[s], tParam);
                segNormals[s][c] = nSrf;
                segDirs[s][c] = ProjectOntoTangentPlane(baseDir, nSrf, dirSign);
            }
        }

        // Reconcile shared corner tangents across adjacent segments so every seam
        // is exact C0 watertight and lies in both adjacent side tangent planes.
        spec.tangents.resize(numSegs);
        for(size_t s = 0; s < numSegs; s++) {
            int deg = endChain[s].deg;
            spec.tangents[s].resize((size_t)(deg + 1));
            for(int c = 0; c <= deg; c++) {
                double spanLen = ComputeSpanLength(endChain, neighborChain, s, c, loftLen);
                spec.tangents[s][c] = segDirs[s][c].ScaledBy(weight * spanLen);
            }
        }

        for(size_t s = 0; s < numSegs; s++) {
            size_t sPrev = (s + numSegs - 1) % numSegs;
            int degPrev = endChain[sPrev].deg;
            if(!endChain[s].Start().Equals(endChain[sPrev].Finish())) {
                continue;
            }
            Vector cornerDir = ComputeCornerDirection(
                segNormals[sPrev][degPrev], segNormals[s][0],
                segDirs[sPrev][degPrev], segDirs[s][0],
                baseDir, dirSign);
            double spanPrev = ComputeSpanLength(endChain, neighborChain, sPrev, degPrev, loftLen);
            double spanCurr = ComputeSpanLength(endChain, neighborChain, s, 0, loftLen);
            double cornerSpan = 0.5 * (spanPrev + spanCurr);
            Vector cornerTan = cornerDir.ScaledBy(weight * cornerSpan);
            spec.tangents[s][0] = cornerTan;
            spec.tangents[sPrev][degPrev] = cornerTan;
        }

        spec.clamped = true;
        return spec;
    }

    return spec;
}

} // namespace Loft
} // namespace SolveSpace
