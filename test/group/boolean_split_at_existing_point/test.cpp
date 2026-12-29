#include "solvespace.h"

#include "harness.h"

// Two bars that make an L, and a plate that fills its corner. Joining the bars
// splits a long edge of one where the other ends, and the plate has a corner at
// that same point, to within rounding. The edge was split there again, which
// made an edge of zero length, so a face's trim polygon failed to assemble. The
// mesh was still okay, but the group was marked as failed.
TEST_CASE(normal_boolean_okay) {
    CHECK_LOAD("normal.slvs");

    for(Group &g : SK.group) {
        CHECK_FALSE(g.booleanFailed);
    }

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
    CHECK_TRUE(fabs(m->CalculateVolume()/60750 - 1) < 0.01);
}
