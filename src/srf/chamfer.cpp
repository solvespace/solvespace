//-----------------------------------------------------------------------------
// NURBS shell chamfer and fillet operations using exact swept/extruded
// NURBS cutters and SolveSpace's exact surface-surface Boolean engine.
//-----------------------------------------------------------------------------
#include "solvespace.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace SolveSpace {

//-----------------------------------------------------------------------------
// Helper: find an SCurve in `shell` matching edge endpoints (v1, v2).
// Pass 1: exact endpoint match (either direction).
// Pass 2: collinear max-overlap match (for edges already shortened by prior
//         chamfer/fillet operations at one or both ends).
//-----------------------------------------------------------------------------
static hSCurve FindSCurveByEdgeEndpoints(SShell *shell, Vector v1, Vector v2) {
    // Pass 1: exact endpoint match
    for(SCurve &sc : shell->curve) {
        if(sc.pts.n < 2) continue;
        Vector first = sc.pts[0].p;
        Vector last  = sc.pts[sc.pts.n - 1].p;
        if((first.Equals(v1) && last.Equals(v2)) ||
           (first.Equals(v2) && last.Equals(v1))) {
            return sc.h;
        }
    }

    // Pass 2: collinear overlap fallback
    Vector edgeDir = v2.Minus(v1);
    double edgeLen = edgeDir.Magnitude();
    if(edgeLen > LENGTH_EPS) {
        Vector edgeUnit = edgeDir.ScaledBy(1.0 / edgeLen);
        hSCurve bestMatch = { 0 };
        double bestOverlap = -1.0;

        for(SCurve &sc : shell->curve) {
            if(sc.pts.n < 2) continue;
            // Must be a straight edge (all points collinear with v1..v2)
            Vector first = sc.pts[0].p;
            Vector last  = sc.pts[sc.pts.n - 1].p;

            double tf = first.Minus(v1).Dot(edgeUnit);
            Vector projF = v1.Plus(edgeUnit.ScaledBy(tf));
            if(!first.Equals(projF)) continue;

            double tl = last.Minus(v1).Dot(edgeUnit);
            Vector projL = v1.Plus(edgeUnit.ScaledBy(tl));
            if(!last.Equals(projL)) continue;

            if(fabs(tf - tl) < LENGTH_EPS) continue;

            double lo = std::min(tf, tl);
            double hi = std::max(tf, tl);
            double overlap = std::min(hi, edgeLen) - std::max(lo, 0.0);
            if(overlap < LENGTH_EPS) continue;

            // Verify midpoint of curve is also on the line (reject curved arcs
            // whose endpoints happen to lie on the line)
            if(sc.pts.n > 2) {
                Vector mid = sc.pts[sc.pts.n / 2].p;
                double tm = mid.Minus(v1).Dot(edgeUnit);
                if(!mid.Equals(v1.Plus(edgeUnit.ScaledBy(tm)))) continue;
            }

            if(overlap > bestOverlap) {
                bestOverlap = overlap;
                bestMatch = sc.h;
            }
        }
        return bestMatch;
    }

    return { 0 };
}

