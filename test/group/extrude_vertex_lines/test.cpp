#include "solvespace.h"

#include "harness.h"

// hole.slvs is a 20 x 20 square with a square hole, from (-4, -4) to (4, 4),
// extruded along z. The hole's four lines are requests 0x10 to 0x13, each
// finishing where the next starts, so at each corner of the hole there are
// two coincident points. The extrusion makes its line along z for only one
// of them (Group::LoopVertices()). The outline's corners are the same, except
// (-10, -10) and (10, 10), the ends of a construction line that get their own.

static hGroup ExtrudeGroup() {
    for(Group &g : SK.group) {
        if(g.type == Group::Type::EXTRUDE) return g.h;
    }
    return {};
}

// The number of lines of group hg along z at (x, y) of the sketch, and the
// last one found.
static int LinesAt(hGroup hg, double x, double y, hEntity *line) {
    int n = 0;
    for(Entity &e : SK.entity) {
        if(e.group != hg || e.type != Entity::Type::LINE_SEGMENT) continue;
        Vector a = SK.GetEntity(e.point[0])->PointGetNum(),
               b = SK.GetEntity(e.point[1])->PointGetNum();
        if(fabs(a.x - x) > LENGTH_EPS || fabs(a.y - y) > LENGTH_EPS ||
           fabs(b.x - x) > LENGTH_EPS || fabs(b.y - y) > LENGTH_EPS) {
            continue;
        }
        *line = e.h;
        n++;
    }
    return n;
}

// Move the hole by dx along x, as dragging it would, and regenerate.
static void MoveHole(double dx) {
    for(uint32_t r = 0x10; r <= 0x13; r++) {
        SK.GetParam({ (r << 16) | 0x10 })->val += dx;   // start point, u
        SK.GetParam({ (r << 16) | 0x13 })->val += dx;   // finish point, u
    }
    SS.MarkGroupDirty(SK.GetRequest({ 0x10 })->group);
    SS.GenerateAll();
}

TEST_CASE(one_line_per_vertex) {
    CHECK_LOAD("hole.slvs");
    hGroup hg = ExtrudeGroup();
    hEntity line;
    double corners[4][2] = { { -4, -4 }, { 4, -4 }, { 4, 4 }, { -4, 4 } };
    for(int i = 0; i < 4; i++) {
        CHECK_TRUE(LinesAt(hg, corners[i][0], corners[i][1], &line) == 1);
    }
    CHECK_TRUE(LinesAt(hg, 10, -10, &line) == 1);
}

TEST_CASE(hole_dragged_out_keeps_constraint) {
    CHECK_LOAD("hole.slvs");
    hGroup hg = ExtrudeGroup();

    // A reference angle (no equations to solve) between the line at a
    // corner of the hole and one at a corner of the outline, as the user
    // might add.
    hEntity holeLine, outerLine;
    CHECK_TRUE(LinesAt(hg, -4, -4, &holeLine) == 1);
    CHECK_TRUE(LinesAt(hg, 10, -10, &outerLine) == 1);
    Constraint c = {};
    c.group     = hg;
    c.workplane = Entity::FREE_IN_3D;
    c.type      = Constraint::Type::ANGLE;
    c.reference = true;
    c.entityA   = holeLine;
    c.entityB   = outerLine;
    hConstraint hc = SK.constraint.AddAndAssignId(&c);
    SS.MarkGroupDirty(hg);
    SS.GenerateAll();
    CHECK_TRUE(SK.constraint.FindByIdNoOops(hc) != NULL);

    // Drag the hole out of the outline. Its loop is then an outline itself,
    // so it turns the other way, and at each corner the other of the two
    // points gets the line.
    MoveHole(30);
    hEntity movedLine;
    CHECK_TRUE(LinesAt(hg, 26, -4, &movedLine) == 1);
    CHECK_TRUE(movedLine != holeLine);

    // The constraint follows the line instead of being deleted.
    Constraint *cc = SK.constraint.FindByIdNoOops(hc);
    CHECK_TRUE(cc != NULL);
    CHECK_TRUE(cc->entityA == movedLine);
    CHECK_TRUE(cc->entityB == outerLine);

    // And back again.
    MoveHole(-30);
    hEntity backLine;
    CHECK_TRUE(LinesAt(hg, -4, -4, &backLine) == 1);
    CHECK_TRUE(backLine == holeLine);
    cc = SK.constraint.FindByIdNoOops(hc);
    CHECK_TRUE(cc != NULL);
    CHECK_TRUE(cc->entityA == holeLine);
}
