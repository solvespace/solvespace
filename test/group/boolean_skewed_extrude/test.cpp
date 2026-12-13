#include "solvespace.h"

#include "harness.h"

// Booleans with skewed extrusions: a 20*10 rectangle extruded along a vector
// that is not normal to its workplane, so its side faces are parallelograms
// whose u and v directions are not perpendicular. Two places assumed that
// they were: the shortcut for planes in SSurface::ClosestPointTo(), and the
// trimming of the line where two planes intersect, in
// SSurface::IntersectAgainst(). Either one gave the wrong (u, v) on such a
// face, the trim loops did not close, and the Boolean failed or left naked
// edges.

// Check that the active group's Boolean succeeded and its mesh is watertight,
// and return its volume. The CHECK_* macros return from this function on
// failure, so the caller tells that it failed by the count of failed checks.
static void CheckWatertight(Test::Helper *helper, double *volume) {
    Group *g = SK.GetGroup(SS.GW.activeGroup);
    g->GenerateDisplayItems();
    CHECK_FALSE(g->booleanFailed);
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

    *volume = m->CalculateVolume();
}

// A 60*40*8 plate below the XY plane, and the rectangle extruded one-sided
// from the XY plane by (-7, 4, 12), unioned with it.
TEST_CASE(union_watertight_volume) {
    CHECK_LOAD("union.slvs");
    double volume = 0;
    size_t failCount = helper->failCount;
    CheckWatertight(helper, &volume);
    if(helper->failCount != failCount) return;

    // The plate, and the prism: 20*10 in section and 12 high.
    CHECK_EQ_EPS(volume / (60*40*8 + 20*10*12), 1.0);
}

// The same plate, and the rectangle extruded two-sided by (6, 2, 12) through
// it, subtracted from it.
TEST_CASE(difference_watertight_volume) {
    CHECK_LOAD("difference.slvs");
    double volume = 0;
    size_t failCount = helper->failCount;
    CheckWatertight(helper, &volume);
    if(helper->failCount != failCount) return;

    // Every section of the prism is the 20*10 rectangle, and it stays inside
    // the plate through the plate's 8 thickness.
    CHECK_EQ_EPS(volume / (60*40*8 - 20*10*8), 1.0);
}

// The rectangle extruded one-sided by (15, 5, 20), unioned with the same
// rectangle extruded one-sided by (4, -2, 16), so that skewed side faces
// intersect each other.
TEST_CASE(skewed_union_watertight_volume) {
    CHECK_LOAD("skewed_union.slvs");
    double volume = 0;
    size_t failCount = helper->failCount;
    CheckWatertight(helper, &volume);
    if(helper->failCount != failCount) return;

    // At height z the two sections are offset by (z/2, 3z/8), so they overlap
    // in (20 - z/2)*(10 - 3z/8); integrated over 0 <= z <= 16 that is 1856.
    CHECK_EQ_EPS(volume / (20*10*20 + 20*10*16 - 1856), 1.0);
}
