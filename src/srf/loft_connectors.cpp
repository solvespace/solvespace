//-----------------------------------------------------------------------------
// Explicit Match Connectors for SolveSpace native rational Bezier lofting:
// validates user-pinned point chains across stations, projects points to exact
// normalized arc-length parameters on closed section loops, rejects crossing
// or coincident connectors, partitions loops into per-span open chains with
// independent compatibility subdivision, and generates 3D preview polylines.
//-----------------------------------------------------------------------------
#include "srf/loft.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace SolveSpace {
namespace Loft {

namespace {

static const double VERTEX_SNAP_TOL     = 1e-4;
static const double PROFILE_POINT_TOL   = 1e-2;
static const double CONNECTOR_MIN_SEP   = 1e-4;
static const double BOUNDARY_SNAP_EPS   = 1e-5;
static const double SPLIT_T_EPS         = 1e-5;
static const double WRAP_ONE_EPS        = 1e-12;

inline void CopyBezierMeta(const SBezier &src, SBezier *dst) {
    dst->tag    = src.tag;
    dst->auxA   = src.auxA;
    dst->auxB   = src.auxB;
    dst->entity = src.entity;
}

inline void SplitBezierPreservingMeta(const SBezier &src, double t,
                                      SBezier *bef, SBezier *aft) {
    if(src.deg < 1) {
        *bef = src;
        *aft = src;
        return;
    }
    src.SplitAt(t, bef, aft);
    CopyBezierMeta(src, bef);
    CopyBezierMeta(src, aft);
}

// Wrap a normalized parameter into [0, 1), collapsing values within
// WRAP_ONE_EPS of 1.0 back to 0.0 to keep closed-loop seams consistent.
inline double WrapUnit01(double s) {
    s = std::fmod(s, 1.0);
    if(s < 0.0) s += 1.0;
    if(s >= 1.0 || (1.0 - s) < WRAP_ONE_EPS) s = 0.0;
    return s;
}

// Shortest cyclic distance between two parameters in [0, 1).
inline double CyclicDist01(double a, double b) {
    double d = std::fabs(a - b);
    if(d > 0.5) d = 1.0 - d;
    return d;
}

struct LoopProjection {
    double s;       // Normalized arc-length parameter in [0, 1)
    double dist;    // Minimum Euclidean distance from query point to loop
    size_t segIdx;  // Closest segment index
    double t;       // Local Bezier parameter in [0, 1]
};

// Find parameter t in [0, 1] minimizing ||sb.PointAt(t) - pt||^2.
// Uses exact analytical projection for linear non-rational segments, and
// multi-start sampling + golden-section search + safeguarded Newton refinement
// for quadratic, cubic, and rational segments.
void ProjectPointOntoSegment(const SBezier &sb, Vector pt,
                             double *bestTOut, double *bestDistSqOut) {
    if(sb.deg <= 0) {
        *bestTOut      = 0.0;
        *bestDistSqOut = sb.ctrl[0].Minus(pt).MagSquared();
        return;
    }

    if(sb.deg == 1 && !sb.IsRational()) {
        Vector a = sb.ctrl[0];
        Vector b = sb.ctrl[1];
        Vector ab = b.Minus(a);
        double ab2 = ab.MagSquared();
        double t = 0.0;
        if(ab2 > 1e-24) {
            t = pt.Minus(a).Dot(ab) / ab2;
            if(t < 0.0) t = 0.0;
            if(t > 1.0) t = 1.0;
        }
        Vector closest = a.Plus(ab.ScaledBy(t));
        *bestTOut      = t;
        *bestDistSqOut = closest.Minus(pt).MagSquared();
        return;
    }

    static const int NUM_SAMPLES = 32;
    static const double INV_PHI  = 0.6180339887498948482;

    double sampleD2[NUM_SAMPLES + 1];
    for(int i = 0; i <= NUM_SAMPLES; i++) {
        double ti = (double)i / (double)NUM_SAMPLES;
        sampleD2[i] = sb.PointAt(ti).Minus(pt).MagSquared();
    }

    double bestT  = 0.0;
    double bestD2 = sampleD2[0];
    if(sampleD2[NUM_SAMPLES] < bestD2) {
        bestT  = 1.0;
        bestD2 = sampleD2[NUM_SAMPLES];
    }

    for(int i = 0; i <= NUM_SAMPLES; i++) {
        if(i > 0 && sampleD2[i] > sampleD2[i - 1]) continue;
        if(i < NUM_SAMPLES && sampleD2[i] > sampleD2[i + 1]) continue;

        double lo = (i > 0) ? (double)(i - 1) / (double)NUM_SAMPLES : 0.0;
        double hi = (i < NUM_SAMPLES) ? (double)(i + 1) / (double)NUM_SAMPLES : 1.0;

        double c  = hi - INV_PHI * (hi - lo);
        double d  = lo + INV_PHI * (hi - lo);
        double fc = sb.PointAt(c).Minus(pt).MagSquared();
        double fd = sb.PointAt(d).Minus(pt).MagSquared();

        for(int iter = 0; iter < 50; iter++) {
            if(fc < fd) {
                hi = d;
                d  = c;
                fd = fc;
                c  = hi - INV_PHI * (hi - lo);
                fc = sb.PointAt(c).Minus(pt).MagSquared();
            } else {
                lo = c;
                c  = d;
                fc = fd;
                d  = lo + INV_PHI * (hi - lo);
                fd = sb.PointAt(d).Minus(pt).MagSquared();
            }
            if(hi - lo <= 1e-13) break;
        }

        double tCur  = 0.5 * (lo + hi);
        double d2Cur = sb.PointAt(tCur).Minus(pt).MagSquared();
        if(fc < d2Cur) { tCur = c; d2Cur = fc; }
        if(fd < d2Cur) { tCur = d; d2Cur = fd; }

        // Safeguarded Newton polish on g'(t) = (P(t) - pt) . P'(t) = 0.
        for(int iter = 0; iter < 10; iter++) {
            Vector p    = sb.PointAt(tCur);
            Vector dp   = sb.TangentAt(tCur);
            Vector diff = p.Minus(pt);
            double gp   = diff.Dot(dp);
            if(std::fabs(gp) <= 1e-14) break;

            double h      = 1e-7;
            double tPlus  = std::min(1.0, tCur + h);
            double tMinus = std::max(0.0, tCur - h);
            double gpp    = dp.MagSquared();
            if(tPlus - tMinus > 1e-12) {
                double gpPlus  = sb.PointAt(tPlus).Minus(pt).Dot(sb.TangentAt(tPlus));
                double gpMinus = sb.PointAt(tMinus).Minus(pt).Dot(sb.TangentAt(tMinus));
                double fdGpp   = (gpPlus - gpMinus) / (tPlus - tMinus);
                if(fdGpp > 1e-12) {
                    gpp = fdGpp;
                }
            }
            if(gpp <= 1e-15) break;

            double step  = gp / gpp;
            double tNext = tCur - step;
            if(tNext < 0.0) tNext = 0.0;
            if(tNext > 1.0) tNext = 1.0;

            double d2Next = sb.PointAt(tNext).Minus(pt).MagSquared();
            if(d2Next < d2Cur) {
                double dt = std::fabs(tNext - tCur);
                tCur  = tNext;
                d2Cur = d2Next;
                if(dt <= 1e-13) break;
            } else {
                double tHalf = tCur - 0.5 * step;
                if(tHalf < 0.0) tHalf = 0.0;
                if(tHalf > 1.0) tHalf = 1.0;
                double d2Half = sb.PointAt(tHalf).Minus(pt).MagSquared();
                if(d2Half < d2Cur) {
                    double dt = std::fabs(tHalf - tCur);
                    tCur  = tHalf;
                    d2Cur = d2Half;
                    if(dt <= 1e-13) break;
                } else {
                    break;
                }
            }
        }

        if(d2Cur < bestD2) {
            bestD2 = d2Cur;
            bestT  = tCur;
        }
    }

    *bestTOut      = bestT;
    *bestDistSqOut = bestD2;
}

// Project a 3D point onto a closed Bezier loop, snapping to segment vertices
// within VERTEX_SNAP_TOL first, otherwise projecting onto all segments and
// computing the exact normalized arc-length parameter s in [0, 1).
void ProjectPointOntoClosedLoop(Vector pt,
                                const std::vector<SBezier> &segs,
                                const std::vector<double> &cumLen,
                                double totalLen,
                                LoopProjection *out) {
    // Phase 1: check all segment endpoints for exact vertex snap.
    double bestVertDist = std::numeric_limits<double>::max();
    double bestVertArc  = 0.0;
    size_t bestVertSeg  = 0;
    double bestVertT    = 0.0;

    for(size_t i = 0; i < segs.size(); i++) {
        double dStart = segs[i].Start().Minus(pt).Magnitude();
        if(dStart < bestVertDist) {
            bestVertDist = dStart;
            bestVertArc  = cumLen[i];
            bestVertSeg  = i;
            bestVertT    = 0.0;
        }
        double dFin = segs[i].Finish().Minus(pt).Magnitude();
        if(dFin < bestVertDist) {
            bestVertDist = dFin;
            bestVertArc  = cumLen[i + 1];
            bestVertSeg  = i;
            bestVertT    = 1.0;
        }
    }

    if(bestVertDist <= VERTEX_SNAP_TOL) {
        out->s      = WrapUnit01(bestVertArc / totalLen);
        out->dist   = bestVertDist;
        out->segIdx = bestVertSeg;
        out->t      = bestVertT;
        return;
    }

    // Phase 2: sample and refine across every Bezier segment.
    double bestDistSq = std::numeric_limits<double>::max();
    size_t bestSeg    = 0;
    double bestT      = 0.0;

    for(size_t i = 0; i < segs.size(); i++) {
        double tSeg  = 0.0;
        double d2Seg = std::numeric_limits<double>::max();
        ProjectPointOntoSegment(segs[i], pt, &tSeg, &d2Seg);
        if(d2Seg < bestDistSq) {
            bestDistSq = d2Seg;
            bestSeg    = i;
            bestT      = tSeg;
        }
    }

    double arcLen = cumLen[bestSeg] + ComputeBezierArcLength(segs[bestSeg], 0.0, bestT);
    out->s      = WrapUnit01(arcLen / totalLen);
    out->dist   = std::sqrt(std::max(0.0, bestDistSq));
    out->segIdx = bestSeg;
    out->t      = bestT;
}

// Split a rotated closed loop `rot` at strictly increasing normalized
// arc-length cut parameters `cuts` (each in (0, 1), size M - 1) into M
// non-empty open sub-chains `outSpans[0..M-1]`. Snaps cuts within
// BOUNDARY_SNAP_EPS of existing interior segment boundaries to avoid slivers.
bool SplitLoopAtCuts(const std::vector<SBezier> &rot,
                     const std::vector<double> &cuts,
                     std::vector<std::vector<SBezier>> *outSpans) {
    size_t N = rot.size();
    size_t M = cuts.size() + 1;
    if(N == 0 || cuts.empty() || !outSpans) {
        return false;
    }

    std::vector<double> cumLen;
    double totalLen = ComputeLoopArcLength(rot, &cumLen);
    if(totalLen <= 1e-15 || cumLen.size() != N + 1) {
        return false;
    }

    std::vector<bool> cutBeforeSeg(N, false);
    std::vector<std::vector<double>> interiorCuts(N);

    for(size_t r = 0; r < cuts.size(); r++) {
        double c = cuts[r];
        if(c <= 0.0 || c >= 1.0) {
            return false;
        }

        // Check whether c snaps to an existing interior segment boundary b in [1, N-1].
        size_t bestB = N;
        double bestDist = BOUNDARY_SNAP_EPS;
        for(size_t b = 1; b < N; b++) {
            double sb = cumLen[b] / totalLen;
            double d = std::fabs(c - sb);
            if(d <= bestDist) {
                bestDist = d;
                bestB = b;
            }
        }

        if(bestB < N && !cutBeforeSeg[bestB]) {
            cutBeforeSeg[bestB] = true;
            continue;
        }

        double targetArc = c * totalLen;
        std::vector<double>::const_iterator it =
            std::upper_bound(cumLen.begin(), cumLen.end(), targetArc);
        size_t segIdx = (it == cumLen.begin()) ? 0 : (size_t)(it - cumLen.begin()) - 1;
        if(segIdx >= N) segIdx = N - 1;
        interiorCuts[segIdx].push_back(targetArc);
    }

    outSpans->assign(M, std::vector<SBezier>());
    size_t spanIdx = 0;

    for(size_t i = 0; i < N; i++) {
        if(i > 0 && cutBeforeSeg[i]) {
            spanIdx++;
            if(spanIdx >= M) return false;
        }

        if(interiorCuts[i].empty()) {
            (*outSpans)[spanIdx].push_back(rot[i]);
            continue;
        }

        SBezier rem = rot[i];
        double remStartArc = cumLen[i];
        double remLen = cumLen[i + 1] - cumLen[i];
        bool remConsumed = false;

        for(size_t ci = 0; ci < interiorCuts[i].size(); ci++) {
            double targetArc = interiorCuts[i][ci];
            double localTarget = targetArc - remStartArc;
            double tSplit = (remLen > 1e-15)
                ? ParameterAtArcLength(rem, localTarget, remLen)
                : 0.5;

            if(tSplit <= SPLIT_T_EPS) {
                if(!(*outSpans)[spanIdx].empty()) {
                    // Snap to start of remaining piece without producing a sliver.
                    spanIdx++;
                    if(spanIdx >= M) return false;
                    continue;
                }
                tSplit = SPLIT_T_EPS;
            } else if(tSplit >= 1.0 - SPLIT_T_EPS) {
                bool hasMoreCutsHere = (ci + 1 < interiorCuts[i].size());
                bool hasNextSegSameSpan = (i + 1 < N) && !cutBeforeSeg[i + 1];
                if(!hasMoreCutsHere && hasNextSegSameSpan) {
                    // Snap to end of remaining piece without producing a sliver.
                    (*outSpans)[spanIdx].push_back(rem);
                    spanIdx++;
                    if(spanIdx >= M) return false;
                    remConsumed = true;
                    break;
                }
                tSplit = 1.0 - SPLIT_T_EPS;
            }

            SBezier bef = {};
            SBezier aft = {};
            SplitBezierPreservingMeta(rem, tSplit, &bef, &aft);
            (*outSpans)[spanIdx].push_back(bef);
            spanIdx++;
            if(spanIdx >= M) return false;

            rem = aft;
            remStartArc = targetArc;
            remLen = ComputeBezierArcLength(rem, 0.0, 1.0);
        }

        if(!remConsumed) {
            (*outSpans)[spanIdx].push_back(rem);
        }
    }

    if(spanIdx + 1 != M) {
        return false;
    }
    for(size_t m = 0; m < M; m++) {
        if((*outSpans)[m].empty()) {
            return false;
        }
    }
    return true;
}

struct ConnectorOrderCompare {
    const std::vector<std::vector<double>> *sVal;
    bool operator()(size_t a, size_t b) const {
        return (*sVal)[a][0] < (*sVal)[b][0];
    }
};

} // namespace

//-----------------------------------------------------------------------------
// Partition K closed Bezier loops using explicit Match Connectors on `group`.
// Produces compatible loops in `*compatLoops` and 3D connector polylines in
// `*previewChains`. Returns false without setting loftError if no connectors
// are configured or K < 2; sets LoftError::CONNECTOR_INVALID on invalid input.
//-----------------------------------------------------------------------------
bool PartitionLoopsByConnectors(Sketch *sketch, Group *group,
                                const std::vector<std::vector<SBezier>> &rawLoops,
                                std::vector<std::vector<SBezier>> *compatLoops,
                                std::vector<std::vector<Vector>> *previewChains) {
    if(!sketch || !group || !compatLoops) {
        return false;
    }

    size_t K = rawLoops.size();
    size_t M = group->loftConnectors.size();
    if(M == 0 || K < 2) {
        return false;
    }

    // Precompute cumulative arc lengths for each raw closed loop.
    std::vector<std::vector<double>> loopCumLen(K);
    std::vector<double> loopTotalLen(K, 0.0);
    for(size_t k = 0; k < K; k++) {
        if(rawLoops[k].empty()) {
            SetLoftError(group, LoftError::CONNECTOR_INVALID,
                         "Loft section profile is empty for match connector projection.");
            return false;
        }
        loopTotalLen[k] = ComputeLoopArcLength(rawLoops[k], &loopCumLen[k]);
        if(loopTotalLen[k] <= 1e-15) {
            SetLoftError(group, LoftError::CONNECTOR_INVALID,
                         "Loft section profile has zero arc length for match connector projection.");
            return false;
        }
    }

    // Step 2: Validate each connector and project its points onto each station loop.
    std::vector<std::vector<double>> sVal(M, std::vector<double>(K, 0.0));
    std::vector<std::vector<Vector>> ptVal(M, std::vector<Vector>(K, Vector::From(0.0, 0.0, 0.0)));

    for(size_t ci = 0; ci < M; ci++) {
        const LoftConnector &conn = group->loftConnectors[ci];
        if(conn.points.size() != K) {
            SetLoftError(group, LoftError::CONNECTOR_INVALID,
                         "Each match connector must have exactly one point per sketch section.");
            return false;
        }

        for(size_t k = 0; k < K; k++) {
            Entity *ep = sketch->entity.FindByIdNoOops(conn.points[k]);
            if(!ep || !ep->IsPoint()) {
                SetLoftError(group, LoftError::CONNECTOR_INVALID,
                             "Match connector references a missing or non-point entity.");
                return false;
            }

            Vector pt = ep->PointGetNum();
            LoopProjection proj = {};
            ProjectPointOntoClosedLoop(pt, rawLoops[k], loopCumLen[k], loopTotalLen[k], &proj);

            if(proj.dist > PROFILE_POINT_TOL) {
                SetLoftError(group, LoftError::CONNECTOR_INVALID,
                             "Match connector point does not lie on its loft section profile.",
                             true, pt);
                return false;
            }

            sVal[ci][k]  = proj.s;
            ptVal[ci][k] = pt;
        }
    }

    // Step 3: Sort connectors by station 0 arc-length parameter and verify
    // non-coincidence on all stations and consistent cyclic ordering (no crossings).
    std::vector<size_t> order(M);
    for(size_t i = 0; i < M; i++) {
        order[i] = i;
    }
    ConnectorOrderCompare cmp = { &sVal };
    std::sort(order.begin(), order.end(), cmp);

    for(size_t k = 0; k < K; k++) {
        for(size_t i = 0; i < M; i++) {
            for(size_t j = i + 1; j < M; j++) {
                if(CyclicDist01(sVal[order[i]][k], sVal[order[j]][k]) < CONNECTOR_MIN_SEP) {
                    SetLoftError(group, LoftError::CONNECTOR_INVALID,
                                 "Two match connectors coincide on the same loft section.",
                                 true, ptVal[order[j]][k]);
                    return false;
                }
            }
        }
    }

    if(M >= 3) {
        for(size_t k = 1; k < K; k++) {
            double sBase = sVal[order[0]][k];
            double prevRel = 0.0;
            for(size_t m = 1; m < M; m++) {
                double rel = WrapUnit01(sVal[order[m]][k] - sBase + 1.0);
                if(rel <= prevRel + CONNECTOR_MIN_SEP || rel >= 1.0 - CONNECTOR_MIN_SEP) {
                    SetLoftError(group, LoftError::CONNECTOR_INVALID,
                                 "Match connectors cross each other between sections.",
                                 true, ptVal[order[m]][k]);
                    return false;
                }
                prevRel = rel;
            }
        }
    }

    // Step 4: Loop partitioning & per-span compatibility.
    if(M == 1) {
        compatLoops->assign(K, std::vector<SBezier>());
        for(size_t k = 0; k < K; k++) {
            RotateClosedLoopToParam(rawLoops[k], sVal[order[0]][k], &(*compatLoops)[k]);
        }
        MakeChainsCompatible(compatLoops, /*closedLoop=*/true);
    } else {
        // spans[m][k] holds the open chain for span m (0..M-1) on station k (0..K-1).
        std::vector<std::vector<std::vector<SBezier>>> spans(
            M, std::vector<std::vector<SBezier>>(K));

        for(size_t k = 0; k < K; k++) {
            double sBase = sVal[order[0]][k];
            std::vector<SBezier> rot;
            RotateClosedLoopToParam(rawLoops[k], sBase, &rot);

            std::vector<double> cuts;
            cuts.reserve(M - 1);
            for(size_t m = 1; m < M; m++) {
                double cutParam = WrapUnit01(sVal[order[m]][k] - sBase + 1.0);
                cuts.push_back(cutParam);
            }

            std::vector<std::vector<SBezier>> stationSpans;
            if(!SplitLoopAtCuts(rot, cuts, &stationSpans) || stationSpans.size() != M) {
                SetLoftError(group, LoftError::CONNECTOR_INVALID,
                             "Failed to partition loft section profile at match connectors.",
                             true, ptVal[order[0]][k]);
                return false;
            }

            for(size_t m = 0; m < M; m++) {
                spans[m][k] = std::move(stationSpans[m]);
            }
        }

        // Make each span independently compatible across all K stations.
        for(size_t m = 0; m < M; m++) {
            MakeChainsCompatible(&spans[m], /*closedLoop=*/false);
        }

        // Concatenate spans 0..M-1 into (*compatLoops)[k] for each station k.
        compatLoops->assign(K, std::vector<SBezier>());
        for(size_t k = 0; k < K; k++) {
            size_t totalSegs = 0;
            for(size_t m = 0; m < M; m++) {
                totalSegs += spans[m][k].size();
            }
            (*compatLoops)[k].reserve(totalSegs);
            for(size_t m = 0; m < M; m++) {
                for(size_t j = 0; j < spans[m][k].size(); j++) {
                    (*compatLoops)[k].push_back(spans[m][k][j]);
                }
            }
        }

        size_t expectedSegs = (*compatLoops)[0].size();
        if(expectedSegs == 0) {
            SetLoftError(group, LoftError::CONNECTOR_INVALID,
                         "Match connector partitioning produced an empty profile.");
            return false;
        }
        for(size_t k = 1; k < K; k++) {
            if((*compatLoops)[k].size() != expectedSegs) {
                SetLoftError(group, LoftError::CONNECTOR_INVALID,
                             "Match connector partitioning produced mismatched segment counts.");
                return false;
            }
        }
        ElevateColumnDegrees(compatLoops);
    }

    // Step 5: Build 3D preview polylines for each sorted connector.
    if(previewChains) {
        previewChains->clear();
        previewChains->reserve(M);
        for(size_t m = 0; m < M; m++) {
            std::vector<Vector> poly;
            poly.reserve(K + (group->loftClosed ? 1 : 0));
            for(size_t k = 0; k < K; k++) {
                poly.push_back(ptVal[order[m]][k]);
            }
            if(group->loftClosed) {
                poly.push_back(ptVal[order[m]][0]);
            }
            previewChains->push_back(std::move(poly));
        }
    }

    return true;
}

} // namespace Loft
} // namespace SolveSpace
