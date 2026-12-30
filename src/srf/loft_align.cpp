//-----------------------------------------------------------------------------
// Station extraction, topology verification, loop pairing, winding
// unification, and minimum-twist seam alignment for native SolveSpace lofting.
//-----------------------------------------------------------------------------
#include "srf/loft.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SolveSpace {
namespace Loft {

//-----------------------------------------------------------------------------
// Record a loft diagnostic error (and optional 3D error location) on a Group.
//-----------------------------------------------------------------------------
void SetLoftError(Group *group, LoftError err, const std::string &detail,
                  bool hasPoint, Vector pt) {
    if(!group) return;
    group->loftError.how           = err;
    group->loftError.detail        = detail;
    group->loftError.hasErrorPoint = hasPoint;
    group->loftError.errorPointAt  = pt;
}

//-----------------------------------------------------------------------------
// Internal geometry helpers for closed Bezier loops.
//-----------------------------------------------------------------------------
static void SampleLoopPoints(const std::vector<SBezier> &segs, std::vector<Vector> *pts) {
    pts->clear();
    for(size_t i = 0; i < segs.size(); i++) {
        const SBezier &sb = segs[i];
        int samples = (sb.deg <= 1) ? 1 : 16;
        for(int j = 0; j < samples; j++) {
            if(j == 0) {
                pts->push_back(sb.Start());
            } else {
                pts->push_back(sb.PointAt((double)j / (double)samples));
            }
        }
    }
}

// Compute the arc-length weighted centroid of a closed Bezier loop.
static Vector ComputeLoopCentroid(const std::vector<SBezier> &segs) {
    if(segs.empty()) return Vector::From(0, 0, 0);

    Vector weightedSum = Vector::From(0, 0, 0);
    double totalLen = 0.0;

    for(size_t i = 0; i < segs.size(); i++) {
        const SBezier &sb = segs[i];
        int samples = (sb.deg <= 1) ? 1 : 16;
        Vector p0 = sb.Start();
        for(int j = 1; j <= samples; j++) {
            Vector p1 = (j == samples) ? sb.Finish()
                                       : sb.PointAt((double)j / (double)samples);
            double segLen = p1.Minus(p0).Magnitude();
            if(segLen > 0.0) {
                Vector mid = p0.Plus(p1).ScaledBy(0.5);
                weightedSum = weightedSum.Plus(mid.ScaledBy(segLen));
                totalLen += segLen;
            }
            p0 = p1;
        }
    }

    if(totalLen > LENGTH_EPS) {
        return weightedSum.ScaledBy(1.0 / totalLen);
    }
    return segs[0].Start();
}

// Fallback plane normal via Newell's method when an SBezierLoopSet normal is degenerate.
static Vector ComputeFallbackNormal(const std::vector<SBezier> &segs) {
    std::vector<Vector> pts;
    SampleLoopPoints(segs, &pts);
    if(pts.size() < 3) return Vector::From(0, 0, 1);

    Vector origin = pts[0];
    Vector n = Vector::From(0, 0, 0);
    for(size_t i = 0; i < pts.size(); i++) {
        Vector a = pts[i].Minus(origin);
        Vector b = pts[(i + 1) % pts.size()].Minus(origin);
        n = n.Plus(a.Cross(b));
    }
    if(n.MagSquared() > LENGTH_EPS * LENGTH_EPS) {
        return n.WithMagnitude(1.0);
    }
    return Vector::From(0, 0, 1);
}

// Compute signed area of a closed Bezier loop projected onto planeNormal.
// Positive for counter-clockwise (CCW) loops when viewed from +planeNormal;
// negative for clockwise (CW) loops.
static double ComputeLoopSignedArea(const std::vector<SBezier> &segs, Vector planeNormal) {
    if(planeNormal.MagSquared() < LENGTH_EPS * LENGTH_EPS) return 0.0;
    Vector n = planeNormal.WithMagnitude(1.0);
    Vector u = n.Normal(0);
    Vector v = n.Normal(1); // u x v == n

    std::vector<Vector> pts;
    SampleLoopPoints(segs, &pts);
    size_t m = pts.size();
    if(m < 3) return 0.0;

    // Shift by pts[0] to preserve precision far from the world origin.
    Vector origin = pts[0];
    double area2 = 0.0;
    for(size_t i = 0; i < m; i++) {
        Vector a = pts[i].Minus(origin);
        Vector b = pts[(i + 1) % m].Minus(origin);
        double ua = a.Dot(u);
        double va = a.Dot(v);
        double ub = b.Dot(u);
        double vb = b.Dot(v);
        area2 += (ua * vb - ub * va);
    }
    return 0.5 * area2;
}

static Vector StationCentroid(const StationData &st) {
    if(st.isApex) return st.apex;
    if(st.outerLoops.empty()) return st.planePoint;

    Vector sum = Vector::From(0, 0, 0);
    for(size_t i = 0; i < st.outerLoops.size(); i++) {
        sum = sum.Plus(st.outerLoops[i].centroid);
    }
    return sum.ScaledBy(1.0 / (double)st.outerLoops.size());
}

static void ApplyNormalizedSegmentShift(std::vector<SBezier> *segs, int shift) {
    if(!segs || segs->empty() || shift == 0) return;
    int n = (int)segs->size();
    int normShift = ((shift % n) + n) % n;
    if(normShift == 0) return;
    std::vector<SBezier> rotated;
    RotateClosedLoopBySegments(*segs, normShift, &rotated);
    *segs = rotated;
}

// Match N loops in `curr` 1-to-1 against N loops in `prev` by minimum total
// centroid distance. Returns `perm` where curr[perm[j]] pairs with prev[j].
static std::vector<size_t> MatchLoopsByCentroid(const std::vector<LoopData> &prev,
                                                const std::vector<LoopData> &curr) {
    size_t n = prev.size();
    std::vector<size_t> perm(n, 0);
    for(size_t i = 0; i < n; i++) perm[i] = i;
    if(n <= 1) return perm;

    std::vector<std::vector<double>> dist(n, std::vector<double>(n, 0.0));
    for(size_t j = 0; j < n; j++) {
        for(size_t c = 0; c < n; c++) {
            dist[j][c] = prev[j].centroid.Minus(curr[c].centroid).Magnitude();
        }
    }

    if(n <= 6) {
        // Exact minimum-cost permutation search (at most 6! = 720 permutations).
        std::vector<size_t> bestPerm = perm;
        double bestCost = std::numeric_limits<double>::max();
        do {
            double cost = 0.0;
            for(size_t j = 0; j < n; j++) {
                cost += dist[j][perm[j]];
            }
            if(cost < bestCost) {
                bestCost = cost;
                bestPerm = perm;
            }
        } while(std::next_permutation(perm.begin(), perm.end()));
        return bestPerm;
    }

    // Greedy global-nearest matching for larger loop counts.
    std::vector<size_t> bestPerm(n, 0);
    std::vector<bool> usedPrev(n, false);
    std::vector<bool> usedCurr(n, false);
    for(size_t step = 0; step < n; step++) {
        double bestD = std::numeric_limits<double>::max();
        size_t bestJ = 0;
        size_t bestC = 0;
        for(size_t j = 0; j < n; j++) {
            if(usedPrev[j]) continue;
            for(size_t c = 0; c < n; c++) {
                if(usedCurr[c]) continue;
                if(dist[j][c] < bestD) {
                    bestD = dist[j][c];
                    bestJ = j;
                    bestC = c;
                }
            }
        }
        bestPerm[bestJ] = bestC;
        usedPrev[bestJ] = true;
        usedCurr[bestC] = true;
    }
    return bestPerm;
}

//-----------------------------------------------------------------------------
// Minimize twist between closed loop `prev` and `*curr` using chord-squared
// energy across Q = 32 uniform arc-length samples, then apply user seamShift.
// If `reverse` is true, flips `*curr` winding before twist minimization.
//-----------------------------------------------------------------------------
void AlignChainToPrevious(const std::vector<SBezier> &prev, std::vector<SBezier> *curr,
                          int seamShift, bool reverse) {
    if(!curr || curr->empty()) return;

    if(reverse) {
        ReverseBezierChain(curr);
    }

    if(prev.empty()) {
        ApplyNormalizedSegmentShift(curr, seamShift);
        return;
    }

    const int Q = 32;
    std::vector<double> cumPrev;
    double totalPrev = ComputeLoopArcLength(prev, &cumPrev);
    if(totalPrev <= LENGTH_EPS) {
        ApplyNormalizedSegmentShift(curr, seamShift);
        return;
    }

    std::vector<Vector> prevPts(Q);
    for(int q = 0; q < Q; q++) {
        double s = (double)q / (double)Q;
        prevPts[q] = PointAtNormalizedArcLength(prev, cumPrev, totalPrev, s);
    }

    if(prev.size() == curr->size()) {
        int n = (int)curr->size();
        int bestK = 0;
        double bestE = std::numeric_limits<double>::max();

        for(int k = 0; k < n; k++) {
            std::vector<SBezier> cand;
            RotateClosedLoopBySegments(*curr, k, &cand);
            std::vector<double> cumCand;
            double totalCand = ComputeLoopArcLength(cand, &cumCand);
            if(totalCand <= LENGTH_EPS) continue;

            double energy = 0.0;
            for(int q = 0; q < Q; q++) {
                double s = (double)q / (double)Q;
                Vector pCurr = PointAtNormalizedArcLength(cand, cumCand, totalCand, s);
                energy += prevPts[q].Minus(pCurr).MagSquared();
            }
            if(energy < bestE) {
                bestE = energy;
                bestK = k;
            }
        }

        int totalShift = ((bestK + seamShift) % n + n) % n;
        if(totalShift != 0) {
            std::vector<SBezier> rotated;
            RotateClosedLoopBySegments(*curr, totalShift, &rotated);
            *curr = rotated;
        }
    } else {
        std::vector<double> cumCurr;
        double totalCurr = ComputeLoopArcLength(*curr, &cumCurr);
        if(totalCurr <= LENGTH_EPS) {
            ApplyNormalizedSegmentShift(curr, seamShift);
            return;
        }

        const int M = 64;
        std::vector<double> candidates;
        candidates.reserve((size_t)M + curr->size());
        for(int m = 0; m < M; m++) {
            candidates.push_back((double)m / (double)M);
        }

        // Also test all exact vertex normalized arc-length parameters of *curr.
        double acc = 0.0;
        for(size_t i = 0; i < curr->size(); i++) {
            double sv = acc / totalCurr;
            if(sv >= 0.0 && sv < 1.0) {
                candidates.push_back(sv);
            }
            acc += ComputeBezierArcLength((*curr)[i]);
        }

        double bestS = 0.0;
        double bestE = std::numeric_limits<double>::max();
        for(size_t ci = 0; ci < candidates.size(); ci++) {
            double shift = candidates[ci];
            double energy = 0.0;
            for(int q = 0; q < Q; q++) {
                double s = (double)q / (double)Q + shift;
                if(s >= 1.0) s -= 1.0;
                Vector pCurr = PointAtNormalizedArcLength(*curr, cumCurr, totalCurr, s);
                energy += prevPts[q].Minus(pCurr).MagSquared();
            }
            if(energy < bestE) {
                bestE = energy;
                bestS = shift;
            }
        }

        std::vector<SBezier> rotated;
        RotateClosedLoopToParam(*curr, bestS, &rotated);
        if(seamShift != 0) {
            ApplyNormalizedSegmentShift(&rotated, seamShift);
        }
        *curr = rotated;
    }
}

//-----------------------------------------------------------------------------
// Extract closed planar loops, inner holes, and optional start/end apex points
// from Group::loftSections, validate topology, pair loops across stations,
// unify plane normals & winding, and align seams for minimum twist.
//-----------------------------------------------------------------------------
bool ExtractAndAlignStations(Sketch *sketch, Group *group,
                             std::vector<StationData> *stations) {
    if(!stations) return false;
    stations->clear();
    if(!group) return false;
    group->loftError = {};
    if(!sketch) {
        SetLoftError(group, LoftError::INVALID_SECTION, "Internal error: null sketch.");
        return false;
    }

    size_t numSections = group->loftSections.size();
    if(numSections < 2) {
        SetLoftError(group, LoftError::TOO_FEW_SECTIONS,
                     "Loft requires at least 2 sections.");
        return false;
    }
    if(group->loftClosed && numSections < 3) {
        SetLoftError(group, LoftError::CLOSED_TOO_FEW,
                     "Closed loft requires at least 3 sections.");
        return false;
    }

    stations->reserve(numSections);
    for(size_t idx = 0; idx < numSections; idx++) {
        const LoftSection &sec = group->loftSections[idx];
        StationData st = {};
        st.seamShift = sec.seamShift;
        st.reverse   = sec.reverse;

        if(sec.group.v == 0 && sec.point.v != 0) {
            // Apex datum point section.
            Entity *pe = sketch->entity.FindByIdNoOops(sec.point);
            bool hasPt = (pe != NULL && pe->IsPoint());
            Vector apexPt = hasPt ? pe->PointGetNum() : Vector::From(0, 0, 0);

            if(idx != 0 && idx != numSections - 1) {
                SetLoftError(group, LoftError::APEX_NOT_AT_END,
                             "Apex point may only be used as the first or last loft section.",
                             hasPt, apexPt);
                return false;
            }
            if(group->loftClosed) {
                SetLoftError(group, LoftError::CLOSED_WITH_APEX,
                             "Closed loft cannot contain an apex point section.",
                             hasPt, apexPt);
                return false;
            }
            if(!hasPt) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Loft apex section does not reference a valid point entity.");
                return false;
            }

            st.isApex      = true;
            st.apex        = apexPt;
            st.planePoint  = apexPt;
            st.planeNormal = Vector::From(0, 0, 0);
            st.sourceGroup = { 0 };
        } else {
            // Planar sketch profile section.
            Group *src = (sec.group.v != 0) ? sketch->group.FindByIdNoOops(sec.group) : NULL;
            if(!src) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Loft section references a missing sketch group.");
                return false;
            }
            if(src->polyError.how != PolyError::GOOD) {
                Vector errPt = src->polyError.errorPointAt;
                if(src->polyError.how == PolyError::NOT_CLOSED) {
                    errPt = src->polyError.notClosedAt.a;
                }
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Loft section sketch does not form valid closed planar loops.",
                             true, errPt);
                return false;
            }
            if(src->bezierLoops.l.IsEmpty()) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Loft section sketch contains no closed contours.");
                return false;
            }

            st.isApex      = false;
            st.sourceGroup = sec.group;
            st.planePoint  = src->bezierLoops.l[0].point;

            Vector baseNormal = src->bezierLoops.l[0].normal;
            bool baseNormalValid = (baseNormal.MagSquared() > LENGTH_EPS * LENGTH_EPS);
            if(baseNormalValid) {
                baseNormal = baseNormal.WithMagnitude(1.0);
            }

            for(int si = 0; si < src->bezierLoops.l.n; si++) {
                const SBezierLoopSet &sbls = src->bezierLoops.l[si];
                if(sbls.l.IsEmpty() || sbls.l[0].l.IsEmpty()) {
                    SetLoftError(group, LoftError::INVALID_SECTION,
                                 "Loft section contains an empty contour loop.");
                    return false;
                }

                // Extract outer loop (index 0).
                LoopData outer = {};
                outer.isHole = false;
                outer.segs.reserve((size_t)sbls.l[0].l.n);
                for(int bi = 0; bi < sbls.l[0].l.n; bi++) {
                    outer.segs.push_back(sbls.l[0].l[bi]);
                }

                Vector setNormal = sbls.normal;
                if(setNormal.MagSquared() > LENGTH_EPS * LENGTH_EPS) {
                    setNormal = setNormal.WithMagnitude(1.0);
                } else {
                    setNormal = ComputeFallbackNormal(outer.segs);
                }
                if(!baseNormalValid) {
                    baseNormal = setNormal;
                    baseNormalValid = true;
                }

                outer.normal   = setNormal;
                outer.centroid = ComputeLoopCentroid(outer.segs);
                outer.area     = ComputeLoopSignedArea(outer.segs, setNormal);
                st.outerLoops.push_back(outer);

                // Extract inner hole loops (indices 1..).
                std::vector<LoopData> holes;
                for(int hi = 1; hi < sbls.l.n; hi++) {
                    if(sbls.l[hi].l.IsEmpty()) {
                        SetLoftError(group, LoftError::INVALID_SECTION,
                                     "Loft section contains an empty inner hole loop.");
                        return false;
                    }
                    LoopData hole = {};
                    hole.isHole = true;
                    hole.segs.reserve((size_t)sbls.l[hi].l.n);
                    for(int bi = 0; bi < sbls.l[hi].l.n; bi++) {
                        hole.segs.push_back(sbls.l[hi].l[bi]);
                    }
                    hole.normal   = setNormal;
                    hole.centroid = ComputeLoopCentroid(hole.segs);
                    hole.area     = ComputeLoopSignedArea(hole.segs, setNormal);
                    holes.push_back(hole);
                }
                st.innerHoles.push_back(holes);
            }

            if(st.outerLoops.empty()) {
                SetLoftError(group, LoftError::INVALID_SECTION,
                             "Loft section contains no outer loops.");
                return false;
            }
            st.planeNormal = baseNormal;
        }

        stations->push_back(st);
    }

    // Collect indices of all non-apex sketch stations.
    std::vector<size_t> sketchIdx;
    bool hasApex = false;
    for(size_t i = 0; i < stations->size(); i++) {
        if((*stations)[i].isApex) {
            hasApex = true;
        } else {
            sketchIdx.push_back(i);
        }
    }
    if(sketchIdx.empty()) {
        SetLoftError(group, LoftError::INVALID_SECTION,
                     "Loft requires at least one planar sketch profile.");
        return false;
    }

    // Verify outer loop count matches across all sketch stations.
    size_t M = (*stations)[sketchIdx[0]].outerLoops.size();
    for(size_t k = 1; k < sketchIdx.size(); k++) {
        if((*stations)[sketchIdx[k]].outerLoops.size() != M) {
            SetLoftError(group, LoftError::TOPOLOGY_MISMATCH,
                         "All loft sections must have the same number of outer loops.");
            return false;
        }
    }

    // Apex lofts require a single outer loop with no inner holes.
    if(hasApex) {
        if(M != 1) {
            SetLoftError(group, LoftError::APEX_WITH_HOLES,
                         "Apex loft requires a single outer loop without holes.");
            return false;
        }
        for(size_t k = 0; k < sketchIdx.size(); k++) {
            if(!(*stations)[sketchIdx[k]].innerHoles[0].empty()) {
                SetLoftError(group, LoftError::APEX_WITH_HOLES,
                             "Apex loft does not support profiles with inner holes.");
                return false;
            }
        }
    }

    // Pair outer loops 1-to-1 across consecutive sketch stations by centroid distance.
    if(M > 1) {
        for(size_t k = 1; k < sketchIdx.size(); k++) {
            StationData &stPrev = (*stations)[sketchIdx[k - 1]];
            StationData &stCurr = (*stations)[sketchIdx[k]];
            std::vector<size_t> perm = MatchLoopsByCentroid(stPrev.outerLoops, stCurr.outerLoops);

            std::vector<LoopData> newOuter(M);
            std::vector<std::vector<LoopData>> newHoles(M);
            for(size_t j = 0; j < M; j++) {
                newOuter[j] = stCurr.outerLoops[perm[j]];
                newHoles[j] = stCurr.innerHoles[perm[j]];
            }
            stCurr.outerLoops = newOuter;
            stCurr.innerHoles = newHoles;
        }
    }

    // Verify hole counts match per outer loop chain and pair inner holes across stations.
    for(size_t j = 0; j < M; j++) {
        size_t H = (*stations)[sketchIdx[0]].innerHoles[j].size();
        for(size_t k = 1; k < sketchIdx.size(); k++) {
            if((*stations)[sketchIdx[k]].innerHoles[j].size() != H) {
                SetLoftError(group, LoftError::TOPOLOGY_MISMATCH,
                             "All loft sections must have the same number of inner holes per outer loop.");
                return false;
            }
        }
        if(H > 1) {
            for(size_t k = 1; k < sketchIdx.size(); k++) {
                StationData &stPrev = (*stations)[sketchIdx[k - 1]];
                StationData &stCurr = (*stations)[sketchIdx[k]];
                std::vector<size_t> perm = MatchLoopsByCentroid(stPrev.innerHoles[j],
                                                                stCurr.innerHoles[j]);
                std::vector<LoopData> newH(H);
                for(size_t h = 0; h < H; h++) {
                    newH[h] = stCurr.innerHoles[j][perm[h]];
                }
                stCurr.innerHoles[j] = newH;
            }
        }
    }

    // Unify plane normals along the loft progression direction.
    {
        size_t firstIdx = sketchIdx[0];
        StationData &stFirst = (*stations)[firstIdx];
        Vector c0 = StationCentroid(stFirst);
        Vector dir = Vector::From(0, 0, 0);
        if(firstIdx + 1 < stations->size()) {
            dir = StationCentroid((*stations)[firstIdx + 1]).Minus(c0);
            if(dir.MagSquared() <= LENGTH_EPS * LENGTH_EPS && firstIdx > 0) {
                dir = c0.Minus(StationCentroid((*stations)[firstIdx - 1]));
            }
        } else if(firstIdx > 0) {
            dir = c0.Minus(StationCentroid((*stations)[firstIdx - 1]));
        }
        double dirMag = dir.Magnitude();
        if(dirMag > LENGTH_EPS) {
            Vector dirUnit = dir.ScaledBy(1.0 / dirMag);
            if(stFirst.planeNormal.Dot(dirUnit) < -ANGLE_COS_EPS) {
                stFirst.planeNormal = stFirst.planeNormal.Negated();
            }
        }
    }

    for(size_t k = 1; k < sketchIdx.size(); k++) {
        StationData &stPrev = (*stations)[sketchIdx[k - 1]];
        StationData &stCurr = (*stations)[sketchIdx[k]];
        double dotN = stCurr.planeNormal.Dot(stPrev.planeNormal);
        if(fabs(dotN) < 1e-3) {
            // Perpendicular section planes: align normal with centroid progression vector.
            Vector step = StationCentroid(stCurr).Minus(StationCentroid(stPrev));
            double stepMag = step.Magnitude();
            double dotS = (stepMag > LENGTH_EPS)
                              ? stCurr.planeNormal.Dot(step.ScaledBy(1.0 / stepMag))
                              : 0.0;
            if(fabs(dotS) < ANGLE_COS_EPS && sketchIdx[k] + 1 < stations->size()) {
                Vector nextStep = StationCentroid((*stations)[sketchIdx[k] + 1])
                                      .Minus(StationCentroid(stCurr));
                double nextMag = nextStep.Magnitude();
                if(nextMag > LENGTH_EPS) {
                    dotS = stCurr.planeNormal.Dot(nextStep.ScaledBy(1.0 / nextMag));
                }
            }
            if(dotS < -ANGLE_COS_EPS) {
                stCurr.planeNormal = stCurr.planeNormal.Negated();
            }
        } else if(dotN < 0.0) {
            stCurr.planeNormal = stCurr.planeNormal.Negated();
        }
    }

    // Unify loop winding on every sketch station:
    //   - outerLoops[j]: positive signed area (CCW w.r.t. station planeNormal)
    //   - innerHoles[j][h]: negative signed area (CW w.r.t. station planeNormal)
    for(size_t k = 0; k < sketchIdx.size(); k++) {
        StationData &st = (*stations)[sketchIdx[k]];
        for(size_t j = 0; j < M; j++) {
            LoopData &outer = st.outerLoops[j];
            outer.normal = st.planeNormal;
            outer.area   = ComputeLoopSignedArea(outer.segs, st.planeNormal);
            if(outer.area < 0.0) {
                ReverseBezierChain(&outer.segs);
                outer.area = -outer.area;
            }
            for(size_t h = 0; h < st.innerHoles[j].size(); h++) {
                LoopData &hole = st.innerHoles[j][h];
                hole.normal = st.planeNormal;
                hole.area   = ComputeLoopSignedArea(hole.segs, st.planeNormal);
                if(hole.area > 0.0) {
                    ReverseBezierChain(&hole.segs);
                    hole.area = -hole.area;
                }
            }
        }
    }

    // Apply seam alignment and user seamShift/reverse overrides.
    {
        StationData &st0 = (*stations)[sketchIdx[0]];
        for(size_t j = 0; j < M; j++) {
            if(st0.reverse) {
                ReverseBezierChain(&st0.outerLoops[j].segs);
                st0.outerLoops[j].area = -st0.outerLoops[j].area;
            }
            ApplyNormalizedSegmentShift(&st0.outerLoops[j].segs, st0.seamShift);

            for(size_t h = 0; h < st0.innerHoles[j].size(); h++) {
                if(st0.reverse) {
                    ReverseBezierChain(&st0.innerHoles[j][h].segs);
                    st0.innerHoles[j][h].area = -st0.innerHoles[j][h].area;
                }
                ApplyNormalizedSegmentShift(&st0.innerHoles[j][h].segs, st0.seamShift);
            }
        }
    }

    for(size_t k = 1; k < sketchIdx.size(); k++) {
        const StationData &stPrev = (*stations)[sketchIdx[k - 1]];
        StationData &stCurr = (*stations)[sketchIdx[k]];
        for(size_t j = 0; j < M; j++) {
            AlignChainToPrevious(stPrev.outerLoops[j].segs, &stCurr.outerLoops[j].segs,
                                 stCurr.seamShift, stCurr.reverse);
            if(stCurr.reverse) {
                stCurr.outerLoops[j].area = -stCurr.outerLoops[j].area;
            }

            for(size_t h = 0; h < stCurr.innerHoles[j].size(); h++) {
                AlignChainToPrevious(stPrev.innerHoles[j][h].segs, &stCurr.innerHoles[j][h].segs,
                                     stCurr.seamShift, stCurr.reverse);
                if(stCurr.reverse) {
                    stCurr.innerHoles[j][h].area = -stCurr.innerHoles[j][h].area;
                }
            }
        }
    }

    return true;
}

} // namespace Loft
} // namespace SolveSpace
