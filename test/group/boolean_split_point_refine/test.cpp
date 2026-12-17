#include "solvespace.h"

#include "harness.h"

// The union of two extrusions of profiles made of lines and arcs, one sketched
// in the XY plane and one in the YZ plane, so their curved faces cross at right
// angles. Where a surface crosses an intersection curve more than once, a split
// point refined onto the curve can converge to another crossing, far from the
// pwl segment it was found on; inserted on that segment, it makes the curve fold
// back on itself, and the trim polygon of the surface it bounds is then
// classified wrongly (28 naked or self-intersecting edges here before the fix).
// The model is nucleus.slvs.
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
    // Free the edge list before checking. CHECK_* returns from the test case on
    // failure, so checking first leaks the list whenever the check that matters
    // fails, and the leak report then buries the actual failure.
    bool noEdges = el.l.IsEmpty();
    el.Clear();
    CHECK_FALSE(inters);
    CHECK_FALSE(leaks);
    CHECK_TRUE(noEdges);

    // Without the fix a face is lost and the volume is about 141388 mm³.
    CHECK_EQ_EPS(m->CalculateVolume() / 162756.538198, 1.0);
}
