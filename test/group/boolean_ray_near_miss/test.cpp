#include "solvespace.h"

#include "harness.h"

// A plate with three holes, and a counter-bore around one of them. A ray from
// the bottom edge of that hole's wall, cast to find whether it's inside the
// counter-bore, crossed the counter-bore's floor just outside the pwl circle
// that trims it, between that and the exact cylinder of its wall, so it missed
// the floor and hit only the wall. That edge was then found inside the
// counter-bore, and part of the hole's wall was lost.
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
    CHECK_TRUE(fabs(m->CalculateVolume()/2388.3 - 1) < 0.01);
}