//-----------------------------------------------------------------------------
// Helper: resolve edge entity (or face pair in legacy mode) to
// (hSharedSC, hSurf1, hSurf2) and original untrimmed endpoints (origV1, origV2).
//-----------------------------------------------------------------------------
static bool ResolveEdgeAndSurfaces(SShell *src, Group *g, Sketch *sketch,
                                   hSCurve *hSharedSC,
                                   hSSurface *hSurf1, hSSurface *hSurf2,
                                   Vector *origV1, Vector *origV2,
                                   bool *hasOrigEndpoints)
{
    hEntity entityB = g->predef.entityB;
    hEntity entityC = g->predef.entityC;
    *hSharedSC = { 0 };
    *hSurf1    = { 0 };
    *hSurf2    = { 0 };
    *hasOrigEndpoints = false;

    if(entityC.v == 0) {
        // Edge-based mode: entityB is a LINE_SEGMENT entity
        Entity *e = sketch->entity.FindByIdNoOops(entityB);
        if(!e || !e->HasEndpoints()) return false;
        Vector ev1 = e->EndpointStart();
        Vector ev2 = e->EndpointFinish();

        *hSharedSC = FindSCurveByEdgeEndpoints(src, ev1, ev2);
        if(hSharedSC->v == 0) return false;

        SCurve *sc = src->curve.FindById(*hSharedSC);
        *hSurf1 = sc->surfA;
        *hSurf2 = sc->surfB;
        *origV1 = ev1;
        *origV2 = ev2;
        *hasOrigEndpoints = true;
        return (hSurf1->v != 0 && hSurf2->v != 0);
    } else {
        // Legacy face-based mode: entityB and entityC are face entity handles.
        // Pick the longest shared straight SCurve between any surface pair
        // tagged with entityB and entityC.
        double bestLen = -1.0;
        for(SCurve &sc : src->curve) {
            if(sc.pts.n < 2) continue;
            if(sc.surfA.v == 0 || sc.surfB.v == 0) continue;
            SSurface *sA = src->surface.FindByIdNoOops(sc.surfA);
            SSurface *sB = src->surface.FindByIdNoOops(sc.surfB);
            if(!sA || !sB) continue;

            bool matchFwd = (sA->face == entityB.v && sB->face == entityC.v);
            bool matchRev = (sA->face == entityC.v && sB->face == entityB.v);
            if(!matchFwd && !matchRev) continue;

            double len = sc.pts[sc.pts.n - 1].p.Minus(sc.pts[0].p).Magnitude();
            if(len > bestLen) {
                bestLen    = len;
                *hSharedSC = sc.h;
                *hSurf1    = matchFwd ? sc.surfA : sc.surfB;
                *hSurf2    = matchFwd ? sc.surfB : sc.surfA;
            }
        }
        return (hSharedSC->v != 0 && hSurf1->v != 0 && hSurf2->v != 0);
    }
}

//-----------------------------------------------------------------------------
// Helper: compute unit inward direction `d` lying in planar surface `surf`,
// perpendicular to edge tangent `t`, pointing INTO the interior of `surf`
// away from edge (scV1..scV2).
//
// Uses incident trim edges at scV1/scV2 first (exact even for non-convex faces
// such as L-brackets or faces with cutouts), falling back to off-line trim
// vertex centroid and then control-point centroid.
//-----------------------------------------------------------------------------
static Vector ComputeInwardDirection(SShell *src, SSurface *surf, hSCurve hSharedSC,
                                     Vector scV1, Vector scV2, Vector t, Vector n)
{
    Vector d = n.Cross(t).WithMagnitude(1.0);

    // Pass 1: find trim curves of `surf` incident to scV1 or scV2 (other than hSharedSC)
    double bestProj = 0.0;
    double bestSign = 0.0;
    for(STrimBy &stb : surf->trim) {
        if(stb.curve == hSharedSC) continue;
        SCurve *sc = src->curve.FindByIdNoOops(stb.curve);
        if(!sc || sc->pts.n < 2) continue;

        auto considerVec = [&](Vector dir) {
            double mag = dir.Magnitude();
            if(mag < LENGTH_EPS) return;
            double proj = dir.ScaledBy(1.0 / mag).Dot(d);
            if(fabs(proj) > bestProj) {
                bestProj = fabs(proj);
                bestSign = (proj >= 0.0) ? 1.0 : -1.0;
            }
        };

        // Check actual departure direction along curve pts from scV1 or scV2
        Vector p0 = sc->pts[0].p;
        Vector p1 = sc->pts[1].p;
        Vector pN = sc->pts[sc->pts.n - 1].p;
        Vector pPrev = sc->pts[sc->pts.n - 2].p;

        if(p0.Equals(scV1) || p0.Equals(scV2)) {
            considerVec(p1.Minus(p0));
        }
        if(pN.Equals(scV1) || pN.Equals(scV2)) {
            considerVec(pPrev.Minus(pN));
        }
    }

    if(bestProj > 1e-4) {
        return d.ScaledBy(bestSign);
    }

    // Pass 2: average of all trim endpoints off the shared edge line
    Vector sum = { 0, 0, 0 };
    int count = 0;
    for(STrimBy &stb : surf->trim) {
        Vector pts[2] = { stb.start, stb.finish };
        for(int k = 0; k < 2; k++) {
            Vector rel = pts[k].Minus(scV1);
            double along = rel.Dot(t);
            Vector perp = rel.Minus(t.ScaledBy(along));
            if(perp.Magnitude() > LENGTH_EPS) {
                sum = sum.Plus(perp);
                count++;
            }
        }
    }
    if(count > 0 && fabs(sum.Dot(d)) > LENGTH_EPS) {
        return (sum.Dot(d) >= 0.0) ? d : d.ScaledBy(-1.0);
    }

    // Pass 3: control-point centroid fallback
    Vector c = surf->ctrl[0][0].Plus(surf->ctrl[0][1])
                .Plus(surf->ctrl[1][0]).Plus(surf->ctrl[1][1]).ScaledBy(0.25);
    if(d.Dot(c.Minus(scV1)) < 0.0) {
        d = d.ScaledBy(-1.0);
    }
    return d;
}

