#include "solvespace.h"

#include "harness.h"

// The intersection of a prism with an extrusion whose top is a quarter of a
// cylinder. The cylinder is tangent to the prism's top face along an edge of
// the prism. Classifying the cylinder's edge there used directions that are
// chords into the cylinder, which dip below its tangent plane, so it wasn't
// seen as tangent, both sides were found outside the prism, and the cylinder's
// face was lost.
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
    CHECK_TRUE(fabs(m->CalculateVolume()/563446 - 1) < 0.01);
}
