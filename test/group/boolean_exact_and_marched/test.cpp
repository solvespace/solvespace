#include "solvespace.h"

#include "harness.h"

static void CheckConeCut(Test::Helper *helper, const char *fixture, double angle) {
    CHECK_LOAD(fixture);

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

    // The original cone has horizontal caps. The cut leaves a tilted plane
    // even when the removed volume is smaller than the tessellation error.
    bool hasCutFace = std::any_of(g->runningShell.surface.begin(), g->runningShell.surface.end(),
                                 [](const SSurface &srf) {
        if(srf.trim.IsEmpty() || srf.degm != 1 || srf.degn != 1) return false;
        return fabs(srf.NormalAt(0.5, 0.5).WithMagnitude(1).z) < 0.99;
    });
    CHECK_TRUE(hasCutFace);

    // Integrate the removed circular segment area z^2*(angle - sin(angle))/2
    // from z = 10 to z = 20. The rims can be tessellated differently after
    // the cut, so allow at least 1 mm^3 of volume error.
    Group *prev = g->PreviousGroup(&SK);
    prev->GenerateDisplayItems();
    double removed = prev->displayMesh.CalculateVolume() - m->CalculateVolume();
    double expected = (angle - sin(angle))*(8000 - 1000)/6;
    CHECK_TRUE(fabs(removed - expected) < max(1.0, 0.05*expected));
}

// The cutter's flat face meets the same cone patch along two lines. One is
// already a trim of the cutter. The other crosses the middle of the face and
// must be found by marching, or the resulting shell won't close.
TEST_CASE(normal_watertight_volume) {
    CheckConeCut(helper, "normal.slvs", PI/3);
}

// Each rim has just one sample between the two split points. Removing it
// makes the rim arc coincide with the straight edge of the cut face.
TEST_CASE(near_tangent_watertight_volume) {
    SS.chordTol = 0.1;
    SS.maxSegments = 20;
    CheckConeCut(helper, "near-tangent.slvs", 2*PI/180);
}

// Both crossings of each rim fall between the same pair of samples, so
// the original polyline lies on only one side of the cutting plane.
TEST_CASE(near_tangent_between_samples_watertight_volume) {
    SS.chordTol = 0.1;
    SS.maxSegments = 20;
    CheckConeCut(helper, "near-tangent-between-samples.slvs", 2*PI/180);
}

// The two chord hits are both close to one crossing of the exact rim. Each
// hit must refine within its own span so that the other crossing isn't lost.
TEST_CASE(near_tangent_bracketed_crossings_watertight_volume) {
    SS.chordTol = 0.1;
    SS.maxSegments = 20;
    CheckConeCut(helper, "near-tangent-bracketed-crossings.slvs", 2*PI/180);
}

// One of the two intersections lies on the seam between cone patches.
TEST_CASE(at_patch_seam_watertight_volume) {
    CheckConeCut(helper, "at-patch-seam.slvs", PI/4);
}

// A short rim edge near the seam crosses a triangle's plane, but outside
// the triangle itself. It must not be reported as a mesh self-intersection.
TEST_CASE(near_tangent_next_to_seam_watertight_volume) {
    SS.chordTol = 0.1;
    SS.maxSegments = 20;
    CheckConeCut(helper, "near-tangent-next-to-seam.slvs", 2*PI/180);
}
