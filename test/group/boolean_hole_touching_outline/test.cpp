#include "solvespace.h"

#include "harness.h"

// A cube with a square hole through it along each axis, all the same size. The
// walls of two of the holes lie in the same plane and make one face shaped like
// a cross, and the third hole cuts out its middle, so the face is four arms
// that touch only at the corners of that square. Bridging the outline to the
// square leaves a contour that passes through the other three corners twice,
// and the two visits to one of them differed by rounding, so no ear was found
// and the face was not triangulated.
TEST_CASE(normal_watertight) {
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
}
