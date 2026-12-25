#include "solvespace.h"

#include "harness.h"

namespace {

// Helper: create a new DRAWING_WORKPLANE group at origin `orig` with basis (u, v).
hGroup AddWorkplaneSketch(Vector orig, Vector u, Vector v, const std::string &name) {
    if(SS.chordTolCalculated <= 0.0) {
        SS.chordTolCalculated = 0.05;
    }
    SK.RegenerateGroupOrder();
    Group *last = SK.GetGroup(*SK.groupOrder.Last());

    // Create a datum point in the references/first 3D group? Wait: HGROUP_REFERENCES
    // shouldn't have user requests. Let's create a small 3D group for the anchor point
    // if needed, or add a point in a dedicated 3D group!
    Group g3d = {};
    g3d.visible = true;
    g3d.name = name + "-pt";
    g3d.type = Group::Type::DRAWING_3D;
    g3d.order = last->order + 1;
    SK.group.AddAndAssignId(&g3d);

    Request rp = {};
    rp.type = Request::Type::DATUM_POINT;
    rp.group = g3d.h;
    rp.workplane = Entity::FREE_IN_3D;
    SK.request.AddAndAssignId(&rp);

    // Pre-seed the 3D point parameters and lock them via WHERE_DRAGGED.
    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = g3d.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    hEntity hpt = rp.h.entity(0);
    Entity *ep = SK.GetEntity(hpt);
    ep->PointForceTo(orig);

    Constraint c = {};
    c.group = g3d.h;
    c.workplane = Entity::FREE_IN_3D;
    c.type = Constraint::Type::WHERE_DRAGGED;
    c.ptA = hpt;
    SK.constraint.AddAndAssignId(&c);

    // Now create the DRAWING_WORKPLANE group through hpt with basis (u, v).
    Group gw = {};
    gw.visible = true;
    gw.name = name;
    gw.type = Group::Type::DRAWING_WORKPLANE;
    gw.subtype = Group::Subtype::WORKPLANE_BY_POINT_ORTHO;
    gw.order = g3d.order + 1;
    gw.predef.q = Quaternion::From(u.WithMagnitude(1.0), v.WithMagnitude(1.0));
    gw.predef.origin = hpt;
    SK.group.AddAndAssignId(&gw);
    SK.GetGroup(gw.h)->activeWorkplane = gw.h.entity(0);
    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = gw.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return gw.h;
}

// Add a closed polygon of N vertices (in 2D workplane coordinates) to workplane group `hg`.
std::vector<hEntity> AddPolygonInWorkplane(hGroup hg, const std::vector<Point2d> &pts) {
    hEntity wp = hg.entity(0);
    std::vector<hRequest> reqs;
    for(size_t i = 0; i < pts.size(); i++) {
        Request r = {};
        r.type = Request::Type::LINE_SEGMENT;
        r.group = hg;
        r.workplane = wp;
        SK.request.AddAndAssignId(&r);
        reqs.push_back(r.h);
    }
    SS.GW.activeGroup = hg;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    std::vector<hEntity> verts;
    for(size_t i = 0; i < pts.size(); i++) {
        size_t ni = (i + 1) % pts.size();
        Entity *e = SK.GetEntity(reqs[i].entity(0));
        Entity *p0 = SK.GetEntity(e->point[0]);
        Entity *p1 = SK.GetEntity(e->point[1]);
        Entity *wpe = SK.GetEntity(wp);
        Vector v0 = wpe->WorkplaneGetOffset().Plus(
                        wpe->Normal()->NormalU().ScaledBy(pts[i].x)).Plus(
                        wpe->Normal()->NormalV().ScaledBy(pts[i].y));
        Vector v1 = wpe->WorkplaneGetOffset().Plus(
                        wpe->Normal()->NormalU().ScaledBy(pts[ni].x)).Plus(
                        wpe->Normal()->NormalV().ScaledBy(pts[ni].y));
        p0->PointForceTo(v0);
        p1->PointForceTo(v1);
        verts.push_back(p0->h);
    }

    // Coincident endpoints + pin every vertex so solver holds exact shape.
    for(size_t i = 0; i < pts.size(); i++) {
        size_t ni = (i + 1) % pts.size();
        Constraint c = {};
        c.group = hg;
        c.workplane = wp;
        c.type = Constraint::Type::POINTS_COINCIDENT;
        c.ptA = SK.GetEntity(reqs[i].entity(0))->point[1];
        c.ptB = SK.GetEntity(reqs[ni].entity(0))->point[0];
        SK.constraint.AddAndAssignId(&c);

        Constraint pin = {};
        pin.group = hg;
        pin.workplane = wp;
        pin.type = Constraint::Type::WHERE_DRAGGED;
        pin.ptA = SK.GetEntity(reqs[i].entity(0))->point[0];
        SK.constraint.AddAndAssignId(&pin);
    }

    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return verts;
}

// Add a regular N-gon centered at (cx, cy) with circumradius R and phase angle `ang0`.
std::vector<hEntity> AddRegularPolygon(hGroup hg, int n, double R, double ang0 = 0.0,
                                       double cx = 0.0, double cy = 0.0) {
    std::vector<Point2d> pts;
    for(int i = 0; i < n; i++) {
        double a = ang0 + (2.0 * PI * i) / n;
        pts.push_back({ cx + R * cos(a), cy + R * sin(a) });
    }
    return AddPolygonInWorkplane(hg, pts);
}

// Add a rectangle [-hx, hx] x [-hy, hy] rotated by `theta` in workplane `hg`.
std::vector<hEntity> AddRectInWorkplane(hGroup hg, double hx, double hy, double theta = 0.0) {
    double c = cos(theta), s = sin(theta);
    Point2d raw[4] = { {-hx, -hy}, {hx, -hy}, {hx, hy}, {-hx, hy} };
    std::vector<Point2d> pts;
    for(int i = 0; i < 4; i++) {
        pts.push_back({ raw[i].x * c - raw[i].y * s, raw[i].x * s + raw[i].y * c });
    }
    return AddPolygonInWorkplane(hg, pts);
}

// Add a circle centered at (cx, cy) of radius `r` in workplane `hg`.
void AddCircleInWorkplane(hGroup hg, double r, double cx = 0.0, double cy = 0.0) {
    hEntity wp = hg.entity(0);
    Request rc = {};
    rc.type = Request::Type::CIRCLE;
    rc.group = hg;
    rc.workplane = wp;
    SK.request.AddAndAssignId(&rc);

    SS.GW.activeGroup = hg;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    Entity *ec = SK.GetEntity(rc.h.entity(0));
    Entity *wpe = SK.GetEntity(wp);
    Vector center = wpe->WorkplaneGetOffset()
                        .Plus(wpe->Normal()->NormalU().ScaledBy(cx))
                        .Plus(wpe->Normal()->NormalV().ScaledBy(cy));
    SK.GetEntity(ec->point[0])->PointForceTo(center);
    SK.GetEntity(ec->distance)->DistanceForceTo(r);

    Constraint pin = {};
    pin.group = hg;
    pin.workplane = wp;
    pin.type = Constraint::Type::WHERE_DRAGGED;
    pin.ptA = ec->point[0];
    SK.constraint.AddAndAssignId(&pin);

    Constraint dia = {};
    dia.group = hg;
    dia.workplane = wp;
    dia.type = Constraint::Type::DIAMETER;
    dia.entityA = ec->h;
    dia.valA = 2.0 * r;
    SK.constraint.AddAndAssignId(&dia);

    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
}

hGroup AddLoftGroup(const std::vector<hGroup> &sectionGroups,
                    Group::Subtype subtype = Group::Subtype::LOFT_SMOOTH,
                    bool closed = false,
                    Group::CombineAs combine = Group::CombineAs::UNION) {
    Group *last = SK.GetGroup(*SK.groupOrder.Last());
    Group g = {};
    g.visible = true;
    g.color = RGBi(100, 100, 100);
    g.scale = 1.0;
    g.name = "loft";
    g.type = Group::Type::LOFT;
    g.subtype = subtype;
    g.loftClosed = closed;
    g.meshCombine = combine;
    g.order = last->order + 1;
    g.loftStartWeight = 1.0;
    g.loftEndWeight = 1.0;
    for(size_t i = 0; i < sectionGroups.size(); i++) {
        LoftSection sec = {};
        sec.group = sectionGroups[i];
        sec.point = Entity::NO_ENTITY;
        g.loftSections.push_back(sec);
    }
    if(!sectionGroups.empty()) {
        g.opA = sectionGroups[0];
    }
    SK.group.AddAndAssignId(&g);
    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = g.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return g.h;
}

void CheckActiveWatertight(Test::Helper *helper, double *volume) {
    Group *g = SK.GetGroup(SS.GW.activeGroup);
    g->GenerateDisplayItems();
    CHECK_TRUE(g->loftError.how == LoftError::NONE);
    CHECK_FALSE(g->booleanFailed);
    SMesh *m = &g->displayMesh;
    CHECK_FALSE(m->l.IsEmpty());

    SEdgeList el = {};
    bool inters = false, leaks = false;
    SKdNode::From(m)->MakeCertainEdgesInto(&el,
        EdgeKind::NAKED_OR_SELF_INTER, /*coplanarIsInter=*/true, &inters, &leaks);
    bool noEdges = el.l.IsEmpty();
    el.Clear();

    if(volume) *volume = m->CalculateVolume();
    CHECK_FALSE(inters);
    CHECK_FALSE(leaks);
    CHECK_TRUE(noEdges);
}

} // namespace

