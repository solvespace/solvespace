//-----------------------------------------------------------------------------
// Guide rail curve chaining and exact homogeneous Gordon/Coons surface
// lofting for SolveSpace SShell (single-rail and multi-rail guided lofts).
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

static const double CHAIN_ENDPOINT_TOL = 1e-3;
static const double PIERCE_TOL         = 1e-2;
static const double VERTEX_SNAP_TOL    = 1e-4;
static const double RAIL_MIN_SEP       = 1e-4;
static const double BOUNDARY_SNAP_EPS  = 1e-5;
static const double SPLIT_T_EPS        = 1e-5;
static const double WRAP_ONE_EPS       = 1e-12;
static const double MONOTONIC_EPS      = 1e-5;
static const double DEGEN_ARC_EPS      = 1e-9;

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

inline double WrapUnit01(double s) {
    s = std::fmod(s, 1.0);
    if(s < 0.0) s += 1.0;
    if(s >= 1.0 || (1.0 - s) < WRAP_ONE_EPS) s = 0.0;
    return s;
}

inline double CyclicDist01(double a, double b) {
    double d = std::fabs(a - b);
    if(d > 0.5) d = 1.0 - d;
    return d;
}

//-----------------------------------------------------------------------------
// Standardize rational weights of a Bezier curve so w[0] == 1 and w[deg] == 1
// via projective reparameterization w_i' = (w_i / w_0) * (w_0 / w_d)^(i / d).
// Preserves the exact 3D curve locus.
//-----------------------------------------------------------------------------
void NormalizeRationalWeights(SBezier *sb) {
    if(!sb || sb->deg <= 0) return;
    int d = sb->deg;
    double w0 = sb->weight[0];
    double wd = sb->weight[d];
    if(w0 <= 1e-12 || wd <= 1e-12) {
        for(int i = 0; i <= d; i++) {
            sb->weight[i] = 1.0;
        }
        return;
    }
    if(std::fabs(w0 - 1.0) <= 1e-14 && std::fabs(wd - 1.0) <= 1e-14) {
        sb->weight[0] = 1.0;
        sb->weight[d] = 1.0;
        return;
    }
    double ratio = w0 / wd;
    for(int i = 0; i <= d; i++) {
        double scale = (1.0 / w0) * std::pow(ratio, (double)i / (double)d);
        sb->weight[i] *= scale;
    }
    sb->weight[0] = 1.0;
    sb->weight[d] = 1.0;
}

//-----------------------------------------------------------------------------
// Closest point projection onto a single SBezier and onto a closed loop.
//-----------------------------------------------------------------------------
struct LoopProjection {
    double s;       // Normalized arc-length parameter in [0, 1)
    double dist;    // Minimum Euclidean distance to loop
    size_t segIdx;  // Closest segment index
    double t;       // Local Bezier parameter in [0, 1]
    Vector pt;      // Closest point on loop
};