//-----------------------------------------------------------------------------
// Helper: determine safe overhang distance along `outDir` past `scEnd` (and
// covering `origEnd` if present) for a convex cutter.
//
// - If a solid wall blocks `outDir` right at `scEnd` (e.g., an interior step
//   or T-junction where a face meets `scEnd` with outward normal opposing
//   `outDir`), returns 0 so the cutter stops flush at `scEnd`.
// - If `scEnd` is an open exterior corner (cap normal aligns with `outDir`,
//   including slanted prior chamfers/fillets), extends cleanly past both
//   `scEnd` and `origEnd` so the Boolean slices through the full corner without
//   coplanar cap collisions, while clamping against any distant solid face
//   along the overhang ray.
//-----------------------------------------------------------------------------
static double ComputeConvexEndOverhang(SShell *src, Vector scEnd, Vector origEnd,
                                       bool hasOrigEnd, Vector outDir,
                                       Vector d1, Vector d2, double setback,
                                       hSSurface hSurf1, hSSurface hSurf2)
{
    double extraToOrig = 0.0;
    if(hasOrigEnd) {
        double proj = origEnd.Minus(scEnd).Dot(outDir);
        if(proj > 0.0) extraToOrig = proj;
    }

    // Check faces touching scEnd (other than surf1, surf2)
    bool hasBlockingWall = false;
    bool touchesSlantedOrCurved = false;
    for(SSurface &ss : src->surface) {
        if(ss.h == hSurf1 || ss.h == hSurf2) continue;

        bool touches = false;
        for(STrimBy &stb : ss.trim) {
            if(stb.start.Equals(scEnd) || stb.finish.Equals(scEnd)) {
                touches = true;
                break;
            }
        }
        if(!touches) continue;

        Point2d uv;
        ss.ClosestPointTo(scEnd, &uv);
        Vector nCap = ss.NormalAt(uv).WithMagnitude(1.0);
        double align = nCap.Dot(outDir);

        // A face touching scEnd whose outward normal points OPPOSITE to outDir
        // means the solid continues past scEnd (interior step / shoulder).
        if(align < -0.05) {
            hasBlockingWall = true;
            break;
        }
        if(align < 0.98 || ss.degm > 1 || ss.degn > 1) {
            touchesSlantedOrCurved = true;
        }
    }

    if(hasBlockingWall) {
        return 0.0;
    }

    // Desired overhang: past origEnd (or past a prior slanted chamfer/fillet
    // in face-based mode) plus clean margin to avoid coplanar endcap artifacts.
    double margin = std::max(setback * 0.6, 0.5);
    double desired = extraToOrig + margin;
    if(!hasOrigEnd && touchesSlantedOrCurved) {
        desired = std::max(desired, setback * 2.5 + 0.5);
    }

    // Ray-clamp against any other planar surface in `src` lying ahead in outDir
    // (prevents an overhang from accidentally nicking another boss/wall across a gap).
    Vector bisector = d1.Plus(d2).WithMagnitude(1.0);
    Vector probeBase = scEnd.Plus(bisector.ScaledBy(setback * 0.25));
    for(SSurface &ss : src->surface) {
        if(ss.h == hSurf1 || ss.h == hSurf2) continue;
        if(ss.degm != 1 || ss.degn != 1) continue;

        Vector n = ss.NormalAt(0.5, 0.5).WithMagnitude(1.0);
        double denom = n.Dot(outDir);
        if(fabs(denom) < 1e-6) continue;
        // Only care about walls facing back toward us (blocking material ahead)
        if(denom > -0.05) continue;

        double distAlong = n.Dot(ss.ctrl[0][0].Minus(probeBase)) / denom;
        if(distAlong <= LENGTH_EPS || distAlong >= desired) continue;

        // Check if intersection point actually lies near this surface's UV patch
        Vector hit = probeBase.Plus(outDir.ScaledBy(distAlong));
        Point2d uv;
        ss.ClosestPointTo(hit, &uv);
        Vector onSrf = ss.PointAt(uv);
        if(onSrf.Minus(hit).Magnitude() < setback * 0.5 &&
           uv.x >= -0.05 && uv.x <= 1.05 && uv.y >= -0.05 && uv.y <= 1.05) {
            desired = std::max(0.0, distAlong * 0.5);
        }
    }

    return desired;
}