TEST_CASE(ruled_frustum_volume_and_faces) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "base");
    AddRectInWorkplane(g0, 10.0, 10.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "top");
    AddRectInWorkplane(g1, 5.0, 5.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_RULED);

    double vol = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol);
    if(helper->failCount != fails) return;

    // Exact frustum volume = (20/3) * (400 + 100 + 200) = 14000/3.
    CHECK_TRUE(fabs(vol - (14000.0 / 3.0)) / (14000.0 / 3.0) < 0.005);

    // Check start cap, end cap, and all 4 planar side faces have selectable entities.
    Group *loft = SK.GetGroup(gl);
    hEntity fStart = loft->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_START);
    hEntity fEnd   = loft->Remap(Entity::NO_ENTITY, Group::REMAP_LOFT_END);
    CHECK_TRUE(SK.entity.FindByIdNoOops(fStart) != NULL);
    CHECK_TRUE(SK.entity.FindByIdNoOops(fEnd) != NULL);

    int boundFaces = 0;
    for(const SSurface &ss : loft->thisShell.surface) {
        if(ss.face != 0) boundFaces++;
    }
    CHECK_TRUE(boundFaces >= 6);
}

TEST_CASE(ruled_twisted_square_45deg) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "bot");
    AddRectInWorkplane(g0, 10.0, 10.0, 0.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "top");
    AddRectInWorkplane(g1, 10.0, 10.0, PI / 4.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_RULED);

    double vol = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol);
    if(helper->failCount != fails) return;

    double expectedVol = (20.0 * 400.0 / 3.0) * (2.0 + cos(PI / 4.0));
    CHECK_TRUE(fabs(vol - expectedVol) / expectedVol < 0.015);

    // Manual seamShift = 1 rotates correspondence cleanly and stays watertight.
    Group *loft = SK.GetGroup(gl);
    loft->loftSections[1].seamShift = 1;
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    double twistedVol = 0.0;
    CheckActiveWatertight(helper, &twistedVol);
    CHECK_TRUE(twistedVol > 0.0 && twistedVol < vol);
}

TEST_CASE(unequal_segments_square_to_circle_and_tri_to_hex) {
    // 1. Square (4 lines, deg=1) -> Circle (4 rational arcs, deg=2)
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "sq");
    AddRectInWorkplane(g0, 10.0, 10.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "circ");
    AddCircleInWorkplane(g1, 8.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    AddLoftGroup(secs, Group::Subtype::LOFT_RULED);

    double vol1 = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol1);
    if(helper->failCount != fails) return;
    CHECK_TRUE(vol1 > 4000.0 && vol1 < 8000.0);

    // 2. Triangle (3 lines) -> Hexagon (6 lines): unequal segment counts!
    SS.NewFile();
    hGroup t0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "tri");
    AddRegularPolygon(t0, 3, 12.0);
    hGroup t1 = AddWorkplaneSketch({0, 0, 15}, {1, 0, 0}, {0, 1, 0}, "hex");
    AddRegularPolygon(t1, 6, 10.0);

    std::vector<hGroup> secs2;
    secs2.push_back(t0);
    secs2.push_back(t1);
    AddLoftGroup(secs2, Group::Subtype::LOFT_RULED);

    double vol2 = 0.0;
    fails = helper->failCount;
    CheckActiveWatertight(helper, &vol2);
    if(helper->failCount != fails) return;
    CHECK_TRUE(vol2 > 2000.0 && vol2 < 5000.0);
}