void ProjectPointOntoSegment(const SBezier &sb, Vector pt,
                             double *bestTOut, double *bestDistSqOut) {
    if(sb.deg <= 0) {
        *bestTOut      = 0.0;
        *bestDistSqOut = sb.ctrl[0].Minus(pt).MagSquared();
        return;
    }

    if(sb.deg == 1 && !sb.IsRational()) {
        Vector a  = sb.ctrl[0];
        Vector b  = sb.ctrl[1];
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
    Vector bestVertPt   = Vector::From(0.0, 0.0, 0.0);

    for(size_t i = 0; i < segs.size(); i++) {
        Vector ps = segs[i].Start();
        double dStart = ps.Minus(pt).Magnitude();
        if(dStart < bestVertDist) {
            bestVertDist = dStart;
            bestVertArc  = cumLen[i];
            bestVertSeg  = i;
            bestVertT    = 0.0;
            bestVertPt   = ps;
        }
        Vector pf = segs[i].Finish();
        double dFin = pf.Minus(pt).Magnitude();
        if(dFin < bestVertDist) {
            bestVertDist = dFin;
            bestVertArc  = cumLen[i + 1];
            bestVertSeg  = i;
            bestVertT    = 1.0;
            bestVertPt   = pf;
        }
    }

    if(bestVertDist <= VERTEX_SNAP_TOL) {
        out->s      = WrapUnit01(bestVertArc / totalLen);
        out->dist   = bestVertDist;
        out->segIdx = bestVertSeg;
        out->t      = bestVertT;
        out->pt     = bestVertPt;
        return;
    }

    // Phase 2: project onto every segment and select global minimum.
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
    out->pt     = segs[bestSeg].PointAt(bestT);
}

//-----------------------------------------------------------------------------
// Rail-to-profile pierce detection: combines exact rail endpoints, bisection
// of station-plane crossings, and dense sampling + golden-section refinement
// for grazing/in-plane rails.
//-----------------------------------------------------------------------------
struct PierceCandidate {
    double vRail;
    double uLoop;
    double dist;
    Vector railPt;
    Vector loopPt;
};

struct PierceDistCompare {
    bool operator()(const PierceCandidate &a, const PierceCandidate &b) const {
        return a.dist < b.dist;
    }
};

void AddOrMergeCandidate(const PierceCandidate &cand,
                         std::vector<PierceCandidate> *list) {
    for(size_t i = 0; i < list->size(); i++) {
        if(std::fabs((*list)[i].vRail - cand.vRail) < 1e-4) {
            if(cand.dist < (*list)[i].dist) {
                (*list)[i] = cand;
            }
            return;
        }
    }
    list->push_back(cand);
}

void EvaluateRailCandidate(const std::vector<SBezier> &rail,
                           const std::vector<double> &railCumLen,
                           double railTotalLen,
                           size_t segIdx, double t,
                           const std::vector<SBezier> &loop,
                           const std::vector<double> &loopCumLen,
                           double loopTotalLen,
                           PierceCandidate *outCand) {
    Vector pt = rail[segIdx].PointAt(t);
    LoopProjection proj = {};
    ProjectPointOntoClosedLoop(pt, loop, loopCumLen, loopTotalLen, &proj);

    double railArc = railCumLen[segIdx] + ComputeBezierArcLength(rail[segIdx], 0.0, t);
    double vRail   = (railTotalLen > 1e-15) ? (railArc / railTotalLen) : 0.0;
    if(vRail < 0.0) vRail = 0.0;
    if(vRail > 1.0) vRail = 1.0;

    outCand->vRail  = vRail;
    outCand->uLoop  = proj.s;
    outCand->dist   = proj.dist;
    outCand->railPt = pt;
    outCand->loopPt = proj.pt;
}

void FindRailProfilePierceCandidates(const std::vector<SBezier> &rail,
                                     const std::vector<double> &railCumLen,
                                     double railTotalLen,
                                     const std::vector<SBezier> &loop,
                                     const std::vector<double> &loopCumLen,
                                     double loopTotalLen,
                                     Vector planePt, Vector planeN,
                                     std::vector<PierceCandidate> *validCands,
                                     PierceCandidate *bestOverall) {
    validCands->clear();
    bestOverall->vRail  = 0.0;
    bestOverall->uLoop  = 0.0;
    bestOverall->dist   = std::numeric_limits<double>::max();
    bestOverall->railPt = rail.empty() ? Vector::From(0.0, 0.0, 0.0) : rail[0].Start();
    bestOverall->loopPt = loop.empty() ? Vector::From(0.0, 0.0, 0.0) : loop[0].Start();

    Vector n = (planeN.MagSquared() > 1e-24)
        ? planeN.WithMagnitude(1.0)
        : Vector::From(0.0, 0.0, 1.0);

    static const int SAMPLES_PER_SEG = 32;
    static const double INV_PHI      = 0.6180339887498948482;

    std::vector<std::pair<size_t, double>> paramCands;

    for(size_t segIdx = 0; segIdx < rail.size(); segIdx++) {
        const SBezier &sb = rail[segIdx];
        paramCands.push_back(std::make_pair(segIdx, 0.0));
        paramCands.push_back(std::make_pair(segIdx, 1.0));

        double signedDist[SAMPLES_PER_SEG + 1];
        for(int i = 0; i <= SAMPLES_PER_SEG; i++) {
            double ti = (double)i / (double)SAMPLES_PER_SEG;
            signedDist[i] = sb.PointAt(ti).Minus(planePt).Dot(n);
        }

        // Bisect every plane-crossing sign change.
        for(int i = 0; i < SAMPLES_PER_SEG; i++) {
            double fa = signedDist[i];
            double fb = signedDist[i + 1];
            double ta = (double)i / (double)SAMPLES_PER_SEG;
            double tb = (double)(i + 1) / (double)SAMPLES_PER_SEG;

            if(std::fabs(fa) <= 1e-12) {
                paramCands.push_back(std::make_pair(segIdx, ta));
            }
            if(std::fabs(fb) <= 1e-12) {
                paramCands.push_back(std::make_pair(segIdx, tb));
            }
            if((fa < 0.0 && fb > 0.0) || (fa > 0.0 && fb < 0.0)) {
                double lo = ta, hi = tb;
                double flo = fa;
                for(int iter = 0; iter < 50; iter++) {
                    double mid = 0.5 * (lo + hi);
                    double fm = sb.PointAt(mid).Minus(planePt).Dot(n);
                    if(std::fabs(fm) <= 1e-13 || (hi - lo) <= 1e-13) {
                        lo = hi = mid;
                        break;
                    }
                    if((flo < 0.0 && fm < 0.0) || (flo > 0.0 && fm > 0.0)) {
                        lo  = mid;
                        flo = fm;
                    } else {
                        hi = mid;
                    }
                }
                paramCands.push_back(std::make_pair(segIdx, 0.5 * (lo + hi)));
            }
        }

        // Also refine local minima of |signedDist| near the plane (tangent touch).
        for(int i = 1; i < SAMPLES_PER_SEG; i++) {
            double a0 = std::fabs(signedDist[i - 1]);
            double a1 = std::fabs(signedDist[i]);
            double a2 = std::fabs(signedDist[i + 1]);
            if(a1 <= a0 && a1 <= a2 && a1 < 0.1) {
                double lo = (double)(i - 1) / (double)SAMPLES_PER_SEG;
                double hi = (double)(i + 1) / (double)SAMPLES_PER_SEG;
                double c  = hi - INV_PHI * (hi - lo);
                double d  = lo + INV_PHI * (hi - lo);
                double fc = std::fabs(sb.PointAt(c).Minus(planePt).Dot(n));
                double fd = std::fabs(sb.PointAt(d).Minus(planePt).Dot(n));
                for(int iter = 0; iter < 40; iter++) {
                    if(fc < fd) {
                        hi = d; d = c; fd = fc;
                        c  = hi - INV_PHI * (hi - lo);
                        fc = std::fabs(sb.PointAt(c).Minus(planePt).Dot(n));
                    } else {
                        lo = c; c = d; fc = fd;
                        d  = lo + INV_PHI * (hi - lo);
                        fd = std::fabs(sb.PointAt(d).Minus(planePt).Dot(n));
                    }
                    if(hi - lo <= 1e-12) break;
                }
                paramCands.push_back(std::make_pair(segIdx, 0.5 * (lo + hi)));
            }
        }
    }

    // Evaluate all plane-crossing & endpoint candidates against the loop.
    for(size_t i = 0; i < paramCands.size(); i++) {
        PierceCandidate cand = {};
        EvaluateRailCandidate(rail, railCumLen, railTotalLen,
                              paramCands[i].first, paramCands[i].second,
                              loop, loopCumLen, loopTotalLen, &cand);
        if(cand.dist < bestOverall->dist) {
            *bestOverall = cand;
        }
        if(cand.dist <= PIERCE_TOL) {
            AddOrMergeCandidate(cand, validCands);
        }
    }

    // Fallback dense distance minimization if no tight pierce was found yet
    // (covers coplanar rails or rails that graze the profile slightly off-plane).
    if(bestOverall->dist > 1e-4) {
        for(size_t segIdx = 0; segIdx < rail.size(); segIdx++) {
            double distSamples[SAMPLES_PER_SEG + 1];
            for(int i = 0; i <= SAMPLES_PER_SEG; i++) {
                double ti = (double)i / (double)SAMPLES_PER_SEG;
                PierceCandidate cand = {};
                EvaluateRailCandidate(rail, railCumLen, railTotalLen,
                                      segIdx, ti, loop, loopCumLen, loopTotalLen, &cand);
                distSamples[i] = cand.dist;
                if(cand.dist < bestOverall->dist) {
                    *bestOverall = cand;
                }
                if(cand.dist <= PIERCE_TOL) {
                    AddOrMergeCandidate(cand, validCands);
                }
            }

            for(int i = 0; i <= SAMPLES_PER_SEG; i++) {
                if(i > 0 && distSamples[i] > distSamples[i - 1]) continue;
                if(i < SAMPLES_PER_SEG && distSamples[i] > distSamples[i + 1]) continue;

                double lo = (i > 0) ? (double)(i - 1) / (double)SAMPLES_PER_SEG : 0.0;
                double hi = (i < SAMPLES_PER_SEG) ? (double)(i + 1) / (double)SAMPLES_PER_SEG : 1.0;

                double c = hi - INV_PHI * (hi - lo);
                double d = lo + INV_PHI * (hi - lo);
                PierceCandidate cc = {}, cd = {};
                EvaluateRailCandidate(rail, railCumLen, railTotalLen, segIdx, c,
                                      loop, loopCumLen, loopTotalLen, &cc);
                EvaluateRailCandidate(rail, railCumLen, railTotalLen, segIdx, d,
                                      loop, loopCumLen, loopTotalLen, &cd);

                for(int iter = 0; iter < 36; iter++) {
                    if(cc.dist < cd.dist) {
                        hi = d; d = c; cd = cc;
                        c  = hi - INV_PHI * (hi - lo);
                        EvaluateRailCandidate(rail, railCumLen, railTotalLen, segIdx, c,
                                              loop, loopCumLen, loopTotalLen, &cc);
                    } else {
                        lo = c; c = d; cc = cd;
                        d  = lo + INV_PHI * (hi - lo);
                        EvaluateRailCandidate(rail, railCumLen, railTotalLen, segIdx, d,
                                              loop, loopCumLen, loopTotalLen, &cd);
                    }
                    if(hi - lo <= 1e-11) break;
                }

                PierceCandidate cm = {};
                EvaluateRailCandidate(rail, railCumLen, railTotalLen, segIdx, 0.5 * (lo + hi),
                                      loop, loopCumLen, loopTotalLen, &cm);
                if(cc.dist < cm.dist) cm = cc;
                if(cd.dist < cm.dist) cm = cd;

                if(cm.dist < bestOverall->dist) {
                    *bestOverall = cm;
                }
                if(cm.dist <= PIERCE_TOL) {
                    AddOrMergeCandidate(cm, validCands);
                }
            }
        }
    }

    std::sort(validCands->begin(), validCands->end(), PierceDistCompare());
}

//-----------------------------------------------------------------------------
// Select a strictly monotonic pierce sequence (either strictly increasing or
// strictly decreasing in vRail) minimizing total pierce error across stations.
//-----------------------------------------------------------------------------
bool SelectMonotonicPierceSequence(const std::vector<std::vector<PierceCandidate>> &cands,
                                   bool wantIncreasing,
                                   std::vector<PierceCandidate> *outSeq,
                                   double *outTotalCost) {
    size_t K = cands.size();
    if(K == 0) return false;
    for(size_t k = 0; k < K; k++) {
        if(cands[k].empty()) return false;
    }

    const double INF = std::numeric_limits<double>::max() * 0.25;
    std::vector<std::vector<double>> dp(K);
    std::vector<std::vector<int>> parent(K);

    dp[0].resize(cands[0].size());
    parent[0].assign(cands[0].size(), -1);
    for(size_t j = 0; j < cands[0].size(); j++) {
        dp[0][j] = cands[0][j].dist;
    }

    for(size_t k = 1; k < K; k++) {
        dp[k].assign(cands[k].size(), INF);
        parent[k].assign(cands[k].size(), -1);
        for(size_t j = 0; j < cands[k].size(); j++) {
            double vj = cands[k][j].vRail;
            for(size_t i = 0; i < cands[k - 1].size(); i++) {
                if(dp[k - 1][i] >= INF * 0.5) continue;
                double vi = cands[k - 1][i].vRail;
                bool ok = wantIncreasing
                    ? (vj > vi + MONOTONIC_EPS)
                    : (vj < vi - MONOTONIC_EPS);
                if(!ok) continue;
                double cost = dp[k - 1][i] + cands[k][j].dist;
                if(cost < dp[k][j]) {
                    dp[k][j]     = cost;
                    parent[k][j] = (int)i;
                }
            }
        }
    }

    int bestLast = -1;
    double bestCost = INF * 0.5;
    for(size_t j = 0; j < cands[K - 1].size(); j++) {
        if(dp[K - 1][j] < bestCost) {
            bestCost = dp[K - 1][j];
            bestLast = (int)j;
        }
    }
    if(bestLast < 0) return false;

    outSeq->resize(K);
    int cur = bestLast;
    for(size_t k = K; k-- > 0;) {
        (*outSeq)[k] = cands[k][(size_t)cur];
        cur = parent[k][(size_t)cur];
    }
    *outTotalCost = bestCost;
    return true;
}

//-----------------------------------------------------------------------------
// Extract an open sub-chain from `chain` between normalized arc lengths v0 < v1,
// snapping exact start/end vertices to `exactStartPt` and `exactEndPt`.
//-----------------------------------------------------------------------------
bool ExtractOpenSubChain(const std::vector<SBezier> &chain,
                         const std::vector<double> &cumLen,
                         double totalLen,
                         double v0, double v1,
                         Vector exactStartPt, Vector exactEndPt,
                         std::vector<SBezier> *outSub) {
    outSub->clear();
    size_t N = chain.size();
    if(N == 0 || cumLen.size() != N + 1 || totalLen <= 1e-15 || v1 <= v0) {
        return false;
    }

    if(v0 < 0.0) v0 = 0.0;
    if(v1 > 1.0) v1 = 1.0;

    size_t seg0 = 0;
    double t0   = 0.0;
    if(v0 > 1e-9) {
        double arc0 = v0 * totalLen;
        std::vector<double>::const_iterator it0 =
            std::upper_bound(cumLen.begin(), cumLen.end(), arc0);
        seg0 = (it0 == cumLen.begin()) ? 0 : (size_t)(it0 - cumLen.begin()) - 1;
        if(seg0 >= N) seg0 = N - 1;
        double segLen0 = cumLen[seg0 + 1] - cumLen[seg0];
        t0 = ParameterAtArcLength(chain[seg0], arc0 - cumLen[seg0], segLen0);
        if(t0 < SPLIT_T_EPS) {
            t0 = 0.0;
        } else if(t0 > 1.0 - SPLIT_T_EPS && seg0 + 1 < N) {
            seg0++;
            t0 = 0.0;
        }
    }

    size_t seg1 = N - 1;
    double t1   = 1.0;
    if(v1 < 1.0 - 1e-9) {
        double arc1 = v1 * totalLen;
        std::vector<double>::const_iterator it1 =
            std::upper_bound(cumLen.begin(), cumLen.end(), arc1);
        seg1 = (it1 == cumLen.begin()) ? 0 : (size_t)(it1 - cumLen.begin()) - 1;
        if(seg1 >= N) seg1 = N - 1;
        double segLen1 = cumLen[seg1 + 1] - cumLen[seg1];
        t1 = ParameterAtArcLength(chain[seg1], arc1 - cumLen[seg1], segLen1);
        if(t1 > 1.0 - SPLIT_T_EPS) {
            t1 = 1.0;
        } else if(t1 < SPLIT_T_EPS && seg1 > 0) {
            seg1--;
            t1 = 1.0;
        }
    }

    if(seg0 > seg1) {
        SBezier fallback = SBezier::From(exactStartPt, exactEndPt);
        outSub->push_back(fallback);
        return true;
    }

    if(seg0 == seg1) {
        if(t1 <= t0 + 1e-7) {
            SBezier fallback = SBezier::From(exactStartPt, exactEndPt);
            outSub->push_back(fallback);
            return true;
        }
        SBezier cur = chain[seg0];
        double remT1 = t1;
        if(t0 > 0.0) {
            SBezier bef = {}, aft = {};
            SplitBezierPreservingMeta(cur, t0, &bef, &aft);
            cur   = aft;
            remT1 = (t1 - t0) / (1.0 - t0);
        }
        if(remT1 < 1.0) {
            SBezier bef = {}, aft = {};
            SplitBezierPreservingMeta(cur, remT1, &bef, &aft);
            cur = bef;
        }
        outSub->push_back(cur);
    } else {
        // First segment piece.
        if(t0 <= 0.0) {
            outSub->push_back(chain[seg0]);
        } else if(t0 < 1.0 - 1e-6) {
            SBezier bef = {}, aft = {};
            SplitBezierPreservingMeta(chain[seg0], t0, &bef, &aft);
            outSub->push_back(aft);
        }

        // Complete interior segments.
        for(size_t i = seg0 + 1; i < seg1; i++) {
            outSub->push_back(chain[i]);
        }

        // Last segment piece.
        if(t1 >= 1.0) {
            outSub->push_back(chain[seg1]);
        } else if(t1 > 1e-6) {
            SBezier bef = {}, aft = {};
            SplitBezierPreservingMeta(chain[seg1], t1, &bef, &aft);
            outSub->push_back(bef);
        }
    }

    if(outSub->empty()) {
        SBezier fallback = SBezier::From(exactStartPt, exactEndPt);
        outSub->push_back(fallback);
    }

    for(size_t i = 0; i < outSub->size(); i++) {
        NormalizeRationalWeights(&(*outSub)[i]);
    }
    outSub->front().ctrl[0] = exactStartPt;
    outSub->back().ctrl[outSub->back().deg] = exactEndPt;
    for(size_t i = 1; i < outSub->size(); i++) {
        (*outSub)[i].ctrl[0] = (*outSub)[i - 1].Finish();
    }
    return true;
}

//-----------------------------------------------------------------------------
// Split a rotated closed loop `rot` at strictly increasing normalized cuts in
// (0, 1) (size M - 1) into M non-empty open sub-chains.
//-----------------------------------------------------------------------------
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
                    spanIdx++;
                    if(spanIdx >= M) return false;
                    continue;
                }
                tSplit = SPLIT_T_EPS;
            } else if(tSplit >= 1.0 - SPLIT_T_EPS) {
                bool hasMoreCutsHere = (ci + 1 < interiorCuts[i].size());
                bool hasNextSegSameSpan = (i + 1 < N) && !cutBeforeSeg[i + 1];
                if(!hasMoreCutsHere && hasNextSegSameSpan) {
                    (*outSpans)[spanIdx].push_back(rem);
                    spanIdx++;
                    if(spanIdx >= M) return false;
                    remConsumed = true;
                    break;
                }
                tSplit = 1.0 - SPLIT_T_EPS;
            }

            SBezier bef = {}, aft = {};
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

    if(spanIdx + 1 != M) return false;
    for(size_t m = 0; m < M; m++) {
        if((*outSpans)[m].empty()) return false;
    }
    return true;
}

