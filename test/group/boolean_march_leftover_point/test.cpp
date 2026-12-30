#include "solvespace.h"

#include "harness.h"

// A plate with a conical end, whose underside gets cut flat, in the plane of the
// plate's bottom face but a bit wider than that. So the cut through the cone
// runs along the edge where cone and plate meet, and then goes on past the end
// of it. That gives three points to march from, and one was left over; so the
// last 1.2 mm of the cut was missing, and two faces were lost.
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
    CHECK_TRUE(fabs(m->CalculateVolume()/69400 - 1) < 0.01);
}