TEST_CASE(hollow_annulus_loft) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "bot");
    AddRectInWorkplane(g0, 10.0, 10.0);
    AddRectInWorkplane(g0, 5.0, 5.0);

    hGroup g1 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "top");
    AddRectInWorkplane(g1, 7.0, 7.0);
    AddRectInWorkplane(g1, 3.0, 3.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    AddLoftGroup(secs, Group::Subtype::LOFT_RULED);

    double vol = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol);
    if(helper->failCount != fails) return;

    double vOuter = (20.0 / 3.0) * (400.0 + 196.0 + sqrt(400.0 * 196.0));
    double vInner = (20.0 / 3.0) * (100.0 + 36.0  + sqrt(100.0 * 36.0));
    double expected = vOuter - vInner;
    CHECK_TRUE(fabs(vol - expected) / expected < 0.005);
}

TEST_CASE(smooth_c2_three_section_vase) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "s0");
    AddCircleInWorkplane(g0, 10.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 10}, {1, 0, 0}, {0, 1, 0}, "s1");
    AddCircleInWorkplane(g1, 15.0);
    hGroup g2 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "s2");
    AddCircleInWorkplane(g2, 8.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    secs.push_back(g2);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH);

    double volSmooth = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volSmooth);
    if(helper->failCount != fails) return;

    // Verify smooth patches use cubic degree (degn == 3).
    Group *loft = SK.GetGroup(gl);
    int cubicSideCount = 0;
    for(const SSurface &ss : loft->thisShell.surface) {
        if(ss.degn == 3) cubicSideCount++;
    }
    CHECK_TRUE(cubicSideCount == 8); // 4 arcs * 2 spans

    // Smooth bell shape bulges smoothly past the linear frustum sum.
    double vRuled = (PI * 10.0 / 3.0) * (100.0 + 225.0 + 150.0) +
                    (PI * 10.0 / 3.0) * (225.0 + 64.0  + 120.0);
    CHECK_TRUE(volSmooth > vRuled);
}

TEST_CASE(closed_periodic_torus_loft) {
    SS.NewFile();
    const double R = 30.0, r = 6.0;
    // Four circular cross-sections at 0, 90, 180, 270 degrees around the Z axis.
    hGroup g0 = AddWorkplaneSketch({ R,  0, 0}, { 1,  0, 0}, {0, 0, 1}, "p0");
    AddCircleInWorkplane(g0, r);
    hGroup g1 = AddWorkplaneSketch({ 0,  R, 0}, { 0,  1, 0}, {0, 0, 1}, "p1");
    AddCircleInWorkplane(g1, r);
    hGroup g2 = AddWorkplaneSketch({-R,  0, 0}, {-1,  0, 0}, {0, 0, 1}, "p2");
    AddCircleInWorkplane(g2, r);
    hGroup g3 = AddWorkplaneSketch({ 0, -R, 0}, { 0, -1, 0}, {0, 0, 1}, "p3");
    AddCircleInWorkplane(g3, r);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    secs.push_back(g2);
    secs.push_back(g3);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH, /*closed=*/true);

    double vol = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol);
    if(helper->failCount != fails) return;

    // Closed loft has 0 end caps (4 spans * 4 arcs = 16 surfaces).
    Group *loft = SK.GetGroup(gl);
    CHECK_TRUE(loft->thisShell.surface.n == 16);

    // Verify smooth C1/C2 tangent continuity across closure seam (span 3 end vs span 0 start).
    // Surfaces are added span-major: index = span * 4 + seg.
    const SSurface &sFirst = loft->thisShell.surface[0];  // span 0, seg 0
    const SSurface &sLast  = loft->thisShell.surface[12]; // span 3, seg 0
    CHECK_TRUE(sFirst.PointAt(0.5, 0.0).Equals(sLast.PointAt(0.5, 1.0)));
    Vector tu0, tv0, tu1, tv1;
    sFirst.TangentsAt(0.5, 0.0, &tu0, &tv0);
    sLast.TangentsAt(0.5, 1.0, &tu1, &tv1);
    double cosAng = tv0.WithMagnitude(1.0).Dot(tv1.WithMagnitude(1.0));
    CHECK_TRUE(cosAng > 0.9999);

    // Volume close to exact torus 2 * pi^2 * R * r^2.
    double torusVol = 2.0 * PI * PI * R * r * r;
    CHECK_TRUE(fabs(vol - torusVol) / torusVol < 0.05);
}

TEST_CASE(loft_nurbs_booleans) {
    SS.NewFile();
    // 1. Base plate via Extrude (40x40x5 from z=-5 to z=0)
    hGroup gb = AddWorkplaneSketch({0, 0, -5}, {1, 0, 0}, {0, 1, 0}, "plate");
    AddRectInWorkplane(gb, 20.0, 20.0);

    Group *last = SK.GetGroup(*SK.groupOrder.Last());
    Group gext = {};
    gext.visible = true;
    gext.color = RGBi(100, 100, 100);
    gext.scale = 1.0;
    gext.name = "plate-ext";
    gext.type = Group::Type::EXTRUDE;
    gext.subtype = Group::Subtype::ONE_SIDED;
    gext.opA = gb;
    gext.predef.entityB = gb.entity(0);
    gext.order = last->order + 1;
    SK.group.AddAndAssignId(&gext);
    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = gext.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    SK.GetGroup(gext.h)->ExtrusionForceVectorTo({0, 0, 2.5}); // ONE_SIDED extrudes 2*v = 5
    SS.MarkGroupDirty(gext.h);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    // 2. Smooth 3-section loft starting inside plate (z=-1) up to z=20, UNIONed with plate.
    hGroup s0 = AddWorkplaneSketch({0, 0, -1}, {1, 0, 0}, {0, 1, 0}, "l0");
    AddCircleInWorkplane(s0, 10.0);
    hGroup s1 = AddWorkplaneSketch({0, 0, 10}, {1, 0, 0}, {0, 1, 0}, "l1");
    AddCircleInWorkplane(s1, 13.0);
    hGroup s2 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "l2");
    AddCircleInWorkplane(s2, 7.0);

    std::vector<hGroup> secs;
    secs.push_back(s0);
    secs.push_back(s1);
    secs.push_back(s2);
    AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH, false, Group::CombineAs::UNION);

    double volUnion = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volUnion);
    if(helper->failCount != fails) return;
    CHECK_TRUE(volUnion > 40.0 * 40.0 * 5.0 + 4000.0);

    // 3. Subtract an inner lofted bore (DIFFERENCE) through the entire solid!
    hGroup b0 = AddWorkplaneSketch({0, 0, -8}, {1, 0, 0}, {0, 1, 0}, "bore0");
    AddCircleInWorkplane(b0, 4.0);
    hGroup b1 = AddWorkplaneSketch({0, 0, 24}, {1, 0, 0}, {0, 1, 0}, "bore1");
    AddCircleInWorkplane(b1, 3.0);

    std::vector<hGroup> bsecs;
    bsecs.push_back(b0);
    bsecs.push_back(b1);
    AddLoftGroup(bsecs, Group::Subtype::LOFT_RULED, false, Group::CombineAs::DIFFERENCE);

    double volDiff = 0.0;
    fails = helper->failCount;
    CheckActiveWatertight(helper, &volDiff);
    if(helper->failCount != fails) return;
    CHECK_TRUE(volDiff > 0.0 && volDiff < volUnion - 800.0);
}