struct RailOrderCompare {
    const std::vector<std::vector<double>> *uLoop;
    bool operator()(size_t a, size_t b) const {
        return (*uLoop)[a][0] < (*uLoop)[b][0];
    }
};

//-----------------------------------------------------------------------------
// Build an exact homogeneous 4D bilinearly-blended Coons patch from four
// boundary curves:
//   C0(u) at v=0 (u in [0,1]), C1(u) at v=1 (u in [0,1]),
//   D0(v) at u=0 (v in [0,1]), D1(v) at u=1 (v in [0,1]).
// Captures the standardized left seam D0 into *outLeftSeam BEFORE any affine
// planar reparameterization.
//-----------------------------------------------------------------------------
SSurface BuildCoonsPatch(const SBezier &c0In, const SBezier &c1In,
                         const SBezier &d0In, const SBezier &d1In,
                         RgbaColor color,
                         SBezier *outLeftSeam,
                         bool *outIsPlanar) {
    int p = std::max(c0In.deg, c1In.deg);
    if(p < 1) p = 1;
    if(p > 3) p = 3;

    int q = std::max(d0In.deg, d1In.deg);
    if(q < 1) q = 1;
    if(q > 3) q = 3;

    SBezier c0 = ElevateDegreeTo(c0In, p);
    SBezier c1 = ElevateDegreeTo(c1In, p);
    SBezier d0 = ElevateDegreeTo(d0In, q);
    SBezier d1 = ElevateDegreeTo(d1In, q);

    NormalizeRationalWeights(&c0);
    NormalizeRationalWeights(&c1);
    NormalizeRationalWeights(&d0);
    NormalizeRationalWeights(&d1);

    // Enforce exact corner agreement.
    Vector c00 = c0.ctrl[0];
    Vector cp0 = c0.ctrl[p];
    Vector c0q = c1.ctrl[0];
    Vector cpq = c1.ctrl[p];

    d0.ctrl[0] = c00;
    d1.ctrl[0] = cp0;
    d0.ctrl[q] = c0q;
    d1.ctrl[q] = cpq;

    if(outLeftSeam) {
        *outLeftSeam = d0;
    }

    Vector4 C0w[4], C1w[4], D0w[4], D1w[4];
    for(int i = 0; i <= p; i++) {
        C0w[i] = Vector4::From(c0.weight[i], c0.ctrl[i]);
        C1w[i] = Vector4::From(c1.weight[i], c1.ctrl[i]);
    }
    for(int j = 0; j <= q; j++) {
        D0w[j] = Vector4::From(d0.weight[j], d0.ctrl[j]);
        D1w[j] = Vector4::From(d1.weight[j], d1.ctrl[j]);
    }

    Vector4 P00 = C0w[0];
    Vector4 Pp0 = C0w[p];
    Vector4 P0q = C1w[0];
    Vector4 Ppq = C1w[p];

    SSurface ss = {};
    ss.degm  = p;
    ss.degn  = q;
    ss.color = color;

    for(int i = 0; i <= p; i++) {
        double u = (double)i / (double)p;
        for(int j = 0; j <= q; j++) {
            double v = (double)j / (double)q;

            // Exact boundary copy avoids any 1-ULP drift on shared trims.
            if(j == 0) {
                ss.ctrl[i][0]   = c0.ctrl[i];
                ss.weight[i][0] = c0.weight[i];
                continue;
            }
            if(j == q) {
                ss.ctrl[i][q]   = c1.ctrl[i];
                ss.weight[i][q] = c1.weight[i];
                continue;
            }
            if(i == 0) {
                ss.ctrl[0][j]   = d0.ctrl[j];
                ss.weight[0][j] = d0.weight[j];
                continue;
            }
            if(i == p) {
                ss.ctrl[p][j]   = d1.ctrl[j];
                ss.weight[p][j] = d1.weight[j];
                continue;
            }

            Vector4 bilinear = P00.ScaledBy((1.0 - u) * (1.0 - v))
                                 .Plus(Pp0.ScaledBy(u * (1.0 - v)))
                                 .Plus(P0q.ScaledBy((1.0 - u) * v))
                                 .Plus(Ppq.ScaledBy(u * v));
            Vector4 Sij = C0w[i].ScaledBy(1.0 - v)
                            .Plus(C1w[i].ScaledBy(v))
                            .Plus(D0w[j].ScaledBy(1.0 - u))
                            .Plus(D1w[j].ScaledBy(u))
                            .Minus(bilinear);

            if(Sij.w >= 0.1) {
                ss.weight[i][j] = Sij.w;
                ss.ctrl[i][j]   = Vector::From(Sij.x / Sij.w,
                                               Sij.y / Sij.w,
                                               Sij.z / Sij.w);
            } else {
                // Defensive interior weight clamp with 3D bilinear Coons fallback.
                Vector b3 = c00.ScaledBy((1.0 - u) * (1.0 - v))
                              .Plus(cp0.ScaledBy(u * (1.0 - v)))
                              .Plus(c0q.ScaledBy((1.0 - u) * v))
                              .Plus(cpq.ScaledBy(u * v));
                Vector p3 = c0.ctrl[i].ScaledBy(1.0 - v)
                              .Plus(c1.ctrl[i].ScaledBy(v))
                              .Plus(d0.ctrl[j].ScaledBy(1.0 - u))
                              .Plus(d1.ctrl[j].ScaledBy(u))
                              .Minus(b3);
                ss.weight[i][j] = 0.1;
                ss.ctrl[i][j]   = p3;
            }
        }
    }

    if(p == 1 && q == 1 && !ss.IsPlanar() &&
       ss.DepartureFromCoplanar() < LENGTH_EPS)
    {
        Vector n = ss.NormalAt(0.5, 0.5);
        if(n.Magnitude() > LENGTH_EPS * LENGTH_EPS) {
            std::vector<Vector> pts;
            pts.push_back(ss.ctrl[0][0]);
            pts.push_back(ss.ctrl[1][0]);
            pts.push_back(ss.ctrl[0][1]);
            pts.push_back(ss.ctrl[1][1]);
            SSurface affine = MakeAffinePlanarSurface(pts, n.WithMagnitude(1.0));
            affine.color = color;
            ss = affine;
        }
    }

    if(outIsPlanar) {
        *outIsPlanar = ss.IsPlanar();
    }
    return ss;
}

