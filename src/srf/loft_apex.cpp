//-----------------------------------------------------------------------------
// Degenerate apex pole patch builder for SolveSpace native Bezier lofting.
// Constructs exact ruled (cone/pyramid) and smooth cubic-in-v (dome/nosecone)
// rational Bezier patches while preserving rational weights across v so every
// iso-v cross section of a circular arc remains an exact circle.
//-----------------------------------------------------------------------------
#include "srf/loft.h"

#include <algorithm>
#include <cmath>

namespace SolveSpace {
namespace Loft {

namespace {

static const double MIN_RATIONAL_WEIGHT = 1e-6;
static const double DOME_POLE_RATIO     = 0.55;

inline bool IsFiniteVector(Vector v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline double SafeWeight(double w) {
    if(!std::isfinite(w)) return 1.0;
    return (w < MIN_RATIONAL_WEIGHT) ? MIN_RATIONAL_WEIGHT : w;
}

} // namespace

SSurface BuildApexPatch(const SBezier &seg, Vector apex, bool apexAtStart,
                        bool smooth, const std::vector<Vector> *adjTan,
                        double vSpan) {
    SSurface ss = {};
    int deg = std::max(0, std::min(seg.deg, 3));
    ss.degm = deg;

    if(!smooth) {
        ss.degn = 1;
        for(int i = 0; i <= deg; i++) {
            double w = SafeWeight(seg.weight[i]);
            if(apexAtStart) {
                ss.ctrl[i][0] = apex;
                ss.ctrl[i][1] = seg.ctrl[i];
            } else {
                ss.ctrl[i][0] = seg.ctrl[i];
                ss.ctrl[i][1] = apex;
            }
            ss.weight[i][0] = w;
            ss.weight[i][1] = w;
        }
        return ss;
    }

    // Smooth cubic-in-v pole patch with exact rational weight preservation
    // along every v-column (weight[i][0..3] = seg.weight[i]).
    ss.degn = 3;
    double span = (std::isfinite(vSpan) && vSpan > 0.0) ? vSpan : 1.0;
    const double eps2 = LENGTH_EPS * LENGTH_EPS;

    for(int i = 0; i <= deg; i++) {
        double w     = SafeWeight(seg.weight[i]);
        Vector pSeg  = seg.ctrl[i];
        Vector pApex = apex;

        Vector p0 = apexAtStart ? pApex : pSeg;
        Vector p3 = apexAtStart ? pSeg  : pApex;
        // Always points in the +v direction (from v = 0 toward v = 1).
        Vector chord     = p3.Minus(p0);
        double chordLen2 = chord.MagSquared();

        Vector p1 = p0.Plus(chord.ScaledBy(1.0 / 3.0));
        Vector p2 = p0.Plus(chord.ScaledBy(2.0 / 3.0));

        bool hasAdjTan = (adjTan != NULL && i < (int)adjTan->size());
        if(hasAdjTan && chordLen2 > eps2) {
            Vector tSeg = (*adjTan)[i].ScaledBy(span);
            if(IsFiniteVector(tSeg) && tSeg.MagSquared() > eps2) {
                double chordLen  = std::sqrt(chordLen2);
                Vector chordUnit = chord.ScaledBy(1.0 / chordLen);
                Vector nAxis     = tSeg.WithMagnitude(1.0);

                // Match the requested boundary tangent exactly at the sketch edge.
                Vector pNearSeg = apexAtStart
                    ? pSeg.Minus(tSeg.ScaledBy(1.0 / 3.0))
                    : pSeg.Plus(tSeg.ScaledBy(1.0 / 3.0));

                // Convex-hull fallback for the pole-adjacent control point.
                Vector pNearApex = pApex.Plus(pNearSeg.Minus(pApex).ScaledBy(0.5));

                // Smooth dome/nosecone pole shaping: place the pole-adjacent
                // control point in the plane through apex orthogonal to nAxis
                // when tangent direction and convexity checks are well-behaved.
                Vector radial       = pSeg.Minus(pApex);
                Vector radialOrtho  = radial.Minus(nAxis.ScaledBy(radial.Dot(nAxis)));
                double axisDotChord = nAxis.Dot(chordUnit);

                if(radialOrtho.MagSquared() > eps2 &&
                   axisDotChord > 0.1 &&
                   std::fabs(axisDotChord) < 0.9999)
                {
                    Vector pDome  = pApex.Plus(radialOrtho.ScaledBy(DOME_POLE_RATIO));
                    Vector candP1 = apexAtStart ? pDome    : pNearSeg;
                    Vector candP2 = apexAtStart ? pNearSeg : pDome;

                    if(candP2.Minus(p0).Dot(chord) >= 0.0 &&
                       p3.Minus(candP1).Dot(chord) >= 0.0)
                    {
                        pNearApex = pDome;
                    }
                }

                if(apexAtStart) {
                    p1 = pNearApex;
                    p2 = pNearSeg;
                } else {
                    p1 = pNearSeg;
                    p2 = pNearApex;
                }
            }
        }

        ss.ctrl[i][0]   = p0;
        ss.ctrl[i][1]   = p1;
        ss.ctrl[i][2]   = p2;
        ss.ctrl[i][3]   = p3;
        ss.weight[i][0] = w;
        ss.weight[i][1] = w;
        ss.weight[i][2] = w;
        ss.weight[i][3] = w;
    }

    return ss;
}

} // namespace Loft
} // namespace SolveSpace