TEST_CASE(loft_roundtrip_undo_prune_and_step) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "s0");
    AddRectInWorkplane(g0, 10.0, 10.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 10}, {1, 0, 0}, {0, 1, 0}, "s1");
    AddRectInWorkplane(g1, 14.0, 14.0);
    hGroup g2 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "s2");
    AddRectInWorkplane(g2, 8.0, 8.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    secs.push_back(g2);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH);

    double volBefore = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volBefore);
    if(helper->failCount != fails) return;

    // 1. Save / Load roundtrip
    Platform::Path tmpSlvs = helper->GetAssetPath(__FILE__, "loft_roundtrip.slvs", "out");
    CHECK_TRUE(SS.SaveToFile(tmpSlvs));
    CHECK_TRUE(SS.LoadFromFile(tmpSlvs));
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    SS.GW.activeGroup = gl;

    Group *reloaded = SK.group.FindByIdNoOops(gl);
    CHECK_TRUE(reloaded != NULL);
    CHECK_TRUE(reloaded->type == Group::Type::LOFT);
    CHECK_TRUE(reloaded->loftSections.size() == 3);
    double volAfter = 0.0;
    CheckActiveWatertight(helper, &volAfter);
    CHECK_TRUE(fabs(volAfter - volBefore) / volBefore < 1e-4);

    // 2. STEP export check
    Platform::Path tmpStep = helper->GetAssetPath(__FILE__, "loft_export.step", "out");
    StepFileWriter step = {};
    step.ExportSurfacesTo(tmpStep);
    std::string stepText;
    CHECK_TRUE(ReadFile(tmpStep, &stepText));
    CHECK_TRUE(stepText.find("CLOSED_SHELL") != std::string::npos);
    CHECK_TRUE(stepText.find("RATIONAL_B_SPLINE_SURFACE") != std::string::npos);
    CHECK_TRUE(stepText.find("ADVANCED_FACE") != std::string::npos);

    // 3. Undo / Redo check
    SS.UndoRemember();
    SK.GetGroup(gl)->subtype = Group::Subtype::LOFT_RULED;
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    CHECK_TRUE(SK.GetGroup(gl)->subtype == Group::Subtype::LOFT_RULED);

    SS.UndoUndo();
    CHECK_TRUE(SK.GetGroup(gl)->subtype == Group::Subtype::LOFT_SMOOTH);
    CHECK_TRUE(SK.GetGroup(gl)->loftSections.size() == 3);

    // 4. Graceful pruning: remove middle section g1 -> loft survives with 2 sections!
    SK.group.RemoveById(g1);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    Group *afterDel1 = SK.group.FindByIdNoOops(gl);
    CHECK_TRUE(afterDel1 != NULL);
    CHECK_TRUE(afterDel1->loftSections.size() == 2);
    SS.GW.activeGroup = gl;
    double volPruned = 0.0;
    CheckActiveWatertight(helper, &volPruned);
    CHECK_TRUE(volPruned > 0.0);

    // Removing another section leaves < 2 -> loft group is pruned cleanly without crash.
    SK.group.RemoveById(g2);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    CHECK_TRUE(SK.group.FindByIdNoOops(gl) == NULL);

    Platform::RemoveFile(tmpSlvs);
    Platform::RemoveFile(tmpStep);
}

namespace {

hEntity AddDatumPoint3D(Vector pos, const std::string &name) {
    if(SS.chordTolCalculated <= 0.0) {
        SS.chordTolCalculated = 0.05;
    }
    SK.RegenerateGroupOrder();
    Group *last = SK.GetGroup(*SK.groupOrder.Last());

    Group g3d = {};
    g3d.visible = true;
    g3d.name = name;
    g3d.type = Group::Type::DRAWING_3D;
    g3d.order = last->order + 1;
    SK.group.AddAndAssignId(&g3d);

    Request rp = {};
    rp.type = Request::Type::DATUM_POINT;
    rp.group = g3d.h;
    rp.workplane = Entity::FREE_IN_3D;
    SK.request.AddAndAssignId(&rp);

    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = g3d.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    hEntity hpt = rp.h.entity(0);
    SK.GetEntity(hpt)->PointForceTo(pos);

    Constraint c = {};
    c.group = g3d.h;
    c.workplane = Entity::FREE_IN_3D;
    c.type = Constraint::Type::WHERE_DRAGGED;
    c.ptA = hpt;
    SK.constraint.AddAndAssignId(&c);

    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return hpt;
}

hEntity AddLine3D(Vector p0, Vector p1, const std::string &name) {
    if(SS.chordTolCalculated <= 0.0) {
        SS.chordTolCalculated = 0.05;
    }
    SK.RegenerateGroupOrder();
    Group *last = SK.GetGroup(*SK.groupOrder.Last());

    Group g3d = {};
    g3d.visible = true;
    g3d.name = name;
    g3d.type = Group::Type::DRAWING_3D;
    g3d.order = last->order + 1;
    SK.group.AddAndAssignId(&g3d);

    Request rl = {};
    rl.type = Request::Type::LINE_SEGMENT;
    rl.group = g3d.h;
    rl.workplane = Entity::FREE_IN_3D;
    SK.request.AddAndAssignId(&rl);

    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = g3d.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    hEntity hline = rl.h.entity(0);
    Entity *el = SK.GetEntity(hline);
    SK.GetEntity(el->point[0])->PointForceTo(p0);
    SK.GetEntity(el->point[1])->PointForceTo(p1);

    for(int i = 0; i < 2; i++) {
        Constraint c = {};
        c.group = g3d.h;
        c.workplane = Entity::FREE_IN_3D;
        c.type = Constraint::Type::WHERE_DRAGGED;
        c.ptA = el->point[i];
        SK.constraint.AddAndAssignId(&c);
    }

    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return hline;
}

hGroup AddLoftFromSections(const std::vector<LoftSection> &sections,
                           Group::Subtype subtype,
                           bool closed = false,
                           Group::CombineAs comb = Group::CombineAs::UNION) {
    SK.RegenerateGroupOrder();
    Group *last = SK.GetGroup(*SK.groupOrder.Last());
    Group g = {};
    g.visible = true;
    g.color = RGBi(100, 100, 100);
    g.type = Group::Type::LOFT;
    g.subtype = subtype;
    g.meshCombine = comb;
    g.loftClosed = closed;
    g.loftStartWeight = 1.0;
    g.loftEndWeight = 1.0;
    g.order = last->order + 1;
    g.name = "loft";
    g.loftSections = sections;
    SK.group.AddAndAssignId(&g);
    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = g.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return g.h;
}

} // namespace

