#include "solvespace.h"

#include "harness.h"

// A lathed cone, cut down to a flat step, minus a partial revolve about the
// same axis of a profile that rounds the edge where the step meets the cone
// below it. The rounding is tangent to the cone along a circle, which is also
// the inner edge of the tool's flat face below the rounding; that circle
// crosses the seam of the lathe, so half of it lies on each of two patches of
// the cone.

// The flat face of the tool meets the cone along its own trim curve, the
// circle. Only trim curves of the cone were looked for in the plane, so the
// circle was found again by marching, with different points than the
// rounding's intersection with the cone; the trim polygons of both patches of
// the cone failed to assemble, and they were lost.
TEST_CASE(normal_watertight_volume) {
    CHECK_LOAD("normal.slvs");
    Group *g = SK.GetGroup(SS.GW.activeGroup);
    g->GenerateDisplayItems();
    SMesh *m = &g->displayMesh;
    CHECK_FALSE(m->l.IsEmpty());

    SEdgeList el = {};
    bool inters, leaks;
    SKdNode::From(m)->MakeCertainEdgesInto(&el,
        EdgeKind::NAKED_OR_SELF_INTER, /*coplanarIsInter=*/true, &inters, &leaks);
    // Free the edge list before checking; CHECK_* returns from the test case
    // on failure, and the leaked list would bury the failure that matters.
    bool noEdges = el.l.IsEmpty();
    el.Clear();
    CHECK_FALSE(inters);
    CHECK_FALSE(leaks);
    CHECK_TRUE(noEdges);

    // The rounding cuts away about 610.4 mm³ exactly. That is a small part of
    // the volume of the cone, so its facets make a difference of a few
    // percent; allow for that and for the chord tolerance, rather than
    // expecting this mesh exactly.
    Group *prev = g->PreviousGroup(&SK);
    prev->GenerateDisplayItems();
    double removed = prev->displayMesh.CalculateVolume() - m->CalculateVolume();
    CHECK_TRUE(fabs(removed/610.4 - 1) < 0.1);
}

static bool MatchesPwlSpan(const SCurve &source, const SCurve &piece) {
    auto next = std::find_if(source.pts.begin(), source.pts.end(), [&](const SCurvePt &pt) {
        return pt.p.EqualsExactly(piece.pts.First()->p);
    });
    for(const SCurvePt &pt : piece.pts) {
        if(next == source.pts.end() || !pt.p.EqualsExactly(next->p) || pt.vertex != next->vertex) {
            return false;
        }
        next++;
    }
    return true;
}

static void CheckSharedPwl(Test::Helper *helper, bool shortFirst) {
    double savedChordTol = SS.chordTolCalculated;
    SS.chordTolCalculated = 0.02;
    SShell planes = {}, cones = {}, into = {};
    SSurface plane = SSurface::FromPlane({-1, -1, 1}, {3, 0, 0}, {0, 3, 0});
    SSurface *face = planes.surface.FindById(planes.surface.AddAndAssignId(&plane));

    const double w = sqrt(0.5);
    SCurve arc = {};
    arc.isExact = true;
    arc.surfA = arc.surfB = face->h;
    arc.exact = SBezier::From(Vector4::From(1, 1, 0, 1), Vector4::From(w, w, w, w),
                              Vector4::From(1, 0, 1, 1));
    arc.exact.MakePwlInto(&arc.pts);
    hSCurve h = planes.curve.AddAndAssignId(&arc);
    STrimBy trim = STrimBy::EntireCurve(&planes, h, /*backwards=*/false);
    face->trim.Add(&trim);

    SCurve copy = SCurve::FromTransformationOf(&arc, {}, Quaternion::IDENTITY, 1);
    copy.source = SCurve::Source::B;
    hSCurve source = into.curve.AddAndAssignId(&copy);
    planes.curve.FindById(h)->newH = source;

    // Each cone patch meets the plane along part of the same arc. The short
    // patch's ends fall inside the wide patch's span. The second wide patch
    // exercises reuse of an intersection curve that was itself copied.
    SBezier profile = SBezier::From(Vector{0.5, 0, 0.5}, {1.5, 0, 1.5});
    auto addPatch = [&](double start, double end) {
        SSurface cone = SSurface::FromRevolutionOf(&profile, {}, {0, 0, 1},
                                                   start*PI/180, end*PI/180, 0, 0);
        cones.surface.AddAndAssignId(&cone);
    };
    if(shortFirst) addPatch(30, 60);
    addPatch(5, 85);
    addPatch(5, 85);
    addPatch(0, 90);
    if(!shortFirst) addPatch(30, 60);

    cones.MakeIntersectionCurvesAgainst(&planes, &into);
    const SCurve *on = into.curve.FindById(source);
    int pieces = 0;
    bool samePwl = true;
    for(const SCurve &curve : into.curve) {
        if(curve.source != SCurve::Source::INTERSECTION) continue;
        samePwl &= MatchesPwlSpan(*on, curve);
        pieces++;
    }
    into.Clear();
    planes.Clear();
    cones.Clear();
    SS.chordTolCalculated = savedChordTol;
    CHECK_TRUE(pieces == 4);
    CHECK_TRUE(samePwl);
}

TEST_CASE(short_span_added_last) {
    CheckSharedPwl(helper, /*shortFirst=*/false);
}

TEST_CASE(short_span_added_first) {
    CheckSharedPwl(helper, /*shortFirst=*/true);
}
