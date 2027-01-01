#include "solvespace.h"

#include "harness.h"

// The cutter's flat face meets the same cone patch along two lines. One is
// already a trim of the cutter. The other crosses the middle of the face and
// must be found by marching, or the resulting shell won't close.
TEST_CASE(normal_watertight_volume) {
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
    bool noEdges = el.l.IsEmpty();
    el.Clear();
    CHECK_FALSE(inters);
    CHECK_FALSE(leaks);
    CHECK_TRUE(noEdges);

    // At height z the removed circular segment has area z^2 times the
    // difference between a 60-degree sector and its triangle at unit radius.
    // Integrate from z = 10 to z = 20, and allow for chord tolerance.
    Group *prev = g->PreviousGroup(&SK);
    prev->GenerateDisplayItems();
    double removed = prev->displayMesh.CalculateVolume() - m->CalculateVolume();
    double expected = (PI/6 - sqrt(3.0)/4)*(8000 - 1000)/3;
    CHECK_TRUE(fabs(removed/expected - 1) < 0.05);
}