TEST_CASE(apex_pyramid_and_cone) {
    // 1. Ruled square pyramid: 20x20 base at z=0 -> apex at (0, 0, 15).
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, "base");
    AddRectInWorkplane(g0, 10.0, 10.0);
    hEntity apex = AddDatumPoint3D({0, 0, 15}, "apex");

    std::vector<LoftSection> secs;
    LoftSection s0 = {}; s0.group = g0;
    LoftSection s1 = {}; s1.point = apex;
    secs.push_back(s0);
    secs.push_back(s1);
    AddLoftFromSections(secs, Group::Subtype::LOFT_RULED);

    double volPyr = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volPyr);
    if(helper->failCount != fails) return;
    double expectedPyr = (1.0 / 3.0) * 400.0 * 15.0; // 2000.0
    CHECK_TRUE(fabs(volPyr - expectedPyr) / expectedPyr < 1e-3);

    // 2. Ruled circular cone: r=10 base at z=0 -> apex at (0, 0, 18).
    SS.NewFile();
    SS.chordTol = 0.1;
    hGroup c0 = AddWorkplaneSketch({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, "cbase");
    AddCircleInWorkplane(c0, 10.0);
    hEntity cApex = AddDatumPoint3D({0, 0, 18}, "capex");

    std::vector<LoftSection> csecs;
    LoftSection cs0 = {}; cs0.group = c0;
    LoftSection cs1 = {}; cs1.point = cApex;
    csecs.push_back(cs0);
    csecs.push_back(cs1);
    AddLoftFromSections(csecs, Group::Subtype::LOFT_RULED);

    double volCone = 0.0;
    fails = helper->failCount;
    CheckActiveWatertight(helper, &volCone);
    if(helper->failCount != fails) return;
    double expectedCone = (1.0 / 3.0) * PI * 100.0 * 18.0;
    CHECK_TRUE(fabs(volCone - expectedCone) / expectedCone < 0.01);
    SS.chordTol = 0.5;

    // 3. Apex at start (point -> square sketch)
    SS.NewFile();
    hEntity sApex = AddDatumPoint3D({0, 0, 0}, "sapex");
    hGroup gTop = AddWorkplaneSketch({0, 0, 12}, {1, 0, 0}, {0, 1, 0}, "top");
    AddRectInWorkplane(gTop, 6.0, 6.0);

    std::vector<LoftSection> rsecs;
    LoftSection rs0 = {}; rs0.point = sApex;
    LoftSection rs1 = {}; rs1.group = gTop;
    rsecs.push_back(rs0);
    rsecs.push_back(rs1);
    AddLoftFromSections(rsecs, Group::Subtype::LOFT_RULED);

    double volRev = 0.0;
    fails = helper->failCount;
    CheckActiveWatertight(helper, &volRev);
    if(helper->failCount != fails) return;
    double expectedRev = (1.0 / 3.0) * 144.0 * 12.0;
    CHECK_TRUE(fabs(volRev - expectedRev) / expectedRev < 1e-3);
}

