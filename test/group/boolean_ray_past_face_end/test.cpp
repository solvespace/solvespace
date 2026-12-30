#include "solvespace.h"

#include "harness.h"

// A tube with a ring of 32 rows of holes, whose cutters overlap in the bore. A
// point on one cutter lies closer to the flat end of another than the chord
// tolerance, so every ray from there appeared to hit the rim of that end. We
// gave up on finding a good ray, and drew the edge as a naked edge, though the
// mesh was okay.
TEST_CASE(normal_watertight_volume) {
    CHECK_LOAD("normal.slvs");

    // The Boolean code adds the edges that it had trouble with to these.
    CHECK_TRUE(SS.nakedEdges.l.IsEmpty());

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
    CHECK_TRUE(fabs(m->CalculateVolume()/4627 - 1) < 0.01);
}
