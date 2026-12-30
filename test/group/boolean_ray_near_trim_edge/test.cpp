#include "solvespace.h"

#include "harness.h"

// A thin tube, with a row of five holes cut through one side of it. The cutters
// reach into the bore, and a ray from an edge there, cast to find whether it's
// inside the tube, left the bore through its open end but hit the end face just
// inside the pwl circle that trims it, which lies inside the exact one. That
// edge was then found inside the tube, and part of a cutter was kept.
TEST_CASE(normal_watertight_volume) {
    CHECK_LOAD("normal.slvs");

    Group *g = SK.GetGroup(SS.GW.activeGroup);
    g->GenerateDisplayItems();
    SMesh *m = &g->displayMesh;
    CHECK_FALSE(m->l.IsEmpty());
    CHECK_FALSE(g->booleanFailed);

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
    CHECK_TRUE(fabs(m->CalculateVolume()/12892 - 1) < 0.01);
}