TEST_CASE(smooth_dome_and_continuity_conditions) {
    // 1. Smooth dome: circle r=10 at z=0 -> apex (0,0,10) with NORMAL_TO_PROFILE
    SS.NewFile();
    hGroup c0 = AddWorkplaneSketch({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, "dome_base");
    AddCircleInWorkplane(c0, 10.0);
    hEntity dApex = AddDatumPoint3D({0, 0, 10}, "dome_apex");

    std::vector<LoftSection> dsecs;
    LoftSection ds0 = {}; ds0.group = c0;
    LoftSection ds1 = {}; ds1.point = dApex;
    dsecs.push_back(ds0);
    dsecs.push_back(ds1);
    hGroup gDome = AddLoftFromSections(dsecs, Group::Subtype::LOFT_SMOOTH);
    Group *gd = SK.GetGroup(gDome);
    gd->loftStartCond = LoftEndCondition::NORMAL_TO_PROFILE;
    gd->loftStartWeight = 1.65;
    SS.MarkGroupDirty(gDome);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double volDome = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volDome);
    if(helper->failCount != fails) return;

    // Volume must exceed cone (1/3 pi R^3) and approximate hemisphere (2/3 pi R^3).
    double vCone = (1.0 / 3.0) * PI * 1000.0;
    CHECK_TRUE(volDome > vCone * 1.4);

    // Side surface tangent at v=0 must be purely vertical (+Z).
    const SSurface &domeSide = SK.GetGroup(gDome)->thisShell.surface[0];
    Vector tu, tv;
    domeSide.TangentsAt(0.5, 0.0, &tu, &tv);
    CHECK_TRUE(tv.WithMagnitude(1.0).Dot({0, 0, 1}) > 0.9999);

    // 2. G1 TANGENT_TO_FACE off an extruded cylinder (z=-10..0, r=10)
    //    lofted smoothly to r=5 at z=15.
    SS.NewFile();
    hGroup gBase = AddWorkplaneSketch({0, 0, -10}, {1, 0, 0}, {0, 1, 0}, "cyl_sk");
    AddCircleInWorkplane(gBase, 10.0);

    Group *last = SK.GetGroup(*SK.groupOrder.Last());
    Group gext = {};
    gext.visible = true;
    gext.color = RGBi(100, 100, 100);
    gext.scale = 1.0;
    gext.type = Group::Type::EXTRUDE;
    gext.subtype = Group::Subtype::ONE_SIDED;
    gext.meshCombine = Group::CombineAs::UNION;
    gext.opA = gBase;
    gext.predef.entityB = gBase.entity(0);
    gext.order = last->order + 1;
    gext.name = "cyl";
    SK.group.AddAndAssignId(&gext);
    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = gext.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    SK.GetGroup(gext.h)->ExtrusionForceVectorTo({0, 0, 5.0}); // ONE_SIDED extrudes 2*v = 10 -> z=0
    SS.MarkGroupDirty(gext.h);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    hGroup gJoin = AddWorkplaneSketch({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, "join_sk");
    AddCircleInWorkplane(gJoin, 10.0);
    hGroup gTop = AddWorkplaneSketch({0, 0, 15}, {1, 0, 0}, {0, 1, 0}, "top_sk");
    AddCircleInWorkplane(gTop, 5.0);
    hEntity dirLine = AddLine3D({0, 0, 0}, {4, 0, 10}, "dir_line");

    std::vector<LoftSection> tsecs;
    LoftSection ts0 = {}; ts0.group = gJoin;
    LoftSection ts1 = {}; ts1.group = gTop;
    tsecs.push_back(ts0);
    tsecs.push_back(ts1);
    hGroup gG1 = AddLoftFromSections(tsecs, Group::Subtype::LOFT_SMOOTH, false,
                                     Group::CombineAs::UNION);
    Group *gg1 = SK.GetGroup(gG1);
    gg1->loftStartCond = LoftEndCondition::TANGENT_TO_FACE;
    gg1->loftStartWeight = 1.0;
    SS.MarkGroupDirty(gG1);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double volG1 = 0.0;
    fails = helper->failCount;
    CheckActiveWatertight(helper, &volG1);
    if(helper->failCount != fails) return;

    // Verify G1 continuity (< 0.1 deg) across z=0 join: loft side normal at v=0
    // must be purely radial (perpendicular to Z axis, |n.z| < sin(0.1 deg) = 0.001745).
    const SSurface &loftSide = SK.GetGroup(gG1)->thisShell.surface[0];
    Vector nJoin = loftSide.NormalAt(0.5, 0.0).WithMagnitude(1.0);
    CHECK_TRUE(fabs(nJoin.z) < 0.0017);

    // 3. DIRECTION_VECTOR with a tilted 3D line segment
    gg1 = SK.GetGroup(gG1);
    gg1->loftStartCond = LoftEndCondition::DIRECTION_VECTOR;
    gg1->loftStartDir = dirLine;
    gg1->loftStartWeight = 1.2;
    SS.MarkGroupDirty(gG1);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    CHECK_TRUE(SK.GetGroup(gG1)->loftError.how == LoftError::NONE);
    const SSurface &dirSide = SK.GetGroup(gG1)->thisShell.surface[0];
    dirSide.TangentsAt(0.5, 0.0, &tu, &tv);
    Vector expectedDir = Vector::From(4, 0, 10).WithMagnitude(1.0);
    CHECK_TRUE(tv.WithMagnitude(1.0).Dot(expectedDir) > 0.9999);
}

TEST_CASE(explicit_match_connectors) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "bot");
    std::vector<hEntity> v0 = AddRectInWorkplane(g0, 10.0, 10.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 20}, {1, 0, 0}, {0, 1, 0}, "top");
    std::vector<hEntity> v1 = AddRectInWorkplane(g1, 10.0, 10.0);

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_RULED);

    // Twist by 90 degrees via 2 explicit match connectors: v0[0]->v1[1] and v0[2]->v1[3].
    Group *loft = SK.GetGroup(gl);
    LoftConnector c0 = {};
    c0.points.push_back(v0[0]);
    c0.points.push_back(v1[1]);
    LoftConnector c1 = {};
    c1.points.push_back(v0[2]);
    c1.points.push_back(v1[3]);
    loft->loftConnectors.push_back(c0);
    loft->loftConnectors.push_back(c1);
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double volTwisted = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volTwisted);
    if(helper->failCount != fails) return;

    loft = SK.GetGroup(gl);
    CHECK_TRUE(loft->loftConnectorPreview.size() == 2);
    CHECK_TRUE(loft->loftConnectorPreview[0].size() == 2);
    // 90-degree twisted square prism has smaller volume than untwisted cube (8000).
    CHECK_TRUE(volTwisted > 4000.0 && volTwisted < 7600.0);

    // Save/load roundtrip preserves connectors, weights, and end conditions.
    Platform::Path tmpSlvs = helper->GetAssetPath(__FILE__, "loft_e3_roundtrip.slvs", "out");
    loft->loftStartCond = LoftEndCondition::NORMAL_TO_PROFILE;
    loft->loftStartWeight = 1.35;
    CHECK_TRUE(SS.SaveToFile(tmpSlvs));
    CHECK_TRUE(SS.LoadFromFile(tmpSlvs));
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    Group *reloaded = SK.group.FindByIdNoOops(gl);
    CHECK_TRUE(reloaded != NULL);
    CHECK_TRUE(reloaded->loftConnectors.size() == 2);
    CHECK_TRUE(reloaded->loftStartCond == LoftEndCondition::NORMAL_TO_PROFILE);
    CHECK_TRUE(fabs(reloaded->loftStartWeight - 1.35) < 1e-6);
    Platform::RemoveFile(tmpSlvs);

    // Crossing connectors (3 connectors out of cyclic order) must error cleanly!
    LoftConnector c2 = {};
    c2.points.push_back(v0[1]);
    c2.points.push_back(v1[0]); // crosses c0 (v0[0]->v1[1]) and c1 (v0[2]->v1[3])!
    reloaded->loftConnectors.push_back(c2);
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    CHECK_TRUE(SK.GetGroup(gl)->loftError.how == LoftError::CONNECTOR_INVALID);
}

