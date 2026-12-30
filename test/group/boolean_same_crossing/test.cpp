#include "solvespace.h"

#include "harness.h"

// A helical extrusion, cut by a straight one. Where a wall of the cut crosses
// the seam between two faces of the helix that are tangent there, the curve on
// one of them was split against the other too, a few nanometers from where it
// already ended. The trim polygon failed to assemble, and a face was lost.
// That happens at some chord tolerances and not at others, so try two.
static void CheckWatertight(Test::Helper *helper, double chordTol) {
    SS.chordTol = chordTol;
    CHECK_LOAD("normal.slvs");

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
}

TEST_CASE(watertight_at_default_tolerance) {
    CheckWatertight(helper, 0.1);
}

TEST_CASE(watertight_at_coarse_tolerance) {
    CheckWatertight(helper, 0.3);
}
