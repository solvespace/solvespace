#include "solvespace.h"

#include "harness.h"

// The union of a helical extrusion and a straight one. Lines that pass beyond
// the end of a cylinder were found to hit it, at the nearest point on its rim.
// Curves were split at those points, and faces were lost: 44 naked edges, and
// about a third of the volume missing. That doesn't happen at the default chord
// tolerance, so use a coarser one.
TEST_CASE(normal_watertight_volume) {
    SS.chordTol = 0.3;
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
    CHECK_TRUE(fabs(m->CalculateVolume()/228900 - 1) < 0.01);
}