namespace {

hEntity AddCubic3D(Vector p0, Vector p1, Vector p2, Vector p3, const std::string &name) {
    if(SS.chordTolCalculated <= 0.0) {
        SS.chordTolCalculated = 0.05;
    }
    SK.RegenerateGroupOrder();
    Group *last = SK.GetGroup(*SK.groupOrder.Last());

    Group g3d = {};
    g3d.visible = true;
    g3d.name = name;
    g3d.type = Group::Type::DRAWING_3D;
    g3d.order = last->order + 1;
    SK.group.AddAndAssignId(&g3d);

    Request rc = {};
    rc.type = Request::Type::CUBIC;
    rc.group = g3d.h;
    rc.workplane = Entity::FREE_IN_3D;
    SK.request.AddAndAssignId(&rc);

    SK.RegenerateGroupOrder();
    SS.GW.activeGroup = g3d.h;
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    hEntity hcub = rc.h.entity(0);
    Entity *ec = SK.GetEntity(hcub);
    Vector pts[4] = { p0, p1, p2, p3 };
    for(int i = 0; i < 4; i++) {
        SK.GetEntity(ec->point[i])->PointForceTo(pts[i]);
        Constraint c = {};
        c.group = g3d.h;
        c.workplane = Entity::FREE_IN_3D;
        c.type = Constraint::Type::WHERE_DRAGGED;
        c.ptA = ec->point[i];
        SK.constraint.AddAndAssignId(&c);
    }

    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    return hcub;
}

double MinDistToShellCurves(SShell &sh, Vector target) {
    double best = 1e30;
    for(const SCurve &sc : sh.curve) {
        for(const SCurvePt &pt : sc.pts) {
            double d = pt.p.Minus(target).Magnitude();
            if(d < best) best = d;
        }
        if(sc.isExact && sc.exact.deg >= 1) {
            double t = 0.0;
            sc.exact.ClosestPointTo(target, &t, /*mustConverge=*/false);
            if(t < 0.0) t = 0.0;
            if(t > 1.0) t = 1.0;
            double d = sc.exact.PointAt(t).Minus(target).Magnitude();
            if(d < best) best = d;
        }
    }
    return best;
}

} // namespace

TEST_CASE(guide_rails_two_and_four_rail_gordon) {
    // 1. Two-rail bulged loft between two 20x20 squares at z=0 and z=30.
    //    Rails bow outward in +/-X at mid-height (z=15, x=+/-16).
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "bot");
    AddRectInWorkplane(g0, 10.0, 10.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 30}, {1, 0, 0}, {0, 1, 0}, "top");
    AddRectInWorkplane(g1, 10.0, 10.0);

    // Cubic with P0=(10,0,0), P1=(18,0,10), P2=(18,0,20), P3=(10,0,30) has midpoint (16, 0, 15).
    hEntity railPosX = AddCubic3D({ 10, 0, 0}, { 18, 0, 10}, { 18, 0, 20}, { 10, 0, 30}, "railR");
    hEntity railNegX = AddCubic3D({-10, 0, 0}, {-18, 0, 10}, {-18, 0, 20}, {-10, 0, 30}, "railL");

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH);

    Group *loft = SK.GetGroup(gl);
    loft->loftPathMode = LoftPathMode::GUIDE_RAILS;
    LoftGuideRail r0 = {}; r0.curves.push_back(railPosX);
    LoftGuideRail r1 = {}; r1.curves.push_back(railNegX);
    loft->loftGuides.push_back(r0);
    loft->loftGuides.push_back(r1);
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double vol2Rail = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol2Rail);
    if(helper->failCount != fails) return;

    // Bulged solid must exceed unguided 20x20x30 = 12000 prism volume.
    CHECK_TRUE(vol2Rail > 14000.0);
    // Surface boundary must interpolate both rail midpoints to < 1e-4 mm!
    loft = SK.GetGroup(gl);
    CHECK_TRUE(MinDistToShellCurves(loft->thisShell, { 16, 0, 15}) < 1e-4);
    CHECK_TRUE(MinDistToShellCurves(loft->thisShell, {-16, 0, 15}) < 1e-4);

    // Save / load roundtrip + STEP export of guide-rail loft
    Platform::Path tmpSlvs = helper->GetAssetPath(__FILE__, "loft_rails_rt.slvs", "out");
    Platform::Path tmpStep = helper->GetAssetPath(__FILE__, "loft_rails_exp.step", "out");
    CHECK_TRUE(SS.SaveToFile(tmpSlvs));
    CHECK_TRUE(SS.LoadFromFile(tmpSlvs));
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    SS.GW.activeGroup = gl;
    Group *reloaded = SK.group.FindByIdNoOops(gl);
    CHECK_TRUE(reloaded != NULL);
    CHECK_TRUE(reloaded->loftPathMode == LoftPathMode::GUIDE_RAILS);
    CHECK_TRUE(reloaded->loftGuides.size() == 2);
    double volRt = 0.0;
    CheckActiveWatertight(helper, &volRt);
    CHECK_TRUE(fabs(volRt - vol2Rail) / vol2Rail < 1e-4);

    StepFileWriter step = {};
    step.ExportSurfacesTo(tmpStep);
    std::string stepText;
    CHECK_TRUE(ReadFile(tmpStep, &stepText));
    CHECK_TRUE(stepText.find("CLOSED_SHELL") != std::string::npos);
    Platform::RemoveFile(tmpSlvs);
    Platform::RemoveFile(tmpStep);

    // 2. Four-rail bulged circular vase (r=10 at z=0,24; 4 symmetric bowed rails bulging to r=14.5).
    SS.NewFile();
    hGroup c0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "cbot");
    AddCircleInWorkplane(c0, 10.0);
    hGroup c1 = AddWorkplaneSketch({0, 0, 24}, {1, 0, 0}, {0, 1, 0}, "ctop");
    AddCircleInWorkplane(c1, 10.0);

    hEntity cr0 = AddCubic3D({ 10,   0, 0}, { 16,   0, 8}, { 16,   0, 16}, { 10,   0, 24}, "cr0");
    hEntity cr1 = AddCubic3D({  0,  10, 0}, {  0,  16, 8}, {  0,  16, 16}, {  0,  10, 24}, "cr1");
    hEntity cr2 = AddCubic3D({-10,   0, 0}, {-16,   0, 8}, {-16,   0, 16}, {-10,   0, 24}, "cr2");
    hEntity cr3 = AddCubic3D({  0, -10, 0}, {  0, -16, 8}, {  0, -16, 16}, {  0, -10, 24}, "cr3");

    std::vector<hGroup> csecs;
    csecs.push_back(c0);
    csecs.push_back(c1);
    hGroup g4 = AddLoftGroup(csecs, Group::Subtype::LOFT_SMOOTH);
    Group *lg4 = SK.GetGroup(g4);
    lg4->loftPathMode = LoftPathMode::GUIDE_RAILS;
    hEntity crs[4] = { cr0, cr1, cr2, cr3 };
    for(int i = 0; i < 4; i++) {
        LoftGuideRail r = {};
        r.curves.push_back(crs[i]);
        lg4->loftGuides.push_back(r);
    }
    SS.MarkGroupDirty(g4);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double vol4Rail = 0.0;
    fails = helper->failCount;
    CheckActiveWatertight(helper, &vol4Rail);
    if(helper->failCount != fails) return;

    double volCyl = PI * 100.0 * 24.0;
    CHECK_TRUE(vol4Rail > volCyl * 1.3);
    lg4 = SK.GetGroup(g4);
    CHECK_TRUE(MinDistToShellCurves(lg4->thisShell, {14.5, 0, 12}) < 1e-4);
    CHECK_TRUE(MinDistToShellCurves(lg4->thisShell, {0, 14.5, 12}) < 1e-4);

    // 3. Unpierced guide rail produces RAIL_DOES_NOT_PIERCE cleanly without crashing!
    hEntity badRail = AddLine3D({50, 0, 0}, {50, 0, 24}, "bad_rail");
    // Move badRail before g4? Create a fresh loft referencing badRail!
    hGroup gBad = AddLoftGroup(csecs, Group::Subtype::LOFT_SMOOTH);
    Group *lgBad = SK.GetGroup(gBad);
    lgBad->loftPathMode = LoftPathMode::GUIDE_RAILS;
    LoftGuideRail rb = {}; rb.curves.push_back(badRail);
    lgBad->loftGuides.push_back(rb);
    SS.MarkGroupDirty(gBad);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    CHECK_TRUE(SK.GetGroup(gBad)->loftError.how == LoftError::RAIL_DOES_NOT_PIERCE);
}

