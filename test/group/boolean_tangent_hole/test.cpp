#include "solvespace.h"

#include "harness.h"

// A 5 mm cube, union a cylinder of diameter 5 mm extruded the other way from
// the top face of the cube (issue #1268). The circle is inscribed in the
// square, so the top face is left in four corner pieces that touch at the
// four points where the circle meets the square. The hole was merged into the
// outline at one of those points, leaving the contour pinched at the other
// three, and the ear clipping failed there, leaving two pieces untriangulated.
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

    // The cube is 125 mm³ and the cylinder 98.17 mm³. The missing pieces
    // didn't change the volume, so it's the checks above that catch them.
    double vol = m->CalculateVolume();
    CHECK_TRUE(fabs(vol/223.17 - 1) < 0.01);
}