//-----------------------------------------------------------------------------
// Wire a watertight grid of guided side patches (totalSegs x totalStrips) into
// `sh` with exact shared cross-sectional and longitudinal SCurves and trims,
// matching BuildSkinnedTube's exact sign convention.
//-----------------------------------------------------------------------------
void WireGuidedTubeIntoShell(SShell *sh,
                             const std::vector<std::vector<hSSurface>> &surfs,
                             const std::vector<std::vector<bool>> &patchIsPlanar,
                             const std::vector<std::vector<SBezier>> &crossLoops,
                             const std::vector<std::vector<SBezier>> &longSeams,
                             std::vector<hSCurve> *startCapCurves,
                             std::vector<hSCurve> *endCapCurves,
                             std::vector<hSSurface> *startCapAdjSurfs,
                             std::vector<hSSurface> *endCapAdjSurfs) {
    size_t totalSegs   = surfs.size();
    if(totalSegs == 0) return;
    size_t totalStrips = surfs[0].size();
    if(totalStrips == 0) return;

    startCapCurves->clear();
    endCapCurves->clear();
    startCapAdjSurfs->clear();
    endCapAdjSurfs->clear();

    // 1. Cross-sectional SCurves (st = 0..totalStrips)
    for(size_t st = 0; st <= totalStrips; st++) {
        for(size_t g = 0; g < totalSegs; g++) {
            SCurve sc = {};
            sc.isExact = true;
            sc.exact   = crossLoops[st][g];
            double maxDt = (sc.exact.deg > 1) ? 0.125 : 1.0;
            sc.exact.MakePwlInto(&sc.pts, 0.0, maxDt);

            bool hasPrev = (st > 0);
            bool hasNext = (st < totalStrips);

            hSSurface hPrev = hasPrev ? surfs[g][st - 1] : hSSurface{ 0 };
            hSSurface hNext = hasNext ? surfs[g][st]     : hSSurface{ 0 };

            sc.surfA = hPrev;
            sc.surfB = hNext;
            hSCurve hc = sh->curve.AddAndAssignId(&sc);

            if(hasPrev) {
                // Top boundary (v = 1) of previous strip: backwards = false.
                STrimBy stb = STrimBy::EntireCurve(sh, hc, /*backwards=*/false);
                sh->surface.FindById(hPrev)->trim.Add(&stb);
            } else {
                startCapCurves->push_back(hc);
                startCapAdjSurfs->push_back(hNext);
            }

            if(hasNext) {
                // Bottom boundary (v = 0) of next strip: backwards = true.
                STrimBy stb = STrimBy::EntireCurve(sh, hc, /*backwards=*/true);
                sh->surface.FindById(hNext)->trim.Add(&stb);
            } else {
                endCapCurves->push_back(hc);
                endCapAdjSurfs->push_back(hPrev);
            }
        }
    }

    // 2. Longitudinal seam SCurves along u = 0 of patch[g][st], shared with
    //    patch[gPrev][st]'s u = 1 edge.
    for(size_t st = 0; st < totalStrips; st++) {
        for(size_t g = 0; g < totalSegs; g++) {
            size_t gPrev = (g + totalSegs - 1) % totalSegs;
            const SBezier &seam = longSeams[g][st];
            if(seam.Start().Equals(seam.Finish()) && seam.deg == 1) {
                continue;
            }

            SCurve sc = {};
            sc.isExact = true;
            sc.exact   = seam;
            double maxDt = 1.0;
            if(sc.exact.deg > 1) {
                maxDt = 0.125;
            } else if(!patchIsPlanar[g][st] || !patchIsPlanar[gPrev][st]) {
                maxDt = 0.25;
            }
            sc.exact.MakePwlInto(&sc.pts, 0.0, maxDt);

            hSSurface hCurr = surfs[g][st];
            hSSurface hPrev = surfs[gPrev][st];
            sc.surfA = hCurr;
            sc.surfB = hPrev;
            hSCurve hc = sh->curve.AddAndAssignId(&sc);

            // Left edge (u = 0) of patch g: backwards = false.
            STrimBy stbA = STrimBy::EntireCurve(sh, hc, /*backwards=*/false);
            sh->surface.FindById(hCurr)->trim.Add(&stbA);
            // Right edge (u = 1) of patch gPrev: backwards = true.
            STrimBy stbB = STrimBy::EntireCurve(sh, hc, /*backwards=*/true);
            sh->surface.FindById(hPrev)->trim.Add(&stbB);
        }
    }
}

void AppendChainPreview(const std::vector<SBezier> &chain,
                        std::vector<Vector> *poly) {
    if(chain.empty() || !poly) return;
    for(size_t i = 0; i < chain.size(); i++) {
        const SBezier &sb = chain[i];
        int steps = (sb.deg <= 1) ? 1 : 16;
        int startStep = (poly->empty()) ? 0 : 1;
        for(int s = startStep; s <= steps; s++) {
            double t = (double)s / (double)steps;
            Vector pt = (s == 0) ? sb.Start()
                      : (s == steps) ? sb.Finish()
                                     : sb.PointAt(t);
            poly->push_back(pt);
        }
    }
}

} // namespace

//-----------------------------------------------------------------------------
// Convert a set of SolveSpace curve entities into a single C0-continuous
// ordered open or closed SBezier chain.
//-----------------------------------------------------------------------------
bool ChainCurveEntities(Sketch *sketch, const std::vector<hEntity> &entities,
                        std::vector<SBezier> *outChain, Vector *errorAt) {
    if(outChain) outChain->clear();
    if(errorAt)  *errorAt = Vector::From(0.0, 0.0, 0.0);

    if(!sketch || !outChain || entities.empty()) {
        return false;
    }

    std::vector<SBezier> pool;
    for(size_t i = 0; i < entities.size(); i++) {
        Entity *e = sketch->entity.FindByIdNoOops(entities[i]);
        if(e == NULL) {
            return false;
        }
        SBezierList sbl = {};
        e->GenerateBezierCurves(&sbl);
        int generated = 0;
        for(int j = 0; j < sbl.l.n; j++) {
            const SBezier &sb = sbl.l[j];
            if(sb.deg >= 1 && ComputeBezierArcLength(sb, 0.0, 1.0) > DEGEN_ARC_EPS) {
                pool.push_back(sb);
                generated++;
            }
        }
        sbl.Clear();
        if(generated == 0) {
            return false;
        }
    }

    if(pool.empty()) {
        return false;
    }
    if(pool.size() == 1) {
        *outChain = pool;
        return true;
    }

    size_t N = pool.size();

    // Compute neighbor counts for each endpoint (i, side) against other segments
    // j != i within CHAIN_ENDPOINT_TOL. Any endpoint touching >= 2 other
    // segments indicates a fork/branch and is rejected.
    bool foundStart = false;
    size_t startIdx = 0;
    int startSide   = 0;

    for(size_t i = 0; i < N; i++) {
        Vector eps[2];
        eps[0] = pool[i].Start();
        eps[1] = pool[i].Finish();

        for(int side = 0; side < 2; side++) {
            int neighbors = 0;
            for(size_t j = 0; j < N; j++) {
                if(j == i) continue;
                if(pool[j].Start().Minus(eps[side]).Magnitude() <= CHAIN_ENDPOINT_TOL) {
                    neighbors++;
                }
                if(pool[j].Finish().Minus(eps[side]).Magnitude() <= CHAIN_ENDPOINT_TOL) {
                    neighbors++;
                }
            }
            if(neighbors >= 2) {
                if(errorAt) *errorAt = eps[side];
                return false;
            }
            if(neighbors == 0 && !foundStart) {
                foundStart = true;
                startIdx   = i;
                startSide  = side;
            }
        }
    }

    std::vector<bool> used(N, false);
    std::vector<SBezier> chain;
    chain.reserve(N);

    SBezier first = pool[startIdx];
    if(foundStart && startSide == 1) {
        first.Reverse();
    }
    used[startIdx] = true;
    chain.push_back(first);

    for(size_t step = 1; step < N; step++) {
        Vector tail = chain.back().Finish();
        size_t bestJ   = N;
        bool bestRev   = false;
        double bestDist = CHAIN_ENDPOINT_TOL + 1.0;

        for(size_t j = 0; j < N; j++) {
            if(used[j]) continue;
            double ds = pool[j].Start().Minus(tail).Magnitude();
            if(ds <= CHAIN_ENDPOINT_TOL && ds < bestDist) {
                bestDist = ds;
                bestJ    = j;
                bestRev  = false;
            }
            double df = pool[j].Finish().Minus(tail).Magnitude();
            if(df <= CHAIN_ENDPOINT_TOL && df < bestDist) {
                bestDist = df;
                bestJ    = j;
                bestRev  = true;
            }
        }

        if(bestJ >= N) {
            if(errorAt) *errorAt = tail;
            return false;
        }

        SBezier next = pool[bestJ];
        if(bestRev) {
            next.Reverse();
        }
        // Snap exact C0 continuity at junction.
        next.ctrl[0] = tail;
        used[bestJ] = true;
        chain.push_back(next);
    }

    // If the chain closes back on its start, snap closure exactly.
    if(chain.back().Finish().Minus(chain.front().Start()).Magnitude() <= CHAIN_ENDPOINT_TOL) {
        chain.back().ctrl[chain.back().deg] = chain.front().ctrl[0];
    }

    *outChain = std::move(chain);
    return true;
}

