//-----------------------------------------------------------------------------
// Internal interfaces for SolveSpace native rational Bezier lofting (skinning,
// compatibility, alignment, continuity, apexes, connectors, guide rails, and
// centerline paths).
//-----------------------------------------------------------------------------
#ifndef SOLVESPACE_SRF_LOFT_H
#define SOLVESPACE_SRF_LOFT_H

#include <string>
#include <vector>

#include "solvespace.h"

namespace SolveSpace {
namespace Loft {

struct LoopData {
    std::vector<SBezier> segs;
    bool                 isHole;
    Vector               centroid;
    Vector               normal;
    double               area;
};

struct StationData {
    bool                                isApex;
    Vector                              apex;
    Vector                              planePoint;
    Vector                              planeNormal;
    hGroup                              sourceGroup;
    int                                 seamShift;
    bool                                reverse;
    std::vector<LoopData>               outerLoops;
    std::vector<std::vector<LoopData>>  innerHoles; // indexed by outerLoop index
};

struct EndTangentSpec {
    bool                clamped;
    // One tangent vector per control point per segment:
    // tangents[segIdx][ctrlIdx] where ctrlIdx in [0..deg].
    std::vector<std::vector<Vector>> tangents;
};

//-----------------------------------------------------------------------------
// loft_bezier.cpp: Exact homogeneous Bezier degree elevation, arc-length
// parameterization, loop subdivision, compatibility, and affine planar helper.
//-----------------------------------------------------------------------------
SBezier ElevateDegreeTo(const SBezier &sb, int targetDeg);
double ComputeBezierArcLength(const SBezier &sb, double t0 = 0.0, double t1 = 1.0);
double ParameterAtArcLength(const SBezier &sb, double targetLen, double totalLen);
double ComputeLoopArcLength(const std::vector<SBezier> &segs, std::vector<double> *cumLen);
Vector PointAtNormalizedArcLength(const std::vector<SBezier> &segs,
                                  const std::vector<double> &cumLen,
                                  double totalLen, double s);
void RotateClosedLoopToParam(const std::vector<SBezier> &in, double sStart,
                             std::vector<SBezier> *out);
void RotateClosedLoopBySegments(const std::vector<SBezier> &in, int shift,
                                std::vector<SBezier> *out);
void ReverseBezierChain(std::vector<SBezier> *chain);
void ElevateColumnDegrees(std::vector<std::vector<SBezier>> *chains);
void MakeChainsCompatible(std::vector<std::vector<SBezier>> *chains, bool closedLoop);
SSurface MakeAffinePlanarSurface(const std::vector<Vector> &pts, Vector outwardNormal);

//-----------------------------------------------------------------------------
// loft_align.cpp: Extract loops/holes/apexes from Group::loftSections, verify
// topology, unify winding, minimize twist, and apply seamShift/reverse.
//-----------------------------------------------------------------------------
void SetLoftError(Group *group, LoftError err, const std::string &detail,
                  bool hasPoint = false, Vector pt = {0, 0, 0});
bool ExtractAndAlignStations(Sketch *sketch, Group *group,
                             std::vector<StationData> *stations);
void AlignChainToPrevious(const std::vector<SBezier> &prev, std::vector<SBezier> *curr,
                          int seamShift, bool reverse);

//-----------------------------------------------------------------------------
// loft.cpp: Shared cubic spline solvers & watertight SShell tube builder.
//-----------------------------------------------------------------------------
void ComputeCentripetalParams(const std::vector<std::vector<SBezier>> &chains,
                              bool closedLoop, std::vector<double> *vParams);
void SolveCubicSpline1D(const std::vector<double> &v, const std::vector<double> &y,
                        bool clampStart, double dyStart,
                        bool clampEnd, double dyEnd,
                        std::vector<double> *dyOut);
void SolvePeriodicCubicSpline1D(const std::vector<double> &v, const std::vector<double> &y,
                                std::vector<double> *dyOut);
void ComputeMonotoneHermiteSlopes(const std::vector<double> &v, const std::vector<double> &w,
                                  bool closedLoop, std::vector<double> *dwOut);

// Build a watertight skinned tube (outer wall or inner hole wall) for a single
// matched loop chain across K stations. Returns start/end boundary curves for
// planar end caps (if open and not apex).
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
                      std::vector<hSSurface> *endCapAdjSurfs);

void AddPlanarCapToShell(SShell *sh,
                         const std::vector<std::vector<SBezier>> &loopBeziers,
                         const std::vector<std::vector<hSCurve>> &capCurves,
                         const std::vector<std::vector<hSSurface>> &adjSurfs,
                         Vector outwardNormal,
                         bool isStartCap,
                         RgbaColor color,
                         hEntity faceEntity);

//-----------------------------------------------------------------------------
// loft_continuity.cpp (Commit 3): Start/End continuity derivative calculation.
//-----------------------------------------------------------------------------
EndTangentSpec ComputeEndTangents(Sketch *sketch, Group *group, bool isStart,
                                  const std::vector<SBezier> &endChain,
                                  const std::vector<SBezier> &neighborChain,
                                  Vector planeNormal, Vector loftDir);

//-----------------------------------------------------------------------------
// loft_apex.cpp (Commit 3): Degenerate apex pole patch helpers.
//-----------------------------------------------------------------------------
SSurface BuildApexPatch(const SBezier &seg, Vector apex, bool apexAtStart,
                        bool smooth, const std::vector<Vector> *adjTan,
                        double vSpan);

//-----------------------------------------------------------------------------
// loft_connectors.cpp (Commit 3): Explicit Match Connectors loop partitioning.
//-----------------------------------------------------------------------------
bool PartitionLoopsByConnectors(Sketch *sketch, Group *group,
                                const std::vector<std::vector<SBezier>> &rawLoops,
                                std::vector<std::vector<SBezier>> *compatLoops,
                                std::vector<std::vector<Vector>> *previewChains);

//-----------------------------------------------------------------------------
// loft_rails.cpp (Commit 4): Curve chaining & Gordon/Coons Guide Rail lofting.
//-----------------------------------------------------------------------------
bool ChainCurveEntities(Sketch *sketch, const std::vector<hEntity> &entities,
                        std::vector<SBezier> *outChain, Vector *errorAt);
bool BuildGuidedLoftShell(SShell *sh, Sketch *sketch, Group *group,
                          const std::vector<StationData> &stations);

//-----------------------------------------------------------------------------
// loft_centerline.cpp (Commit 4): Bishop RMF Centerline-guided lofting.
//-----------------------------------------------------------------------------
bool BuildCenterlineLoftShell(SShell *sh, Sketch *sketch, Group *group,
                              const std::vector<StationData> &stations);

} // namespace Loft
} // namespace SolveSpace

#endif // SOLVESPACE_SRF_LOFT_H
