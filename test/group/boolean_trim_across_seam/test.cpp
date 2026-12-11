#include "solvespace.h"

#include "harness.h"

// A lathed cone, cut down to a flat step, minus a partial revolve about the
// same axis of a profile that rounds the edge where the step meets the cone
// below it. The rounding is tangent to the cone along a circle, which is also
// the inner edge of the tool's flat face below the rounding; that circle
// crosses the seam of the lathe, so half of it lies on each of two patches of
// the cone.

// The flat face of the tool meets the cone along its own trim curve, the
// circle. Only trim curves of the cone were looked for in the plane, so the
// circle was found again by marching, with different points than the
// rounding's intersection with the cone; the trim polygons of both patches of
// the cone failed to assemble, and they were lost.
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

    // The rounding cuts away about 610.4 mm³ exactly. That is a small part of
    // the volume of the cone, so its facets make a difference of a few
    // percent; allow for that and for the chord tolerance, rather than
    // expecting this mesh exactly.
    Group *prev = g->PreviousGroup(&SK);
    prev->GenerateDisplayItems();
    double removed = prev->displayMesh.CalculateVolume() - m->CalculateVolume();
    CHECK_TRUE(fabs(removed/610.4 - 1) < 0.1);
}
