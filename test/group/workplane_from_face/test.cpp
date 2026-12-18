#include "solvespace.h"

#include "harness.h"

static const double S3 = 0.86602540378443864676;  // sqrt(3)/2
static const double S2 = 0.70710678118654752440;  // sqrt(1/2)

static bool Same(Vector a, Vector b) { return a.Equals(b, 1e-6); }

static void CheckInitial(Test::Helper *helper, Vector n, Vector u, Vector v) {
    Quaternion q = Group::FaceWorkplaneInitialQ(n);
    CHECK_TRUE(Same(q.RotationU(), u));
    CHECK_TRUE(Same(q.RotationV(), v));
    CHECK_TRUE(Same(q.RotationN(), n));
}

// Y stays up: v points up and u is horizontal.
TEST_CASE(initial_q_plus_z)  { CheckInitial(helper, {0, 0, 1},  {1, 0, 0},  {0, 1, 0}); }
TEST_CASE(initial_q_minus_z) { CheckInitial(helper, {0, 0, -1}, {-1, 0, 0}, {0, 1, 0}); }
TEST_CASE(initial_q_plus_x)  { CheckInitial(helper, {1, 0, 0},  {0, 0, -1}, {0, 1, 0}); }
TEST_CASE(initial_q_minus_x) { CheckInitial(helper, {-1, 0, 0}, {0, 0, 1},  {0, 1, 0}); }
// Facing up or down there is no "up": u = X.
TEST_CASE(initial_q_plus_y)  { CheckInitial(helper, {0, 1, 0},  {1, 0, 0},  {0, 0, -1}); }
TEST_CASE(initial_q_minus_y) { CheckInitial(helper, {0, -1, 0}, {1, 0, 0},  {0, 0, 1}); }

// u is horizontal, v points up the slope.
TEST_CASE(initial_q_ramp) {
    CheckInitial(helper, {0, S2, S2}, {1, 0, 0}, {0, S2, -S2});
}

// A vertical wall turned about Y.
TEST_CASE(initial_q_wall) {
    CheckInitial(helper, {S2, 0, S2}, {S2, 0, -S2}, {0, 1, 0});
}

// Facing up up to numeric noise: u stays X.
TEST_CASE(initial_q_nearly_horizontal) {
    Vector n = {1e-7, 1, 0};
    n = n.WithMagnitude(1);
    Quaternion q = Group::FaceWorkplaneInitialQ(n);
    CHECK_TRUE(fabs(q.RotationU().Dot(n)) < 1e-6);
    CHECK_TRUE(q.RotationU().Dot({1, 0, 0}) > 0.99);
}

TEST_CASE(initial_q_tilted) {
    Vector n = {0.5, 0, S3};
    Quaternion q = Group::FaceWorkplaneInitialQ(n);
    CHECK_TRUE(Same(q.RotationU(), {S3, 0, -0.5}));
    CHECK_TRUE(Same(q.RotationV(), {0, 1, 0}));
    CHECK_TRUE(Same(q.RotationN(), n));
}

TEST_CASE(q_unchanged) {
    Quaternion q0 = Group::FaceWorkplaneInitialQ({0, 0, 1});
    Quaternion q  = Group::FaceWorkplaneQ(q0, {0, 0, 1});
    CHECK_TRUE(Same(q.RotationU(), q0.RotationU()));
    CHECK_TRUE(Same(q.RotationN(), q0.RotationN()));
}

TEST_CASE(q_flipped_face_normal) {
    Quaternion q0 = Group::FaceWorkplaneInitialQ({0, 0, 1});
    Quaternion q  = Group::FaceWorkplaneQ(q0, {0, 0, -1});
    CHECK_TRUE(Same(q.RotationU(), q0.RotationU()));
    CHECK_TRUE(Same(q.RotationN(), q0.RotationN()));
}

TEST_CASE(q_rotated_about_x) {
    Quaternion q0 = Group::FaceWorkplaneInitialQ({0, 0, 1});
    Quaternion q  = Group::FaceWorkplaneQ(q0, {0, -1, 0});
    CHECK_TRUE(Same(q.RotationN(), {0, -1, 0}));
    CHECK_TRUE(Same(q.RotationU(), {1, 0, 0}));
}

