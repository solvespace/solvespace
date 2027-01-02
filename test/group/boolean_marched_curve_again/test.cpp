#include "solvespace.h"

#include "harness.h"

// A cone with its top trimmed by the flat sides of a box, cut by an extrusion
// whose walls are coincident with those sides. Each wall meets the cone in the
// hyperbola that already trims it, but that was marched again, with different
// points, so the two weren't recognized as the same edge, and faces were lost.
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

    // Allow for the chord tolerance, rather than expecting this mesh exactly.
    CHECK_TRUE(fabs(m->CalculateVolume()/93120 - 1) < 0.01);
}

static hSCurve AddTrim(SShell *shell, SSurface *srf, SCurve *curve) {
    curve->surfA = curve->surfB = srf->h;
    hSCurve hc = shell->curve.AddAndAssignId(curve);
    STrimBy trim = STrimBy::EntireCurve(shell, hc, /*backwards=*/false);
    srf->trim.Add(&trim);
    return hc;
}

static void AddExactTrim(SShell *shell, SSurface *srf, const SBezier &bezier) {
    SCurve curve = {};
    curve.isExact = true;
    curve.exact = bezier;
    bezier.MakePwlInto(&curve.pts);
    AddTrim(shell, srf, &curve);
}

// z = x^2 + y^2 - 1; its intersection with z = 0 is the unit circle.
static SSurface *MakeParaboloid(SShell *shell) {
    SSurface patch = {};
    patch.degm = patch.degn = 2;
    const double square[] = {2.25, -2.25, 2.25};
    for(int u = 0; u <= 2; u++) {
        for(int v = 0; v <= 2; v++) {
            patch.ctrl[u][v] = {1.5*(u - 1), 1.5*(v - 1), square[u] + square[v] - 1};
            patch.weight[u][v] = 1;
        }
    }
    SSurface *srf = shell->surface.FindById(shell->surface.AddAndAssignId(&patch));
    const Vector corners[] = {{-1.5, -1.5, 3.5}, {-1.5,  1.5, 3.5},
                              { 1.5,  1.5, 3.5}, { 1.5, -1.5, 3.5}};
    for(int i = 0; i < 4; i++) {
        Vector a = corners[i], b = corners[(i + 1)%4];
        AddExactTrim(shell, srf, SBezier::From(a, {(a.x + b.x)/2, (a.y + b.y)/2, -1}, b));
    }
    return srf;
}

// The upper semicircle already trims the plane. Both semicircles connect the
// same endpoints and lie on both surfaces, but the lower one crosses the face
// and must keep its own path when it is marched.
TEST_CASE(keep_distinct_branches_with_shared_endpoints) {
    double savedChordTol = SS.chordTolCalculated;
    int savedMaxSegments = SS.maxSegments;
    SS.chordTolCalculated = 0.01;
    SS.maxSegments = 64;
    SShell a = {}, b = {}, into = {};
    SSurface plane = SSurface::FromPlane({-2, -2, 0}, {0, 4, 0}, {4, 0, 0});
    SSurface *sa = a.surface.FindById(a.surface.AddAndAssignId(&plane));
    SSurface *sb = MakeParaboloid(&b);

    const Vector left = {-1, 0, 0}, right = {1, 0, 0};
    const Vector outline[] = {right, {1.25, -0.25, 0}, {1.25, -1.25, 0},
                              {-1.25, -1.25, 0}, {-1.25, -0.25, 0}, left};
    // Start the search at the straight trim ending at the left endpoint.
    for(int i = 4; i >= 0; i--) {
        AddExactTrim(&a, sa, SBezier::From(outline[i], outline[i + 1]));
    }
    SCurve upper = {};
    const int steps = 16;
    for(int i = 0; i <= steps; i++) {
        double angle = PI*(steps - i)/steps;
        SCurvePt pt = {};
        pt.p = {cos(angle), sin(angle), 0};
        pt.vertex = i == 0 || i == steps;
        upper.pts.Add(&pt);
    }
    hSCurve hc = AddTrim(&a, sa, &upper);
    SCurve copy = SCurve::FromTransformationOf(&upper, {}, Quaternion::IDENTITY, 1);
    copy.source = SCurve::Source::A;
    a.curve.FindById(hc)->newH = into.curve.AddAndAssignId(&copy);

    sa->MakeClassifyingBsp(&a, NULL);
    sb->MakeClassifyingBsp(&b, NULL);
    sa->IntersectAgainst(sb, &a, &b, &into);

    bool crossedLowerHalf = false;
    for(const SCurve &curve : into.curve) {
        if(curve.source != SCurve::Source::INTERSECTION) continue;
        Vector start = curve.pts.First()->p, finish = curve.pts.Last()->p;
        if(!((start.Equals(left) && finish.Equals(right)) ||
             (start.Equals(right) && finish.Equals(left)))) continue;
        for(const SCurvePt &pt : curve.pts) {
            if(pt.p.y < -0.9) crossedLowerHalf = true;
        }
    }
    into.Clear();
    a.Clear();
    b.Clear();
    Platform::FreeAllTemporary();
    SS.chordTolCalculated = savedChordTol;
    SS.maxSegments = savedMaxSegments;
    CHECK_TRUE(crossedLowerHalf);
}
