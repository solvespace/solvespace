#include "solvespace.h"

#include "harness.h"

static SSurface MakeBilinear(Vector p00, Vector p10, Vector p01, Vector p11) {
    SSurface s = {};
    s.degm = 1;
    s.degn = 1;
    s.ctrl[0][0] = p00;
    s.ctrl[1][0] = p10;
    s.ctrl[0][1] = p01;
    s.ctrl[1][1] = p11;
    s.weight[0][0] = 1.0;
    s.weight[1][0] = 1.0;
    s.weight[0][1] = 1.0;
    s.weight[1][1] = 1.0;
    return s;
}

// Build a watertight closed shell between two 4-vertex polygons (bottom CCW in
// z=0, top CCW in z=h) using degree (1,1) bilinear side patches and planar caps.
static void MakeQuadLoftShell(SShell *sh, const Vector bot[4], const Vector top[4]) {
    RgbaColor color = RGBi(100, 100, 100);

    // Bottom cap: outward normal is -Z.
    // FromPlane(pt, u, v) has ctrl[0][1]=pt+u, ctrl[1][0]=pt+v, so Normal = v x u.
    SSurface sBot = SSurface::FromPlane({-50, -50, bot[0].z}, {100, 0, 0}, {0, 100, 0});
    sBot.color = color;
    // NormalAt = (0,100,0) x (100,0,0) = (0,0,-10000) -> -Z (outward).
    hSSurface hBot = sh->surface.AddAndAssignId(&sBot);

    // Top cap: outward normal is +Z.
    SSurface sTop = SSurface::FromPlane({-50, -50, top[0].z}, {0, 100, 0}, {100, 0, 0});
    sTop.color = color;
    // NormalAt = (100,0,0) x (0,100,0) = (0,0,+10000) -> +Z (outward).
    hSSurface hTop = sh->surface.AddAndAssignId(&sTop);

    hSSurface hSide[4];
    for(int i = 0; i < 4; i++) {
        int ni = (i + 1) % 4;
        // u runs along bottom edge bot[i]->bot[ni], v runs bottom->top.
        // Normal = tu x tv points outward for CCW loops as z increases.
        SSurface side = MakeBilinear(bot[i], bot[ni], top[i], top[ni]);
        side.color = color;
        hSide[i] = sh->surface.AddAndAssignId(&side);
    }

    auto addEdge = [&](Vector a, Vector b, hSSurface sA, bool backA, hSSurface sB, bool backB) {
        SCurve sc = {};
        sc.isExact = true;
        sc.exact = SBezier::From(a, b);
        sc.exact.MakePwlInto(&sc.pts);
        sc.surfA = sA;
        sc.surfB = sB;
        hSCurve hc = sh->curve.AddAndAssignId(&sc);

        STrimBy tbA = STrimBy::EntireCurve(sh, hc, backA);
        sh->surface.FindById(sA)->trim.Add(&tbA);
        STrimBy tbB = STrimBy::EntireCurve(sh, hc, backB);
        sh->surface.FindById(sB)->trim.Add(&tbB);
    };

    // Trim orientation convention in SolveSpace (see SShell::MakeFromExtrusionOf):
    // When looking against the outward normal (from outside), trims run CW in UV?
    // Verify via Extrusion convention:
    //   On sBot (normal -Z): from outside (-Z looking +Z), CCW in XY is CW in view.
    //   On side (u: bot[i]->bot[ni], v: bot->top, normal tu x tv):
    //     In UV space, UvTriangulateInto expects CCW in (u,v) -> FlipNormal flips it,
    //     matching MakeFromExtrusionOf:
    //       bottom curve (u:0->1 at v=0): backwards=true on side, false on bot
    //       top curve    (u:0->1 at v=1): backwards=false on side, true on top
    //       left curve   (v:0->1 at u=0): backwards=false on side[i], true on side[i-1]
    for(int i = 0; i < 4; i++) {
        int ni = (i + 1) % 4;
        int pi = (i + 3) % 4;
        // Bottom edge bot[i] -> bot[ni]
        addEdge(bot[i], bot[ni], hBot, /*backA=*/false, hSide[i], /*backB=*/true);
        // Top edge top[i] -> top[ni]
        addEdge(top[i], top[ni], hTop, /*backA=*/true, hSide[i], /*backB=*/false);
        // Vertical/skew seam edge bot[i] -> top[i]
        addEdge(bot[i], top[i], hSide[pi], /*backA=*/true, hSide[i], /*backB=*/false);
    }
}

static void MakeBoxShell(SShell *sh, double x0, double x1, double y0, double y1,
                         double z0, double z1) {
    Vector bot[4] = { {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0} };
    Vector top[4] = { {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1} };
    MakeQuadLoftShell(sh, bot, top);
}

