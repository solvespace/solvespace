#include "solvespace.h"

#include "harness.h"

// A ring and a block, cut by an extrusion whose flat walls are tangent to the
// ring's inner and outer cylinders, and which ends 0.001 mm past the line where
// they're tangent. A wall and a cylinder are within LENGTH_EPS of each other
// there, but not parallel to within DOTP_TOL, and the end of the cylinder's
// patch is closer than the chord tolerance. The edges at the end of the cut
// were classified wrongly, and six faces were lost.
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
    CHECK_TRUE(fabs(m->CalculateVolume()/127.33 - 1) < 0.01);
}
