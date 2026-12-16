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
