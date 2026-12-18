//-----------------------------------------------------------------------------
// Implementation of the Group class, which represents a set of entities and
// constraints that are solved together, in some cases followed by another
// operation, like to extrude surfaces from the entities or to step and
// repeat them parametrically.
//
// Copyright 2008-2013 Jonathan Westhues.
//-----------------------------------------------------------------------------
#include "solvespace.h"

namespace SolveSpace {

const hParam   Param::NO_PARAM = { 0 };
#define NO_PARAM (Param::NO_PARAM)

const hGroup Group::HGROUP_REFERENCES = { 1 };

//-----------------------------------------------------------------------------
// The group structure includes pointers to other dynamically-allocated
// memory. This clears and frees them all.
//-----------------------------------------------------------------------------
void Group::Clear() {
    solved.remove.Clear();
    polyLoops.Clear();
    bezierLoops.Clear();
    bezierOpens.Clear();
    thisMesh.Clear();
    runningMesh.Clear();
    thisShell.Clear();
    runningShell.Clear();
    displayMesh.Clear();
    displayRenderMesh.Clear();
    displayOutlines.Clear();
    impMesh.Clear();
    impShell.Clear();
    impEntity.Clear();
    // remap is the only one that doesn't get recreated when we regen
    remap.clear();
}

void Group::AddParam(ParamList *param, hParam hp, double v) {
    Param pa = {};
    pa.h = hp;
    pa.val = v;

    param->Add(&pa);
}

bool Group::IsVisible() {
    if(!visible) return false;
    Group *active = SK.GetGroup(SS.GW.activeGroup);
    if(order > active->order) return false;
    return true;
}

size_t Group::GetNumConstraints() {
    return std::count_if(SK.constraint.begin(), SK.constraint.end(),
                         [&](Constraint const &c) { return c.group == h; });
}

Vector Group::ExtrusionGetVector() {
    return SK.VectorFrom(h.param(0), h.param(1), h.param(2));
}

void Group::ExtrusionForceVectorTo(const Vector &v) {
    SK.GetParam(h.param(0))->val = v.x;
    SK.GetParam(h.param(1))->val = v.y;
    SK.GetParam(h.param(2))->val = v.z;
}

//-----------------------------------------------------------------------------
// Count how many existing CHAMFER/FILLET groups have an edge endpoint at the
// given vertex position (within LENGTH_EPS tolerance). Used to enforce a
// maximum of 2 chamfers/fillets per shared vertex (corner).
//-----------------------------------------------------------------------------
int Group::CountChamferFilletsAtVertex(Sketch *sketch, Vector vertex) {
    int count = 0;
    for(auto &gi : sketch->group) {
        if(gi.type != Group::Type::CHAMFER && gi.type != Group::Type::FILLET)
            continue;
        Entity *edge = sketch->entity.FindByIdNoOops(gi.predef.entityB);
        if(!edge) continue;
        if(!edge->HasEndpoints()) continue;
        Vector eStart = edge->EndpointStart();
        Vector eEnd   = edge->EndpointFinish();
        if(eStart.Equals(vertex) || eEnd.Equals(vertex)) {
            count++;
        }
    }
    return count;
}

void Group::MenuGroup(Command id)  {
    MenuGroup(id, Platform::Path());
}

void Group::MenuGroup(Command id, Platform::Path linkFile) {
    Platform::SettingsRef settings = Platform::GetSettings();

    Group g = {};
    g.visible = true;
    g.color = RGBi(100, 100, 100);
    g.scale = 1;
    g.linkFile = linkFile;

    SS.GW.GroupSelection();
    auto const &gs = SS.GW.gs;

    switch(id) {
        case Command::GROUP_3D:
            g.type = Type::DRAWING_3D;
            g.name = C_("group-name", "sketch-in-3d");
            break;

        case Command::GROUP_WRKPL:
            g.type = Type::DRAWING_WORKPLANE;
            g.name = C_("group-name", "sketch-in-plane");
            if(gs.points == 1 && gs.n == 1) {
                g.subtype = Subtype::WORKPLANE_BY_POINT_ORTHO;

                Vector u = SS.GW.projRight, v = SS.GW.projUp;
                u = u.ClosestOrtho();
                v = v.Minus(u.ScaledBy(v.Dot(u)));
                v = v.ClosestOrtho();

                g.predef.q = Quaternion::From(u, v);
                g.predef.origin = gs.point[0];
            } else if(gs.points == 1 && gs.lineSegments == 2 && gs.n == 3) {
                g.subtype = Subtype::WORKPLANE_BY_LINE_SEGMENTS;

                g.predef.origin = gs.point[0];
                g.predef.entityB = gs.entity[0];
                g.predef.entityC = gs.entity[1];

                Vector ut = SK.GetEntity(g.predef.entityB)->VectorGetNum();
                Vector vt = SK.GetEntity(g.predef.entityC)->VectorGetNum();
                ut = ut.WithMagnitude(1);
                vt = vt.WithMagnitude(1);

                if(fabs(SS.GW.projUp.Dot(vt)) < fabs(SS.GW.projUp.Dot(ut))) {
                    swap(ut, vt);
                    g.predef.swapUV = true;
                }
                if(SS.GW.projRight.Dot(ut) < 0) g.predef.negateU = true;
                if(SS.GW.projUp.   Dot(vt) < 0) g.predef.negateV = true;
            } else if(gs.workplanes == 1 && gs.n == 1) {
                if(gs.entity[0].isFromRequest()) {
                    Entity *wrkpl = SK.GetEntity(gs.entity[0]);
                    Entity *normal = SK.GetEntity(wrkpl->normal);
                    g.subtype = Subtype::WORKPLANE_BY_POINT_ORTHO;
                    g.predef.origin = wrkpl->point[0];
                    g.predef.q = normal->NormalGetNum();
                } else {
                    Group *wrkplg = SK.GetGroup(gs.entity[0].group());
                    g.subtype = wrkplg->subtype;
                    g.predef.origin = wrkplg->predef.origin;
                    if(wrkplg->subtype == Subtype::WORKPLANE_BY_LINE_SEGMENTS) {
                        g.predef.entityB = wrkplg->predef.entityB;
                        g.predef.entityC = wrkplg->predef.entityC;
                        g.predef.swapUV = wrkplg->predef.swapUV;
                        g.predef.negateU = wrkplg->predef.negateU;
                        g.predef.negateV = wrkplg->predef.negateV;
                    } else if(wrkplg->subtype == Subtype::WORKPLANE_BY_POINT_ORTHO) {
                        g.predef.q = wrkplg->predef.q;
                    } else if(wrkplg->subtype == Subtype::WORKPLANE_BY_POINT_NORMAL) {
                        g.predef.q = wrkplg->predef.q;
                        g.predef.entityB = wrkplg->predef.entityB;
                    } else ssassert(false, "Unexpected workplane subtype");
                }
            } else if(gs.anyNormals == 1 && gs.points == 1 && gs.n == 2) {
                g.subtype       = Subtype::WORKPLANE_BY_POINT_NORMAL;
                g.predef.entityB = gs.anyNormal[0];
                g.predef.q      = SK.GetEntity(gs.anyNormal[0])->NormalGetNum();
                g.predef.origin = gs.point[0];
            //} else if(gs.faces == 1 && gs.points == 1 && gs.n == 2) {
            //    g.subtype = Subtype::WORKPLANE_BY_POINT_FACE;
            //    g.predef.q      = SK.GetEntity(gs.face[0])->NormalGetNum();
            //    g.predef.origin = gs.point[0];
            } else {
                Error(_("Bad selection for new sketch in workplane. This "
                        "group can be created with:\n\n"
                        "    * a point (through the point, orthogonal to coordinate axes)\n"
                        "    * a point and two line segments (through the point, "
                        "parallel to the lines)\n"
                        "    * a point and a normal (through the point, "
                        "orthogonal to the normal)\n"
                        /*"    * a point and a face (through the point, "
                        "parallel to the face)\n"*/
                        "    * a workplane (copy of the workplane)\n"));
                return;
            }
            break;

        case Command::GROUP_EXTRUDE:
            if(!SS.GW.LockedInWorkplane()) {
                Error(_("Activate a workplane (Sketch -> In Workplane) before "
                        "extruding. The sketch will be extruded normal to the "
                        "workplane."));
                return;
            }
            g.type = Type::EXTRUDE;
            g.opA = SS.GW.activeGroup;
            g.predef.entityB = SS.GW.ActiveWorkplane();
            g.subtype = Subtype::ONE_SIDED;
            g.name = C_("group-name", "extrude");
            break;

        case Command::GROUP_LATHE:
            if(!SS.GW.LockedInWorkplane()) {
                Error(_("Lathe operation can only be applied to planar sketches."));
                return;
            }
            if(gs.points == 1 && gs.vectors == 1 && gs.n == 2) {
                g.predef.origin = gs.point[0];
                g.predef.entityB = gs.vector[0];
            } else if(gs.lineSegments == 1 && gs.n == 1) {
                g.predef.origin = SK.GetEntity(gs.entity[0])->point[0];
                g.predef.entityB = gs.entity[0];
                // since a line segment is a vector
            } else {
                Error(_("Bad selection for new lathe group. This group can "
                        "be created with:\n\n"
                        "    * a point and a line segment or normal "
                                 "(revolved about an axis parallel to line / "
                                 "normal, through point)\n"
                        "    * a line segment (revolved about line segment)\n"));
                return;
            }
            g.type = Type::LATHE;
            g.opA = SS.GW.activeGroup;
            g.name = C_("group-name", "lathe");
            break;

        case Command::GROUP_REVOLVE:
            if(!SS.GW.LockedInWorkplane()) {
                Error(_("Revolve operation can only be applied to planar sketches."));
                return;
            }
            if(gs.points == 1 && gs.vectors == 1 && gs.n == 2) {
                g.predef.origin  = gs.point[0];
                g.predef.entityB = gs.vector[0];
            } else if(gs.lineSegments == 1 && gs.n == 1) {
                g.predef.origin  = SK.GetEntity(gs.entity[0])->point[0];
                g.predef.entityB = gs.entity[0];
                // since a line segment is a vector
            } else {
                Error(_("Bad selection for new revolve group. This group can "
                        "be created with:\n\n"
                        "    * a point and a line segment or normal "
                                 "(revolved about an axis parallel to line / "
                                 "normal, through point)\n"
                        "    * a line segment (revolved about line segment)\n"));
                return;
            }
            g.type    = Type::REVOLVE;
            g.opA     = SS.GW.activeGroup;
            g.valA    = 2;
            g.subtype = Subtype::ONE_SIDED;
            g.name    = C_("group-name", "revolve");
            break;

        case Command::GROUP_HELIX:
            if(!SS.GW.LockedInWorkplane()) {
                Error(_("Helix operation can only be applied to planar sketches."));
                return;
            }
            if(gs.points == 1 && gs.vectors == 1 && gs.n == 2) {
                g.predef.origin  = gs.point[0];
                g.predef.entityB = gs.vector[0];
            } else if(gs.lineSegments == 1 && gs.n == 1) {
                g.predef.origin  = SK.GetEntity(gs.entity[0])->point[0];
                g.predef.entityB = gs.entity[0];
                // since a line segment is a vector
            } else {
                Error(_("Bad selection for new helix group. This group can "
                        "be created with:\n\n"
                        "    * a point and a line segment or normal "
                                 "(revolved about an axis parallel to line / "
                                 "normal, through point)\n"
                        "    * a line segment (revolved about line segment)\n"));
                return;
            }
            g.type    = Type::HELIX;
            g.opA     = SS.GW.activeGroup;
            g.valA    = 2;
            g.subtype = Subtype::ONE_SIDED;
            g.name    = C_("group-name", "helix");
            break;

        case Command::GROUP_ROT: {
            if(gs.points == 1 && gs.n == 1 && SS.GW.LockedInWorkplane()) {
                g.predef.origin = gs.point[0];
                Entity *w = SK.GetEntity(SS.GW.ActiveWorkplane());
                g.predef.entityB = w->Normal()->h;
                g.activeWorkplane = w->h;
            } else if(gs.points == 1 && gs.vectors == 1 && gs.n == 2) {
                g.predef.origin = gs.point[0];
                g.predef.entityB = gs.vector[0];
            } else {
                Error(_("Bad selection for new rotation. This group can "
                        "be created with:\n\n"
                        "    * a point, while locked in workplane (rotate "
                              "in plane, about that point)\n"
                        "    * a point and a line or a normal (rotate about "
                              "an axis through the point, and parallel to "
                              "line / normal)\n"));
                return;
            }
            g.type = Type::ROTATE;
            g.opA = SS.GW.activeGroup;
            g.valA = 3;
            g.subtype = Subtype::ONE_SIDED;
            g.name = C_("group-name", "rotate");
            break;
        }

        case Command::GROUP_TRANS:
            g.type = Type::TRANSLATE;
            g.opA = SS.GW.activeGroup;
            g.valA = 3;
            g.subtype = Subtype::ONE_SIDED;
            g.predef.entityB = SS.GW.ActiveWorkplane();
            g.activeWorkplane = SS.GW.ActiveWorkplane();
            g.name = C_("group-name", "translate");
            break;

        case Command::GROUP_LINK: {
            g.type = Type::LINKED;
            g.meshCombine = CombineAs::ASSEMBLE;
            if(g.linkFile.IsEmpty()) {
                Platform::FileDialogRef dialog = Platform::CreateOpenFileDialog(SS.GW.window);
                dialog->AddFilters(Platform::SolveSpaceLinkFileFilters);
                dialog->ThawChoices(settings, "LinkSketch");
                if(!dialog->RunModal()) return;
                dialog->FreezeChoices(settings, "LinkSketch");
                g.linkFile = dialog->GetFilename();
            }

            // Assign the default name of the group based on the name of
            // the linked file.
            g.name = g.linkFile.FileStem();
            for(size_t i = 0; i < g.name.length(); i++) {
                if(!(isalnum(g.name[i]) || (unsigned)g.name[i] >= 0x80)) {
                    // convert punctuation to dashes
                    g.name[i] = '-';
                }
            }
            break;
        }

        case Command::GROUP_CHAMFER:
            if(gs.lineSegments == 1 && gs.n == 1) {
                g.predef.entityB = gs.entity[0];
                g.predef.entityC.v = 0;
            } else {
                Error(_("Bad selection for new chamfer group. This group requires "
                        "a single edge to be selected."));
                return;
            }
            g.type        = Type::CHAMFER;
            g.opA         = SS.GW.activeGroup;
            g.valA        = 1.0;
            g.meshCombine = CombineAs::ASSEMBLE;
            g.name        = C_("group-name", "chamfer");
            break;

        case Command::GROUP_FILLET:
            if(gs.lineSegments == 1 && gs.n == 1) {
                g.predef.entityB = gs.entity[0];
                g.predef.entityC.v = 0;
            } else {
                Error(_("Bad selection for new fillet group. This group requires "
                        "a single edge to be selected."));
                return;
            }
            g.type        = Type::FILLET;
            g.opA         = SS.GW.activeGroup;
            g.valA        = 1.0;
            g.meshCombine = CombineAs::ASSEMBLE;
            g.name        = C_("group-name", "fillet");
            break;

        default: ssassert(false, "Unexpected menu ID");
    }

    // Copy color from the previous mesh-contributing group.
    if(g.IsMeshGroup() && !SK.groupOrder.IsEmpty()) {
        Group *running = SK.GetRunningMeshGroupFor(SS.GW.activeGroup);
        if(running != NULL) {
            g.color = running->color;
        }
    }

    SS.GW.ClearSelection();
    SS.UndoRemember();

    bool afterActive = false;
    for(hGroup hg : SK.groupOrder) {
        Group *gi = SK.GetGroup(hg);
        if(afterActive)
            gi->order += 1;
        if(gi->h == SS.GW.activeGroup) {
            g.order = gi->order + 1;
            afterActive = true;
        }
    }

    SK.group.AddAndAssignId(&g);
    Group *gg = SK.GetGroup(g.h);

    if(gg->type == Type::LINKED) {
        SS.ReloadAllLinked(SS.saveFile);
    }
    gg->clean = false;
    SS.GW.activeGroup = gg->h;
    SS.GenerateAll();
    if(gg->type == Type::DRAWING_WORKPLANE) {
        // Can't set the active workplane for this one until after we've
        // regenerated, because the workplane doesn't exist until then.
        gg->activeWorkplane = gg->h.entity(0);
    }
    gg->Activate();
    TextWindow::ScreenSelectGroup(0, gg->h.v);
    SS.GW.AnimateOntoWorkplane();
}

void Group::TransformImportedBy(Vector t, Quaternion q) {
    ssassert(type == Type::LINKED, "Expected a linked group");

    hParam tx, ty, tz, qw, qx, qy, qz;
    tx = h.param(0);
    ty = h.param(1);
    tz = h.param(2);
    qw = h.param(3);
    qx = h.param(4);
    qy = h.param(5);
    qz = h.param(6);

    Quaternion qg = SK.QuaternionFrom(qw, qx, qy, qz);
    qg = q.Times(qg);

    Vector tg = SK.VectorFrom(tx, ty, tz);
    tg = tg.Plus(t);

    SK.GetParam(tx)->val = tg.x;
    SK.GetParam(ty)->val = tg.y;
    SK.GetParam(tz)->val = tg.z;

    SK.GetParam(qw)->val = qg.w;
    SK.GetParam(qx)->val = qg.vx;
    SK.GetParam(qy)->val = qg.vy;
    SK.GetParam(qz)->val = qg.vz;
}

bool Group::IsForcedToMeshBySource(Sketch *sketch) const {
    const Group *srcg = this;
    if(type == Type::TRANSLATE || type == Type::ROTATE) {
        // A step and repeat gets merged against the group's previous group,
        // not our own previous group.
        srcg = sketch->GetGroup(opA);
        if(srcg->forceToMesh) return true;
    }
    Group *g = srcg->RunningMeshGroup(sketch);
    if(g == NULL) return false;
    return g->forceToMesh || g->IsForcedToMeshBySource(sketch);
}

bool Group::IsForcedToMesh(Sketch *sketch) const {
    return forceToMesh || IsTriangleMeshAssembly() || IsForcedToMeshBySource(sketch);
}

bool Group::IsTriangleMeshAssembly() const {
    if (type != Type::LINKED) return false;
    if (!impMesh.IsEmpty() && impShell.IsEmpty()) return true;
    return false;
}

std::string Group::DescriptionString() {
    if(name.empty()) {
        return ssprintf("g%03x-%s", h.v, _("(unnamed)"));
    } else {
        return ssprintf("g%03x-%s", h.v, name.c_str());
    }
}

void Group::Activate() {
    if(type == Type::DRAWING_WORKPLANE || type == Type::DRAWING_3D) {
        SS.GW.showFaces = SS.GW.showFacesDrawing;
    } else {
        SS.GW.showFaces = SS.GW.showFacesNonDrawing;
    }
    SS.MarkGroupDirty(h); // for good measure; shouldn't be needed
    SS.ScheduleShowTW();
}

void Group::Generate(Sketch *sketch, EntityList *entity, ParamList *param)
{
    Vector gn = (SS.GW.projRight).Cross(SS.GW.projUp);
    Vector gp = SS.GW.projRight.Plus(SS.GW.projUp);
    Vector gc = (SS.GW.offset).ScaledBy(-1);
    gn = gn.WithMagnitude(200/SS.GW.scale);
    gp = gp.WithMagnitude(200/SS.GW.scale);
    int a, i;
    switch(type) {
        case Type::DRAWING_3D:
            return;

        case Type::DRAWING_WORKPLANE: {
            Quaternion q;
            if(subtype == Subtype::WORKPLANE_BY_LINE_SEGMENTS) {
                Vector u = sketch->GetEntity(predef.entityB)->VectorGetNum();
                Vector v = sketch->GetEntity(predef.entityC)->VectorGetNum();
                u = u.WithMagnitude(1);
                Vector n = u.Cross(v);
                v = (n.Cross(u)).WithMagnitude(1);

                if(predef.swapUV) swap(u, v);
                if(predef.negateU) u = u.ScaledBy(-1);
                if(predef.negateV) v = v.ScaledBy(-1);
                q = Quaternion::From(u, v);
            } else if(subtype == Subtype::WORKPLANE_BY_POINT_ORTHO) {
                // Already given, numerically.
                q = predef.q;
            } else if(subtype == Subtype::WORKPLANE_BY_POINT_NORMAL) {
                q = sketch->GetEntity(predef.entityB)->NormalGetNum();
            } else ssassert(false, "Unexpected workplane subtype");

            Entity normal = {};
            normal.sketch = sketch;
            normal.type = Entity::Type::NORMAL_N_COPY;
            normal.numNormal = q;

            normal.point[0] = h.entity(2);
            normal.group = h;
            normal.h = h.entity(1);
            entity->Add(&normal);

            Entity point = {};
            point.sketch = sketch;
            point.type = Entity::Type::POINT_N_COPY;
            point.numPoint = sketch->GetEntity(predef.origin)->PointGetNum();
            point.construction = true;
            point.group = h;
            point.h = h.entity(2);
            entity->Add(&point);

            Entity wp = {};
            wp.sketch = sketch;
            wp.type = Entity::Type::WORKPLANE;
            wp.normal = normal.h;
            wp.point[0] = point.h;
            wp.group = h;
            wp.h = h.entity(0);
            entity->Add(&wp);
            return;
        }

        case Type::EXTRUDE: {
            AddParam(param, h.param(0), gn.x);
            AddParam(param, h.param(1), gn.y);
            AddParam(param, h.param(2), gn.z);
            int ai, af;
            if((subtype == Subtype::ONE_SIDED) || (subtype == Subtype::ONE_SKEWED)) {
                ai = 0; af = 2;
            } else if((subtype == Subtype::TWO_SIDED) || (subtype == Subtype::TWO_SKEWED)) {
                ai = -1; af = 1;
            } else ssassert(false, "Unexpected extrusion subtype");

            // Get some arbitrary point in the sketch, that will be used
            // as a reference when defining top and bottom faces.
            hEntity pt = { 0 };
            // Not using range-for here because we're changing the size of entity in the loop.
            for(i = 0; i < entity->n; i++) {
                Entity *e = &(entity->Get(i));
                if(e->group != opA) continue;

                if(e->IsPoint()) pt = e->h;

                e->CalculateNumerical(/*forExport=*/false);
                hEntity he = e->h; e = NULL;
                // As soon as I call CopyEntity, e may become invalid! That
                // adds entities, which may cause a realloc.
                CopyEntity(sketch, entity, sketch->GetEntity(he), ai, REMAP_BOTTOM,
                    h.param(0), h.param(1), h.param(2),
                    NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM,
                    CopyAs::N_TRANS);
                CopyEntity(sketch, entity, sketch->GetEntity(he), af, REMAP_TOP,
                    h.param(0), h.param(1), h.param(2),
                    NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM,
                    CopyAs::N_TRANS);
                MakeExtrusionLines(sketch, entity, he);
            }
            // Remapped versions of that arbitrary point will be used to
            // provide points on the plane faces.
            MakeExtrusionTopBottomFaces(sketch, entity, pt);
            return;
        }

        case Type::LATHE: {
            Vector axis_pos = sketch->GetEntity(predef.origin)->PointGetNum();
            Vector axis_dir = sketch->GetEntity(predef.entityB)->VectorGetNum();

            // Not using range-for here because we're changing the size of entity in the loop.
            for(i = 0; i < entity->n; i++) {
                Entity *e = &(entity->Get(i));
                if(e->group != opA) continue;

                e->CalculateNumerical(/*forExport=*/false);
                hEntity he = e->h;

                // As soon as I call CopyEntity, e may become invalid! That
                // adds entities, which may cause a realloc.

                // this is the regular copy of all entities
                CopyEntity(sketch, entity, sketch->GetEntity(he), 0, REMAP_LATHE_START,
                    NO_PARAM, NO_PARAM, NO_PARAM,
                    NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM,
                    CopyAs::NUMERIC);

                e = &(entity->Get(i)); // because we copied.
                if (e->IsPoint()) {
                // for points this copy is used for the circle centers
                    CopyEntity(sketch, entity, sketch->GetEntity(he), 0, REMAP_LATHE_ARC_CENTER,
                        NO_PARAM, NO_PARAM, NO_PARAM,
                        NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM,
                        CopyAs::NUMERIC);
                    MakeLatheCircles(sketch, entity, param, he, axis_pos, axis_dir);
                };
                MakeLatheSurfacesSelectable(sketch, entity, he, axis_dir);
            }
            return;
        }

        case Type::REVOLVE: {
            // this was borrowed from LATHE and ROTATE
            Vector axis_pos = sketch->GetEntity(predef.origin)->PointGetNum();
            Vector axis_dir = sketch->GetEntity(predef.entityB)->VectorGetNum();

            // The center of rotation
            AddParam(param, h.param(0), axis_pos.x);
            AddParam(param, h.param(1), axis_pos.y);
            AddParam(param, h.param(2), axis_pos.z);
            // The rotation quaternion
            AddParam(param, h.param(3), 30 * PI / 180);
            AddParam(param, h.param(4), axis_dir.x);
            AddParam(param, h.param(5), axis_dir.y);
            AddParam(param, h.param(6), axis_dir.z);

            // Get some arbitrary point in the sketch, that will be used
            // as a reference when defining end faces.
            hEntity pt = { 0 };

            int ai = 0, af = 2;
            if (subtype == Subtype::TWO_SIDED)
            {
                ai = -1;
                af = 1;
            }
            // Not using range-for here because we're changing the size of entity in the loop.
            for(i = 0; i < entity->n; i++) {
                Entity *e = &(entity->Get(i));
                if(e->group != opA)
                    continue;

                if(e->IsPoint()) pt = e->h;

                e->CalculateNumerical(/*forExport=*/false);
                hEntity he = e->h;
                // one copy for each end of the revolved surface
                CopyEntity(sketch, entity, e, ai, REMAP_LATHE_START, h.param(0),
                       h.param(1), h.param(2), h.param(3), h.param(4), h.param(5),
                       h.param(6), NO_PARAM, CopyAs::N_ROT_AA);

                e = &(entity->Get(i)); // because we copied.
                CopyEntity(sketch, entity, e, af, REMAP_LATHE_END, h.param(0),
                       h.param(1), h.param(2), h.param(3), h.param(4), h.param(5),
                       h.param(6), NO_PARAM, CopyAs::N_ROT_AA);

                // Arcs are not generated for revolve groups, for now, because our current arc
                // entity is not chiral, and dragging a revolve may break the arc by inverting it.
                // MakeLatheCircles(entity, param, he, axis_pos, axis_dir);
                MakeLatheSurfacesSelectable(sketch, entity, he, axis_dir);
            }
            MakeRevolveEndFaces(sketch, entity, pt, ai, af);
            return;
        }

        case Type::HELIX:   {
            Vector axis_pos = sketch->GetEntity(predef.origin)->PointGetNum();
            Vector axis_dir = sketch->GetEntity(predef.entityB)->VectorGetNum();

            // The center of rotation
            AddParam(param, h.param(0), axis_pos.x);
            AddParam(param, h.param(1), axis_pos.y);
            AddParam(param, h.param(2), axis_pos.z);
            // The rotation quaternion
            AddParam(param, h.param(3), 30 * PI / 180);
            AddParam(param, h.param(4), axis_dir.x);
            AddParam(param, h.param(5), axis_dir.y);
            AddParam(param, h.param(6), axis_dir.z);
            // distance to translate along the rotation axis
            AddParam(param, h.param(7), 20);

            // Get some arbitrary point in the sketch, that will be used
            // as a reference when defining end faces.
            hEntity pt = { 0 };

            int ai = 0, af = 2;  // initial and final number of transformations
            if (subtype != Subtype::ONE_SIDED)
            {
                ai = -1;
                af = 1;
            }

            // Not using range-for here because we're changing the size of entity in the loop.
            for(i = 0; i < entity->n; i++) {
                Entity *e = &(entity->Get(i));
                if((e->group.v != opA.v) && !(e->h == predef.origin))
                    continue;

                if(e->IsPoint()) pt = e->h;

                e->CalculateNumerical(/*forExport=*/false);

                // one copy for each end of the helix
                CopyEntity(sketch, entity, e, ai, REMAP_LATHE_START, h.param(0),
                           h.param(1), h.param(2), h.param(3), h.param(4), h.param(5),
                           h.param(6), h.param(7), CopyAs::N_ROT_AXIS_TRANS);

                e = &(entity->Get(i)); // because we copied.
                CopyEntity(sketch, entity, e, af, REMAP_LATHE_END, h.param(0),
                           h.param(1), h.param(2), h.param(3), h.param(4), h.param(5),
                           h.param(6), h.param(7), CopyAs::N_ROT_AXIS_TRANS);

                // For point entities on the axis, create a construction line
                e = &(entity->Get(i));
                if(e->IsPoint()) {
                    Vector check = e->PointGetNum().Minus(axis_pos).Cross(axis_dir);
                    if (check.Dot(check) < LENGTH_EPS) {
                        //! @todo isn't this the same as &(ent[i])?
                        Entity *ep = sketch->GetEntity(e->h);
                        Entity en = {};
                        en.sketch = sketch;
                        // A point gets extruded to form a line segment
                        en.point[0] = Remap(ep->h, REMAP_LATHE_START);
                        en.point[1] = Remap(ep->h, REMAP_LATHE_END);
                        en.group = h;
                        en.construction = ep->construction;
                        en.style = ep->style;
                        en.h = Remap(ep->h, REMAP_PT_TO_LINE);
                        en.type = Entity::Type::LINE_SEGMENT;
                        entity->Add(&en);
                    }
                }
            }
            MakeRevolveEndFaces(sketch, entity, pt, ai, af);
            return;
        }

        case Type::TRANSLATE: {
            // inherit meshCombine from source group
            Group *srcg = sketch->GetGroup(opA);
            meshCombine = srcg->meshCombine;
            // The translation vector
            AddParam(param, h.param(0), gp.x);
            AddParam(param, h.param(1), gp.y);
            AddParam(param, h.param(2), gp.z);

            int n = (int)valA, a0 = 0;
            if(subtype == Subtype::ONE_SIDED && skipFirst) {
                a0++; n++;
            }

            for(a = a0; a < n; a++) {
                // Not using range-for here because we're changing the size of entity in the loop.
                for(i = 0; i < entity->n; i++) {
                    Entity *e = &(entity->Get(i));
                    if(e->group != opA) continue;

                    e->CalculateNumerical(/*forExport=*/false);
                    CopyEntity(sketch, entity, e,
                        a*2 - (subtype == Subtype::ONE_SIDED ? 0 : (n-1)),
                        (a == (n - 1)) ? REMAP_LAST : a,
                        h.param(0), h.param(1), h.param(2),
                        NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM, NO_PARAM,
                        CopyAs::N_TRANS);
                }
            }
            return;
        }
        case Type::ROTATE: {
            // inherit meshCombine from source group
            Group *srcg = sketch->GetGroup(opA);
            meshCombine = srcg->meshCombine;
            // The center of rotation
            AddParam(param, h.param(0), gc.x);
            AddParam(param, h.param(1), gc.y);
            AddParam(param, h.param(2), gc.z);
            // The rotation quaternion
            AddParam(param, h.param(3), 30*PI/180);
            AddParam(param, h.param(4), gn.x);
            AddParam(param, h.param(5), gn.y);
            AddParam(param, h.param(6), gn.z);

            int n = (int)valA, a0 = 0;
            if(subtype == Subtype::ONE_SIDED && skipFirst) {
                a0++; n++;
            }

            for(a = a0; a < n; a++) {
                // Not using range-for here because we're changing the size of entity in the loop.
                for(i = 0; i < entity->n; i++) {
                    Entity *e = &(entity->Get(i));
                    if(e->group != opA) continue;

                    e->CalculateNumerical(/*forExport=*/false);
                    CopyEntity(sketch, entity, e,
                        a*2 - (subtype == Subtype::ONE_SIDED ? 0 : (n-1)),
                        (a == (n - 1)) ? REMAP_LAST : a,
                        h.param(0), h.param(1), h.param(2),
                        h.param(3), h.param(4), h.param(5), h.param(6), NO_PARAM,
                        CopyAs::N_ROT_AA);
                }
            }
            return;
        }
        case Type::CHAMFER:
        case Type::FILLET:
            // One free parameter: the chamfer distance or fillet radius.
            // No entities are generated; geometry is produced in GenerateShellAndMesh.
            AddParam(param, h.param(0), valA);
            {
                // Generate a face entity for the chamfer/fillet surface so that
                // SK.entity.FindById succeeds when the user clicks on the surface.
                // Each triangle in the display mesh stores the face handle in
                // meta.face; MakeSelected() calls SK.GetEntity() on that handle, so
                // the entity MUST exist in SK.entity or we get an assertion crash.
                //
                // We use FACE_XPROD: FaceGetPointNum() returns numPoint directly
                // (no params needed), and FaceGetNormalNum() = param[0..2].Cross(numNormal).
                // Store the approximate chamfer normal bisector in the cross-product
                // by choosing param[0..2] = d (a vector in one face's plane) and
                // numNormal = another independent vector such that their cross product
                // equals the bisector direction. The simplest encoding: pick the
                // vector (nB + nC) as the stored normal directly in numNormal, and
                // set param[0..2] to an arbitrary unit vector perpendicular to it
                // (we can use any non-zero direction - the cross product will still
                // produce a non-zero normal). Actually, the cleanest approach:
                // just set numNormal = (nB + nC) normalised, and param[0..2] = t
                // (a vector perpendicular to numNormal so the cross product is valid)
                // Register 3 extra params (h.param(1..3)) for the FACE_XPROD cross product.
                bool faceEntityCreated = false;
                if(predef.entityC.v == 0) {
                    // Edge-based mode: resolve edge entity to surfaces via srcShell
                    SShell *srcShell0 = &sketch->GetGroup(opA)->runningShell;
                    Entity *edgeEnt = entity->FindByIdNoOops(predef.entityB);
                    if(edgeEnt && edgeEnt->type == Entity::Type::LINE_SEGMENT &&
                       srcShell0->surface.n > 0) {
                        Vector eV1 = edgeEnt->EndpointStart();
                        Vector eV2 = edgeEnt->EndpointFinish();
                        hSSurface hS1 = {}, hS2 = {};
                        for(SCurve &sc : srcShell0->curve) {
                            if(sc.pts.n < 2) continue;
                            Vector first = sc.pts[0].p;
                            Vector last = sc.pts[sc.pts.n - 1].p;
                            if((first.Equals(eV1) && last.Equals(eV2)) ||
                               (first.Equals(eV2) && last.Equals(eV1))) {
                                hS1 = sc.surfA;
                                hS2 = sc.surfB;
                                break;
                            }
                        }
                        // Collinear fallback: find SCurve on same line as edge (for multi-op)
                        if(hS1.v == 0 || hS2.v == 0) {
                            Vector edgeDir = eV2.Minus(eV1);
                            double edgeLen = edgeDir.Magnitude();
                            if(edgeLen > LENGTH_EPS) {
                                Vector edgeUnit = edgeDir.ScaledBy(1.0 / edgeLen);
                                double bestOverlap = -1.0;
                                for(SCurve &sc : srcShell0->curve) {
                                    if(sc.pts.n < 2) continue;
                                    Vector first = sc.pts[0].p;
                                    Vector last = sc.pts[sc.pts.n - 1].p;
                                    Vector df = first.Minus(eV1);
                                    double tf = df.Dot(edgeUnit);
                                    Vector projF = eV1.Plus(edgeUnit.ScaledBy(tf));
                                    if(!first.Equals(projF)) continue;
                                    Vector dl = last.Minus(eV1);
                                    double tl = dl.Dot(edgeUnit);
                                    Vector projL = eV1.Plus(edgeUnit.ScaledBy(tl));
                                    if(!last.Equals(projL)) continue;
                                    if(fabs(tf - tl) < LENGTH_EPS) continue;
                                    bool fInRange = (tf > -LENGTH_EPS && tf < edgeLen + LENGTH_EPS);
                                    bool lInRange = (tl > -LENGTH_EPS && tl < edgeLen + LENGTH_EPS);
                                    if(!fInRange && !lInRange) continue;
                                    double lo = std::min(tf, tl);
                                    double hi = std::max(tf, tl);
                                    double overlapLo = std::max(lo, 0.0);
                                    double overlapHi = std::min(hi, edgeLen);
                                    double overlap = overlapHi - overlapLo;
                                    if(overlap < LENGTH_EPS) continue;
                                    if(overlap > bestOverlap) {
                                        bestOverlap = overlap;
                                        hS1 = sc.surfA;
                                        hS2 = sc.surfB;
                                    }
                                }
                            }
                        }
                        if(hS1.v != 0 && hS2.v != 0) {
                            SSurface *s1 = srcShell0->surface.FindById(hS1);
                            SSurface *s2 = srcShell0->surface.FindById(hS2);
                            Vector edgeMid = eV1.Plus(eV2).ScaledBy(0.5);
                            Point2d uv1e, uv2e;
                            s1->ClosestPointTo(edgeMid, &uv1e);
                            s2->ClosestPointTo(edgeMid, &uv2e);
                            Vector nb = s1->NormalAt(uv1e).WithMagnitude(1);
                            Vector nc = s2->NormalAt(uv2e).WithMagnitude(1);
                            Vector chamferNormal = nb.Plus(nc).WithMagnitude(1);
                            Vector perp = chamferNormal.Normal(0).WithMagnitude(1);
                            AddParam(param, h.param(1), perp.x);
                            AddParam(param, h.param(2), perp.y);
                            AddParam(param, h.param(3), perp.z);
                            Entity en = {};
                            en.sketch = sketch;
                            en.group = h;
                            en.type  = Entity::Type::FACE_XPROD;
                            en.numPoint  = edgeMid;
                            en.numNormal = Quaternion::From(0,
                                               chamferNormal.x, chamferNormal.y, chamferNormal.z);
                            en.param[0]  = h.param(1);
                            en.param[1]  = h.param(2);
                            en.param[2]  = h.param(3);
                            int remapId  = (type == Type::CHAMFER)
                                               ? REMAP_CHAMFER_FACE
                                               : REMAP_FILLET_FACE;
                            en.h = Remap(predef.entityB, remapId);
                            entity->Add(&en);
                            faceEntityCreated = true;
                        }
                    }
                }
                if(!faceEntityCreated) {
                Entity *faceB = entity->FindByIdNoOops(predef.entityB);
                Entity *faceC = entity->FindByIdNoOops(predef.entityC);
                if(faceB && faceB->IsFace() && faceC && faceC->IsFace()) {
                    Vector nb = faceB->FaceGetNormalNum().WithMagnitude(1);
                    Vector nc = faceC->FaceGetNormalNum().WithMagnitude(1);
                    Vector chamferNormal = nb.Plus(nc).WithMagnitude(1);
                    Vector perp = chamferNormal.Normal(0).WithMagnitude(1);
                    AddParam(param, h.param(1), perp.x);
                    AddParam(param, h.param(2), perp.y);
                    AddParam(param, h.param(3), perp.z);
                    Entity en = {};
                    en.sketch = sketch;
                    en.group = h;
                    en.type  = Entity::Type::FACE_XPROD;
                    en.numPoint  = faceB->FaceGetPointNum();
                    en.numNormal = Quaternion::From(0,
                                       chamferNormal.x, chamferNormal.y, chamferNormal.z);
                    en.param[0]  = h.param(1);
                    en.param[1]  = h.param(2);
                    en.param[2]  = h.param(3);
                    int remapId  = (type == Type::CHAMFER)
                                       ? REMAP_CHAMFER_FACE
                                       : REMAP_FILLET_FACE;
                    en.h = Remap(predef.entityB, remapId);
                    entity->Add(&en);
                } else {
                    // Source face entities not available yet; register dummy params so
                    // that SK.GetParam() doesn't assert if FaceGetNormalNum is called.
                    AddParam(param, h.param(1), 1.0);
                    AddParam(param, h.param(2), 0.0);
                    AddParam(param, h.param(3), 0.0);
                }
                } // !faceEntityCreated
            }
            // For CHAMFER only: generate setback point entities at A, B, D, C.
            // These are computed by replaying Steps 2-8 of MakeFromChamferOf,
            // using opA's runningShell which is available at Generate() time
            // (GenerateAll processes each group's Generate + GenerateShellAndMesh
            // in sequence, so opA's shell is populated before we get here).
            if(type == Type::CHAMFER) {
                SShell *srcShell = &sketch->GetGroup(opA)->runningShell;
                if(srcShell->surface.n > 0) {
                    double dist = valA;
                    hEntity entityB_h = predef.entityB;
                    hEntity entityC_h = predef.entityC;

                    // Find surf1 and surf2 (dual-mode: edge-based or face-based)
                    hSSurface hSurf1 = { 0 }, hSurf2 = { 0 };
                    hSCurve hSharedSC = { 0 };
                    if(entityC_h.v == 0) {
                        // Edge-based mode: find SCurve by edge entity endpoints
                        Entity *edgeEnt = entity->FindByIdNoOops(entityB_h);
                        if(edgeEnt && edgeEnt->type == Entity::Type::LINE_SEGMENT) {
                            Vector eV1 = edgeEnt->EndpointStart();
                            Vector eV2 = edgeEnt->EndpointFinish();
                            for(SCurve &sc : srcShell->curve) {
                                if(sc.pts.n < 2) continue;
                                Vector first = sc.pts[0].p;
                                Vector last = sc.pts[sc.pts.n - 1].p;
                                if((first.Equals(eV1) && last.Equals(eV2)) ||
                                   (first.Equals(eV2) && last.Equals(eV1))) {
                                    hSharedSC = sc.h;
                                    hSurf1 = sc.surfA;
                                    hSurf2 = sc.surfB;
                                    break;
                                }
                            }
                            // Collinear fallback: find SCurve on same line as edge (for multi-op)
                            if(hSharedSC.v == 0) {
                                Vector edgeDir = eV2.Minus(eV1);
                                double edgeLen = edgeDir.Magnitude();
                                if(edgeLen > LENGTH_EPS) {
                                    Vector edgeUnit = edgeDir.ScaledBy(1.0 / edgeLen);
                                    double bestOverlap = -1.0;
                                    for(SCurve &sc2 : srcShell->curve) {
                                        if(sc2.pts.n < 2) continue;
                                        Vector first = sc2.pts[0].p;
                                        Vector last = sc2.pts[sc2.pts.n - 1].p;
                                        Vector df = first.Minus(eV1);
                                        double tf = df.Dot(edgeUnit);
                                        Vector projF = eV1.Plus(edgeUnit.ScaledBy(tf));
                                        if(!first.Equals(projF)) continue;
                                        Vector dl = last.Minus(eV1);
                                        double tl = dl.Dot(edgeUnit);
                                        Vector projL = eV1.Plus(edgeUnit.ScaledBy(tl));
                                        if(!last.Equals(projL)) continue;
                                        if(fabs(tf - tl) < LENGTH_EPS) continue;
                                        bool fInRange = (tf > -LENGTH_EPS && tf < edgeLen + LENGTH_EPS);
                                        bool lInRange = (tl > -LENGTH_EPS && tl < edgeLen + LENGTH_EPS);
                                        if(!fInRange && !lInRange) continue;
                                        double lo = std::min(tf, tl);
                                        double hi = std::max(tf, tl);
                                        double overlapLo = std::max(lo, 0.0);
                                        double overlapHi = std::min(hi, edgeLen);
                                        double overlap = overlapHi - overlapLo;
                                        if(overlap < LENGTH_EPS) continue;
                                        if(overlap > bestOverlap) {
                                            bestOverlap = overlap;
                                            hSharedSC = sc2.h;
                                            hSurf1 = sc2.surfA;
                                            hSurf2 = sc2.surfB;
                                        }
                                    }
                                }
                            }
                        }
                    } else {
                        // Face-based mode: find surfaces by face handle
                        for(SSurface &ss : srcShell->surface) {
                            if(ss.face == entityB_h.v) hSurf1 = ss.h;
                            if(ss.face == entityC_h.v) hSurf2 = ss.h;
                        }
                    }

                    if(hSurf1.v != 0 && hSurf2.v != 0) {
                        if(hSharedSC.v == 0) {
                            // Face-based mode: find shared SCurve (Step 4)
                            for(SCurve &sc : srcShell->curve) {
                                if((sc.surfA == hSurf1 && sc.surfB == hSurf2) ||
                                   (sc.surfA == hSurf2 && sc.surfB == hSurf1)) {
                                    hSharedSC = sc.h;
                                    break;
                                }
                            }
                        }

                        if(hSharedSC.v != 0) {
                            SCurve *sharedSC = srcShell->curve.FindById(hSharedSC);
                            if(sharedSC->pts.n >= 2) {
                                Vector V1 = sharedSC->pts[0].p;
                                Vector V2 = sharedSC->pts[sharedSC->pts.n - 1].p;
                                Vector edgeVec = V2.Minus(V1);
                                double edgeLen = edgeVec.Magnitude();

                                if(edgeLen > LENGTH_EPS && dist > LENGTH_EPS &&
                                   dist <= edgeLen / 2.0) {
                                    Vector t = edgeVec.WithMagnitude(1);

                                    // Step 5.5: V extension for adjacent chamfers.
                                    // If V1 or V2 was truncated by a prior chamfer,
                                    // extend back to the original corner position.
                                    Vector V1_orig = V1;
                                    Vector V2_orig = V2;
                                    hSSurface hAdjCapAtV1 = {};
                                    hSSurface hAdjCapAtV2 = {};
                                    for(SCurve &sc_pre : srcShell->curve) {
                                        if(sc_pre.h == hSharedSC) continue;
                                        if(sc_pre.pts.n < 2) continue;
                                        Vector first_pre = sc_pre.pts[0].p;
                                        Vector last_pre  = sc_pre.pts[sc_pre.pts.n - 1].p;
                                        bool touchesV1_pre = first_pre.Equals(V1) || last_pre.Equals(V1);
                                        bool touchesV2_pre = first_pre.Equals(V2) || last_pre.Equals(V2);
                                        if(!touchesV1_pre && !touchesV2_pre) continue;
                                        for(int side_pre = 0; side_pre < 2; side_pre++) {
                                            hSSurface hCand_pre = (side_pre == 0)
                                                                      ? sc_pre.surfA
                                                                      : sc_pre.surfB;
                                            if(hCand_pre.v == 0) continue;
                                            if(hCand_pre == hSurf1 || hCand_pre == hSurf2) continue;
                                            SSurface *sCand_pre =
                                                srcShell->surface.FindById(hCand_pre);
                                            if(sCand_pre->degm != 1 || sCand_pre->degn != 1)
                                                continue;
                                            double projMax = -1e20, projMin = 1e20;
                                            for(int ci = 0; ci < 2; ci++) {
                                                for(int cj = 0; cj < 2; cj++) {
                                                    double p =
                                                        sCand_pre->ctrl[ci][cj].Dot(t);
                                                    if(p > projMax) projMax = p;
                                                    if(p < projMin) projMin = p;
                                                }
                                            }
                                            if(touchesV2_pre) {
                                                double v2proj = V2.Dot(t);
                                                if(projMax > v2proj + LENGTH_EPS) {
                                                    V2 = V2.Plus(
                                                        t.ScaledBy(projMax - v2proj));
                                                    hAdjCapAtV2 = hCand_pre;
                                                }
                                            }
                                            if(touchesV1_pre) {
                                                double v1proj = V1.Dot(t);
                                                if(projMin < v1proj - LENGTH_EPS) {
                                                    V1 = V1.Plus(
                                                        t.ScaledBy(projMin - v1proj));
                                                    hAdjCapAtV1 = hCand_pre;
                                                }
                                            }
                                        }
                                    }
                                    if(!V1.Equals(V1_orig) || !V2.Equals(V2_orig)) {
                                        edgeVec = V2.Minus(V1);
                                        edgeLen = edgeVec.Magnitude();
                                        t = edgeVec.WithMagnitude(1);
                                    }

                                    SSurface *surf1 = srcShell->surface.FindById(hSurf1);
                                    SSurface *surf2 = srcShell->surface.FindById(hSurf2);

                                    // Step 6: normals at edge midpoint
                                    Vector edgeMid = V1.Plus(V2).ScaledBy(0.5);
                                    Point2d uv1, uv2;
                                    surf1->ClosestPointTo(edgeMid, &uv1);
                                    surf2->ClosestPointTo(edgeMid, &uv2);
                                    Vector n1 = surf1->NormalAt(uv1).WithMagnitude(1);
                                    Vector n2 = surf2->NormalAt(uv2).WithMagnitude(1);

                                    // Step 7: inward offset directions
                                    Vector d1 = n1.Cross(t).WithMagnitude(1);
                                    Vector d2 = n2.Cross(t).WithMagnitude(1);
                                    Vector c1 = surf1->ctrl[0][0].Plus(surf1->ctrl[0][1])
                                                     .Plus(surf1->ctrl[1][0])
                                                     .Plus(surf1->ctrl[1][1]).ScaledBy(0.25);
                                    if(d1.Dot(c1.Minus(V1)) < 0) d1 = d1.ScaledBy(-1);
                                    Vector c2 = surf2->ctrl[0][0].Plus(surf2->ctrl[0][1])
                                                     .Plus(surf2->ctrl[1][0])
                                                     .Plus(surf2->ctrl[1][1]).ScaledBy(0.25);
                                    if(d2.Dot(c2.Minus(V1)) < 0) d2 = d2.ScaledBy(-1);

                                    // Step 7b: orientation normalization (same swap as MakeFromChamferOf)
                                    Vector expectedNormal = t.Cross(d2.Minus(d1));
                                    if(expectedNormal.Dot(n1.Plus(n2)) > 0) {
                                        std::swap(d1, d2);
                                    }

                                    // Step 8: compute setback points
                                    Vector A = V1.Plus(d1.ScaledBy(dist));
                                    Vector B = V2.Plus(d1.ScaledBy(dist));
                                    Vector D = V1.Plus(d2.ScaledBy(dist));
                                    Vector C = V2.Plus(d2.ScaledBy(dist));

                                    // Step 8.5: diagonal trim for adjacent chamfers.
                                    if(hAdjCapAtV2.v != 0) {
                                        SSurface *adjCapV2 =
                                            srcShell->surface.FindById(hAdjCapAtV2);
                                        Point2d uvMidAdj2;
                                        uvMidAdj2.x = 0.5;
                                        uvMidAdj2.y = 0.5;
                                        Vector nAdj2 =
                                            adjCapV2->NormalAt(uvMidAdj2).WithMagnitude(1.0);
                                        Vector ptAdj2 = adjCapV2->ctrl[0][0];
                                        Vector DC = C.Minus(D);
                                        double denom2 = nAdj2.Dot(DC);
                                        double lambda2 =
                                            (fabs(denom2) > LENGTH_EPS)
                                                ? nAdj2.Dot(ptAdj2.Minus(D)) / denom2
                                                : 0.0;
                                        Vector AB = B.Minus(A);
                                        double denomB = nAdj2.Dot(AB);
                                        double lambdaB =
                                            (fabs(denomB) > LENGTH_EPS)
                                                ? nAdj2.Dot(ptAdj2.Minus(A)) / denomB
                                                : 0.0;
                                        if(lambda2 > 1.0 + 1e-3 ||
                                           lambdaB > 1.0 + 1e-3) {
                                            V2 = V2_orig;
                                            B = V2.Plus(d1.ScaledBy(dist));
                                            C = V2.Plus(d2.ScaledBy(dist));
                                            hAdjCapAtV2 = {};
                                            edgeVec = V2.Minus(V1);
                                            edgeLen = edgeVec.Magnitude();
                                            t = edgeVec.WithMagnitude(1);
                                        } else {
                                            if(lambda2 > LENGTH_EPS &&
                                               lambda2 < 1.0 - LENGTH_EPS) {
                                                C = D.Plus(DC.ScaledBy(lambda2));
                                            }
                                            if(lambdaB > LENGTH_EPS &&
                                               lambdaB < 1.0 - LENGTH_EPS) {
                                                B = A.Plus(AB.ScaledBy(lambdaB));
                                            }
                                        }
                                    }
                                    if(hAdjCapAtV1.v != 0) {
                                        SSurface *adjCapV1 =
                                            srcShell->surface.FindById(hAdjCapAtV1);
                                        Point2d uvMidAdj1;
                                        uvMidAdj1.x = 0.5;
                                        uvMidAdj1.y = 0.5;
                                        Vector nAdj1 =
                                            adjCapV1->NormalAt(uvMidAdj1).WithMagnitude(1.0);
                                        Vector ptAdj1 = adjCapV1->ctrl[0][0];
                                        Vector CD = D.Minus(C);
                                        double denom1 = nAdj1.Dot(CD);
                                        double lambda1 =
                                            (fabs(denom1) > LENGTH_EPS)
                                                ? nAdj1.Dot(ptAdj1.Minus(C)) / denom1
                                                : 0.0;
                                        Vector BA = A.Minus(B);
                                        double denomA = nAdj1.Dot(BA);
                                        double lambdaA =
                                            (fabs(denomA) > LENGTH_EPS)
                                                ? nAdj1.Dot(ptAdj1.Minus(B)) / denomA
                                                : 0.0;
                                        if(lambda1 > 1.0 + 1e-3 ||
                                           lambdaA > 1.0 + 1e-3) {
                                            V1 = V1_orig;
                                            A = V1.Plus(d1.ScaledBy(dist));
                                            D = V1.Plus(d2.ScaledBy(dist));
                                            hAdjCapAtV1 = {};
                                            edgeVec = V2.Minus(V1);
                                            edgeLen = edgeVec.Magnitude();
                                            t = edgeVec.WithMagnitude(1);
                                        } else {
                                            if(lambda1 > LENGTH_EPS &&
                                               lambda1 < 1.0 - LENGTH_EPS) {
                                                D = C.Plus(CD.ScaledBy(lambda1));
                                            }
                                            if(lambdaA > LENGTH_EPS &&
                                               lambdaA < 1.0 - LENGTH_EPS) {
                                                A = B.Plus(BA.ScaledBy(lambdaA));
                                            }
                                        }
                                    }

                                    // Hide the original extrude group's point entities at V1 and V2,
                                    // since those vertices no longer exist in the chamfered geometry.
                                    // Also hide the directly selected edge entity and its original endpoints
                                    // when in edge-based mode (handles chained ops where V1/V2 were shortened).
                                    Vector hideP0 = V1_orig, hideP1 = V2_orig;
                                    if(entityC_h.v == 0) {
                                        Entity *selEdgeEnt = entity->FindByIdNoOops(entityB_h);
                                        if(selEdgeEnt && selEdgeEnt->type == Entity::Type::LINE_SEGMENT) {
                                            selEdgeEnt->forceHidden = true;
                                            Entity *sp0 = entity->FindByIdNoOops(selEdgeEnt->point[0]);
                                            Entity *sp1 = entity->FindByIdNoOops(selEdgeEnt->point[1]);
                                            if(sp0) { sp0->forceHidden = true; hideP0 = sp0->PointGetNum(); }
                                            if(sp1) { sp1->forceHidden = true; hideP1 = sp1->PointGetNum(); }
                                        }
                                    }
                                    for(int ei = 0; ei < entity->n; ei++) {
                                        Entity &existEnt = entity->Get(ei);
                                        if(existEnt.IsPoint()) {
                                            Vector ep_ch = existEnt.PointGetNum();
                                            if(ep_ch.Equals(V1_orig) || ep_ch.Equals(V2_orig) ||
                                               ep_ch.Equals(hideP0) || ep_ch.Equals(hideP1)) {
                                                existEnt.forceHidden = true;
                                            }
                                        }
                                    }
                                    // Hide only the specific LINE_SEGMENT entity whose endpoints
                                    // match the chamfered edge.
                                    for(int ei = 0; ei < entity->n; ei++) {
                                        Entity &existEnt = entity->Get(ei);
                                        if(existEnt.type != Entity::Type::LINE_SEGMENT) continue;
                                        Entity *ep0 = entity->FindByIdNoOops(existEnt.point[0]);
                                        Entity *ep1 = entity->FindByIdNoOops(existEnt.point[1]);
                                        if(ep0 && ep1) {
                                            Vector p0 = ep0->PointGetNum();
                                            Vector p1 = ep1->PointGetNum();
                                            if((p0.Equals(V1_orig) && p1.Equals(V2_orig)) ||
                                               (p0.Equals(V2_orig) && p1.Equals(V1_orig)) ||
                                               (p0.Equals(hideP0)  && p1.Equals(hideP1))  ||
                                               (p0.Equals(hideP1)  && p1.Equals(hideP0))) {
                                                existEnt.forceHidden = true;
                                            }
                                        }
                                    }
                                    auto addPt = [&](Vector pt, int remapId) {
                                        Entity en = {};
                                        en.sketch = sketch;
                                        en.group = h;
                                        en.type = Entity::Type::POINT_N_COPY;
                                        en.numPoint = pt;
                                        en.h = Remap(predef.entityB, remapId);
                                        entity->Add(&en);
                                    };
                                    addPt(A, REMAP_CHAMFER_PT_A);
                                    addPt(B, REMAP_CHAMFER_PT_B);
                                    addPt(D, REMAP_CHAMFER_PT_D);
                                    addPt(C, REMAP_CHAMFER_PT_C);
                                    // Also generate LINE_SEGMENT entities for the 4 chamfer
                                    // boundary edges, referencing the POINT_N_COPY entities above.
                                    auto addEdge = [&](int remap0, int remap1, int edgeRemap) {
                                        Entity en = {};
                                        en.sketch = sketch;
                                        en.group = h;
                                        en.type = Entity::Type::LINE_SEGMENT;
                                        en.point[0] = Remap(predef.entityB, remap0);
                                        en.point[1] = Remap(predef.entityB, remap1);
                                        en.h = Remap(predef.entityB, edgeRemap);
                                        entity->Add(&en);
                                    };
                                    addEdge(REMAP_CHAMFER_PT_A, REMAP_CHAMFER_PT_B, REMAP_CHAMFER_EDGE_AB);  // surf1 contact edge
                                    addEdge(REMAP_CHAMFER_PT_D, REMAP_CHAMFER_PT_C, REMAP_CHAMFER_EDGE_DC);  // surf2 contact edge
                                    addEdge(REMAP_CHAMFER_PT_A, REMAP_CHAMFER_PT_D, REMAP_CHAMFER_EDGE_AD);  // top cap at V1
                                    addEdge(REMAP_CHAMFER_PT_B, REMAP_CHAMFER_PT_C, REMAP_CHAMFER_EDGE_BC);  // bottom cap at V2
                                }
                            }
                        }
                    }
                }
            }
            // For FILLET only: generate tangent contact point entities at A0, A1, B0, B1.
            // These are computed by replaying Steps 2-8 of MakeFromFilletOf,
            // using opA's runningShell which is available at Generate() time.
            // setback = r / tan(half_angle), where half_angle = acos(-n1.Dot(n2)) / 2.
            if(type == Type::FILLET) {
                SShell *srcShell = &sketch->GetGroup(opA)->runningShell;
                if(srcShell->surface.n > 0) {
                    double r = valA;
                    hEntity entityB_h = predef.entityB;
                    hEntity entityC_h = predef.entityC;

                    // Find surf1 and surf2 (dual-mode: edge-based or face-based)
                    hSSurface hSurf1 = { 0 }, hSurf2 = { 0 };
                    hSCurve hSharedSC = { 0 };
                    if(entityC_h.v == 0) {
                        // Edge-based mode: find SCurve by edge entity endpoints
                        Entity *edgeEnt = entity->FindByIdNoOops(entityB_h);
                        if(edgeEnt && edgeEnt->type == Entity::Type::LINE_SEGMENT) {
                            Vector eV1 = edgeEnt->EndpointStart();
                            Vector eV2 = edgeEnt->EndpointFinish();
                            for(SCurve &sc : srcShell->curve) {
                                if(sc.pts.n < 2) continue;
                                Vector first = sc.pts[0].p;
                                Vector last = sc.pts[sc.pts.n - 1].p;
                                if((first.Equals(eV1) && last.Equals(eV2)) ||
                                   (first.Equals(eV2) && last.Equals(eV1))) {
                                    hSharedSC = sc.h;
                                    hSurf1 = sc.surfA;
                                    hSurf2 = sc.surfB;
                                    break;
                                }
                            }
                            // Collinear fallback: find SCurve on same line as edge (for multi-op)
                            if(hSharedSC.v == 0) {
                                Vector edgeDir = eV2.Minus(eV1);
                                double edgeLen = edgeDir.Magnitude();
                                if(edgeLen > LENGTH_EPS) {
                                    Vector edgeUnit = edgeDir.ScaledBy(1.0 / edgeLen);
                                    double bestOverlap = -1.0;
                                    for(SCurve &sc2 : srcShell->curve) {
                                        if(sc2.pts.n < 2) continue;
                                        Vector first = sc2.pts[0].p;
                                        Vector last = sc2.pts[sc2.pts.n - 1].p;
                                        Vector df = first.Minus(eV1);
                                        double tf = df.Dot(edgeUnit);
                                        Vector projF = eV1.Plus(edgeUnit.ScaledBy(tf));
                                        if(!first.Equals(projF)) continue;
                                        Vector dl = last.Minus(eV1);
                                        double tl = dl.Dot(edgeUnit);
                                        Vector projL = eV1.Plus(edgeUnit.ScaledBy(tl));
                                        if(!last.Equals(projL)) continue;
                                        if(fabs(tf - tl) < LENGTH_EPS) continue;
                                        bool fInRange = (tf > -LENGTH_EPS && tf < edgeLen + LENGTH_EPS);
                                        bool lInRange = (tl > -LENGTH_EPS && tl < edgeLen + LENGTH_EPS);
                                        if(!fInRange && !lInRange) continue;
                                        double lo = std::min(tf, tl);
                                        double hi = std::max(tf, tl);
                                        double overlapLo = std::max(lo, 0.0);
                                        double overlapHi = std::min(hi, edgeLen);
                                        double overlap = overlapHi - overlapLo;
                                        if(overlap < LENGTH_EPS) continue;
                                        if(overlap > bestOverlap) {
                                            bestOverlap = overlap;
                                            hSharedSC = sc2.h;
                                            hSurf1 = sc2.surfA;
                                            hSurf2 = sc2.surfB;
                                        }
                                    }
                                }
                            }
                        }
                    } else {
                        // Face-based mode: find surfaces by face handle
                        for(SSurface &ss : srcShell->surface) {
                            if(ss.face == entityB_h.v) hSurf1 = ss.h;
                            if(ss.face == entityC_h.v) hSurf2 = ss.h;
                        }
                    }

                    if(hSurf1.v != 0 && hSurf2.v != 0) {
                        if(hSharedSC.v == 0) {
                            // Face-based mode: find shared SCurve
                            for(SCurve &sc : srcShell->curve) {
                                if((sc.surfA == hSurf1 && sc.surfB == hSurf2) ||
                                   (sc.surfA == hSurf2 && sc.surfB == hSurf1)) {
                                    hSharedSC = sc.h;
                                    break;
                                }
                            }
                        }

                        if(hSharedSC.v != 0) {
                            SCurve *sharedSC = srcShell->curve.FindById(hSharedSC);
                            if(sharedSC->pts.n >= 2) {
                                Vector V1 = sharedSC->pts[0].p;
                                Vector V2 = sharedSC->pts[sharedSC->pts.n - 1].p;
                                Vector edgeVec = V2.Minus(V1);
                                double edgeLen = edgeVec.Magnitude();

                                if(edgeLen > LENGTH_EPS && r > LENGTH_EPS) {
                                    Vector t = edgeVec.WithMagnitude(1);
                                    SSurface *surf1 = srcShell->surface.FindById(hSurf1);
                                    SSurface *surf2 = srcShell->surface.FindById(hSurf2);
                                    Vector edgeMid = V1.Plus(V2).ScaledBy(0.5);
                                    Point2d uv1, uv2;
                                    surf1->ClosestPointTo(edgeMid, &uv1);
                                    surf2->ClosestPointTo(edgeMid, &uv2);
                                    Vector n1 = surf1->NormalAt(uv1).WithMagnitude(1);
                                    Vector n2 = surf2->NormalAt(uv2).WithMagnitude(1);
                                    Vector d1 = n1.Cross(t).WithMagnitude(1);
                                    Vector d2 = n2.Cross(t).WithMagnitude(1);
                                    Vector c1 = surf1->ctrl[0][0].Plus(surf1->ctrl[0][1])
                                                     .Plus(surf1->ctrl[1][0])
                                                     .Plus(surf1->ctrl[1][1]).ScaledBy(0.25);
                                    if(d1.Dot(c1.Minus(V1)) < 0) d1 = d1.ScaledBy(-1);
                                    Vector c2 = surf2->ctrl[0][0].Plus(surf2->ctrl[0][1])
                                                     .Plus(surf2->ctrl[1][0])
                                                     .Plus(surf2->ctrl[1][1]).ScaledBy(0.25);
                                    if(d2.Dot(c2.Minus(V1)) < 0) d2 = d2.ScaledBy(-1);
                                    double cosDihedral = d1.Dot(d2);
                                    if(cosDihedral < -1.0 + 1e-9) cosDihedral = -1.0 + 1e-9;
                                    if(cosDihedral >  1.0 - 1e-9) cosDihedral =  1.0 - 1e-9;
                                    if(fabs(d1.Dot(n2)) > 1e-4) {
                                        double half_angle = acos(cosDihedral) / 2.0;
                                        double tanHalf = tan(half_angle);
                                        if(fabs(tanHalf) > 1e-10) {
                                            double setback = r / tanHalf;
                                            if(setback > LENGTH_EPS) {
                                                Vector expectedNormal = t.Cross(d2.Minus(d1));
                                                if(expectedNormal.Dot(n1.Plus(n2)) > 0) {
                                                    std::swap(d1, d2);
                                                }
                                                Vector A0 = V1.Plus(d1.ScaledBy(setback));
                                                Vector A1 = V2.Plus(d1.ScaledBy(setback));
                                                Vector B0 = V1.Plus(d2.ScaledBy(setback));
                                                Vector B1 = V2.Plus(d2.ScaledBy(setback));
                                                // Hide the directly selected edge entity and its original
                                                // endpoints in edge-based mode (handles chained ops where
                                                // V1/V2 were shortened by prior chamfer/fillet).
                                                Vector hideP0 = V1, hideP1 = V2;
                                                if(entityC_h.v == 0) {
                                                    Entity *selEdgeEnt = entity->FindByIdNoOops(entityB_h);
                                                    if(selEdgeEnt && selEdgeEnt->type == Entity::Type::LINE_SEGMENT) {
                                                        selEdgeEnt->forceHidden = true;
                                                        Entity *sp0 = entity->FindByIdNoOops(selEdgeEnt->point[0]);
                                                        Entity *sp1 = entity->FindByIdNoOops(selEdgeEnt->point[1]);
                                                        if(sp0) { sp0->forceHidden = true; hideP0 = sp0->PointGetNum(); }
                                                        if(sp1) { sp1->forceHidden = true; hideP1 = sp1->PointGetNum(); }
                                                    }
                                                }
                                                for(int ei_f = 0; ei_f < entity->n; ei_f++) {
                                                    Entity &existEnt_f = entity->Get(ei_f);
                                                    if(existEnt_f.IsPoint()) {
                                                        Vector ep_f = existEnt_f.PointGetNum();
                                                        if(ep_f.Equals(V1) || ep_f.Equals(V2) ||
                                                           ep_f.Equals(hideP0) || ep_f.Equals(hideP1)) {
                                                            existEnt_f.forceHidden = true;
                                                        }
                                                    }
                                                }
                                                for(int ei_f = 0; ei_f < entity->n; ei_f++) {
                                                    Entity &existEnt_f = entity->Get(ei_f);
                                                    if(existEnt_f.type != Entity::Type::LINE_SEGMENT) continue;
                                                    Entity *ep0_f = entity->FindByIdNoOops(existEnt_f.point[0]);
                                                    Entity *ep1_f = entity->FindByIdNoOops(existEnt_f.point[1]);
                                                    if(ep0_f && ep1_f) {
                                                        Vector p0_f = ep0_f->PointGetNum();
                                                        Vector p1_f = ep1_f->PointGetNum();
                                                        if((p0_f.Equals(V1) && p1_f.Equals(V2)) ||
                                                           (p0_f.Equals(V2) && p1_f.Equals(V1)) ||
                                                           (p0_f.Equals(hideP0) && p1_f.Equals(hideP1)) ||
                                                           (p0_f.Equals(hideP1) && p1_f.Equals(hideP0))) {
                                                            existEnt_f.forceHidden = true;
                                                        }
                                                    }
                                                }
                                                auto addPt = [&](Vector pt, int remapId) {
                                                    Entity en = {};
                                                    en.sketch = sketch;
                                                    en.group = h;
                                                    en.type = Entity::Type::POINT_N_COPY;
                                                    en.numPoint = pt;
                                                    en.h = Remap(predef.entityB, remapId);
                                                    entity->Add(&en);
                                                };
                                                addPt(A0, REMAP_FILLET_PT_A);
                                                addPt(A1, REMAP_FILLET_PT_B);
                                                addPt(B0, REMAP_FILLET_PT_D);
                                                addPt(B1, REMAP_FILLET_PT_C);
                                                // Also generate LINE_SEGMENT entities for the 2 fillet
                                                // contact edges (straight lines on each adjacent face).
                                                // Cap arcs at V1 and V2 are non-linear; TODO.
                                                auto addEdge = [&](int remap0, int remap1, int edgeRemap) {
                                                    Entity en = {};
                                                    en.sketch = sketch;
                                                    en.group = h;
                                                    en.type = Entity::Type::LINE_SEGMENT;
                                                    en.point[0] = Remap(predef.entityB, remap0);
                                                    en.point[1] = Remap(predef.entityB, remap1);
                                                    en.h = Remap(predef.entityB, edgeRemap);
                                                    entity->Add(&en);
                                                };
                                                addEdge(REMAP_FILLET_PT_A, REMAP_FILLET_PT_B, REMAP_FILLET_EDGE_AB);  // surf1 contact
                                                addEdge(REMAP_FILLET_PT_D, REMAP_FILLET_PT_C, REMAP_FILLET_EDGE_DC);  // surf2 contact
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            return;
        case Type::LINKED:
            // The translation vector
            AddParam(param, h.param(0), gp.x);
            AddParam(param, h.param(1), gp.y);
            AddParam(param, h.param(2), gp.z);
            // The rotation quaternion
            AddParam(param, h.param(3), 1);
            AddParam(param, h.param(4), 0);
            AddParam(param, h.param(5), 0);
            AddParam(param, h.param(6), 0);

            // Not using range-for here because we're changing the size of entity in the loop.
            for(i = 0; i < impEntity.n; i++) {
                Entity *ie = &(impEntity[i]);
                CopyEntity(sketch, entity, ie, 0, 0,
                    h.param(0), h.param(1), h.param(2),
                    h.param(3), h.param(4), h.param(5), h.param(6), NO_PARAM,
                    CopyAs::N_ROT_TRANS);
            }
            return;
    }
    ssassert(false, "Unexpected group type");
}

bool Group::IsSolvedOkay() const {
    return this->solved.how == SolveResult::OKAY ||
           (this->allowRedundant && this->solved.how == SolveResult::REDUNDANT_OKAY);
}

void Group::AddEq(IdList<Equation,hEquation> *l, Expr *expr, int index) {
    Equation eq;
    eq.e = expr;
    eq.h = h.equation(index);
    l->Add(&eq);
}

void Group::GenerateEquations(Sketch *sketch, IdList<Equation,hEquation> *l) {
    if(type == Type::LINKED) {
        // Normalize the quaternion
        ExprQuaternion q = {
            Expr::From(h.param(3)),
            Expr::From(h.param(4)),
            Expr::From(h.param(5)),
            Expr::From(h.param(6)) };
        AddEq(l, (q.Magnitude())->Minus(Expr::From(1)), 0);
    } else if(type == Type::ROTATE || type == Type::REVOLVE || type == Type::HELIX) {
        // The axis and center of rotation are specified numerically
#define EC(x) (Expr::From(x))
#define EP(x) (Expr::From(h.param(x)))
        ExprVector orig = sketch->GetEntity(predef.origin)->PointGetExprs();
        AddEq(l, (orig.x)->Minus(EP(0)), 0);
        AddEq(l, (orig.y)->Minus(EP(1)), 1);
        AddEq(l, (orig.z)->Minus(EP(2)), 2);
        // param 3 is the angle, which is free
        Vector axis = sketch->GetEntity(predef.entityB)->VectorGetNum();
        axis = axis.WithMagnitude(1);
        AddEq(l, (EC(axis.x))->Minus(EP(4)), 3);
        AddEq(l, (EC(axis.y))->Minus(EP(5)), 4);
        AddEq(l, (EC(axis.z))->Minus(EP(6)), 5);
#undef EC
#undef EP
        if(type == Type::HELIX) {
            if(valB != 0.0) {
                AddEq(l, Expr::From(h.param(7))->Times(Expr::From(PI))->
                Minus(Expr::From(h.param(3))->Times(Expr::From(valB))), 6);
            }
        }
    } else if((type == Type::EXTRUDE) && (subtype != Subtype::ONE_SKEWED) &&
              (subtype != Subtype::TWO_SKEWED)) {
        if(predef.entityB != Entity::FREE_IN_3D) {
            // The extrusion path is locked along a line, normal to the
            // specified workplane. Don't constrain for skewed extrusions.
            Entity *w = sketch->GetEntity(predef.entityB);
            ExprVector u = w->Normal()->NormalExprsU();
            ExprVector v = w->Normal()->NormalExprsV();
            ExprVector extruden = {
                Expr::From(h.param(0)),
                Expr::From(h.param(1)),
                Expr::From(h.param(2)) };

            AddEq(l, u.Dot(extruden), 0);
            AddEq(l, v.Dot(extruden), 1);
        }
    } else if(type == Type::TRANSLATE) {
        if(predef.entityB != Entity::FREE_IN_3D) {
            Entity *w = sketch->GetEntity(predef.entityB);
            ExprVector n = w->Normal()->NormalExprsN();
            ExprVector trans;
            trans = ExprVector::From(h.param(0), h.param(1), h.param(2));

            // The translation vector is parallel to the workplane
            AddEq(l, trans.Dot(n), 0);
        }
    }
}

hEntity Group::Remap(hEntity in, int copyNumber) {
    auto it = remap.find({ in, copyNumber });
    if(it == remap.end()) {
        // Due to the way the remap value is combined with the group handle into a 32-bit
        // handle value to generate an entity handle, the mapped value must fit in a 16-bit
        // variable.
        // This limit can be lifted once the handle values are extended to 64-bit.
        ssassert(remap.size() < (1 << 16) - 1, "Too many entities in group");
        std::tie(it, std::ignore) =
            remap.insert({ { in, copyNumber }, { (uint32_t)remap.size() + 1 } });
    }
    return h.entity(it->second.v);
}

void Group::MakeExtrusionLines(Sketch *sketch, EntityList *el, hEntity in) {
    Entity *ep = sketch->GetEntity(in);

    Entity en = {};
    en.sketch = sketch;
    if(ep->IsPoint()) {
        // A point gets extruded to form a line segment
        en.point[0] = Remap(ep->h, REMAP_TOP);
        en.point[1] = Remap(ep->h, REMAP_BOTTOM);
        en.group = h;
        en.construction = ep->construction;
        en.style = ep->style;
        en.h = Remap(ep->h, REMAP_PT_TO_LINE);
        en.type = Entity::Type::LINE_SEGMENT;
        el->Add(&en);
    } else if(ep->type == Entity::Type::LINE_SEGMENT) {
        // A line gets extruded to form a plane face; an endpoint of the
        // original line is a point in the plane, and the line is in the plane.
        Vector a = sketch->GetEntity(ep->point[0])->PointGetNum();
        Vector b = sketch->GetEntity(ep->point[1])->PointGetNum();
        Vector ab = b.Minus(a);

        en.param[0] = h.param(0);
        en.param[1] = h.param(1);
        en.param[2] = h.param(2);
        en.numPoint = a;
        // we need a point somewhere on the face, and it must be from the current group.
        en.point[0] = Remap(ep->point[0], REMAP_TOP);
        en.numNormal = Quaternion::From(0, ab.x, ab.y, ab.z);

        en.group = h;
        en.construction = ep->construction;
        en.style = ep->style;
        en.h = Remap(ep->h, REMAP_LINE_TO_FACE);
        en.type = Entity::Type::FACE_XPROD;
        el->Add(&en);
    }
}

void Group::MakeLatheCircles(Sketch *sketch, EntityList *el, ParamList *param, hEntity in,
                             Vector pt, Vector axis) {
    Entity *ep = sketch->GetEntity(in);

    Entity en = {};
    en.sketch = sketch;
    if(ep->IsPoint()) {
        // A point gets revolved to form an arc.
        en.point[0] = Remap(ep->h, REMAP_LATHE_ARC_CENTER);
        en.point[1] = Remap(ep->h, REMAP_LATHE_START);
        en.point[2] = en.point[1]; //Remap(ep->h, REMAP_LATHE_END);

        // Get arc center and point on arc.
        Entity *pc = sketch->GetEntity(en.point[0]);
        Entity *pp = sketch->GetEntity(en.point[1]);

        // Project arc point to the revolution axis and use it for arc center.
        double k = pp->numPoint.Minus(pt).Dot(axis) / axis.Dot(axis);
        pc->numPoint = pt.Plus(axis.ScaledBy(k));

        // Create arc entity.
        en.group = h;
        en.construction = ep->construction;
        en.style = ep->style;
        en.h = Remap(ep->h, REMAP_PT_TO_ARC);
        en.type = Entity::Type::ARC_OF_CIRCLE;

        // Generate a normal.
        Entity n = {};
        n.sketch = sketch;
        n.workplane = en.workplane;
        n.h = Remap(ep->h, REMAP_PT_TO_NORMAL);
        n.group = en.group;
        n.style = en.style;
        n.type = Entity::Type::NORMAL_N_COPY;

        // Create basis for the normal.
        Vector nu = pp->numPoint.Minus(pc->numPoint).WithMagnitude(1.0);
        Vector nv = nu.Cross(axis).WithMagnitude(1.0);
        n.numNormal = Quaternion::From(nv, nu);

        // The point determines where the normal gets displayed on-screen;
        // it's entirely cosmetic.
        n.point[0] = en.point[0];
        el->Add(&n);
        en.normal = n.h;
        el->Add(&en);
    }
}

void Group::MakeLatheSurfacesSelectable(Sketch *sketch, EntityList *el, hEntity in,
                                        Vector axis) {
    Entity *ep = sketch->GetEntity(in);

    Entity en = {};
    en.sketch = sketch;
    if(ep->type == Entity::Type::LINE_SEGMENT) {
        // An axis-perpendicular line gets revolved to form a face.
        Vector a = sketch->GetEntity(ep->point[0])->PointGetNum();
        Vector b = sketch->GetEntity(ep->point[1])->PointGetNum();
        Vector u = b.Minus(a).WithMagnitude(1.0);

        // Check for perpendicularity: calculate cosine of the angle
        // between axis and line direction and check that
        // cos(angle) == 0 <-> angle == +-90 deg.
        if(fabs(u.Dot(axis) / axis.Magnitude()) < ANGLE_COS_EPS) {
            en.param[0] = h.param(0);
            en.param[1] = h.param(1);
            en.param[2] = h.param(2);
            Vector v = axis.Cross(u).WithMagnitude(1.0);
            Vector n = u.Cross(v);
            en.numNormal = Quaternion::From(0, n.x, n.y, n.z);

            en.group = h;
            en.construction = ep->construction;
            en.style = ep->style;
            en.h = Remap(ep->h, REMAP_LINE_TO_FACE);
            en.type = Entity::Type::FACE_NORMAL_PT;
            en.point[0] = Remap(ep->point[0], REMAP_LATHE_START);
            el->Add(&en);
        }
    }
}

// For Revolve and Helix groups the end faces are remapped from an arbitrary
// point on the sketch. We reference the transformed point but there is
// no existing normal so we need to define the rotation and timesApplied.
void Group::MakeRevolveEndFaces(Sketch *sketch, EntityList *el, hEntity pt, int ai, int af)
{
    if(pt.v == 0) return;
    Group *src = sketch->GetGroup(opA);
    Vector n = src->polyLoops.normal;

    // When there is no loop normal (e.g. if the loop is broken), use normal of workplane
    // as fallback, to avoid breaking constraints depending on the faces.
    if(n.Equals({0, 0, 0}) && src->type == Group::Type::DRAWING_WORKPLANE) {
        n = sketch->GetEntity(src->h.entity(0))->Normal()->NormalN();
    }

    Entity en = {};
    en.sketch = sketch;
    en.type = Entity::Type::FACE_ROT_NORMAL_PT;
    en.group = h;
    // The center of rotation
    en.param[0] = h.param(0);
    en.param[1] = h.param(1);
    en.param[2] = h.param(2);
    // The rotation quaternion
    en.param[3] = h.param(3);
    en.param[4] = h.param(4);
    en.param[5] = h.param(5);
    en.param[6] = h.param(6);

    en.numNormal = Quaternion::From(0, n.x, n.y, n.z);
    en.point[0] = Remap(pt, REMAP_LATHE_START);
    en.timesApplied = ai;
    en.h = Remap(Entity::NO_ENTITY, REMAP_LATHE_START);
    el->Add(&en);

    en.point[0] = Remap(pt, REMAP_LATHE_END);
    en.timesApplied = af;
    en.h = Remap(Entity::NO_ENTITY, REMAP_LATHE_END);
    el->Add(&en);
}

void Group::MakeExtrusionTopBottomFaces(Sketch *sketch, EntityList *el, hEntity pt)
{
    if(pt.v == 0) return;
    Group *src = sketch->GetGroup(opA);
    Vector n = src->polyLoops.normal;

    // When there is no loop normal (e.g. if the loop is broken), use normal of workplane
    // as fallback, to avoid breaking constraints depending on the faces.
    if(n.Equals({0, 0, 0}) && src->type == Group::Type::DRAWING_WORKPLANE) {
        n = sketch->GetEntity(src->h.entity(0))->Normal()->NormalN();
    }

    Entity en = {};
    en.sketch = sketch;
    en.type = Entity::Type::FACE_NORMAL_PT;
    en.group = h;

    en.numNormal = Quaternion::From(0, n.x, n.y, n.z);
    en.point[0] = Remap(pt, REMAP_TOP);
    en.h = Remap(Entity::NO_ENTITY, REMAP_TOP);
    el->Add(&en);

    en.point[0] = Remap(pt, REMAP_BOTTOM);
    en.h = Remap(Entity::NO_ENTITY, REMAP_BOTTOM);
    el->Add(&en);
}

void Group::CopyEntity(Sketch *sketch, EntityList *el,
                       Entity *ep, int timesApplied, int remap,
                       hParam dx, hParam dy, hParam dz,
                       hParam qw, hParam qvx, hParam qvy, hParam qvz, hParam dist,
                       CopyAs as)
{
    Entity en = {};
    en.sketch = sketch;
    en.type = ep->type;
    en.extraPoints = ep->extraPoints;
    en.h = Remap(ep->h, remap);
    en.timesApplied = timesApplied;
    en.group = h;
    en.construction = ep->construction;
    en.style = ep->style;
    en.str = ep->str;
    en.font = ep->font;
    en.file = ep->file;

    switch(ep->type) {
        case Entity::Type::WORKPLANE:
            // Don't copy these.
            return;

        case Entity::Type::POINT_N_COPY:
        case Entity::Type::POINT_N_TRANS:
        case Entity::Type::POINT_N_ROT_TRANS:
        case Entity::Type::POINT_N_ROT_AA:
        case Entity::Type::POINT_N_ROT_AXIS_TRANS:
        case Entity::Type::POINT_IN_3D:
        case Entity::Type::POINT_IN_2D:
            if(as == CopyAs::N_TRANS) {
                en.type = Entity::Type::POINT_N_TRANS;
                en.param[0] = dx;
                en.param[1] = dy;
                en.param[2] = dz;
            } else if(as == CopyAs::NUMERIC) {
                en.type = Entity::Type::POINT_N_COPY;
            } else {
                if(as == CopyAs::N_ROT_AA) {
                    en.type = Entity::Type::POINT_N_ROT_AA;
                } else if (as == CopyAs::N_ROT_AXIS_TRANS) {
                    en.type = Entity::Type::POINT_N_ROT_AXIS_TRANS;
                } else {
                    en.type = Entity::Type::POINT_N_ROT_TRANS;
                }
                en.param[0] = dx;
                en.param[1] = dy;
                en.param[2] = dz;
                en.param[3] = qw;
                en.param[4] = qvx;
                en.param[5] = qvy;
                en.param[6] = qvz;
                if (as ==  CopyAs::N_ROT_AXIS_TRANS) {
                    en.param[7] = dist;
                }
            }
            en.numPoint = (ep->actPoint).ScaledBy(scale);
            break;

        case Entity::Type::NORMAL_N_COPY:
        case Entity::Type::NORMAL_N_ROT:
        case Entity::Type::NORMAL_N_ROT_AA:
        case Entity::Type::NORMAL_IN_3D:
        case Entity::Type::NORMAL_IN_2D:
            if(as == CopyAs::N_TRANS || as == CopyAs::NUMERIC) {
                en.type = Entity::Type::NORMAL_N_COPY;
            } else {  // N_ROT_AXIS_TRANS probably doesn't warrant a new entity Type
                if(as == CopyAs::N_ROT_AA || as == CopyAs::N_ROT_AXIS_TRANS) {
                    en.type = Entity::Type::NORMAL_N_ROT_AA;
                } else {
                    en.type = Entity::Type::NORMAL_N_ROT;
                }
                en.param[0] = qw;
                en.param[1] = qvx;
                en.param[2] = qvy;
                en.param[3] = qvz;
            }
            en.numNormal = ep->actNormal;
            if(scale < 0) en.numNormal = en.numNormal.Mirror();

            en.point[0] = Remap(ep->point[0], remap);
            break;

        case Entity::Type::DISTANCE_N_COPY:
        case Entity::Type::DISTANCE:
            en.type = Entity::Type::DISTANCE_N_COPY;
            en.numDistance = ep->actDistance*fabs(scale);
            break;

        case Entity::Type::FACE_NORMAL_PT:
        case Entity::Type::FACE_XPROD:
        case Entity::Type::FACE_N_ROT_TRANS:
        case Entity::Type::FACE_N_TRANS:
        case Entity::Type::FACE_N_ROT_AA:
        case Entity::Type::FACE_ROT_NORMAL_PT:
        case Entity::Type::FACE_N_ROT_AXIS_TRANS:
            if(as == CopyAs::N_TRANS) {
                en.type = Entity::Type::FACE_N_TRANS;
                en.param[0] = dx;
                en.param[1] = dy;
                en.param[2] = dz;
            } else if (as == CopyAs::NUMERIC) {
                en.type = Entity::Type::FACE_NORMAL_PT;
            } else if (as == CopyAs::N_ROT_AXIS_TRANS) {
                en.type = Entity::Type::FACE_N_ROT_AXIS_TRANS;
                en.param[0] = dx;
                en.param[1] = dy;
                en.param[2] = dz;
                en.param[3] = qw;
                en.param[4] = qvx;
                en.param[5] = qvy;
                en.param[6] = qvz;
                en.param[7] = dist;
            } else {
                if(as == CopyAs::N_ROT_AA) {
                    en.type = Entity::Type::FACE_N_ROT_AA;
                } else {
                    en.type = Entity::Type::FACE_N_ROT_TRANS;
                }
                en.param[0] = dx;
                en.param[1] = dy;
                en.param[2] = dz;
                en.param[3] = qw;
                en.param[4] = qvx;
                en.param[5] = qvy;
                en.param[6] = qvz;
            }
            en.numPoint  = (ep->actPoint).ScaledBy(scale);
            en.numNormal = (ep->actNormal).ScaledBy(scale);
            // the new face needs an associated point (old files may not have one)
            if(ep->point[0].v != 0) {
                en.point[0] = Remap(ep->point[0], remap);
            }
            break;

        default: {
            if((Entity::Type::IMAGE == ep->type) && (true == ep->construction)) {
                // Do not copy image entities if they are construction.
                return;
            }

            int i, points;
            bool hasNormal, hasDistance;
            ssassert(EntReqTable::GetEntityInfo(ep->type, ep->extraPoints,
                NULL, &points, &hasNormal, &hasDistance), "No entity info");
            for(i = 0; i < points; i++) {
                en.point[i] = Remap(ep->point[i], remap);
            }
            if(hasNormal)   en.normal   = Remap(ep->normal, remap);
            if(hasDistance) en.distance = Remap(ep->distance, remap);
            break;
        }
    }

    // If the entity came from an linked file where it was invisible then
    // ep->actiVisble will be false, and we should hide it. Or if the entity
    // came from a copy (e.g. step and repeat) of a force-hidden linked
    // entity, then we also want to hide it.
    en.forceHidden = (!ep->actVisible) || ep->forceHidden;

    el->Add(&en);
}

bool Group::ShouldDrawExploded() const {
    return SS.explode && h == SS.GW.activeGroup && type == Type::DRAWING_WORKPLANE && !SS.exportMode;
}

} // namespace SolveSpace
