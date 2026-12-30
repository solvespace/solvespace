#include "solvespace.h"

#include "harness.h"

// A helical extrusion, cut by a cylinder that just grazes the long edge of a
// helical face. The strip that it cuts off lies between that edge and the new
// intersection curve. Both were simplified to the same line, so the strip had no
// width, the trim polygon failed to assemble, and the whole face was lost.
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
