//-----------------------------------------------------------------------------
// Native rational Bezier utilities for lofting: exact homogeneous degree
// elevation, arc-length quadrature and inversion, loop rotation/reversal,
// multi-chain compatibility subdivision, and affine planar surface creation.
//-----------------------------------------------------------------------------
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

#include "solvespace.h"
#include "srf/loft.h"

namespace SolveSpace {
namespace Loft {

namespace {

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

// 5-point Gauss-Legendre quadrature nodes and weights on [-1, 1].
static const double GL5_X[5] = {
    -0.90617984593866396,
    -0.53846931010568311,
     0.0,
     0.53846931010568311,
     0.90617984593866396
};

static const double GL5_W[5] = {
    0.23692688505618908,
    0.47862867049936647,
    0.56888888888888889,
    0.47862867049936647,
    0.23692688505618908
};

} // namespace

//-----------------------------------------------------------------------------
// Exact homogeneous degree elevation in Vector4 = (w, w*x, w*y, w*z).
//-----------------------------------------------------------------------------
SBezier ElevateDegreeTo(const SBezier &sb, int targetDeg) {
    int clampedTarget = min(targetDeg, 3);
    if(sb.deg >= clampedTarget) {
        return sb;
    }

    SBezier cur = sb;
    while(cur.deg < clampedTarget) {
        if(cur.deg == 0) {
            Vector4 p0 = Vector4::From(cur.weight[0], cur.ctrl[0]);
            cur = SBezier::From(p0, p0);
        } else if(cur.deg == 1) {
            Vector4 p0 = Vector4::From(cur.weight[0], cur.ctrl[0]);
            Vector4 p1 = Vector4::From(cur.weight[1], cur.ctrl[1]);
            Vector4 q1 = p0.Plus(p1).ScaledBy(0.5);
            cur = SBezier::From(p0, q1, p1);
        } else if(cur.deg == 2) {
            Vector4 p0 = Vector4::From(cur.weight[0], cur.ctrl[0]);
            Vector4 p1 = Vector4::From(cur.weight[1], cur.ctrl[1]);
            Vector4 p2 = Vector4::From(cur.weight[2], cur.ctrl[2]);
            Vector4 q1 = p0.Plus(p1.ScaledBy(2.0)).ScaledBy(1.0 / 3.0);
            Vector4 q2 = p1.ScaledBy(2.0).Plus(p2).ScaledBy(1.0 / 3.0);
            cur = SBezier::From(p0, q1, q2, p2);
        } else {
            break;
        }
    }

    CopyBezierMeta(sb, &cur);
    return cur;
}

//-----------------------------------------------------------------------------
// Arc length of a rational Bezier segment over [t0, t1].
// Uses exact chord length for non-rational linear segments and composite
// 4x5-point Gauss-Legendre quadrature on ||TangentAt(t)|| otherwise.
//-----------------------------------------------------------------------------
double ComputeBezierArcLength(const SBezier &sb, double t0, double t1) {
    if(sb.deg <= 0) return 0.0;
    if(std::fabs(t1 - t0) <= 1e-15) return 0.0;
    if(t1 < t0) {
        std::swap(t0, t1);
    }

    if(sb.deg == 1 && !sb.IsRational()) {
        return sb.PointAt(t1).Minus(sb.PointAt(t0)).Magnitude();
    }

    static const int NUM_SUBINTERVALS = 4;
    double h = (t1 - t0) / (double)NUM_SUBINTERVALS;
    double half = 0.5 * h;
    double total = 0.0;

    for(int sub = 0; sub < NUM_SUBINTERVALS; sub++) {
        double mid = t0 + ((double)sub + 0.5) * h;
        double subSum = 0.0;
        for(int i = 0; i < 5; i++) {
            double t = mid + half * GL5_X[i];
            subSum += GL5_W[i] * sb.TangentAt(t).Magnitude();
        }
        total += half * subSum;
    }

    return total;
}

//-----------------------------------------------------------------------------
// Invert arc length on a Bezier segment: find t in [0, 1] such that
// ComputeBezierArcLength(sb, 0, t) == targetLen.
//-----------------------------------------------------------------------------
double ParameterAtArcLength(const SBezier &sb, double targetLen, double totalLen) {
    if(totalLen <= 1e-15 || targetLen <= 0.0) return 0.0;
    if(targetLen >= totalLen) return 1.0;

    if(sb.deg == 1 && !sb.IsRational()) {
        double t = targetLen / totalLen;
        if(t < 0.0) return 0.0;
        if(t > 1.0) return 1.0;
        return t;
    }

    double tol = 1e-9 * max(1.0, totalLen);
    double lo = 0.0;
    double hi = 1.0;
    double t = targetLen / totalLen;
    if(t <= lo) t = 0.5 * (lo + hi);
    if(t >= hi) t = 0.5 * (lo + hi);

    for(int iter = 0; iter < 64; iter++) {
        double len = ComputeBezierArcLength(sb, 0.0, t);
        double err = len - targetLen;
        if(std::fabs(err) <= tol) {
            return t;
        }

        if(err < 0.0) {
            lo = t;
        } else {
            hi = t;
        }

        if(hi - lo <= 1e-13) {
            return 0.5 * (lo + hi);
        }

        double speed = sb.TangentAt(t).Magnitude();
        double tNext = 0.5 * (lo + hi);
        if(speed > 1e-12) {
            double cand = t - err / speed;
            if(cand > lo && cand < hi) {
                tNext = cand;
            }
        }
        t = tNext;
    }

    return 0.5 * (lo + hi);
}

//-----------------------------------------------------------------------------
// Compute cumulative arc lengths for a chain/loop of Bezier segments.
// cumLen receives segs.size() + 1 entries with cumLen[0] = 0 and
// cumLen[segs.size()] = total length.
//-----------------------------------------------------------------------------
double ComputeLoopArcLength(const std::vector<SBezier> &segs, std::vector<double> *cumLen) {
    if(cumLen) {
        cumLen->clear();
        cumLen->reserve(segs.size() + 1);
        cumLen->push_back(0.0);
    }

    double total = 0.0;
    for(size_t i = 0; i < segs.size(); i++) {
        total += ComputeBezierArcLength(segs[i], 0.0, 1.0);
        if(cumLen) {
            cumLen->push_back(total);
        }
    }
    return total;
}

//-----------------------------------------------------------------------------
// Evaluate a point along a Bezier chain/loop at normalized arc length s in [0, 1].
// Wraps s modulo 1 for closed loops and clamps to [0, 1] for open chains.
//-----------------------------------------------------------------------------
Vector PointAtNormalizedArcLength(const std::vector<SBezier> &segs,
                                  const std::vector<double> &cumLen,
                                  double totalLen, double s) {
    if(segs.empty()) return {0, 0, 0};
    if(totalLen <= 1e-15 || cumLen.size() != segs.size() + 1) {
        return segs.front().Start();
    }

    bool isClosed = segs.front().Start().Equals(segs.back().Finish());
    if(isClosed) {
        if(s < 0.0 || s > 1.0) {
            s = s - std::floor(s);
        }
    } else {
        if(s < 0.0) s = 0.0;
        if(s > 1.0) s = 1.0;
    }

    if(s <= 0.0) return segs.front().Start();
    if(s >= 1.0) return segs.back().Finish();

    double target = s * totalLen;
    std::vector<double>::const_iterator it =
        std::upper_bound(cumLen.begin(), cumLen.end(), target);
    size_t idx = (it == cumLen.begin()) ? 0 : (size_t)(it - cumLen.begin()) - 1;
    if(idx >= segs.size()) idx = segs.size() - 1;

    double segLen = cumLen[idx + 1] - cumLen[idx];
    double localTarget = target - cumLen[idx];
    double t = ParameterAtArcLength(segs[idx], localTarget, segLen);
    return segs[idx].PointAt(t);
}

//-----------------------------------------------------------------------------
// Rotate a closed Bezier loop so its start lies at normalized arc length sStart.
// Snaps to an existing segment boundary if within 1e-6 to avoid tiny slivers.
//-----------------------------------------------------------------------------
void RotateClosedLoopToParam(const std::vector<SBezier> &in, double sStart,
                             std::vector<SBezier> *out) {
    if(!out) return;
    if(in.empty()) {
        out->clear();
        return;
    }

    double s = sStart - std::floor(sStart);
    if(s < 1e-6 || s > 1.0 - 1e-6) {
        if(out != &in) *out = in;
        return;
    }

    std::vector<double> cumLen;
    double totalLen = ComputeLoopArcLength(in, &cumLen);
    if(totalLen <= 1e-15) {
        if(out != &in) *out = in;
        return;
    }

    // Snap to an existing segment boundary if s is within 1e-6 of one.
    size_t n = in.size();
    size_t bestBoundary = n + 1;
    double bestDist = 1e-6;
    for(size_t k = 0; k <= n; k++) {
        double sk = cumLen[k] / totalLen;
        double d = std::fabs(s - sk);
        if(d <= bestDist) {
            bestDist = d;
            bestBoundary = k;
        }
    }
    if(bestBoundary <= n) {
        int shift = (int)(bestBoundary % n);
        RotateClosedLoopBySegments(in, shift, out);
        return;
    }

    double target = s * totalLen;
    std::vector<double>::const_iterator it =
        std::upper_bound(cumLen.begin(), cumLen.end(), target);
    size_t idx = (it == cumLen.begin()) ? 0 : (size_t)(it - cumLen.begin()) - 1;
    if(idx >= n) idx = n - 1;

    double segLen = cumLen[idx + 1] - cumLen[idx];
    double localTarget = target - cumLen[idx];
    double tSplit = ParameterAtArcLength(in[idx], localTarget, segLen);

    if(tSplit <= 1e-6) {
        RotateClosedLoopBySegments(in, (int)idx, out);
        return;
    }
    if(tSplit >= 1.0 - 1e-6) {
        RotateClosedLoopBySegments(in, (int)((idx + 1) % n), out);
        return;
    }

    SBezier bef = {};
    SBezier aft = {};
    SplitBezierPreservingMeta(in[idx], tSplit, &bef, &aft);

    std::vector<SBezier> res;
    res.reserve(n + 1);
    res.push_back(aft);
    for(size_t i = idx + 1; i < n; i++) {
        res.push_back(in[i]);
    }
    for(size_t i = 0; i < idx; i++) {
        res.push_back(in[i]);
    }
    res.push_back(bef);

    *out = std::move(res);
}

//-----------------------------------------------------------------------------
// Cyclic segment shift of a closed Bezier loop by ((shift % n) + n) % n.
//-----------------------------------------------------------------------------
void RotateClosedLoopBySegments(const std::vector<SBezier> &in, int shift,
                                std::vector<SBezier> *out) {
    if(!out) return;
    int n = (int)in.size();
    if(n == 0) {
        out->clear();
        return;
    }

    int s = ((shift % n) + n) % n;
    if(s == 0) {
        if(out != &in) *out = in;
        return;
    }

    std::vector<SBezier> res;
    res.reserve((size_t)n);
    for(int i = 0; i < n; i++) {
        res.push_back(in[(size_t)((i + s) % n)]);
    }
    *out = std::move(res);
}

//-----------------------------------------------------------------------------
// Reverse the order of segments in a chain and reverse each Bezier segment.
//-----------------------------------------------------------------------------
void ReverseBezierChain(std::vector<SBezier> *chain) {
    if(!chain || chain->empty()) return;
    std::reverse(chain->begin(), chain->end());
    for(size_t i = 0; i < chain->size(); i++) {
        (*chain)[i].Reverse();
    }
}

//-----------------------------------------------------------------------------
// Elevate every column j across all chains to the maximum degree in that column
// (clamped to [1, 3]).
//-----------------------------------------------------------------------------
void ElevateColumnDegrees(std::vector<std::vector<SBezier>> *chains) {
    if(!chains || chains->empty()) return;

    size_t numCols = (*chains)[0].size();
    for(size_t k = 1; k < chains->size(); k++) {
        numCols = min(numCols, (*chains)[k].size());
    }

    for(size_t j = 0; j < numCols; j++) {
        int maxDeg = 1;
        for(size_t k = 0; k < chains->size(); k++) {
            int d = (*chains)[k][j].deg;
            if(d > maxDeg) maxDeg = d;
        }
        if(maxDeg < 1) maxDeg = 1;
        if(maxDeg > 3) maxDeg = 3;

        for(size_t k = 0; k < chains->size(); k++) {
            if((*chains)[k][j].deg < maxDeg) {
                (*chains)[k][j] = ElevateDegreeTo((*chains)[k][j], maxDeg);
            }
        }
    }
}

//-----------------------------------------------------------------------------
// Make a set of Bezier chains compatible (identical segment counts and matching
// per-column degrees). Preserves exact segment boundaries when all chains
// already have the same segment count; otherwise subdivides at the merged union
// of normalized arc-length breakpoints.
//-----------------------------------------------------------------------------
void MakeChainsCompatible(std::vector<std::vector<SBezier>> *chains, bool closedLoop) {
    (void)closedLoop;
    if(!chains || chains->empty()) return;

    size_t firstCount = (*chains)[0].size();
    bool allSame = (firstCount > 0);
    for(size_t k = 1; k < chains->size(); k++) {
        if((*chains)[k].size() != firstCount) {
            allSame = false;
            break;
        }
    }
    if(allSame) {
        ElevateColumnDegrees(chains);
        return;
    }

    static const double MERGE_TOL = 1e-4;
    static const double SPLIT_T_EPS = 1e-5;

    size_t numChains = chains->size();
    std::vector<std::vector<double>> allCumLen(numChains);
    std::vector<double> allTotalLen(numChains, 0.0);
    std::vector<double> rawBreaks;

    for(size_t k = 0; k < numChains; k++) {
        const std::vector<SBezier> &ch = (*chains)[k];
        if(ch.empty()) continue;
        double total = ComputeLoopArcLength(ch, &allCumLen[k]);
        allTotalLen[k] = total;
        if(total <= 1e-15) continue;

        for(size_t i = 1; i < ch.size(); i++) {
            double s = allCumLen[k][i] / total;
            if(s > MERGE_TOL && s < 1.0 - MERGE_TOL) {
                rawBreaks.push_back(s);
            }
        }
    }

    std::sort(rawBreaks.begin(), rawBreaks.end());

    std::vector<double> mergedBreaks;
    for(size_t i = 0; i < rawBreaks.size(); i++) {
        double b = rawBreaks[i];
        if(b <= MERGE_TOL || b >= 1.0 - MERGE_TOL) continue;
        if(mergedBreaks.empty() || (b - mergedBreaks.back()) >= MERGE_TOL) {
            mergedBreaks.push_back(b);
        }
    }

    for(size_t k = 0; k < numChains; k++) {
        const std::vector<SBezier> &orig = (*chains)[k];
        double total = allTotalLen[k];
        const std::vector<double> &cumLen = allCumLen[k];
        if(orig.empty() || total <= 1e-15 || mergedBreaks.empty()) {
            continue;
        }

        // Match each existing interior boundary of this chain to at most one
        // merged breakpoint within MERGE_TOL (1-to-1 closest match) so we do
        // not introduce tiny slivers adjacent to an existing corner.
        std::vector<bool> breakMatched(mergedBreaks.size(), false);
        for(size_t j = 1; j < orig.size(); j++) {
            double cj = cumLen[j] / total;
            size_t bestM = mergedBreaks.size();
            double bestDist = MERGE_TOL + 1e-12;
            for(size_t m = 0; m < mergedBreaks.size(); m++) {
                if(breakMatched[m]) continue;
                double d = std::fabs(mergedBreaks[m] - cj);
                if(d < bestDist) {
                    bestDist = d;
                    bestM = m;
                }
            }
            if(bestM < mergedBreaks.size()) {
                breakMatched[bestM] = true;
            }
        }

        // Assign every unmatched merged breakpoint to its containing segment.
        std::vector<std::vector<double>> splitsPerSeg(orig.size());
        for(size_t m = 0; m < mergedBreaks.size(); m++) {
            if(breakMatched[m]) continue;
            double target = mergedBreaks[m] * total;
            std::vector<double>::const_iterator it =
                std::upper_bound(cumLen.begin(), cumLen.end(), target);
            size_t segIdx = (it == cumLen.begin()) ? 0 : (size_t)(it - cumLen.begin()) - 1;
            if(segIdx >= orig.size()) segIdx = orig.size() - 1;
            splitsPerSeg[segIdx].push_back(target);
        }

        std::vector<SBezier> subdivided;
        subdivided.reserve(mergedBreaks.size() + 1);

        for(size_t i = 0; i < orig.size(); i++) {
            const std::vector<double> &segTargets = splitsPerSeg[i];
            if(segTargets.empty()) {
                subdivided.push_back(orig[i]);
                continue;
            }

            SBezier rem = orig[i];
            double remStart = cumLen[i];
            double remLen = cumLen[i + 1] - cumLen[i];

            for(size_t sIdx = 0; sIdx < segTargets.size(); sIdx++) {
                double targetArc = segTargets[sIdx];
                double localTarget = targetArc - remStart;
                if(remLen <= 1e-15) continue;

                double tSplit = ParameterAtArcLength(rem, localTarget, remLen);
                if(tSplit > SPLIT_T_EPS && tSplit < 1.0 - SPLIT_T_EPS) {
                    SBezier bef = {};
                    SBezier aft = {};
                    SplitBezierPreservingMeta(rem, tSplit, &bef, &aft);
                    subdivided.push_back(bef);
                    rem = aft;
                    remStart = targetArc;
                    remLen = ComputeBezierArcLength(rem, 0.0, 1.0);
                }
            }
            subdivided.push_back(rem);
        }

        (*chains)[k] = std::move(subdivided);
    }

    // Guard against any edge rounding or micro-segment discrepancy so that
    // every non-empty chain has the exact same segment count M.
    size_t targetCount = mergedBreaks.size() + 1;
    for(size_t k = 0; k < numChains; k++) {
        if((*chains)[k].size() > targetCount) {
            targetCount = (*chains)[k].size();
        }
    }

    for(size_t k = 0; k < numChains; k++) {
        std::vector<SBezier> &ch = (*chains)[k];
        if(ch.empty()) continue;
        while(ch.size() < targetCount) {
            size_t bestIdx = 0;
            double bestLen = -1.0;
            for(size_t i = 0; i < ch.size(); i++) {
                double l = ComputeBezierArcLength(ch[i], 0.0, 1.0);
                if(l > bestLen) {
                    bestLen = l;
                    bestIdx = i;
                }
            }

            SBezier bef = {};
            SBezier aft = {};
            SplitBezierPreservingMeta(ch[bestIdx], 0.5, &bef, &aft);
            ch[bestIdx] = bef;
            ch.insert(ch.begin() + (std::ptrdiff_t)(bestIdx + 1), aft);
        }
    }

    ElevateColumnDegrees(chains);
}

//-----------------------------------------------------------------------------
// Build an affine planar SSurface spanning all given coplanar points (with
// 5% + 1e-3 padding) and oriented so NormalAt(0.5, 0.5) aligns with outwardNormal.
//-----------------------------------------------------------------------------
SSurface MakeAffinePlanarSurface(const std::vector<Vector> &pts, Vector outwardNormal) {
    Vector n = (outwardNormal.MagSquared() > 1e-24)
        ? outwardNormal.WithMagnitude(1.0)
        : Vector::From(0.0, 0.0, 1.0);

    // SSurface::FromPlane(pt, u, v) sets ctrl[0][1] = pt + u, ctrl[1][0] = pt + v,
    // so tu = v, tv = u, and NormalAt = tu x tv = v x u.
    // With u = n x v, v x u = v x (n x v) = +n.
    Vector vDir = n.Normal(0).WithMagnitude(1.0);
    Vector uDir = n.Cross(vDir).WithMagnitude(1.0);

    if(pts.empty()) {
        SSurface s = SSurface::FromPlane({0.0, 0.0, 0.0}, uDir, vDir);
        if(s.NormalAt(0.5, 0.5).Dot(n) < 0.0) {
            s = SSurface::FromPlane(uDir, uDir.Negated(), vDir);
        }
        return s;
    }

    Vector ref = {0.0, 0.0, 0.0};
    for(size_t i = 0; i < pts.size(); i++) {
        ref = ref.Plus(pts[i]);
    }
    ref = ref.ScaledBy(1.0 / (double)pts.size());

    double uMin = VERY_POSITIVE;
    double uMax = VERY_NEGATIVE;
    double vMin = VERY_POSITIVE;
    double vMax = VERY_NEGATIVE;

    for(size_t i = 0; i < pts.size(); i++) {
        Vector d = pts[i].Minus(ref);
        double pu = d.Dot(uDir);
        double pv = d.Dot(vDir);
        if(pu < uMin) uMin = pu;
        if(pu > uMax) uMax = pu;
        if(pv < vMin) vMin = pv;
        if(pv > vMax) vMax = pv;
    }

    double padU = 0.05 * (uMax - uMin) + 1e-3;
    double padV = 0.05 * (vMax - vMin) + 1e-3;
    uMin -= padU;
    uMax += padU;
    vMin -= padV;
    vMax += padV;

    Vector orig = ref.Plus(uDir.ScaledBy(uMin)).Plus(vDir.ScaledBy(vMin));
    Vector uVec = uDir.ScaledBy(uMax - uMin);
    Vector vVec = vDir.ScaledBy(vMax - vMin);

    SSurface s = SSurface::FromPlane(orig, uVec, vVec);
    if(s.NormalAt(0.5, 0.5).Dot(n) < 0.0) {
        s = SSurface::FromPlane(orig.Plus(uVec), uVec.Negated(), vVec);
    }
    return s;
}

} // namespace Loft
} // namespace SolveSpace