//-----------------------------------------------------------------------------
// Build a watertight guided loft shell using single-rail (R == 1) or
// multi-rail (R >= 2) exact homogeneous 4D Gordon/Coons patches.
//-----------------------------------------------------------------------------
bool BuildGuidedLoftShell(SShell *sh, Sketch *sketch, Group *group,
                          const std::vector<StationData> &stations) {
    if(!sh || !sketch || !group) {
        return false;
    }

    if(group->loftClosed) {
        SetLoftError(group, LoftError::RAIL_INVALID_CHAIN,
                     "Closed lofts do not support guide rails.");
        return false;
    }

    bool hasStartApex = !stations.empty() && stations.front().isApex;
    bool hasEndApex   = !stations.empty() && stations.back().isApex;
    if(hasStartApex || hasEndApex) {
        SetLoftError(group, LoftError::RAIL_INVALID_CHAIN,
                     "Guide rail lofting does not support apex point sections.");
        return false;
    }

    std::vector<const StationData *> sketchStations;
    for(size_t i = 0; i < stations.size(); i++) {
        if(!stations[i].isApex) {
            sketchStations.push_back(&stations[i]);
        }
    }

    size_t K = sketchStations.size();
    if(K < 2) {
        SetLoftError(group, LoftError::TOO_FEW_SECTIONS,
                     "Guide rail loft requires at least two sketch profiles.");
        return false;
    }

    size_t numOuters = sketchStations[0]->outerLoops.size();
    if(numOuters == 0) {
        SetLoftError(group, LoftError::INVALID_SECTION,
                     "Guide rail loft requires at least one closed profile loop.");
        return false;
    }

    size_t R = group->loftGuides.size();
    if(R == 0) {
        SetLoftError(group, LoftError::RAIL_INVALID_CHAIN,
                     "No guide rails were specified.");
        return false;
    }

    // 1. Chain every guide rail into a single C0-continuous Bezier chain.
    std::vector<std::vector<SBezier>> rawRails(R);
    std::vector<std::vector<double>>  railCumLen(R);
    std::vector<double>               railTotalLen(R, 0.0);

    for(size_t r = 0; r < R; r++) {
        Vector errPt = Vector::From(0.0, 0.0, 0.0);
        if(!ChainCurveEntities(sketch, group->loftGuides[r].curves, &rawRails[r], &errPt)) {
            SetLoftError(group, LoftError::RAIL_INVALID_CHAIN,
                         "Guide rail entities do not form a continuous chain.",
                         true, errPt);
            return false;
        }
        railTotalLen[r] = ComputeLoopArcLength(rawRails[r], &railCumLen[r]);
        if(railTotalLen[r] <= 1e-6) {
            SetLoftError(group, LoftError::RAIL_INVALID_CHAIN,
                         "Guide rail has degenerate zero length.",
                         true, rawRails[r][0].Start());
            return false;
        }
    }

    // Precompute arc-length tables for outer loop 0 on every sketch station.
    std::vector<std::vector<double>> loopCumLen(K);
    std::vector<double>              loopTotalLen(K, 0.0);
    for(size_t k = 0; k < K; k++) {
        const std::vector<SBezier> &outerSegs = sketchStations[k]->outerLoops[0].segs;
        if(outerSegs.empty()) {
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "Loft section profile is empty.");
            return false;
        }
        loopTotalLen[k] = ComputeLoopArcLength(outerSegs, &loopCumLen[k]);
        if(loopTotalLen[k] <= 1e-12) {
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "Loft section profile has zero arc length.");
            return false;
        }
    }

    // 2. Verify every rail pierces every profile monotonically.
    std::vector<std::vector<double>> uLoop(R, std::vector<double>(K, 0.0));
    std::vector<std::vector<double>> vRail(R, std::vector<double>(K, 0.0));
    std::vector<std::vector<Vector>> piercePt(R, std::vector<Vector>(K, Vector::From(0.0, 0.0, 0.0)));

    for(size_t r = 0; r < R; r++) {
        std::vector<std::vector<PierceCandidate>> candsPerStation(K);
        for(size_t k = 0; k < K; k++) {
            PierceCandidate bestOverall = {};
            FindRailProfilePierceCandidates(rawRails[r], railCumLen[r], railTotalLen[r],
                                            sketchStations[k]->outerLoops[0].segs,
                                            loopCumLen[k], loopTotalLen[k],
                                            sketchStations[k]->planePoint,
                                            sketchStations[k]->planeNormal,
                                            &candsPerStation[k], &bestOverall);
            if(candsPerStation[k].empty() || bestOverall.dist > PIERCE_TOL) {
                SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                             "Guide rail does not intersect every loft profile.",
                             true, bestOverall.railPt);
                return false;
            }
        }

        std::vector<PierceCandidate> incSeq, decSeq;
        double incCost = std::numeric_limits<double>::max();
        double decCost = std::numeric_limits<double>::max();
        bool hasInc = SelectMonotonicPierceSequence(candsPerStation, true,  &incSeq, &incCost);
        bool hasDec = SelectMonotonicPierceSequence(candsPerStation, false, &decSeq, &decCost);

        if(!hasInc && !hasDec) {
            // Find the offending non-monotonic station for clear error reporting.
            Vector errPt = candsPerStation[0][0].railPt;
            for(size_t k = 0; k + 1 < K; k++) {
                if(candsPerStation[k + 1][0].vRail <= candsPerStation[k][0].vRail + MONOTONIC_EPS) {
                    errPt = candsPerStation[k + 1][0].railPt;
                    break;
                }
            }
            SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                         "Guide rail does not pass through profiles in monotonic order.",
                         true, errPt);
            return false;
        }

        bool useDec = (!hasInc) || (hasDec && decCost < incCost);
        const std::vector<PierceCandidate> &chosen = useDec ? decSeq : incSeq;

        if(useDec) {
            ReverseBezierChain(&rawRails[r]);
            railTotalLen[r] = ComputeLoopArcLength(rawRails[r], &railCumLen[r]);
            for(size_t k = 0; k < K; k++) {
                double vr = 1.0 - chosen[k].vRail;
                if(vr < 0.0) vr = 0.0;
                if(vr > 1.0) vr = 1.0;
                vRail[r][k]    = vr;
                uLoop[r][k]    = chosen[k].uLoop;
                piercePt[r][k] = chosen[k].loopPt;
            }
        } else {
            for(size_t k = 0; k < K; k++) {
                vRail[r][k]    = chosen[k].vRail;
                uLoop[r][k]    = chosen[k].uLoop;
                piercePt[r][k] = chosen[k].loopPt;
            }
        }

        // Final strict increasing monotonicity verification after orientation.
        for(size_t k = 0; k + 1 < K; k++) {
            if(vRail[r][k + 1] <= vRail[r][k] + MONOTONIC_EPS) {
                SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                             "Guide rail does not pass through profiles in monotonic order.",
                             true, piercePt[r][k + 1]);
                return false;
            }
        }
    }

    // 3. Build the guided outer loop surface grid (totalSegs x totalStrips)
    //    using Case A (Single Rail, R == 1) or Case B (Multi-Rail, R >= 2).
    std::vector<std::vector<SBezier>>   crossLoops;
    std::vector<std::vector<hSSurface>> surfs;
    std::vector<std::vector<bool>>      patchIsPlanar;
    std::vector<std::vector<SBezier>>   longSeams;
    size_t totalSegs   = 0;
    size_t totalStrips = 0;

    group->loftConnectorPreview.clear();

    if(R == 1) {
        //---------------------------------------------------------------------
        // Case A: Single-Rail (R == 1) Guided Loft
        //---------------------------------------------------------------------
        std::vector<std::vector<SBezier>> profChains(K);
        for(size_t k = 0; k < K; k++) {
            RotateClosedLoopToParam(sketchStations[k]->outerLoops[0].segs,
                                    uLoop[0][k], &profChains[k]);
        }
        MakeChainsCompatible(&profChains, /*closedLoop=*/true);

        totalSegs = profChains[0].size();
        if(totalSegs == 0) {
            SetLoftError(group, LoftError::INVALID_SECTION,
                         "Guided loft produced an empty profile loop.");
            return false;
        }

        for(size_t k = 0; k < K; k++) {
            for(size_t s = 0; s < totalSegs; s++) {
                NormalizeRationalWeights(&profChains[k][s]);
            }
            for(size_t s = 0; s < totalSegs; s++) {
                size_t sNext = (s + 1) % totalSegs;
                profChains[k][sNext].ctrl[0] = profChains[k][s].Finish();
            }
        }

        // Split rail 0 across each station interval k = 0..K-2.
        std::vector<std::vector<SBezier>> railSpans(K - 1);
        std::vector<Vector> railPreview;
        for(size_t k = 0; k + 1 < K; k++) {
            Vector pStart = profChains[k][0].Start();
            Vector pEnd   = profChains[k + 1][0].Start();
            if(!ExtractOpenSubChain(rawRails[0], railCumLen[0], railTotalLen[0],
                                    vRail[0][k], vRail[0][k + 1],
                                    pStart, pEnd, &railSpans[k])) {
                SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                             "Failed to split guide rail between loft profiles.",
                             true, pStart);
                return false;
            }
            totalStrips += railSpans[k].size();
            AppendChainPreview(railSpans[k], &railPreview);
        }
        if(!railPreview.empty()) {
            group->loftConnectorPreview.push_back(std::move(railPreview));
        }

        crossLoops.resize(totalStrips + 1, std::vector<SBezier>(totalSegs));
        surfs.resize(totalSegs, std::vector<hSSurface>(totalStrips));
        patchIsPlanar.resize(totalSegs, std::vector<bool>(totalStrips, false));
        longSeams.resize(totalSegs, std::vector<SBezier>(totalStrips));

        crossLoops[0] = profChains[0];
        size_t curStrip = 0;

        for(size_t k = 0; k + 1 < K; k++) {
            const std::vector<SBezier> &rSegs = railSpans[k];
            size_t Mk = rSegs.size();
            std::vector<double> rCum;
            double rTot = ComputeLoopArcLength(rSegs, &rCum);

            std::vector<std::vector<SBezier>> stripProf(Mk + 1);
            stripProf[0]  = profChains[k];
            stripProf[Mk] = profChains[k + 1];

            Vector dStart = profChains[k][0].Start();
            Vector dEnd   = profChains[k + 1][0].Start();

            for(size_t j = 1; j < Mk; j++) {
                double f = (rTot > 1e-12) ? (rCum[j] / rTot) : ((double)j / (double)Mk);
                Vector chordPt = dStart.ScaledBy(1.0 - f).Plus(dEnd.ScaledBy(f));
                Vector offset  = rSegs[j].Start().Minus(chordPt);

                stripProf[j].resize(totalSegs);
                for(size_t s = 0; s < totalSegs; s++) {
                    const SBezier &b0 = profChains[k][s];
                    const SBezier &b1 = profChains[k + 1][s];
                    int p = b0.deg;
                    SBezier bm = {};
                    bm.deg = p;
                    for(int i = 0; i <= p; i++) {
                        bm.ctrl[i] = b0.ctrl[i].ScaledBy(1.0 - f)
                                       .Plus(b1.ctrl[i].ScaledBy(f))
                                       .Plus(offset);
                        bm.weight[i] = b0.weight[i] * (1.0 - f) + b1.weight[i] * f;
                    }
                    NormalizeRationalWeights(&bm);
                    stripProf[j][s] = bm;
                }
                // Snap exact loop closure and rail vertex coincidence.
                stripProf[j][0].ctrl[0] = rSegs[j].Start();
                for(size_t s = 0; s < totalSegs; s++) {
                    size_t sNext = (s + 1) % totalSegs;
                    stripProf[j][sNext].ctrl[0] = stripProf[j][s].Finish();
                }
            }

            for(size_t j = 0; j < Mk; j++) {
                crossLoops[curStrip + 1] = stripProf[j + 1];

                SBezier D = rSegs[j];
                int q = D.deg;
                if(q < 1) q = 1;
                if(q > 3) q = 3;
                D = ElevateDegreeTo(D, q);
                NormalizeRationalWeights(&D);
                D.ctrl[0] = stripProf[j][0].Start();
                D.ctrl[q] = stripProf[j + 1][0].Start();

                Vector dev[4];
                for(int jj = 0; jj <= q; jj++) {
                    double frac = (double)jj / (double)q;
                    Vector chord = D.ctrl[0].ScaledBy(1.0 - frac).Plus(D.ctrl[q].ScaledBy(frac));
                    dev[jj] = D.ctrl[jj].Minus(chord);
                }

                // Build longitudinal seam curve for each profile vertex s = 0..totalSegs-1.
                std::vector<SBezier> seamCurves(totalSegs);
                for(size_t s = 0; s < totalSegs; s++) {
                    if(s == 0) {
                        seamCurves[0] = D;
                    } else {
                        Vector pBot = stripProf[j][s].Start();
                        Vector pTop = stripProf[j + 1][s].Start();
                        SBezier ds = {};
                        ds.deg = q;
                        for(int jj = 0; jj <= q; jj++) {
                            double frac = (double)jj / (double)q;
                            ds.ctrl[jj] = pBot.ScaledBy(1.0 - frac)
                                            .Plus(pTop.ScaledBy(frac))
                                            .Plus(dev[jj]);
                            ds.weight[jj] = D.weight[jj];
                        }
                        NormalizeRationalWeights(&ds);
                        ds.ctrl[0] = pBot;
                        ds.ctrl[q] = pTop;
                        seamCurves[s] = ds;
                    }
                }

                for(size_t s = 0; s < totalSegs; s++) {
                    size_t sNext = (s + 1) % totalSegs;
                    SBezier leftSeam = {};
                    bool isPlanar = false;
                    SSurface ss = BuildCoonsPatch(stripProf[j][s],
                                                  stripProf[j + 1][s],
                                                  seamCurves[s],
                                                  seamCurves[sNext],
                                                  group->color,
                                                  &leftSeam,
                                                  &isPlanar);
                    longSeams[s][curStrip]     = leftSeam;
                    patchIsPlanar[s][curStrip] = isPlanar;
                    surfs[s][curStrip]         = sh->surface.AddAndAssignId(&ss);
                }

                curStrip++;
            }
        }
    } else {
        //---------------------------------------------------------------------
        // Case B: Multi-Rail (R >= 2) Exact Homogeneous Gordon/Coons Loft
        //---------------------------------------------------------------------
        std::vector<size_t> order(R);
        for(size_t r = 0; r < R; r++) {
            order[r] = r;
        }
        RailOrderCompare cmp = { &uLoop };
        std::sort(order.begin(), order.end(), cmp);

        // Verify no two rails coincide on any station.
        for(size_t k = 0; k < K; k++) {
            for(size_t i = 0; i < R; i++) {
                for(size_t j = i + 1; j < R; j++) {
                    if(CyclicDist01(uLoop[order[i]][k], uLoop[order[j]][k]) < RAIL_MIN_SEP) {
                        SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                                     "Two guide rails coincide on the same loft profile.",
                                     true, piercePt[order[j]][k]);
                        return false;
                    }
                }
            }
        }

        // Verify consistent cyclic order across all stations (no crossing rails).
        if(R >= 3) {
            for(size_t k = 1; k < K; k++) {
                double sBase   = uLoop[order[0]][k];
                double prevRel = 0.0;
                for(size_t m = 1; m < R; m++) {
                    double rel = WrapUnit01(uLoop[order[m]][k] - sBase + 1.0);
                    if(rel <= prevRel + RAIL_MIN_SEP || rel >= 1.0 - RAIL_MIN_SEP) {
                        SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                                     "Guide rails cross each other between loft profiles.",
                                     true, piercePt[order[m]][k]);
                        return false;
                    }
                    prevRel = rel;
                }
            }
        }

        // Partition every profile loop k into R open rail-bounded spans profSpan[m][k].
        std::vector<std::vector<std::vector<SBezier>>> profSpan(
            R, std::vector<std::vector<SBezier>>(K));

        for(size_t k = 0; k < K; k++) {
            double sBase = uLoop[order[0]][k];
            std::vector<SBezier> rot;
            RotateClosedLoopToParam(sketchStations[k]->outerLoops[0].segs, sBase, &rot);

            std::vector<double> cuts;
            cuts.reserve(R - 1);
            for(size_t m = 1; m < R; m++) {
                double cutParam = WrapUnit01(uLoop[order[m]][k] - sBase + 1.0);
                cuts.push_back(cutParam);
            }

            std::vector<std::vector<SBezier>> stationSpans;
            if(!SplitLoopAtCuts(rot, cuts, &stationSpans) || stationSpans.size() != R) {
                SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                             "Failed to partition loft profile at guide rail pierce points.",
                             true, piercePt[order[0]][k]);
                return false;
            }

            for(size_t m = 0; m < R; m++) {
                profSpan[m][k] = std::move(stationSpans[m]);
            }
        }

        // Make each rail-bounded profile span m independently compatible across all K stations.
        std::vector<size_t> spanSegCount(R, 0);
        std::vector<size_t> spanOffset(R, 0);
        totalSegs = 0;
        for(size_t m = 0; m < R; m++) {
            MakeChainsCompatible(&profSpan[m], /*closedLoop=*/false);
            spanSegCount[m] = profSpan[m][0].size();
            if(spanSegCount[m] == 0) {
                SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                             "Profile partitioning between guide rails produced an empty span.");
                return false;
            }
            spanOffset[m] = totalSegs;
            totalSegs += spanSegCount[m];
        }

        // Standardize rational weights and snap exact continuity around every station loop.
        for(size_t k = 0; k < K; k++) {
            for(size_t m = 0; m < R; m++) {
                for(size_t s = 0; s < spanSegCount[m]; s++) {
                    NormalizeRationalWeights(&profSpan[m][k][s]);
                }
                for(size_t s = 1; s < spanSegCount[m]; s++) {
                    profSpan[m][k][s].ctrl[0] = profSpan[m][k][s - 1].Finish();
                }
            }
            for(size_t m = 0; m < R; m++) {
                size_t mNext = (m + 1) % R;
                profSpan[mNext][k].front().ctrl[0] = profSpan[m][k].back().Finish();
            }
        }

        // Exact profile vertices where rail order[m] meets station k.
        std::vector<std::vector<Vector>> railVertex(R, std::vector<Vector>(K));
        for(size_t m = 0; m < R; m++) {
            for(size_t k = 0; k < K; k++) {
                railVertex[m][k] = profSpan[m][k].front().Start();
            }
        }

        // Extract and make compatible the R rail sub-chains for every interval k = 0..K-2.
        // intervalRails[k][m] is the compatible chain for rail order[m] across interval k.
        std::vector<std::vector<std::vector<SBezier>>> intervalRails(
            K - 1, std::vector<std::vector<SBezier>>(R));
        std::vector<std::vector<Vector>> railPreviews(R);

        for(size_t k = 0; k + 1 < K; k++) {
            for(size_t m = 0; m < R; m++) {
                size_t r = order[m];
                if(!ExtractOpenSubChain(rawRails[r], railCumLen[r], railTotalLen[r],
                                        vRail[r][k], vRail[r][k + 1],
                                        railVertex[m][k], railVertex[m][k + 1],
                                        &intervalRails[k][m])) {
                    SetLoftError(group, LoftError::RAIL_DOES_NOT_PIERCE,
                                 "Failed to split guide rail between loft profiles.",
                                 true, railVertex[m][k]);
                    return false;
                }
            }
            MakeChainsCompatible(&intervalRails[k], /*closedLoop=*/false);
            size_t Mk = intervalRails[k][0].size();
            if(Mk == 0) {
                SetLoftError(group, LoftError::RAIL_INVALID_CHAIN,
                             "Guide rail interval produced zero segments.");
                return false;
            }
            for(size_t m = 0; m < R; m++) {
                for(size_t j = 0; j < Mk; j++) {
                    NormalizeRationalWeights(&intervalRails[k][m][j]);
                }
                intervalRails[k][m].front().ctrl[0] = railVertex[m][k];
                intervalRails[k][m].back().ctrl[intervalRails[k][m].back().deg] =
                    railVertex[m][k + 1];
                for(size_t j = 1; j < Mk; j++) {
                    intervalRails[k][m][j].ctrl[0] = intervalRails[k][m][j - 1].Finish();
                }
                AppendChainPreview(intervalRails[k][m], &railPreviews[m]);
            }
            totalStrips += Mk;
        }

        for(size_t m = 0; m < R; m++) {
            if(!railPreviews[m].empty()) {
                group->loftConnectorPreview.push_back(std::move(railPreviews[m]));
            }
        }

        crossLoops.resize(totalStrips + 1, std::vector<SBezier>(totalSegs));
        surfs.resize(totalSegs, std::vector<hSSurface>(totalStrips));
        patchIsPlanar.resize(totalSegs, std::vector<bool>(totalStrips, false));
        longSeams.resize(totalSegs, std::vector<SBezier>(totalStrips));

        // Populate initial station cross-section crossLoops[0].
        for(size_t m = 0; m < R; m++) {
            for(size_t s = 0; s < spanSegCount[m]; s++) {
                crossLoops[0][spanOffset[m] + s] = profSpan[m][0][s];
            }
        }

        size_t curStrip = 0;

        for(size_t k = 0; k + 1 < K; k++) {
            size_t Mk = intervalRails[k][0].size();

            // Precompute rail arc lengths for each rail in interval k.
            std::vector<std::vector<double>> railSegCum(R);
            std::vector<double> railSegTot(R, 0.0);
            for(size_t m = 0; m < R; m++) {
                railSegTot[m] = ComputeLoopArcLength(intervalRails[k][m], &railSegCum[m]);
            }

            // Build strip-by-strip profile spans stripSpan[m][0..Mk] for every span m.
            std::vector<std::vector<std::vector<SBezier>>> stripSpan(
                R, std::vector<std::vector<SBezier>>(Mk + 1));
            std::vector<std::vector<double>> spanAlphas(R);

            for(size_t m = 0; m < R; m++) {
                size_t Nm    = spanSegCount[m];
                size_t mNext = (m + 1) % R;

                std::vector<double> pCum0, pCum1;
                double pTot0 = ComputeLoopArcLength(profSpan[m][k], &pCum0);
                double pTot1 = ComputeLoopArcLength(profSpan[m][k + 1], &pCum1);

                spanAlphas[m].resize(Nm + 1, 0.0);
                spanAlphas[m][0]  = 0.0;
                spanAlphas[m][Nm] = 1.0;
                for(size_t s = 1; s < Nm; s++) {
                    double a0 = (pTot0 > 1e-12) ? (pCum0[s] / pTot0) : ((double)s / (double)Nm);
                    double a1 = (pTot1 > 1e-12) ? (pCum1[s] / pTot1) : ((double)s / (double)Nm);
                    spanAlphas[m][s] = 0.5 * (a0 + a1);
                }

                stripSpan[m][0]  = profSpan[m][k];
                stripSpan[m][Mk] = profSpan[m][k + 1];

                for(size_t j = 1; j < Mk; j++) {
                    double fL = (railSegTot[m] > 1e-12)
                        ? (railSegCum[m][j] / railSegTot[m])
                        : ((double)j / (double)Mk);
                    double fR = (railSegTot[mNext] > 1e-12)
                        ? (railSegCum[mNext][j] / railSegTot[mNext])
                        : ((double)j / (double)Mk);

                    Vector chordL = railVertex[m][k].ScaledBy(1.0 - fL)
                                      .Plus(railVertex[m][k + 1].ScaledBy(fL));
                    Vector offL   = intervalRails[k][m][j].Start().Minus(chordL);

                    Vector chordR = railVertex[mNext][k].ScaledBy(1.0 - fR)
                                      .Plus(railVertex[mNext][k + 1].ScaledBy(fR));
                    Vector offR   = intervalRails[k][mNext][j].Start().Minus(chordR);

                    stripSpan[m][j].resize(Nm);
                    for(size_t s = 0; s < Nm; s++) {
                        const SBezier &b0 = profSpan[m][k][s];
                        const SBezier &b1 = profSpan[m][k + 1][s];
                        int p = b0.deg;
                        SBezier bm = {};
                        bm.deg = p;
                        double aStart = spanAlphas[m][s];
                        double aEnd   = spanAlphas[m][s + 1];

                        for(int i = 0; i <= p; i++) {
                            double uFrac = aStart + ((double)i / (double)p) * (aEnd - aStart);
                            double f     = (1.0 - uFrac) * fL + uFrac * fR;
                            Vector off   = offL.ScaledBy(1.0 - uFrac).Plus(offR.ScaledBy(uFrac));

                            bm.ctrl[i] = b0.ctrl[i].ScaledBy(1.0 - f)
                                           .Plus(b1.ctrl[i].ScaledBy(f))
                                           .Plus(off);
                            bm.weight[i] = b0.weight[i] * (1.0 - f) + b1.weight[i] * f;
                        }
                        NormalizeRationalWeights(&bm);
                        stripSpan[m][j][s] = bm;
                    }

                    // Snap exact endpoints to rail breakpoints and internal continuity.
                    stripSpan[m][j].front().ctrl[0] = intervalRails[k][m][j].Start();
                    stripSpan[m][j].back().ctrl[stripSpan[m][j].back().deg] =
                        intervalRails[k][mNext][j].Start();
                    for(size_t s = 1; s < Nm; s++) {
                        stripSpan[m][j][s].ctrl[0] = stripSpan[m][j][s - 1].Finish();
                    }
                }
            }

            // Construct exact Coons patches for each longitudinal sub-strip j = 0..Mk-1.
            for(size_t j = 0; j < Mk; j++) {
                for(size_t m = 0; m < R; m++) {
                    size_t Nm    = spanSegCount[m];
                    size_t mNext = (m + 1) % R;

                    for(size_t s = 0; s < Nm; s++) {
                        crossLoops[curStrip + 1][spanOffset[m] + s] = stripSpan[m][j + 1][s];
                    }

                    SBezier DL = intervalRails[k][m][j];
                    SBezier DR = intervalRails[k][mNext][j];
                    int q = std::max(DL.deg, DR.deg);
                    if(q < 1) q = 1;
                    if(q > 3) q = 3;
                    DL = ElevateDegreeTo(DL, q);
                    DR = ElevateDegreeTo(DR, q);
                    NormalizeRationalWeights(&DL);
                    NormalizeRationalWeights(&DR);

                    DL.ctrl[0] = stripSpan[m][j].front().Start();
                    DL.ctrl[q] = stripSpan[m][j + 1].front().Start();
                    DR.ctrl[0] = stripSpan[m][j].back().Finish();
                    DR.ctrl[q] = stripSpan[m][j + 1].back().Finish();

                    Vector devL[4], devR[4];
                    for(int jj = 0; jj <= q; jj++) {
                        double frac = (double)jj / (double)q;
                        Vector cL = DL.ctrl[0].ScaledBy(1.0 - frac).Plus(DL.ctrl[q].ScaledBy(frac));
                        Vector cR = DR.ctrl[0].ScaledBy(1.0 - frac).Plus(DR.ctrl[q].ScaledBy(frac));
                        devL[jj] = DL.ctrl[jj].Minus(cL);
                        devR[jj] = DR.ctrl[jj].Minus(cR);
                    }

                    std::vector<SBezier> seamCurves(Nm + 1);
                    seamCurves[0]  = DL;
                    seamCurves[Nm] = DR;

                    for(size_t s = 1; s < Nm; s++) {
                        Vector pBot = stripSpan[m][j][s].Start();
                        Vector pTop = stripSpan[m][j + 1][s].Start();
                        double a    = spanAlphas[m][s];

                        SBezier ds = {};
                        ds.deg = q;
                        for(int jj = 0; jj <= q; jj++) {
                            double frac = (double)jj / (double)q;
                            Vector chord = pBot.ScaledBy(1.0 - frac).Plus(pTop.ScaledBy(frac));
                            Vector dev   = devL[jj].ScaledBy(1.0 - a).Plus(devR[jj].ScaledBy(a));
                            ds.ctrl[jj]   = chord.Plus(dev);
                            ds.weight[jj] = (1.0 - a) * DL.weight[jj] + a * DR.weight[jj];
                        }
                        NormalizeRationalWeights(&ds);
                        ds.ctrl[0] = pBot;
                        ds.ctrl[q] = pTop;
                        seamCurves[s] = ds;
                    }

                    for(size_t s = 0; s < Nm; s++) {
                        size_t g = spanOffset[m] + s;
                        SBezier leftSeam = {};
                        bool isPlanar = false;
                        SSurface ss = BuildCoonsPatch(stripSpan[m][j][s],
                                                      stripSpan[m][j + 1][s],
                                                      seamCurves[s],
                                                      seamCurves[s + 1],
                                                      group->color,
                                                      &leftSeam,
                                                      &isPlanar);
                        longSeams[g][curStrip]     = leftSeam;
                        patchIsPlanar[g][curStrip] = isPlanar;
                        surfs[g][curStrip]         = sh->surface.AddAndAssignId(&ss);
                    }
                }

                curStrip++;
            }
        }
    }

    // 4. Wire the guided outer wall into the SShell and collect start/end cap boundaries.
    std::vector<std::vector<SBezier>>   startCapBeziers, endCapBeziers;
    std::vector<std::vector<hSCurve>>   startCapCurves,  endCapCurves;
    std::vector<std::vector<hSSurface>> startCapAdj,     endCapAdj;

    std::vector<hSCurve>   outerSCurves, outerECurves;
    std::vector<hSSurface> outerSAdj,    outerEAdj;
    WireGuidedTubeIntoShell(sh, surfs, patchIsPlanar, crossLoops, longSeams,
                            &outerSCurves, &outerECurves, &outerSAdj, &outerEAdj);

    startCapBeziers.push_back(crossLoops.front());
    startCapCurves.push_back(outerSCurves);
    startCapAdj.push_back(outerSAdj);

    endCapBeziers.push_back(crossLoops.back());
    endCapCurves.push_back(outerECurves);
    endCapAdj.push_back(outerEAdj);

    // 5. Skin any inner holes of outer loop 0 using BuildSkinnedTube so planar
    //    end caps cut them out cleanly.
    bool ruled = (group->subtype == Group::Subtype::LOFT_RULED);
    EndTangentSpec emptyTan = {};
    Vector zeroVec = Vector::From(0.0, 0.0, 0.0);

    size_t numHoles0 = sketchStations[0]->innerHoles[0].size();
    for(size_t hi = 0; hi < numHoles0; hi++) {
        std::vector<std::vector<SBezier>> holeChains(K);
        for(size_t k = 0; k < K; k++) {
            holeChains[k] = sketchStations[k]->innerHoles[0][hi].segs;
        }
        MakeChainsCompatible(&holeChains, /*closedLoop=*/true);

        std::vector<hSCurve>   hSCurves, hECurves;
        std::vector<hSSurface> hSAdj,    hEAdj;
        BuildSkinnedTube(sh, holeChains, /*closedLoop=*/false, ruled,
                         emptyTan, emptyTan,
                         /*hasStartApex=*/false, zeroVec,
                         /*hasEndApex=*/false, zeroVec,
                         group->color, /*isHole=*/true, group, sketch,
                         &hSCurves, &hECurves, &hSAdj, &hEAdj);

        startCapBeziers.push_back(holeChains.front());
        startCapCurves.push_back(hSCurves);
        startCapAdj.push_back(hSAdj);

        endCapBeziers.push_back(holeChains.back());
        endCapCurves.push_back(hECurves);
        endCapAdj.push_back(hEAdj);
    }

    // 6. Emit start and end planar caps for outer loop 0.
    hEntity startFace = group->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_START);
    hEntity endFace   = group->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_END);
    if(sketch->entity.FindByIdNoOops(startFace) == NULL) startFace = Entity::NO_ENTITY;
    if(sketch->entity.FindByIdNoOops(endFace)   == NULL) endFace   = Entity::NO_ENTITY;

    Vector startOutN = sketchStations.front()->planeNormal.ScaledBy(-1.0);
    Vector endOutN   = sketchStations.back()->planeNormal;

    AddPlanarCapToShell(sh, startCapBeziers, startCapCurves, startCapAdj,
                        startOutN, /*isStartCap=*/true, group->color, startFace);
    AddPlanarCapToShell(sh, endCapBeziers, endCapCurves, endCapAdj,
                        endOutN, /*isStartCap=*/false, group->color, endFace);

    // 7. Skin and cap any additional unguided outer loops (oi > 0).
    for(size_t oi = 1; oi < numOuters; oi++) {
        size_t numHoles = sketchStations[0]->innerHoles[oi].size();
        std::vector<std::vector<SBezier>>   sCapBez, eCapBez;
        std::vector<std::vector<hSCurve>>   sCapCrv, eCapCrv;
        std::vector<std::vector<hSSurface>> sCapAdj, eCapAdj;

        for(size_t loopKind = 0; loopKind <= numHoles; loopKind++) {
            bool isHole = (loopKind > 0);
            std::vector<std::vector<SBezier>> chains(K);
            for(size_t k = 0; k < K; k++) {
                chains[k] = isHole ? sketchStations[k]->innerHoles[oi][loopKind - 1].segs
                                   : sketchStations[k]->outerLoops[oi].segs;
            }
            MakeChainsCompatible(&chains, /*closedLoop=*/true);

            std::vector<hSCurve>   sC, eC;
            std::vector<hSSurface> sA, eA;
            BuildSkinnedTube(sh, chains, /*closedLoop=*/false, ruled,
                             emptyTan, emptyTan,
                             /*hasStartApex=*/false, zeroVec,
                             /*hasEndApex=*/false, zeroVec,
                             group->color, isHole, group, sketch,
                             &sC, &eC, &sA, &eA);

            sCapBez.push_back(chains.front());
            sCapCrv.push_back(sC);
            sCapAdj.push_back(sA);

            eCapBez.push_back(chains.back());
            eCapCrv.push_back(eC);
            eCapAdj.push_back(eA);
        }

        AddPlanarCapToShell(sh, sCapBez, sCapCrv, sCapAdj,
                            startOutN, /*isStartCap=*/true, group->color, startFace);
        AddPlanarCapToShell(sh, eCapBez, eCapCrv, eCapAdj,
                            endOutN, /*isStartCap=*/false, group->color, endFace);
    }

    return true;
}

} // namespace Loft
} // namespace SolveSpace