TEST_CASE(q_rotated_about_y) {
    Quaternion q0 = Group::FaceWorkplaneInitialQ({0, 0, 1});
    Quaternion q  = Group::FaceWorkplaneQ(q0, {0.5, 0, S3});
    CHECK_TRUE(Same(q.RotationN(), {0.5, 0, S3}));
    CHECK_TRUE(Same(q.RotationU(), {S3, 0, -0.5}));
}

// A cylinder with a workplane on its bottom face. Only top and bottom are faces.
static const char *FIXTURE = "with_workplane.slvs";

static std::vector<hEntity> FacesOfExtrusion() {
    std::vector<hEntity> faces;
    for(Entity &e : SK.entity) {
        if(e.IsFace() && SK.GetGroup(e.group)->type == Group::Type::EXTRUDE) {
            faces.push_back(e.h);
        }
    }
    return faces;
}

static Vector BodyCentroid() {
    Group *g = SK.GetGroup(SS.GW.activeGroup);
    g->GenerateDisplayItems();
    Vector sum = {};
    int n = 0;
    for(const STriangle &tr : g->displayMesh.l) {
        sum = sum.Plus(tr.a).Plus(tr.b).Plus(tr.c);
        n += 3;
    }
    return n ? sum.ScaledBy(1.0 / n) : sum;
}

// Like Group::MenuGroup, minus the GUI parts the headless testsuite doesn't have.
static Group *WorkplaneFromFace(hEntity face) {
    Group g = {};
    g.visible = true;
    g.color   = RGBi(100, 100, 100);
    g.scale   = 1;
    g.type    = Group::Type::DRAWING_WORKPLANE;
    g.name    = "sketch-in-plane";
    if(!g.InitWorkplaneByFace(face)) return NULL;
    g.order = SK.GetGroup(SS.GW.activeGroup)->order + 1;

    SK.group.AddAndAssignId(&g);
    Group *gg = SK.GetGroup(g.h);
    gg->clean = false;
    SS.GW.activeGroup = gg->h;
    SS.GenerateAll();
    return gg;
}

// The workplane lies on its face and points away from the body.
static void CheckWorkplaneOnFace(Test::Helper *helper, Group *g, Vector bodyCentroid) {
    CHECK_TRUE(g->type == Group::Type::DRAWING_WORKPLANE);
    CHECK_TRUE(g->subtype == Group::Subtype::WORKPLANE_BY_FACE);

    Entity *wp = SK.GetEntity(g->h.entity(0));
    Vector n = wp->Normal()->NormalN();
    Vector p = wp->WorkplaneGetOffset();
    CHECK_TRUE(p.Minus(bodyCentroid).Dot(n) > 0);

    Vector fp = SK.GetEntity(g->predef.entityB)->FaceGetPointNum();
    CHECK_TRUE(fabs(p.Minus(fp).Dot(n)) < LENGTH_EPS);
}

TEST_CASE(workplane_from_each_face) {
    CHECK_LOAD(FIXTURE);
    std::vector<hEntity> faces = FacesOfExtrusion();
    CHECK_EQ_EPS((double)faces.size(), 2.0);  // top and bottom

    for(hEntity face : faces) {
        CHECK_LOAD(FIXTURE);
        Vector centroid = BodyCentroid();
        Group *g = WorkplaneFromFace(face);
        CHECK_TRUE(g != NULL);
        CheckWorkplaneOnFace(helper, g, centroid);
    }
}

TEST_CASE(outward_normal_unknown_face_fails) {
    CHECK_LOAD(FIXTURE);
    Vector n = {};
    hEntity bogus = {};
    bogus.v = 0x7ffffff0;
    CHECK_FALSE(Group::OutwardNormalOfFace(bogus, &n));
}

TEST_CASE(roundtrip) {
    CHECK_LOAD(FIXTURE);
    Group *g = SK.GetGroup(SS.GW.activeGroup);
    Vector centroid = BodyCentroid();
    CHECK_FALSE(g->displayMesh.l.IsEmpty());
    CheckWorkplaneOnFace(helper, g, centroid);
    CHECK_SAVE(FIXTURE);
}