TEST_CASE(guide_rail_single_rail_curved) {
    SS.NewFile();
    hGroup g0 = AddWorkplaneSketch({0, 0, 0},  {1, 0, 0}, {0, 1, 0}, "bot");
    AddRectInWorkplane(g0, 8.0, 8.0);
    hGroup g1 = AddWorkplaneSketch({0, 0, 24}, {1, 0, 0}, {0, 1, 0}, "top");
    AddRectInWorkplane(g1, 6.0, 6.0);

    // Single curved cubic rail connecting (+8, 0, 0) to (+6, 0, 24) bowing out to X=+14
    hEntity rail = AddCubic3D({8, 0, 0}, {16, 0, 8}, {16, 0, 16}, {6, 0, 24}, "single_rail");

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH);
    Group *loft = SK.GetGroup(gl);
    loft->loftPathMode = LoftPathMode::GUIDE_RAILS;
    LoftGuideRail r = {}; r.curves.push_back(rail);
    loft->loftGuides.push_back(r);
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double vol = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &vol);
    if(helper->failCount != fails) return;

    // Exact midpoint of cubic (8,0,0)-(16,0,8)-(16,0,16)-(6,0,24) at t=0.5 is (13.75, 0, 12).
    loft = SK.GetGroup(gl);
    CHECK_TRUE(MinDistToShellCurves(loft->thisShell, {13.75, 0, 12}) < 1e-4);
    CHECK_TRUE(vol > 4000.0 && vol < 6500.0);
}

TEST_CASE(centerline_3d_s_curve_rmf_and_override) {
    SS.NewFile();
    // 3D S-curve centerline with an exact inflection point (curvature == 0) at midpoint (10, 0, 15)!
    // Start tangent at (0,0,0) is +Z; end tangent at (20,0,30) is +Z.
    hGroup g0 = AddWorkplaneSketch({ 0, 0,  0}, {1, 0, 0}, {0, 1, 0}, "start_sk");
    AddRectInWorkplane(g0, 4.0, 2.0);
    hGroup g1 = AddWorkplaneSketch({20, 0, 30}, {1, 0, 0}, {0, 1, 0}, "end_sk");
    AddRectInWorkplane(g1, 3.0, 1.5);

    hEntity spine = AddCubic3D({0, 0, 0}, {0, 0, 15}, {20, 0, 15}, {20, 0, 30}, "s_curve");

    std::vector<hGroup> secs;
    secs.push_back(g0);
    secs.push_back(g1);
    hGroup gl = AddLoftGroup(secs, Group::Subtype::LOFT_SMOOTH);
    Group *loft = SK.GetGroup(gl);
    loft->loftPathMode = LoftPathMode::CENTERLINE;
    loft->loftCenterline.push_back(spine);
    loft->loftCenterlineSections = 0; // Auto adaptive RMF stations
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    double volAuto = 0.0;
    size_t fails = helper->failCount;
    CheckActiveWatertight(helper, &volAuto);
    if(helper->failCount != fails) return;

    // Cross-sectional area transitions from 8x4=32 to 6x3=18 (avg ~24.7),
    // spine arc length is ~37.5 mm -> expected volume ~900..960 mm^3 (no pinch/Frenet flip!).
    CHECK_TRUE(volAuto > 800.0 && volAuto < 1050.0);

    // Check zero Frenet flip: at midpoint (10, 0, 15), the bounding box of the mesh in Y
    // stays symmetric around +/-1.75 (not collapsed to 0 from a 180-deg twist!).
    double maxYMid = 0.0;
    loft = SK.GetGroup(gl);
    for(const STriangle &tr : loft->displayMesh.l) {
        Vector pts[3] = { tr.a, tr.b, tr.c };
        for(int i = 0; i < 3; i++) {
            if(fabs(pts[i].z - 15.0) < 2.0 && fabs(pts[i].y) > maxYMid) {
                maxYMid = fabs(pts[i].y);
            }
        }
    }
    CHECK_TRUE(maxYMid > 1.5 && maxYMid < 2.1);

    // Manual section count override + save/load roundtrip
    loft->loftCenterlineSections = 12;
    SS.MarkGroupDirty(gl);
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    double volManual = 0.0;
    CheckActiveWatertight(helper, &volManual);
    CHECK_TRUE(fabs(volManual - volAuto) / volAuto < 0.03);

    Platform::Path tmpSlvs = helper->GetAssetPath(__FILE__, "loft_cline_rt.slvs", "out");
    CHECK_TRUE(SS.SaveToFile(tmpSlvs));
    CHECK_TRUE(SS.LoadFromFile(tmpSlvs));
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);
    Group *reloaded = SK.group.FindByIdNoOops(gl);
    CHECK_TRUE(reloaded != NULL);
    CHECK_TRUE(reloaded->loftPathMode == LoftPathMode::CENTERLINE);
    CHECK_TRUE(reloaded->loftCenterline.size() == 1);
    CHECK_TRUE(reloaded->loftCenterlineSections == 12);
    Platform::RemoveFile(tmpSlvs);
}

