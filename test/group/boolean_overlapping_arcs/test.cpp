#include "solvespace.h"

#include "harness.h"

static void CheckWatertightVolume(Test::Helper *helper, const char *fixture, double volume) {
    CHECK_LOAD(fixture);

    Group *g = SK.GetGroup(SS.GW.activeGroup);
    CHECK_FALSE(g->booleanFailed);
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
    CHECK_TRUE(fabs(m->CalculateVolume()/volume - 1) < 0.01);
}

// The arcs where two cylinders meet have different seams and need to share
// samples along the portions that overlap.
TEST_CASE(normal_watertight_volume) {
    CheckWatertightVolume(helper, "normal.slvs", 128400);
}

// Sharing the samples of two identical cubic arches must not move the far
// endpoint onto the first chord. The arch encloses 90 mm² and is extruded
// 10 mm in each of the two touching solids.
TEST_CASE(cubic_trim_union_watertight_volume) {
    CheckWatertightVolume(helper, "cubic-trim-union.slvs", 1800);
}

// The upper arch is two pieces of the lower cubic, split at t = 0.37.
// They trace the same shape but their polyline samples don't line up.
TEST_CASE(split_cubic_trim_union_watertight_volume) {
    CheckWatertightVolume(helper, "split-cubic-trim-union.slvs", 1800);
}

static void CheckShallowCubicCut(Test::Helper *helper, const char *fixture) {
    CheckWatertightVolume(helper, fixture, 900);
    if(helper->failCount != 0) return;

    // The cut removes less than the volume error from approximating the arc;
    // check for the new face, whose outward normal points toward +Y.
    auto &faces = SK.GetGroup(SS.GW.activeGroup)->runningShell.surface;
    bool hasCutFace = std::any_of(faces.begin(), faces.end(), [](const SSurface &srf) {
        return srf.degm == 1 && srf.degn == 1 && !srf.trim.IsEmpty() &&
               srf.NormalAt(0.5, 0.5).WithMagnitude(1).y > 0.99;
    });
    CHECK_TRUE(hasCutFace);
}

// A tilted plane cuts the tip of a cubic arch between its original samples.
TEST_CASE(shallow_cubic_cut_watertight_volume) {
    CheckShallowCubicCut(helper, "shallow-cubic-cut.slvs");
}

// A sample near one crossing makes both chord hits refine to the same root
// unless refinement stays within the exact curve interval for each chord.
TEST_CASE(shallow_cubic_bracketed_crossings_watertight_volume) {
    SS.chordTol = 0.1;
    SS.maxSegments = 20;
    CheckShallowCubicCut(helper, "shallow-cubic-bracketed-crossings.slvs");
}

// A wholly removed sector leaves behind a curve that no surviving face uses.
// It must not split the join between the two later sectors. The distant box
// contributes 1000 mm³ and the two live 45° sectors contribute 250π mm³.
TEST_CASE(deleted_arc_seam_watertight_volume) {
    CheckWatertightVolume(helper, "deleted-arc-seam.slvs", 1000 + 250*PI);
}