static void CheckShellWatertight(Test::Helper *helper, SShell *sh, double *volume,
                                 int *triCount = NULL) {
    SMesh m = {};
    sh->TriangulateInto(&m);
    CHECK_FALSE(m.l.IsEmpty());

    SEdgeList el = {};
    bool inters = false, leaks = false;
    SKdNode::From(&m)->MakeCertainEdgesInto(&el,
        EdgeKind::NAKED_OR_SELF_INTER, /*coplanarIsInter=*/true, &inters, &leaks);
    bool noEdges = el.l.IsEmpty();
    el.Clear();

    if(volume) *volume = m.CalculateVolume();
    if(triCount) *triCount = m.l.n;
    m.Clear();

    CHECK_FALSE(inters);
    CHECK_FALSE(leaks);
    CHECK_TRUE(noEdges);
}

TEST_CASE(is_planar_classification) {
    SSurface rect = MakeBilinear({0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {10, 10, 0});
    CHECK_TRUE(rect.IsPlanar());

    // Skewed parallelogram is still affine -> planar.
    SSurface para = MakeBilinear({0, 0, 0}, {10, 0, 0}, {3, 10, 0}, {13, 10, 0});
    CHECK_TRUE(para.IsPlanar());

    // Non-affine bilinear trapezoid and degenerate triangle have nonlinear UV
    // maps, so IsPlanar() must return false to avoid corrupting planar fast paths.
    SSurface trap = MakeBilinear({0, 0, 0}, {20, 0, 0}, {5, 10, 0}, {15, 10, 0});
    CHECK_FALSE(trap.IsPlanar());

    SSurface tri = MakeBilinear({0, 0, 0}, {10, 0, 0}, {5, 10, 0}, {5, 10, 0});
    CHECK_FALSE(tri.IsPlanar());

    SSurface hypar = MakeBilinear({0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {10, 10, 5});
    CHECK_FALSE(hypar.IsPlanar());

    SSurface colinear = MakeBilinear({0, 0, 0}, {10, 0, 0}, {20, 0, 0}, {30, 0, 0});
    CHECK_FALSE(colinear.IsPlanar());
}

TEST_CASE(hyperbolic_paraboloid_raycast) {
    SS.chordTolCalculated = 0.05;

    // z(u, v) = 5 * u * v; at (u, v) = (0.5, 0.5) the surface passes through (5, 5, 1.25).
    SSurface hypar = MakeBilinear({0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {10, 10, 5});
    CHECK_FALSE(hypar.IsPlanar());

    List<SInter> l = {};
    hypar.AllPointsIntersecting({5, 5, -10}, {5, 5, 10}, &l,
        /*asSegment=*/true, /*trimmed=*/false, /*inclTangent=*/false);
    size_t n = l.n;
    Vector hit = (n == 1) ? l[0].p : Vector{0, 0, 0};
    l.Clear();

    CHECK_TRUE(n == 1);
    CHECK_EQ_EPS(hit.x, 5.0);
    CHECK_EQ_EPS(hit.y, 5.0);
    CHECK_EQ_EPS(hit.z, 1.25);
}

TEST_CASE(twisted_bilinear_shell_triangulate_and_boolean) {
    SS.chordTolCalculated = 0.05;
    SS.maxSegments = 20;

    // 20x20 square at z=0 lofted to 20x20 square rotated 45 deg at z=20.
    const double s = 10.0, h = 20.0;
    const double c = cos(PI / 4.0), sn = sin(PI / 4.0);
    Vector bot[4] = { {-s, -s, 0}, {s, -s, 0}, {s, s, 0}, {-s, s, 0} };
    Vector top[4];
    for(int i = 0; i < 4; i++) {
        top[i] = { bot[i].x * c - bot[i].y * sn,
                   bot[i].x * sn + bot[i].y * c,
                   h };
    }

    SShell twisted = {};
    MakeQuadLoftShell(&twisted, bot, top);
    // Caps are planar; all 4 twisted side faces must be classified non-planar.
    CHECK_TRUE(twisted.surface[0].IsPlanar());
    CHECK_TRUE(twisted.surface[1].IsPlanar());
    for(int i = 2; i < 6; i++) {
        CHECK_FALSE(twisted.surface[i].IsPlanar());
    }

    double vol = 0.0;
    int triCount = 0;
    size_t fails = helper->failCount;
    CheckShellWatertight(helper, &twisted, &vol, &triCount);
    if(helper->failCount != fails) {
        twisted.Clear();
        return;
    }

    // Twisted side faces must be grid-subdivided (far more than 2 triangles/face).
    CHECK_TRUE(triCount > 40);
    // Analytical volume of twisted square prism: (h * side^2 / 3) * (2 + cos(theta)).
    double expectedVol = (h * (2*s) * (2*s) / 3.0) * (2.0 + c);
    CHECK_TRUE(fabs(vol - expectedVol) / expectedVol < 0.01);

    // Subtract a box cutting directly through one of the twisted hyperbolic paraboloid sides.
    SShell cutter = {};
    MakeBoxShell(&cutter, 2.0, 20.0, -5.0, 5.0, 5.0, 15.0);

    SShell diff = {};
    diff.MakeFromDifferenceOf(&twisted, &cutter);
    bool boolFailed = diff.booleanFailed;
    double diffVol = 0.0;
    fails = helper->failCount;
    CheckShellWatertight(helper, &diff, &diffVol);

    diff.Clear();
    cutter.Clear();
    twisted.Clear();

    CHECK_FALSE(boolFailed);
    if(helper->failCount != fails) return;
    CHECK_TRUE(diffVol > 0.0 && diffVol < vol - 100.0);
}

static SSurface MakeAffinePlanarQuad(Vector p00, Vector p10, Vector p01, Vector p11) {
    // Match SolveSpace's planar representation (see MakeFirstOrderRevolvedSurfaces):
    // a flat trapezoid or triangle is represented as an affine FromPlane patch
    // spanning all four corners, trimmed by its exact boundary SCurves.
    Vector pts[4] = { p00, p10, p01, p11 };
    Vector n = p10.Minus(p00).Cross(p01.Minus(p00));
    if(n.Magnitude() < LENGTH_EPS * LENGTH_EPS) {
        n = p10.Minus(p11).Cross(p01.Minus(p11));
    }
    n = n.WithMagnitude(1.0);
    // FromPlane(orig, u, v) has NormalAt = v x u; pick u, v so v x u = +n.
    Vector v = n.Normal(0).WithMagnitude(1.0);
    Vector u = n.Cross(v).WithMagnitude(1.0);
    double umin = VERY_POSITIVE, umax = VERY_NEGATIVE;
    double vmin = VERY_POSITIVE, vmax = VERY_NEGATIVE;
    for(int i = 0; i < 4; i++) {
        Vector d = pts[i].Minus(p00);
        umin = min(umin, d.Dot(u));
        umax = max(umax, d.Dot(u));
        vmin = min(vmin, d.Dot(v));
        vmax = max(vmax, d.Dot(v));
    }
    double pad = max(umax - umin, vmax - vmin) * 0.05 + 1e-3;
    umin -= pad; umax += pad;
    vmin -= pad; vmax += pad;
    Vector orig = p00.Plus(u.ScaledBy(umin)).Plus(v.ScaledBy(vmin));
    return SSurface::FromPlane(orig, u.ScaledBy(umax - umin), v.ScaledBy(vmax - vmin));
}

TEST_CASE(planar_trapezoid_frustum_boolean) {
    SS.chordTolCalculated = 0.05;
    SS.maxSegments = 20;

    // Square frustum: 20x20 at z=0 -> 10x10 at z=20 (4 coplanar trapezoid sides
    // parameterized as affine planes, matching SolveSpace's planar invariant).
    Vector bot[4] = { {-10, -10, 0}, {10, -10, 0}, {10, 10, 0}, {-10, 10, 0} };
    Vector top[4] = { {-5, -5, 20},  {5, -5, 20},  {5, 5, 20},  {-5, 5, 20} };

    SShell frustum = {};
    MakeQuadLoftShell(&frustum, bot, top);
    for(int i = 0; i < 4; i++) {
        int ni = (i + 1) % 4;
        SSurface *side = &frustum.surface[2 + i];
        SSurface affine = MakeAffinePlanarQuad(bot[i], bot[ni], top[i], top[ni]);
        side->degm = affine.degm;
        side->degn = affine.degn;
        for(int r = 0; r <= 1; r++) {
            for(int c = 0; c <= 1; c++) {
                side->ctrl[r][c] = affine.ctrl[r][c];
                side->weight[r][c] = affine.weight[r][c];
            }
        }
    }
    for(int i = 0; i < 6; i++) {
        CHECK_TRUE(frustum.surface[i].IsPlanar());
    }

    double vol = 0.0;
    size_t fails = helper->failCount;
    CheckShellWatertight(helper, &frustum, &vol);
    if(helper->failCount != fails) {
        frustum.Clear();
        return;
    }
    // Exact frustum volume: (h/3) * (A1 + A2 + sqrt(A1*A2)) = (20/3)*(400 + 100 + 200).
    CHECK_EQ_EPS(vol / (14000.0 / 3.0), 1.0);

    // Subtract a transverse box cutting through two trapezoidal side faces.
    SShell cutter = {};
    MakeBoxShell(&cutter, -20.0, 20.0, -3.0, 3.0, 6.0, 14.0);

    SShell diff = {};
    diff.MakeFromDifferenceOf(&frustum, &cutter);
    bool boolFailed = diff.booleanFailed;
    double diffVol = 0.0;
    fails = helper->failCount;
    CheckShellWatertight(helper, &diff, &diffVol);

    diff.Clear();
    cutter.Clear();
    frustum.Clear();

    CHECK_FALSE(boolFailed);
    if(helper->failCount != fails) return;
    // Subtracted slot is 6 wide in y, 8 tall in z (6..14), average x-width 15 -> 720.
    double expectedDiff = (14000.0 / 3.0) - 720.0;
    CHECK_TRUE(fabs(diffVol - expectedDiff) / expectedDiff < 0.01);
}