//-----------------------------------------------------------------------------
// Helper: build an extruded NURBS cutter/bead shell and apply exact Boolean
// DIFFERENCE (convex) or UNION (concave) against `src`.
//-----------------------------------------------------------------------------
static void MakeFromChamferOrFilletOf(SShell *out, SShell *src, Group *g,
                                      double val, Sketch *sketch, bool isFillet)
{
    out->booleanFailed = false;

    auto failGracefully = [&]() {
        out->Clear();
        out->MakeFromCopyOf(src);
        out->booleanFailed = true;
    };

    if(!src || src->surface.n == 0 || val <= LENGTH_EPS) {
        failGracefully();
        return;
    }

    // Step 1: resolve edge SCurve and adjacent surfaces
    hSCurve hSharedSC = { 0 };
    hSSurface hSurf1 = { 0 }, hSurf2 = { 0 };
    Vector origV1 = {}, origV2 = {};
    bool hasOrigEndpoints = false;
    if(!ResolveEdgeAndSurfaces(src, g, sketch,
                               &hSharedSC, &hSurf1, &hSurf2,
                               &origV1, &origV2, &hasOrigEndpoints)) {
        failGracefully();
        return;
    }

    SSurface *surf1 = src->surface.FindByIdNoOops(hSurf1);
    SSurface *surf2 = src->surface.FindByIdNoOops(hSurf2);
    SCurve *sharedSC = src->curve.FindByIdNoOops(hSharedSC);
    if(!surf1 || !surf2 || !sharedSC || sharedSC->pts.n < 2) {
        failGracefully();
        return;
    }

    // Currently requires planar adjacent faces
    if(surf1->degm != 1 || surf1->degn != 1 ||
       surf2->degm != 1 || surf2->degn != 1) {
        failGracefully();
        return;
    }

    // Step 2: edge geometry & local orthonormal frame
    Vector scV1 = sharedSC->pts[0].p;
    Vector scV2 = sharedSC->pts[sharedSC->pts.n - 1].p;
    Vector edgeVec = scV2.Minus(scV1);
    double scLen = edgeVec.Magnitude();
    if(scLen <= LENGTH_EPS) {
        failGracefully();
        return;
    }
    Vector t = edgeVec.ScaledBy(1.0 / scLen);

    // Orient origV1/origV2 consistently with t
    if(hasOrigEndpoints && origV2.Minus(origV1).Dot(t) < 0.0) {
        std::swap(origV1, origV2);
    }

    Vector edgeMid = scV1.Plus(scV2).ScaledBy(0.5);
    Point2d uv1, uv2;
    surf1->ClosestPointTo(edgeMid, &uv1);
    surf2->ClosestPointTo(edgeMid, &uv2);
    Vector n1 = surf1->NormalAt(uv1).WithMagnitude(1.0);
    Vector n2 = surf2->NormalAt(uv2).WithMagnitude(1.0);

    Vector d1 = ComputeInwardDirection(src, surf1, hSharedSC, scV1, scV2, t, n1);
    Vector d2 = ComputeInwardDirection(src, surf2, hSharedSC, scV1, scV2, t, n2);

    // Step 3: convex vs concave classification & arbitrary dihedral angle math
    double convDot = d1.Dot(n2);
    if(fabs(convDot) < 1e-4) {
        // Coplanar (180-degree) faces — nothing to chamfer/fillet
        failGracefully();
        return;
    }
    bool isConvex = (convDot < 0.0);

    double cosDihedral = std::max(-1.0 + 1e-9, std::min(1.0 - 1e-9, d1.Dot(d2)));
    double halfAngle   = acos(cosDihedral) * 0.5;
    double tanHalf     = tan(halfAngle);
    if(fabs(tanHalf) < 1e-6) {
        failGracefully();
        return;
    }

    double setback   = isFillet ? (val / tanHalf) : val;
    double arcWeight = sin(halfAngle);

    // Sanity check: setback must fit within the edge/model scale
    double fullEdgeLen = scLen;
    if(hasOrigEndpoints) {
        fullEdgeLen = std::max(fullEdgeLen, origV2.Minus(origV1).Magnitude());
    }
    if(setback <= LENGTH_EPS) {
        failGracefully();
        return;
    }

    // Step 4: compute extrusion endpoints t0..t1 along t
    double over1 = 0.0, over2 = 0.0;
    if(isConvex) {
        over1 = ComputeConvexEndOverhang(src, scV1, origV1, hasOrigEndpoints,
                                         t.ScaledBy(-1.0), d1, d2, setback,
                                         hSurf1, hSurf2);
        over2 = ComputeConvexEndOverhang(src, scV2, origV2, hasOrigEndpoints,
                                         t, d1, d2, setback,
                                         hSurf1, hSurf2);
    }

    Vector t0 = scV1.Minus(t.ScaledBy(over1));
    Vector t1 = scV2.Plus(t.ScaledBy(over2));
    Vector extrudeVec = t1.Minus(t0);
    if(extrudeVec.Magnitude() <= LENGTH_EPS) {
        failGracefully();
        return;
    }

    // Step 5: build exact 2D cross-section loop at plane z = t0
    Vector A = t0.Plus(d1.ScaledBy(setback));
    Vector D = t0.Plus(d2.ScaledBy(setback));

    SBezierList sbl = {};
    auto addLine = [&](Vector p0, Vector p1) {
        SBezier sb = SBezier::From(p0, p1);
        sbl.l.Add(&sb);
    };
    auto addCutCurve = [&](Vector pFrom, Vector pCorner, Vector pTo) {
        if(!isFillet) {
            SBezier sb = SBezier::From(pFrom, pTo);
            sbl.l.Add(&sb);
        } else {
            SBezier sb = {};
            sb.deg       = 2;
            sb.ctrl[0]   = pFrom;
            sb.ctrl[1]   = pCorner;
            sb.ctrl[2]   = pTo;
            sb.weight[0] = 1.0;
            sb.weight[1] = arcWeight;
            sb.weight[2] = 1.0;
            sbl.l.Add(&sb);
        }
    };

    if(isConvex) {
        // Outward-extended cutter polygon:
        //   A -> P1 -> P2 -> P3 -> D -> (chamfer line or tangent fillet arc) -> A
        // Leaves face 1 at A perpendicularly along +n1 (strictly outside S1),
        // wraps cleanly around t0 at offset +m, returns perpendicularly along -n2
        // to D on face 2, then cuts from D to A. Zero coplanar side-wall ambiguity!
        double m = std::max(setback * 0.35, 0.25);
        double denom = 1.0 + n1.Dot(n2); // = 2 * sin^2(halfAngle) > 0
        if(denom < 1e-6) {
            failGracefully();
            return;
        }
        Vector P1 = A.Plus(n1.ScaledBy(m));
        Vector P3 = D.Plus(n2.ScaledBy(m));
        Vector P2 = t0.Plus(n1.Plus(n2).ScaledBy(m / denom));

        addLine(A, P1);
        addLine(P1, P2);
        addLine(P2, P3);
        addLine(P3, D);
        addCutCurve(D, t0, A);
    } else {
        // Concave additive bead:
        //   A -> t0 -> D -> (chamfer line or tangent fillet arc) -> A
        // Flush with faces S1 and S2, unioned into `src`.
        addLine(A, t0);
        addLine(t0, D);
        addCutCurve(D, t0, A);
    }

    SPolygon spxyz = {};
    SBezierLoopSetSet sblss = {};
    bool allClosed = false, allCoplanar = false;
    SEdge notClosedAt = {};
    Vector notCoplanarAt = {};

    sblss.FindOuterFacesFrom(&sbl, &spxyz, NULL, SS.ChordTolMm(),
                             &allClosed, &notClosedAt,
                             &allCoplanar, &notCoplanarAt, NULL);
    sbl.Clear();
    spxyz.Clear();

    if(!allClosed || !allCoplanar || sblss.l.n != 1) {
        sblss.Clear();
        failGracefully();
        return;
    }

    // Step 6: extrude cutter shell and tag the chamfer/fillet cutting surface
    SShell cutter = {};
    cutter.MakeFromExtrusionOf(&sblss.l[0], Vector{ 0, 0, 0 }, extrudeVec, g->color);
    sblss.Clear();

    int remapId = isFillet ? Group::REMAP_FILLET_FACE : Group::REMAP_CHAMFER_FACE;
    hEntity faceH = g->Remap(g->predef.entityB, remapId);

    // Identify the cutting face on `cutter` and assign its face entity handle
    Vector cutMidAtT0 = isFillet
        ? A.Plus(D).Plus(t0.ScaledBy(2.0 * arcWeight)).ScaledBy(1.0 / (2.0 + 2.0 * arcWeight))
        : A.Plus(D).ScaledBy(0.5);
    Vector cutMid = cutMidAtT0.Plus(extrudeVec.ScaledBy(0.5));

    hSSurface bestCutSurf = { 0 };
    double bestCutDist = 1e30;
    for(SSurface &ss : cutter.surface) {
        if(isFillet && (ss.degm >= 2 || ss.degn >= 2)) {
            bestCutSurf = ss.h;
            break;
        }
        Point2d uv;
        ss.ClosestPointTo(cutMid, &uv);
        double d = ss.PointAt(uv).Minus(cutMid).Magnitude();
        if(d < bestCutDist) {
            bestCutDist = d;
            bestCutSurf = ss.h;
        }
    }
    if(bestCutSurf.v != 0) {
        cutter.surface.FindById(bestCutSurf)->face = faceH.v;
    }

    // For concave additive beads, tag the cutter's end-cap planes with the
    // coplanar source cap surface's face handle and color so MergeCoincidentSurfaces
    // seamlessly merges them and no triangle has unassigned meta.face == 0.
    if(!isConvex) {
        for(SSurface &cs : cutter.surface) {
            if(cs.h == bestCutSurf) continue;
            if(cs.degm != 1 || cs.degn != 1) continue;
            Vector cn = cs.NormalAt(0.5, 0.5).WithMagnitude(1.0);
            Vector cp = cs.PointAt(0.5, 0.5);
            for(SSurface &ss : src->surface) {
                if(ss.degm != 1 || ss.degn != 1 || ss.face == 0) continue;
                Vector sn = ss.NormalAt(0.5, 0.5).WithMagnitude(1.0);
                if(cn.Dot(sn) < 0.999) continue;
                double planeDist = fabs(sn.Dot(cp.Minus(ss.ctrl[0][0])));
                if(planeDist < LENGTH_EPS * 10.0) {
                    cs.face  = ss.face;
                    cs.color = ss.color;
                    break;
                }
            }
        }
    }

    // Step 7: run SolveSpace's exact NURBS Boolean
    out->Clear();
    if(isConvex) {
        out->MakeFromDifferenceOf(src, &cutter);
    } else {
        out->MakeFromUnionOf(src, &cutter);
    }
    cutter.Clear();

    if(out->booleanFailed || out->surface.n == 0) {
        failGracefully();
        return;
    }

    out->MergeCoincidentSurfaces();

    // Step 8: post-Boolean B-rep hygiene
    // 8a. Remove any orphaned SCurves not referenced by any non-empty surface trim.
    out->curve.ClearTags();
    for(SCurve &sc : out->curve) sc.tag = 1;
    for(SSurface &ss : out->surface) {
        if(ss.trim.n == 0) continue;
        for(STrimBy &stb : ss.trim) {
            SCurve *sc = out->curve.FindByIdNoOops(stb.curve);
            if(sc) sc->tag = 0;
        }
    }
    out->curve.RemoveTagged();

    // 8b. Ensure every surviving SCurve's surfA/surfB points to non-empty surfaces,
    //     then remove any phantom surfaces with zero trim entries.
    for(SCurve &sc : out->curve) {
        SSurface *sA = out->surface.FindByIdNoOops(sc.surfA);
        SSurface *sB = out->surface.FindByIdNoOops(sc.surfB);
        bool badA = (!sA || sA->trim.n == 0);
        bool badB = (!sB || sB->trim.n == 0);
        if(badA || badB) {
            hSSurface owners[2] = { {0}, {0} };
            int nOwn = 0;
            for(SSurface &ss : out->surface) {
                if(ss.trim.n == 0) continue;
                for(STrimBy &stb : ss.trim) {
                    if(stb.curve == sc.h) {
                        if(nOwn < 2) owners[nOwn++] = ss.h;
                        break;
                    }
                }
            }
            if(nOwn == 2) {
                sc.surfA = owners[0];
                sc.surfB = owners[1];
            } else if(nOwn == 1) {
                if(badA) sc.surfA = owners[0];
                if(badB) sc.surfB = owners[0];
            }
        }
    }
    out->surface.ClearTags();
    for(SSurface &ss : out->surface) {
        if(ss.trim.n == 0) ss.tag = 1;
    }
    // Never delete a surface still referenced by a surviving curve
    for(SCurve &sc : out->curve) {
        SSurface *sA = out->surface.FindByIdNoOops(sc.surfA);
        SSurface *sB = out->surface.FindByIdNoOops(sc.surfB);
        if(sA) sA->tag = 0;
        if(sB) sB->tag = 0;
    }
    out->surface.RemoveTagged();

    // 8c. Truncate each surviving SCurve's `pts` to the exact span actually used
    //     by surviving STrimBy entries (removes stale original corner vertices
    //     and overhanging cutter endpoints from sc.pts).
    for(SCurve &sc : out->curve) {
        if(sc.pts.n < 2) continue;
        int minIdx = sc.pts.n - 1;
        int maxIdx = 0;
        bool foundAny = false;

        for(SSurface &ss : out->surface) {
            for(STrimBy &stb : ss.trim) {
                if(stb.curve != sc.h) continue;
                int iStart = -1, iFinish = -1;
                double dStart = 1e30, dFinish = 1e30;
                for(int k = 0; k < sc.pts.n; k++) {
                    double ds = sc.pts[k].p.Minus(stb.start).Magnitude();
                    if(ds < dStart) { dStart = ds; iStart = k; }
                    double df = sc.pts[k].p.Minus(stb.finish).Magnitude();
                    if(df < dFinish) { dFinish = df; iFinish = k; }
                }
                if(iStart >= 0 && iFinish >= 0 &&
                   dStart < LENGTH_EPS * 10.0 && dFinish < LENGTH_EPS * 10.0) {
                    minIdx = std::min(minIdx, std::min(iStart, iFinish));
                    maxIdx = std::max(maxIdx, std::max(iStart, iFinish));
                    foundAny = true;
                }
            }
        }

        if(foundAny && minIdx < maxIdx && (minIdx > 0 || maxIdx < sc.pts.n - 1)) {
            List<SCurvePt> trimmed = {};
            for(int k = minIdx; k <= maxIdx; k++) {
                SCurvePt pt = sc.pts[k];
                if(k == minIdx || k == maxIdx) pt.vertex = true;
                trimmed.Add(&pt);
            }
            sc.pts.Clear();
            sc.pts = trimmed;
            if(sc.isExact && sc.exact.deg == 1) {
                sc.exact.ctrl[0] = sc.pts[0].p;
                sc.exact.ctrl[1] = sc.pts[sc.pts.n - 1].p;
            }
        }
        // Ensure terminal points are marked as vertices
        if(sc.pts.n >= 2) {
            sc.pts[0].vertex = true;
            sc.pts[sc.pts.n - 1].vertex = true;
        }
    }

    // 8c-2. Deduplicate geometrically identical SCurves (MakeFromBoolean often
    //       emits one curve copy for opA's surface and a reversed copy for opB's
    //       surface along the same intersection seam). Merging them makes the
    //       shell and STEP export cleanly manifold with shared edges.
    {
        auto curveMid = [](const SCurve &c) -> Vector {
            if(c.pts.n == 2) return c.pts[0].p.Plus(c.pts[1].p).ScaledBy(0.5);
            return c.pts[c.pts.n / 2].p;
        };
        out->curve.ClearTags();
        for(int i = 0; i < out->curve.n; i++) {
            SCurve &ci = out->curve[i];
            if(ci.tag || ci.pts.n < 2) continue;
            Vector i0 = ci.pts[0].p;
            Vector i1 = ci.pts[ci.pts.n - 1].p;
            Vector iMid = curveMid(ci);

            for(int j = i + 1; j < out->curve.n; j++) {
                SCurve &cj = out->curve[j];
                if(cj.tag || cj.pts.n < 2) continue;
                Vector j0 = cj.pts[0].p;
                Vector j1 = cj.pts[cj.pts.n - 1].p;

                bool sameDir = (i0.Equals(j0) && i1.Equals(j1));
                bool revDir  = (i0.Equals(j1) && i1.Equals(j0));
                if(!sameDir && !revDir) continue;

                // Verify curves follow the same path (midpoints match within chord tol)
                Vector jMid = curveMid(cj);
                double midTol = std::max(LENGTH_EPS * 50.0, SS.ChordTolMm() * 0.5);
                if(iMid.Minus(jMid).Magnitude() > midTol) continue;

                // Prefer keeping the exact (higher-degree) curve as canonical
                bool keepJ = (!ci.isExact && cj.isExact) ||
                             (ci.isExact && cj.isExact && cj.exact.deg > ci.exact.deg);
                hSCurve hKeep = keepJ ? cj.h : ci.h;
                hSCurve hDrop = keepJ ? ci.h : cj.h;

                // Rewrite all trims referencing hDrop to hKeep
                for(SSurface &ss : out->surface) {
                    for(STrimBy &stb : ss.trim) {
                        if(stb.curve == hDrop) {
                            stb.curve = hKeep;
                            if(revDir) stb.backwards = !stb.backwards;
                        }
                    }
                }

                // Update surfA/surfB on canonical curve to the two surfaces referencing it
                SCurve *cKeep = out->curve.FindById(hKeep);
                hSSurface owners[2] = { {0}, {0} };
                int nOwn = 0;
                for(SSurface &ss : out->surface) {
                    for(STrimBy &stb : ss.trim) {
                        if(stb.curve == hKeep) {
                            bool dupOwn = (nOwn > 0 && owners[0] == ss.h);
                            if(!dupOwn && nOwn < 2) owners[nOwn++] = ss.h;
                            break;
                        }
                    }
                }
                if(nOwn == 2) {
                    cKeep->surfA = owners[0];
                    cKeep->surfB = owners[1];
                }

                out->curve.FindById(hDrop)->tag = 1;
                if(keepJ) break; // ci was dropped; move to next i
            }
        }
        out->curve.RemoveTagged();
    }

    // 8d. Refit planar chamfer surface control points tightly to its actual
    //     trimmed vertices (eliminates overhang padding in ctrl[0..1][0..1]).
    if(!isFillet) {
        for(SSurface &ss : out->surface) {
            if(ss.face != faceH.v || ss.degm != 1 || ss.degn != 1 || ss.trim.n < 3) continue;
            Vector orig = ss.ctrl[0][0];
            Vector uAxis = ss.ctrl[1][0].Minus(orig);
            Vector vAxis = ss.ctrl[0][1].Minus(orig);
            double uLen = uAxis.Magnitude(), vLen = vAxis.Magnitude();
            if(uLen < LENGTH_EPS || vLen < LENGTH_EPS) continue;
            Vector uHat = uAxis.ScaledBy(1.0 / uLen);
            Vector nHat = uHat.Cross(vAxis).WithMagnitude(1.0);
            Vector vHat = nHat.Cross(uHat).WithMagnitude(1.0);
            // Keep original normal orientation: (uHat x vHat) == nHat
            double uMin = 1e30, uMax = -1e30, vMin = 1e30, vMax = -1e30;
            for(STrimBy &stb : ss.trim) {
                Vector pts[2] = { stb.start, stb.finish };
                for(int k = 0; k < 2; k++) {
                    Vector rel = pts[k].Minus(orig);
                    double pu = rel.Dot(uHat);
                    double pv = rel.Dot(vHat);
                    uMin = std::min(uMin, pu); uMax = std::max(uMax, pu);
                    vMin = std::min(vMin, pv); vMax = std::max(vMax, pv);
                }
            }
            if(uMax - uMin > LENGTH_EPS && vMax - vMin > LENGTH_EPS) {
                Vector p00 = orig.Plus(uHat.ScaledBy(uMin)).Plus(vHat.ScaledBy(vMin));
                Vector p10 = orig.Plus(uHat.ScaledBy(uMax)).Plus(vHat.ScaledBy(vMin));
                Vector p01 = orig.Plus(uHat.ScaledBy(uMin)).Plus(vHat.ScaledBy(vMax));
                Vector p11 = orig.Plus(uHat.ScaledBy(uMax)).Plus(vHat.ScaledBy(vMax));
                // Preserve original surface normal direction
                Vector oldN = ss.NormalAt(0.5, 0.5);
                Vector newN = p10.Minus(p00).Cross(p01.Minus(p00));
                if(oldN.Dot(newN) < 0.0) {
                    std::swap(p00, p10);
                    std::swap(p01, p11);
                }
                ss.ctrl[0][0] = p00;
                ss.ctrl[1][0] = p10;
                ss.ctrl[0][1] = p01;
                ss.ctrl[1][1] = p11;
            }
        }
    }
}

//-----------------------------------------------------------------------------
// Public entry points declared in src/srf/surface.h
//-----------------------------------------------------------------------------
void SShell::MakeFromChamferOf(SShell *src, Group *g, double dist, Sketch *sketch) {
    MakeFromChamferOrFilletOf(this, src, g, dist, sketch, /*isFillet=*/false);
}

void SShell::MakeFromFilletOf(SShell *src, Group *g, double r, Sketch *sketch) {
    MakeFromChamferOrFilletOf(this, src, g, r, sketch, /*isFillet=*/true);
}

} // namespace SolveSpace
