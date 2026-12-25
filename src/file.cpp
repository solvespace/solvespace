//-----------------------------------------------------------------------------
// Routines to write and read our .slvs file format.
//
// Copyright 2008-2013 Jonathan Westhues.
//-----------------------------------------------------------------------------
#include "solvespace.h"

namespace SolveSpace {

#define VERSION_STRING "\261\262\263" "SolveSpaceREVa"

static int StrStartsWith(const char *str, const char *start) {
    return memcmp(str, start, strlen(start)) == 0;
}

static bool ParseHexEntityLine(const char *line, std::vector<hEntity> *out) {
    const char *q = line;
    while(*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
    if(*q == '\0' || *q == '}') return false;
    while(*q != '\0') {
        while(*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if(*q == '\0' || *q == '}') break;
        char *end = NULL;
        unsigned long ev = strtoul(q, &end, 16);
        if(end == q) break;
        hEntity he = { (uint32_t)ev };
        out->push_back(he);
        q = end;
    }
    return true;
}

//-----------------------------------------------------------------------------
// Clear and free all the dynamic memory associated with our currently-loaded
// sketch. This does not leave the program in an acceptable state (with the
// references created, and so on), so anyone calling this must fix that later.
//-----------------------------------------------------------------------------
void SolveSpaceUI::ClearExisting() {
    UndoClearStack(&redo);
    UndoClearStack(&undo);

    for(hGroup hg : SK.groupOrder) {
        Group *g = SK.GetGroup(hg);
        g->Clear();
    }

    SK.constraint.Clear();
    SK.request.Clear();
    SK.group.Clear();
    SK.groupOrder.Clear();
    SK.style.Clear();
    ClearLinkedSketches();

    SK.entity.Clear();
    SK.param.Clear();
    images.clear();
}

hGroup SolveSpaceUI::CreateDefaultDrawingGroup() {
    Group g = {};

    // And an empty group, for the first stuff the user draws.
    g.visible = true;
    g.name = C_("group-name", "sketch-in-plane");
    g.type = Group::Type::DRAWING_WORKPLANE;
    g.subtype = Group::Subtype::WORKPLANE_BY_POINT_ORTHO;
    g.order = 1;
    g.predef.q = Quaternion::From(1, 0, 0, 0);
    hRequest hr = Request::HREQUEST_REFERENCE_XY;
    g.predef.origin = hr.entity(1);
    SK.group.AddAndAssignId(&g);
    SK.GetGroup(g.h)->activeWorkplane = g.h.entity(0);
    return g.h;
}

void SolveSpaceUI::NewFile() {
    ClearExisting();

    // Our initial group, that contains the references.
    Group g = {};
    g.visible = true;
    g.name = C_("group-name", "#references");
    g.type = Group::Type::DRAWING_3D;
    g.order = 0;
    g.h = Group::HGROUP_REFERENCES;
    SK.group.Add(&g);

    // Let's create three two-d coordinate systems, for the coordinate
    // planes; these are our references, present in every sketch.
    Request r = {};
    r.type = Request::Type::WORKPLANE;
    r.group = Group::HGROUP_REFERENCES;
    r.workplane = Entity::FREE_IN_3D;

    r.h = Request::HREQUEST_REFERENCE_XY;
    SK.request.Add(&r);

    r.h = Request::HREQUEST_REFERENCE_YZ;
    SK.request.Add(&r);

    r.h = Request::HREQUEST_REFERENCE_ZX;
    SK.request.Add(&r);

    CreateDefaultDrawingGroup();
}

const SolveSpaceUI::SaveTable SolveSpaceUI::SAVED[] = {
    { 'g',  "Group.h.v",                'x',    &(SS.sv.g.h.v)                },
    { 'g',  "Group.type",               'd',    &(SS.sv.g.type)               },
    { 'g',  "Group.order",              'd',    &(SS.sv.g.order)              },
    { 'g',  "Group.name",               'S',    &(SS.sv.g.name)               },
    { 'g',  "Group.activeWorkplane.v",  'x',    &(SS.sv.g.activeWorkplane.v)  },
    { 'g',  "Group.opA.v",              'x',    &(SS.sv.g.opA.v)              },
    { 'g',  "Group.opB.v",              'x',    &(SS.sv.g.opB.v)              },
    { 'g',  "Group.valA",               'f',    &(SS.sv.g.valA)               },
    { 'g',  "Group.valB",               'f',    &(SS.sv.g.valB)               },
    { 'g',  "Group.valC",               'f',    &(SS.sv.g.valC)               },
    { 'g',  "Group.color",              'c',    &(SS.sv.g.color)              },
    { 'g',  "Group.subtype",            'd',    &(SS.sv.g.subtype)            },
    { 'g',  "Group.skipFirst",          'b',    &(SS.sv.g.skipFirst)          },
    { 'g',  "Group.meshCombine",        'd',    &(SS.sv.g.meshCombine)        },
    { 'g',  "Group.forceToMesh",        'd',    &(SS.sv.g.forceToMesh)        },
    { 'g',  "Group.predef.q.w",         'f',    &(SS.sv.g.predef.q.w)         },
    { 'g',  "Group.predef.q.vx",        'f',    &(SS.sv.g.predef.q.vx)        },
    { 'g',  "Group.predef.q.vy",        'f',    &(SS.sv.g.predef.q.vy)        },
    { 'g',  "Group.predef.q.vz",        'f',    &(SS.sv.g.predef.q.vz)        },
    { 'g',  "Group.predef.origin.v",    'x',    &(SS.sv.g.predef.origin.v)    },
    { 'g',  "Group.predef.entityB.v",   'x',    &(SS.sv.g.predef.entityB.v)   },
    { 'g',  "Group.predef.entityC.v",   'x',    &(SS.sv.g.predef.entityC.v)   },
    { 'g',  "Group.predef.swapUV",      'b',    &(SS.sv.g.predef.swapUV)      },
    { 'g',  "Group.predef.negateU",     'b',    &(SS.sv.g.predef.negateU)     },
    { 'g',  "Group.predef.negateV",     'b',    &(SS.sv.g.predef.negateV)     },
    { 'g',  "Group.visible",            'b',    &(SS.sv.g.visible)            },
    { 'g',  "Group.suppress",           'b',    &(SS.sv.g.suppress)           },
    { 'g',  "Group.relaxConstraints",   'b',    &(SS.sv.g.relaxConstraints)   },
    { 'g',  "Group.allowRedundant",     'b',    &(SS.sv.g.allowRedundant)     },
    { 'g',  "Group.allDimsReference",   'b',    &(SS.sv.g.allDimsReference)   },
    { 'g',  "Group.scale",              'f',    &(SS.sv.g.scale)              },
    { 'g',  "Group.remap",              'M',    &(SS.sv.g.remap)              },
    { 'g',  "Group.impFile",            'i',    NULL                          },
    { 'g',  "Group.impFileRel",         'P',    &(SS.sv.g.linkFile)           },
    { 'g',  "Group.loftSections",           'L',    &(SS.sv.g.loftSections)           },
    { 'g',  "Group.loftClosed",             'B',    &(SS.sv.g.loftClosed)             },
    { 'g',  "Group.loftPathMode",           'd',    &(SS.sv.g.loftPathMode)           },
    { 'g',  "Group.loftGuides",             'G',    &(SS.sv.g.loftGuides)             },
    { 'g',  "Group.loftCenterline",         'E',    &(SS.sv.g.loftCenterline)         },
    { 'g',  "Group.loftCenterlineSections", 'd',    &(SS.sv.g.loftCenterlineSections) },
    { 'g',  "Group.loftConnectors",         'K',    &(SS.sv.g.loftConnectors)         },
    { 'g',  "Group.loftStartCond",          'd',    &(SS.sv.g.loftStartCond)          },
    { 'g',  "Group.loftEndCond",            'd',    &(SS.sv.g.loftEndCond)            },
    { 'g',  "Group.loftStartDir.v",         'x',    &(SS.sv.g.loftStartDir.v)         },
    { 'g',  "Group.loftEndDir.v",           'x',    &(SS.sv.g.loftEndDir.v)           },
    { 'g',  "Group.loftStartWeight",        'f',    &(SS.sv.g.loftStartWeight)        },
    { 'g',  "Group.loftEndWeight",          'f',    &(SS.sv.g.loftEndWeight)          },

    { 'p',  "Param.h.v.",               'x',    &(SS.sv.p.h.v)                },
    { 'p',  "Param.val",                'f',    &(SS.sv.p.val)                },

    { 'r',  "Request.h.v",              'x',    &(SS.sv.r.h.v)                },
    { 'r',  "Request.type",             'd',    &(SS.sv.r.type)               },
    { 'r',  "Request.extraPoints",      'd',    &(SS.sv.r.extraPoints)        },
    { 'r',  "Request.workplane.v",      'x',    &(SS.sv.r.workplane.v)        },
    { 'r',  "Request.group.v",          'x',    &(SS.sv.r.group.v)            },
    { 'r',  "Request.construction",     'b',    &(SS.sv.r.construction)       },
    { 'r',  "Request.style",            'x',    &(SS.sv.r.style)              },
    { 'r',  "Request.str",              'S',    &(SS.sv.r.str)                },
    { 'r',  "Request.font",             'S',    &(SS.sv.r.font)               },
    { 'r',  "Request.file",             'P',    &(SS.sv.r.file)               },
    { 'r',  "Request.aspectRatio",      'f',    &(SS.sv.r.aspectRatio)        },
    { 'r',  "Request.expression",       'S',    &(SS.sv.r.expression)         },

    { 'e',  "Entity.h.v",               'x',    &(SS.sv.e.h.v)                },
    { 'e',  "Entity.type",              'd',    &(SS.sv.e.type)               },
    { 'e',  "Entity.construction",      'b',    &(SS.sv.e.construction)       },
    { 'e',  "Entity.style",             'x',    &(SS.sv.e.style)              },
    { 'e',  "Entity.str",               'S',    &(SS.sv.e.str)                },
    { 'e',  "Entity.font",              'S',    &(SS.sv.e.font)               },
    { 'e',  "Entity.file",              'P',    &(SS.sv.e.file)               },
    { 'e',  "Entity.point[0].v",        'x',    &(SS.sv.e.point[0].v)         },
    { 'e',  "Entity.point[1].v",        'x',    &(SS.sv.e.point[1].v)         },
    { 'e',  "Entity.point[2].v",        'x',    &(SS.sv.e.point[2].v)         },
    { 'e',  "Entity.point[3].v",        'x',    &(SS.sv.e.point[3].v)         },
    { 'e',  "Entity.point[4].v",        'x',    &(SS.sv.e.point[4].v)         },
    { 'e',  "Entity.point[5].v",        'x',    &(SS.sv.e.point[5].v)         },
    { 'e',  "Entity.point[6].v",        'x',    &(SS.sv.e.point[6].v)         },
    { 'e',  "Entity.point[7].v",        'x',    &(SS.sv.e.point[7].v)         },
    { 'e',  "Entity.point[8].v",        'x',    &(SS.sv.e.point[8].v)         },
    { 'e',  "Entity.point[9].v",        'x',    &(SS.sv.e.point[9].v)         },
    { 'e',  "Entity.point[10].v",       'x',    &(SS.sv.e.point[10].v)        },
    { 'e',  "Entity.point[11].v",       'x',    &(SS.sv.e.point[11].v)        },
    { 'e',  "Entity.extraPoints",       'd',    &(SS.sv.e.extraPoints)        },
    { 'e',  "Entity.normal.v",          'x',    &(SS.sv.e.normal.v)           },
    { 'e',  "Entity.distance.v",        'x',    &(SS.sv.e.distance.v)         },
    { 'e',  "Entity.workplane.v",       'x',    &(SS.sv.e.workplane.v)        },
    { 'e',  "Entity.actPoint.x",        'f',    &(SS.sv.e.actPoint.x)         },
    { 'e',  "Entity.actPoint.y",        'f',    &(SS.sv.e.actPoint.y)         },
    { 'e',  "Entity.actPoint.z",        'f',    &(SS.sv.e.actPoint.z)         },
    { 'e',  "Entity.actNormal.w",       'f',    &(SS.sv.e.actNormal.w)        },
    { 'e',  "Entity.actNormal.vx",      'f',    &(SS.sv.e.actNormal.vx)       },
    { 'e',  "Entity.actNormal.vy",      'f',    &(SS.sv.e.actNormal.vy)       },
    { 'e',  "Entity.actNormal.vz",      'f',    &(SS.sv.e.actNormal.vz)       },
    { 'e',  "Entity.actDistance",       'f',    &(SS.sv.e.actDistance)        },
    { 'e',  "Entity.actVisible",        'b',    &(SS.sv.e.actVisible),        },


    { 'c',  "Constraint.h.v",           'x',    &(SS.sv.c.h.v)                },
    { 'c',  "Constraint.type",          'd',    &(SS.sv.c.type)               },
    { 'c',  "Constraint.group.v",       'x',    &(SS.sv.c.group.v)            },
    { 'c',  "Constraint.workplane.v",   'x',    &(SS.sv.c.workplane.v)        },
    { 'c',  "Constraint.valA",          'f',    &(SS.sv.c.valA)               },
    { 'c',  "Constraint.valP.v",        'x',    &(SS.sv.c.valP.v)             },
    { 'c',  "Constraint.ptA.v",         'x',    &(SS.sv.c.ptA.v)              },
    { 'c',  "Constraint.ptB.v",         'x',    &(SS.sv.c.ptB.v)              },
    { 'c',  "Constraint.entityA.v",     'x',    &(SS.sv.c.entityA.v)          },
    { 'c',  "Constraint.entityB.v",     'x',    &(SS.sv.c.entityB.v)          },
    { 'c',  "Constraint.entityC.v",     'x',    &(SS.sv.c.entityC.v)          },
    { 'c',  "Constraint.entityD.v",     'x',    &(SS.sv.c.entityD.v)          },
    { 'c',  "Constraint.other",         'b',    &(SS.sv.c.other)              },
    { 'c',  "Constraint.other2",        'b',    &(SS.sv.c.other2)             },
    { 'c',  "Constraint.reference",     'b',    &(SS.sv.c.reference)          },
    { 'c',  "Constraint.comment",       'S',    &(SS.sv.c.comment)            },
    { 'c',  "Constraint.expression",    'S',    &(SS.sv.c.expression)         },
    { 'c',  "Constraint.exprScale",     'f',    &(SS.sv.c.exprScale)          },
    { 'c',  "Constraint.disp.offset.x", 'f',    &(SS.sv.c.disp.offset.x)      },
    { 'c',  "Constraint.disp.offset.y", 'f',    &(SS.sv.c.disp.offset.y)      },
    { 'c',  "Constraint.disp.offset.z", 'f',    &(SS.sv.c.disp.offset.z)      },
    { 'c',  "Constraint.disp.style",    'x',    &(SS.sv.c.disp.style)         },

    { 's',  "Style.h.v",                'x',    &(SS.sv.s.h.v)                },
    { 's',  "Style.name",               'S',    &(SS.sv.s.name)               },
    { 's',  "Style.width",              'f',    &(SS.sv.s.width)              },
    { 's',  "Style.widthAs",            'd',    &(SS.sv.s.widthAs)            },
    { 's',  "Style.textHeight",         'f',    &(SS.sv.s.textHeight)         },
    { 's',  "Style.textHeightAs",       'd',    &(SS.sv.s.textHeightAs)       },
    { 's',  "Style.textAngle",          'f',    &(SS.sv.s.textAngle)          },
    { 's',  "Style.textOrigin",         'x',    &(SS.sv.s.textOrigin)         },
    { 's',  "Style.color",              'c',    &(SS.sv.s.color)              },
    { 's',  "Style.fillColor",          'c',    &(SS.sv.s.fillColor)          },
    { 's',  "Style.filled",             'b',    &(SS.sv.s.filled)             },
    { 's',  "Style.visible",            'b',    &(SS.sv.s.visible)            },
    { 's',  "Style.exportable",         'b',    &(SS.sv.s.exportable)         },
    { 's',  "Style.stippleType",        'd',    &(SS.sv.s.stippleType)        },
    { 's',  "Style.stippleScale",       'f',    &(SS.sv.s.stippleScale)       },

    { 0, NULL, 0, NULL }
};

struct SAVEDptr {
    EntityMap                  &M() { return *((EntityMap *)this); }
    std::vector<LoftSection>   &L() { return *((std::vector<LoftSection> *)this); }
    std::vector<LoftGuideRail> &G() { return *((std::vector<LoftGuideRail> *)this); }
    std::vector<hEntity>       &E() { return *((std::vector<hEntity> *)this); }
    std::vector<LoftConnector> &K() { return *((std::vector<LoftConnector> *)this); }
    std::string    &S() { return *((std::string *)this); }
    Platform::Path &P() { return *((Platform::Path *)this); }
    bool      &b() { return *((bool *)this); }
    RgbaColor &c() { return *((RgbaColor *)this); }
    int       &d() { return *((int *)this); }
    double    &f() { return *((double *)this); }
    uint32_t  &x() { return *((uint32_t *)this); }
};

void SolveSpaceUI::SaveUsingTable(const Platform::Path &filename, int type) {
    int i;
    for(i = 0; SAVED[i].type != 0; i++) {
        if(SAVED[i].type != type) continue;

        int fmt = SAVED[i].fmt;
        SAVEDptr *p = (SAVEDptr *)SAVED[i].ptr;
        // Any items that aren't specified are assumed to be zero
        if(fmt == 'S' && p->S().empty())          continue;
        if(fmt == 'P' && p->P().IsEmpty())        continue;
        if(fmt == 'B' && !p->b())                 continue;
        if(fmt == 'd' && p->d() == 0)             continue;
        if(fmt == 'f' && EXACT(p->f() == 0.0))    continue;
        if(fmt == 'x' && p->x() == 0)             continue;
        if(fmt == 'L' && p->L().empty())          continue;
        if(fmt == 'G' && p->G().empty())          continue;
        if(fmt == 'E' && p->E().empty())          continue;
        if(fmt == 'K' && p->K().empty())          continue;
        if(fmt == 'i')                            continue;

        fprintf(fh, "%s=", SAVED[i].desc);
        switch(fmt) {
            case 'S': fprintf(fh, "%s",    p->S().c_str());       break;
            case 'b':
            case 'B': fprintf(fh, "%d",    p->b() ? 1 : 0);       break;
            case 'c': fprintf(fh, "%08x",  p->c().ToPackedInt()); break;
            case 'd': fprintf(fh, "%d",    p->d());               break;
            case 'f': fprintf(fh, "%.20f", p->f());               break;
            case 'x': fprintf(fh, "%08x",  p->x());               break;

            case 'P': {
                if(!p->P().IsEmpty()) {
                    Platform::Path relativePath = p->P().Expand(/*fromCurrentDirectory=*/true).RelativeTo(filename.Expand(/*fromCurrentDirectory=*/true).Parent());
                    ssassert(!relativePath.IsEmpty(), "Cannot relativize path");
                    fprintf(fh, "%s", relativePath.ToPortable().c_str());
                }
                break;
            }

            case 'M': {
                fprintf(fh, "{\n");
                // Sort the mapping, since EntityMap is not deterministic.
                std::vector<std::pair<EntityKey, EntityId>> sorted(p->M().begin(), p->M().end());
                std::sort(sorted.begin(), sorted.end(),
                    [](std::pair<EntityKey, EntityId> &a, std::pair<EntityKey, EntityId> &b) {
                        return a.second.v < b.second.v;
                    });
                for(const auto &it : sorted) {
                    fprintf(fh, "    %d %08x %d\n",
                            it.second.v, it.first.input.v, it.first.copyNumber);
                }
                fprintf(fh, "}");
                break;
            }

            case 'L': {
                fprintf(fh, "{\n");
                for(const LoftSection &sec : p->L()) {
                    fprintf(fh, "    %08x %08x %d %d\n",
                            sec.group.v, sec.point.v, sec.seamShift, sec.reverse ? 1 : 0);
                }
                fprintf(fh, "}");
                break;
            }

            case 'G': {
                fprintf(fh, "{\n");
                for(const LoftGuideRail &rail : p->G()) {
                    if(rail.curves.empty()) continue;
                    fprintf(fh, "   ");
                    for(const hEntity &he : rail.curves) {
                        fprintf(fh, " %08x", he.v);
                    }
                    fprintf(fh, "\n");
                }
                fprintf(fh, "}");
                break;
            }

            case 'E': {
                fprintf(fh, "{\n");
                for(const hEntity &he : p->E()) {
                    fprintf(fh, "    %08x\n", he.v);
                }
                fprintf(fh, "}");
                break;
            }

            case 'K': {
                fprintf(fh, "{\n");
                for(const LoftConnector &conn : p->K()) {
                    if(conn.points.empty()) continue;
                    fprintf(fh, "   ");
                    for(const hEntity &he : conn.points) {
                        fprintf(fh, " %08x", he.v);
                    }
                    fprintf(fh, "\n");
                }
                fprintf(fh, "}");
                break;
            }

            case 'i': break;

            default: ssassert(false, "Unexpected value format");
        }
        fprintf(fh, "\n");
    }
}

bool SolveSpaceUI::SaveToFile(const Platform::Path &filename) {
    // Make sure all the entities are regenerated up to date, since they will be exported.
    SS.ScheduleShowTW();
    SS.GenerateAll(SolveSpaceUI::Generate::ALL);

    for(Group &g : SK.group) {
        if(g.type != Group::Type::LINKED) continue;

        // Expand for "filename" below is needed on Linux when the file was opened with a relative
        // path on the command line. dialog->RunModal() in SolveSpaceUI::GetFilenameAndSave will
        // convert the file name to full path on Windows but not on GTK.
        if(g.linkFile.Expand(/*fromCurrentDirectory=*/true)
               .RelativeTo(filename.Expand(/*fromCurrentDirectory=*/true))
               .IsEmpty()) {
            Error("This sketch links the sketch '%s'; it can only be saved "
                  "on the same volume.", g.linkFile.raw.c_str());
            return false;
        }
    }

    fh = OpenFile(filename, "wb");
    if(!fh) {
        Error("Couldn't write to file '%s'", filename.raw.c_str());
        return false;
    }

    fprintf(fh, "%s\n\n\n", VERSION_STRING);

    int i, j;
    for(auto &g : SK.group) {
        sv.g = g;
        SaveUsingTable(filename, 'g');
        fprintf(fh, "AddGroup\n\n");
    }

    for(auto &p : SK.param) {
        sv.p = p;
        SaveUsingTable(filename, 'p');
        fprintf(fh, "AddParam\n\n");
    }

    for(auto &r : SK.request) {
        sv.r = r;
        SaveUsingTable(filename, 'r');
        fprintf(fh, "AddRequest\n\n");
    }

    for(auto &e : SK.entity) {
        e.CalculateNumerical(/*forExport=*/true);
        sv.e = e;
        SaveUsingTable(filename, 'e');
        fprintf(fh, "AddEntity\n\n");
    }

    for(auto &c : SK.constraint) {
        sv.c = c;
        SaveUsingTable(filename, 'c');
        fprintf(fh, "AddConstraint\n\n");
    }

    for(auto &s : SK.style) {
        sv.s = s;
        if(sv.s.h.v >= Style::FIRST_CUSTOM) {
            SaveUsingTable(filename, 's');
            fprintf(fh, "AddStyle\n\n");
        }
    }

    // The mesh or shell of the last group is regenerated when a file is
    // opened or linked, so it is saved only if asked, for older versions,
    // which link a file by reading it.
    if(!saveSolid) {
        fclose(fh);
        return true;
    }

    // A group will have either a mesh or a shell, but not both; but the code
    // to print either of those just does nothing if the mesh/shell is empty.

    Group *g = SK.GetGroup(*SK.groupOrder.Last());
    SMesh *m = &g->runningMesh;
    for(i = 0; i < m->l.n; i++) {
        STriangle *tr = &(m->l[i]);
        fprintf(fh, "Triangle %08x %08x "
                "%.20f %.20f %.20f  %.20f %.20f %.20f  %.20f %.20f %.20f\n",
            tr->meta.face, tr->meta.color.ToPackedInt(),
            CO(tr->a), CO(tr->b), CO(tr->c));
    }

    SShell *s = &g->runningShell;
    for(SSurface &srf : s->surface) {
        fprintf(fh, "Surface %08x %08x %08x %d %d\n",
            srf.h.v, srf.color.ToPackedInt(), srf.face, srf.degm, srf.degn);
        for(i = 0; i <= srf.degm; i++) {
            for(j = 0; j <= srf.degn; j++) {
                fprintf(fh, "SCtrl %d %d %.20f %.20f %.20f Weight %20.20f\n",
                    i, j, CO(srf.ctrl[i][j]), srf.weight[i][j]);
            }
        }

        STrimBy *stb;
        for(stb = srf.trim.First(); stb; stb = srf.trim.NextAfter(stb)) {
            fprintf(fh, "TrimBy %08x %d %.20f %.20f %.20f  %.20f %.20f %.20f\n",
                stb->curve.v, stb->backwards ? 1 : 0,
                CO(stb->start), CO(stb->finish));
        }

        fprintf(fh, "AddSurface\n");
    }
    for(SCurve &sc : s->curve) {
        fprintf(fh, "Curve %08x %d %d %08x %08x\n",
            sc.h.v,
            sc.isExact ? 1 : 0, sc.exact.deg,
            sc.surfA.v, sc.surfB.v);

        if(sc.isExact) {
            for(i = 0; i <= sc.exact.deg; i++) {
                fprintf(fh, "CCtrl %d %.20f %.20f %.20f Weight %.20f\n",
                    i, CO(sc.exact.ctrl[i]), sc.exact.weight[i]);
            }
        }
        SCurvePt *scpt;
        for(scpt = sc.pts.First(); scpt; scpt = sc.pts.NextAfter(scpt)) {
            fprintf(fh, "CurvePt %d %.20f %.20f %.20f\n",
                scpt->vertex ? 1 : 0, CO(scpt->p));
        }

        fprintf(fh, "AddCurve\n");
    }

    fclose(fh);

    return true;
}

void SolveSpaceUI::LoadUsingTable(const Platform::Path &filename, char *key, char *val) {
    int i;
    for(i = 0; SAVED[i].type != 0; i++) {
        if(strcmp(SAVED[i].desc, key)==0) {
            SAVEDptr *p = (SAVEDptr *)SAVED[i].ptr;
            unsigned int u = 0;
            switch(SAVED[i].fmt) {
                case 'S': p->S() = val;                     break;
                case 'b':
                case 'B': p->b() = (atoi(val) != 0);        break;
                case 'd': p->d() = atoi(val);               break;
                case 'f': p->f() = atof(val);               break;
                case 'x': sscanf(val, "%x", &u); p->x()= u; break;

                case 'P': {
                    Platform::Path path = Platform::Path::FromPortable(val);
                    if(!path.IsEmpty()) {
                        p->P() = filename.Parent().Join(path).Expand();
                    }
                    break;
                }

                case 'c':
                    sscanf(val, "%x", &u);
                    p->c() = RgbaColor::FromPackedInt(u);
                    break;

                case 'M': {
                    p->M().clear();
                    for(;;) {
                        EntityKey ek;
                        EntityId ei;
                        char line2[1024];
                        if (fgets(line2, (int)sizeof(line2), fh) == NULL)
                            break;
                        if(sscanf(line2, "%d %x %d", &(ei.v), &(ek.input.v),
                                                     &(ek.copyNumber)) == 3) {
                            if(ei.v == Entity::NO_ENTITY.v) {
                                // Commit bd84bc1a mistakenly introduced code that would remap
                                // some entities to NO_ENTITY. This was fixed in commit bd84bc1a,
                                // but files created meanwhile are corrupt, and can cause crashes.
                                //
                                // To fix this, we skip any such remaps when loading; they will be
                                // recreated on the next regeneration. Any resulting orphans will
                                // be pruned in the usual way, recovering to a well-defined state.
                                continue;
                            }
                            p->M().insert({ ek, ei });
                        } else {
                            break;
                        }
                    }
                    break;
                }

                case 'L': {
                    p->L().clear();
                    for(;;) {
                        char line2[1024];
                        if(fgets(line2, (int)sizeof(line2), fh) == NULL)
                            break;
                        unsigned int gv = 0, pv = 0;
                        int seamShift = 0, rev = 0;
                        if(sscanf(line2, "%x %x %d %d", &gv, &pv, &seamShift, &rev) == 4) {
                            LoftSection sec = {};
                            sec.group.v   = (uint32_t)gv;
                            sec.point.v   = (uint32_t)pv;
                            sec.seamShift = seamShift;
                            sec.reverse   = (rev != 0);
                            p->L().push_back(sec);
                        } else {
                            break;
                        }
                    }
                    break;
                }

                case 'G': {
                    p->G().clear();
                    for(;;) {
                        char line2[4096];
                        if(fgets(line2, (int)sizeof(line2), fh) == NULL)
                            break;
                        LoftGuideRail rail = {};
                        if(!ParseHexEntityLine(line2, &rail.curves))
                            break;
                        if(!rail.curves.empty()) {
                            p->G().push_back(rail);
                        }
                    }
                    break;
                }

                case 'E': {
                    p->E().clear();
                    for(;;) {
                        char line2[1024];
                        if(fgets(line2, (int)sizeof(line2), fh) == NULL)
                            break;
                        unsigned int ev = 0;
                        if(sscanf(line2, "%x", &ev) == 1) {
                            hEntity he = { (uint32_t)ev };
                            p->E().push_back(he);
                        } else {
                            break;
                        }
                    }
                    break;
                }

                case 'K': {
                    p->K().clear();
                    for(;;) {
                        char line2[4096];
                        if(fgets(line2, (int)sizeof(line2), fh) == NULL)
                            break;
                        LoftConnector conn = {};
                        if(!ParseHexEntityLine(line2, &conn.points))
                            break;
                        if(!conn.points.empty()) {
                            p->K().push_back(conn);
                        }
                    }
                    break;
                }

                case 'i': break;

                default: ssassert(false, "Unexpected value format");
            }
            break;
        }
    }
    if(SAVED[i].type == 0) {
        fileLoadError = true;
    }
}

bool SolveSpaceUI::ReadSketchFile(const Platform::Path &filename, Sketch *sketch,
                                  EntityList *savedEntities, bool *isEmpty) {
    fileLoadError = false;
    *isEmpty = true;

    fh = OpenFile(filename, "rb");
    if(!fh) return false;

    sv = {};
    sv.g.scale = 1; // default is 1, not 0; so legacy files need this
    Style::FillDefaultStyle(&sv.s);

    char line[1024];
    while(fgets(line, (int)sizeof(line), fh)) {
        char *s = strchr(line, '\n');
        if(s) *s = '\0';
        // We should never get files with \r characters in them, but mailers
        // will sometimes mangle attachments.
        s = strchr(line, '\r');
        if(s) *s = '\0';

        if(*line == '\0') continue;

        *isEmpty = false;

        char *e = strchr(line, '=');
        if(e) {
            *e = '\0';
            char *key = line, *val = e+1;
            LoadUsingTable(filename, key, val);
        } else if(strcmp(line, "AddGroup")==0) {
            // legacy files have a spurious dependency between linked groups
            // and their parent groups, remove
            if(sv.g.type == Group::Type::LINKED)
                sv.g.opA.v = 0;

            sketch->group.Add(&(sv.g));
            sv.g = {};
            sv.g.scale = 1; // default is 1, not 0; so legacy files need this
        } else if(strcmp(line, "AddParam")==0) {
            // params are regenerated, but we want to preload the values
            // for initial guesses
            sketch->param.Add(&(sv.p));
            sv.p = {};
        } else if(strcmp(line, "AddEntity")==0) {
            // entities are regenerated, but the saved ones may be wanted
            if(savedEntities != NULL) {
                savedEntities->Add(&(sv.e));
            }
            sv.e = {};
        } else if(strcmp(line, "AddRequest")==0) {
            sketch->request.Add(&(sv.r));
            sv.r = {};
        } else if(strcmp(line, "AddConstraint")==0) {
            sketch->constraint.Add(&(sv.c));
            sv.c = {};
        } else if(strcmp(line, "AddStyle")==0) {
            sketch->style.Add(&(sv.s));
            sv.s = {};
            Style::FillDefaultStyle(&sv.s);
        } else if(strcmp(line, VERSION_STRING)==0) {
            // do nothing, version string
        } else if(StrStartsWith(line, "Triangle ")      ||
                  StrStartsWith(line, "Surface ")       ||
                  StrStartsWith(line, "SCtrl ")         ||
                  StrStartsWith(line, "TrimBy ")        ||
                  StrStartsWith(line, "Curve ")         ||
                  StrStartsWith(line, "CCtrl ")         ||
                  StrStartsWith(line, "CurvePt ")       ||
                  strcmp(line, "AddSurface")==0         ||
                  strcmp(line, "AddCurve")==0)
        {
            // ignore the mesh or shell, since we regenerate that
        } else {
            fileLoadError = true;
        }
    }

    fclose(fh);
    return true;
}

bool SolveSpaceUI::LoadFromFile(const Platform::Path &filename, bool canCancel) {
    allConsistent = false;

    // Don't clear the sketch for a file that can't be read.
    FILE *f = OpenFile(filename, "rb");
    if(!f) {
        Error("Couldn't read from file '%s'", filename.raw.c_str());
        return false;
    }
    fclose(f);

    ClearExisting();

    bool fileIsEmpty;
    ReadSketchFile(filename, &SK, /*savedEntities=*/NULL, &fileIsEmpty);

    if(fileIsEmpty) {
        Error(_("The file is empty. It may be corrupt."));
        NewFile();
    }

    if(fileLoadError) {
        Error(_("Unrecognized data in file. This file may be corrupt, or "
                "from a newer version of the program."));
        // At least leave the program in a non-crashing state.
        if(SK.group.IsEmpty()) {
            NewFile();
        }
    }
    if(!ReloadAllLinked(filename, canCancel)) {
        return false;
    }
    UpgradeLegacyData();

    return true;
}

void Sketch::UpgradeLegacyData(const GenerateOptions &opts, GenerateResult *result) {
    for(Request &r : this->request) {
        switch(r.type) {
            // TTF text requests saved in versions prior to 3.0 only have two
            // reference points (origin and origin plus v); version 3.0 adds two
            // more points, and if we don't do anything, then they will appear
            // at workplane origin, and the solver will mess up the sketch if
            // it is not fully constrained.
            case Request::Type::TTF_TEXT: {
                EntityList entity = {};
                ParamList  param = {};
                r.Generate(this, &entity, &param);

                // If we didn't load all of the entities and params that this
                // request would generate, then add them now, so that we can
                // force them to their appropriate positions.
                for(Param &p : param) {
                    if(this->param.FindByIdNoOops(p.h) != NULL) continue;
                    this->param.Add(&p);
                }
                bool allPointsExist = true;
                for(Entity &e : entity) {
                    if(this->entity.FindByIdNoOops(e.h) != NULL) continue;
                    this->entity.Add(&e);
                    allPointsExist = false;
                }

                if(!allPointsExist) {
                    Entity *text = entity.FindById(r.h.entity(0));
                    Entity *b = entity.FindById(text->point[2]);
                    Entity *c = entity.FindById(text->point[3]);
                    ExprVector bex, cex;
                    text->RectGetPointsExprs(&bex, &cex);
                    b->PointForceParamTo(Vector::From(Evaluate(bex.x), Evaluate(bex.y),
                                                      Evaluate(bex.z)));
                    c->PointForceParamTo(Vector::From(Evaluate(cex.x), Evaluate(cex.y),
                                                      Evaluate(cex.z)));
                }
                entity.Clear();
                param.Clear();
                break;
            }

            default:
                break;
        }
    }

    // Constraints saved in versions prior to 3.0 never had any params;
    // version 3.0 introduced params to constraints to avoid the hairy ball problem,
    // so force them where they belong.
    ParamList oldParam = {};
    this->param.DeepCopyInto(&oldParam);
    // Regenerate, without solving anything
    RegenerateGroupOrder();
    GenerateEntities(opts, result);

    auto AllParamsExistFor = [&](Constraint &c) {
        ParamList param = {};
        c.Generate(&param);
        bool allParamsExist = true;
        for(Param &p : param) {
            if(oldParam.FindByIdNoOops(p.h) != NULL) continue;
            allParamsExist = false;
            break;
        }
        param.Clear();
        return allParamsExist;
    };

    for(Constraint &c : this->constraint) {
        switch(c.type) {
            case Constraint::Type::PT_ON_LINE: {
                if(AllParamsExistFor(c)) continue;

                EntityBase *eln = this->GetEntity(c.entityA);
                EntityBase *ea = this->GetEntity(eln->point[0]);
                EntityBase *eb = this->GetEntity(eln->point[1]);
                EntityBase *ep = this->GetEntity(c.ptA);

                ExprVector exp = ep->PointGetExprsInWorkplane(c.workplane);
                ExprVector exa = ea->PointGetExprsInWorkplane(c.workplane);
                ExprVector exb = eb->PointGetExprsInWorkplane(c.workplane);
                ExprVector exba = exb.Minus(exa);
                Param *p = this->GetParam(c.h.param(0));
                p->val = Evaluate(exba.Dot(exp.Minus(exa))) / Evaluate(exba.Dot(exba));
                break;
            }

            case Constraint::Type::CUBIC_LINE_TANGENT: {
                if(AllParamsExistFor(c)) continue;

                EntityBase *cubic = this->GetEntity(c.entityA);
                EntityBase *line  = this->GetEntity(c.entityB);

                ExprVector a;
                if(c.other) {
                    a = cubic->CubicGetFinishTangentExprs();
                } else {
                    a = cubic->CubicGetStartTangentExprs();
                }

                ExprVector b = line->VectorGetExprs();

                Param *param = this->GetParam(c.h.param(0));
                param->val = Evaluate(a.Dot(b)) / Evaluate(b.Dot(b));
                break;
            }

            case Constraint::Type::SAME_ORIENTATION: {
                if(AllParamsExistFor(c)) continue;

                EntityBase *an = this->GetEntity(c.entityA);
                EntityBase *bn = this->GetEntity(c.entityB);

                ExprVector a = an->NormalExprsN();
                ExprVector b = bn->NormalExprsN();

                Param *param = this->GetParam(c.h.param(0));
                param->val = Evaluate(a.Dot(b)) / Evaluate(b.Dot(b));
                break;
            }

            case Constraint::Type::PARALLEL: {
                if(AllParamsExistFor(c)) continue;

                EntityBase *ea = this->GetEntity(c.entityA),
                           *eb = this->GetEntity(c.entityB);
                ExprVector a = ea->VectorGetExprsInWorkplane(c.workplane);
                ExprVector b = eb->VectorGetExprsInWorkplane(c.workplane);

                Param *param = this->GetParam(c.h.param(0));
                param->val = Evaluate(a.Dot(b)) / Evaluate(b.Dot(b));
                break;
            }

            default:
                break;
        }
    }
    oldParam.Clear();
}

void SolveSpaceUI::UpgradeLegacyData() {
    Sketch::GenerateOptions opts = {};
    opts.first = -1;
    opts.last = -1;
    opts.sys = &sys;
    Sketch::GenerateResult result;
    SK.UpgradeLegacyData(opts, &result);

    deleted.requests += result.requests;
    deleted.groups += result.groups;
    deleted.constraints += result.constraints;
    deleted.nonTrivialConstraints += result.nonTrivialConstraints;
}

// Whether the file is a SolveSpace sketch, rather than a mesh or a board
static bool IsSketchFile(const Platform::Path &filename) {
    std::string ext = filename.Extension();
    return !(ext == "emn" || ext == "EMN" || ext == "stl" || ext == "STL");
}

bool SolveSpaceUI::LoadEntitiesFromFile(const Platform::Path &filename, EntityList *le,
                                        SMesh *m, SShell *sh)
{
    if(strcmp(filename.Extension().c_str(), "emn")==0) {
        return LinkIDF(filename, le, m, sh);
    } else if(strcmp(filename.Extension().c_str(), "EMN")==0) {
        return LinkIDF(filename, le, m, sh);
    } else if(strcmp(filename.Extension().c_str(), "stl")==0) {
        return LinkStl(filename, le, m, sh);    
    } else if(strcmp(filename.Extension().c_str(), "STL")==0) {
        return LinkStl(filename, le, m, sh);    
    } else {
        // Generate the linked sketch; if that can't be done, use what was
        // saved in its file when it was last generated.
        if(LoadLinkedSketch(filename, LinkValues(), le, m, sh, NULL, /*checkFiles=*/true)) {
            return true;
        }
        return LoadEntitiesFromSlvs(filename, le, m, sh);
    }
}

bool SolveSpaceUI::LoadLinkedGroup(Group *g, const LinkValues &values, bool checkFiles) {
    g->impEntity.Clear();
    g->impMesh.Clear();
    g->impShell.Clear();
    g->linkValues = values;
    g->linkParams.clear();

    bool ok;
    if(IsSketchFile(g->linkFile)) {
        // If the linked sketch can't be generated, use what was saved in its
        // file when it was last generated, without any values.
        ok = LoadLinkedSketch(g->linkFile, values, &g->impEntity, &g->impMesh, &g->impShell,
                              &g->linkParams, checkFiles) ||
             LoadEntitiesFromSlvs(g->linkFile, &g->impEntity, &g->impMesh, &g->impShell);
    } else {
        ok = LoadEntitiesFromFile(g->linkFile, &g->impEntity, &g->impMesh, &g->impShell);
    }
    if(ok && g->IsTriangleMeshAssembly()) {
        g->forceToMesh = true;
    }
    return ok;
}

// Generating a sketch loads what a linked group gets, when the values given
// to the linked sketch's parameters change; files aren't checked for changes
// then, since that can happen on every step of a drag.
bool SolveSpaceUI::LoadLinkedForGeneration(Group *g, const LinkValues &values) {
    return SS.LoadLinkedGroup(g, values, /*checkFiles=*/false);
}

// The hash of a file's contents, or false if it can't be read.
static bool HashOfFile(const Platform::Path &filename, size_t *hash) {
    std::string data;
    if(!ReadFile(filename, &data)) return false;
    *hash = std::hash<std::string>()(data);
    return true;
}

std::string SolveSpaceUI::LinkKey(const Platform::Path &filename, const LinkValues &values) {
    std::string key = filename.raw;
    for(const LinkValue &lv : values) {
        key += ssprintf("\n%s=%.17g", lv.name.c_str(), lv.value);
    }
    return key;
}

void SolveSpaceUI::DropLinkedSketchFile(const Platform::Path &filename) {
    LinkedSketchFile *lf = &linkedSketchFiles[filename];
    if(lf->sketch != NULL) {
        lf->sketch->Clear();
        delete lf->sketch;
    }
    lf->saved.Clear();
    linkedSketchFiles.erase(filename);

    // What it made is out of date too.
    std::string prefix = filename.raw + "\n";
    std::vector<std::string> keys;
    for(auto &entry : linkedSketches) {
        if(entry.first == filename.raw || entry.first.compare(0, prefix.size(), prefix) == 0) {
            keys.push_back(entry.first);
        }
    }
    for(const std::string &key : keys) {
        ClearLinkedSketch(&linkedSketches[key]);
        linkedSketches.erase(key);
    }
}

SolveSpaceUI::LinkedSketchFile *SolveSpaceUI::ReadLinkedSketch(const Platform::Path &filename,
                                                               bool checkFiles) {
    if(linkedSketchFiles.count(filename) > 0) {
        LinkedSketchFile *lf = &linkedSketchFiles[filename];
        bool current = true;
        if(checkFiles) {
            for(const LinkedFile &made : lf->madeFrom) {
                size_t hash;
                if(!HashOfFile(made.path, &hash) || hash != made.hash) current = false;
            }
        }
        if(current) return lf;
        DropLinkedSketchFile(filename);
    }

    // A file that links itself, directly or through others, can't be
    // generated.
    for(const Platform::Path &loading : linkedFilesLoading) {
        if(loading.Equals(filename)) return NULL;
    }

    LinkedSketchFile read = {};
    LinkedFile self;
    self.path = filename;
    if(!HashOfFile(filename, &self.hash)) return NULL;
    read.madeFrom.push_back(self);

    read.sketch = new Sketch();
    bool isEmpty;
    bool ok = ReadSketchFile(filename, read.sketch, &read.saved, &isEmpty) &&
              !isEmpty && !fileLoadError;

    // The files that this one links must be loaded before it is generated.
    if(ok) {
        linkedFilesLoading.push_back(filename);
        ok = LoadLinkedGroups(read.sketch, checkFiles);
        linkedFilesLoading.pop_back();
    }
    if(!ok) {
        read.sketch->Clear();
        delete read.sketch;
        read.saved.Clear();
        return NULL;
    }

    Sketch::GenerateOptions opts = {};
    opts.first = -1;
    opts.last = -1;
    opts.sys = &sys;
    Sketch::GenerateResult result;
    read.sketch->UpgradeLegacyData(opts, &result);
    read.sketch->RegenerateGroupOrder();

    // Its parameters are those of its references group.
    for(Request &r : read.sketch->request) {
        if(r.group != Group::HGROUP_REFERENCES || !r.IsNamedParam()) continue;
        LinkValue lv;
        lv.name = r.str;
        lv.value = Request::NAMED_PARAM_DEFAULT;
        if(Param *p = read.sketch->param.FindByIdNoOops(r.NamedParam())) {
            lv.value = p->val;
        }
        read.params.push_back(lv);
    }
    std::sort(read.params.begin(), read.params.end());

    // It was made from the files that its linked groups link, too.
    for(Group &g : read.sketch->group) {
        if(g.type != Group::Type::LINKED) continue;
        if(linkedSketchFiles.count(g.linkFile) > 0) {
            for(const LinkedFile &made : linkedSketchFiles[g.linkFile].madeFrom) {
                read.madeFrom.push_back(made);
            }
        } else {
            LinkedFile made;
            made.path = g.linkFile;
            if(HashOfFile(g.linkFile, &made.hash)) {
                read.madeFrom.push_back(made);
            }
        }
    }

    linkedSketchFiles[filename] = read;
    return &linkedSketchFiles[filename];
}

// Give a linked group what the linked sketch made.
void SolveSpaceUI::UseLinkedSketch(LinkedSketch *ls, EntityList *le, SMesh *m, SShell *sh) {
    le->Clear();
    for(Entity &e : ls->entities) {
        Entity copy = e;
        copy.beziers = {};
        copy.edges = {};
        le->Add(&copy);
    }
    m->MakeFromCopyOf(&ls->mesh);
    sh->MakeFromCopyOf(&ls->shell);

    // Import any styles that we don't have yet.
    for(Style &s : ls->styles) {
        if(SK.style.FindByIdNoOops(s.h) == nullptr) {
            SK.style.Add(&s);
        }
    }
}

void SolveSpaceUI::ClearLinkedSketch(LinkedSketch *ls) {
    ls->entities.Clear();
    ls->mesh.Clear();
    ls->shell.Clear();
    ls->styles.Clear();
}

bool SolveSpaceUI::LoadLinkedSketch(const Platform::Path &filename, const LinkValues &values,
                                    EntityList *le, SMesh *m, SShell *sh, LinkValues *params,
                                    bool checkFiles) {
    LinkedSketchFile *lf = ReadLinkedSketch(filename, checkFiles);
    if(lf == NULL) return false;
    if(params != NULL) *params = lf->params;

    // Use what was made before with these values, if the settings are the
    // same.
    std::string key = LinkKey(filename, values);
    if(linkedSketches.count(key) > 0) {
        LinkedSketch *ls = &linkedSketches[key];
        if(ls->chordTol == chordTol && ls->maxSegments == maxSegments) {
            UseLinkedSketch(ls, le, m, sh);
            return true;
        }
        ClearLinkedSketch(ls);
        linkedSketches.erase(key);
    }

    // Give each of its parameters the value given for it, or else its own.
    Sketch *sketch = lf->sketch;
    for(const LinkValue &own : lf->params) {
        double value = own.value;
        for(const LinkValue &given : values) {
            if(given.name == own.name) value = given.value;
        }
        for(Request &r : sketch->request) {
            if(r.group != Group::HGROUP_REFERENCES || !r.IsNamedParam()) continue;
            if(r.str != own.name) continue;
            if(Param *p = sketch->param.FindByIdNoOops(r.NamedParam())) {
                p->val = value;
            }
        }
    }

    // Solve every group, and generate the shells and meshes.
    Sketch::GenerateOptions opts = {};
    opts.first = 0;
    opts.last = INT_MAX;
    opts.sys = &sys;
    opts.timeoutRedundantConstr = timeoutRedundantConstr;
    opts.loadLinked = &LoadLinkedForGeneration;
    Sketch::GenerateResult result;
    linkedFilesLoading.push_back(filename);
    sketch->GenerateEntities(opts, &result);
    linkedFilesLoading.pop_back();
    sketch->GenerateShellsAndMeshes(result.first, result.last,
                                    sketch->ChordTolForSize(chordTol));

    LinkedSketch made = {};
    made.chordTol = chordTol;
    made.maxSegments = maxSegments;

    // The entities are stored, not part of a sketch. Whether each is visible
    // is as it was in the saved file, which is how the linked sketch was last
    // shown.
    for(Entity &e : sketch->entity) {
        e.CalculateNumerical(/*forExport=*/false);
        Entity copy = e;
        copy.sketch = NULL;
        copy.beziers = {};
        copy.edges = {};
        copy.screenBBoxValid = false;
        Entity *se = lf->saved.FindByIdNoOops(e.h);
        copy.actVisible = (se != NULL) ? se->actVisible : true;
        made.entities.Add(&copy);
    }

    // The mesh and shell are those of the last group, as saved.
    Group *last = sketch->GetGroup(*sketch->groupOrder.Last());
    made.mesh.MakeFromCopyOf(&last->runningMesh);
    made.shell.MakeFromCopyOf(&last->runningShell);
    for(Style &s : sketch->style) {
        made.styles.Add(&s);
    }

    linkedSketches[key] = made;
    UseLinkedSketch(&linkedSketches[key], le, m, sh);
    return true;
}

// Load the files linked by the linked groups of a sketch that is being
// loaded as a link itself. Returns false if one can't be.
bool SolveSpaceUI::LoadLinkedGroups(Sketch *sketch, bool checkFiles) {
    for(Group &g : sketch->group) {
        if(g.type != Group::Type::LINKED) continue;

        LinkValues values = sketch->LinkValuesFor(&g, &sketch->param, /*evaluate=*/false);
        if(!LoadLinkedGroup(&g, values, checkFiles)) {
            return false;
        }
    }
    return true;
}

void SolveSpaceUI::PruneLinkedSketches() {
    // What the linked groups of SK, and of the linked sketches, use
    std::set<std::string> keysUsed;
    std::set<std::string> filesUsed;
    for(Group &g : SK.group) {
        if(g.type != Group::Type::LINKED) continue;
        keysUsed.insert(LinkKey(g.linkFile, g.linkValues));
        filesUsed.insert(g.linkFile.raw);
    }
    for(auto &entry : linkedSketchFiles) {
        for(Group &g : entry.second.sketch->group) {
            if(g.type != Group::Type::LINKED) continue;
            keysUsed.insert(LinkKey(g.linkFile, g.linkValues));
            filesUsed.insert(g.linkFile.raw);
        }
    }

    std::vector<std::string> keys;
    for(auto &entry : linkedSketches) {
        if(keysUsed.count(entry.first) == 0) keys.push_back(entry.first);
    }
    for(const std::string &key : keys) {
        ClearLinkedSketch(&linkedSketches[key]);
        linkedSketches.erase(key);
    }

    std::vector<Platform::Path> files;
    for(auto &entry : linkedSketchFiles) {
        if(filesUsed.count(entry.first.raw) == 0) files.push_back(entry.first);
    }
    for(const Platform::Path &file : files) {
        DropLinkedSketchFile(file);
    }
}

void SolveSpaceUI::ClearLinkedSketches() {
    std::vector<Platform::Path> files;
    for(auto &entry : linkedSketchFiles) {
        files.push_back(entry.first);
    }
    for(const Platform::Path &file : files) {
        DropLinkedSketchFile(file);
    }
    for(auto &entry : linkedSketches) {
        ClearLinkedSketch(&entry.second);
    }
    linkedSketches.clear();
}

bool SolveSpaceUI::LoadEntitiesFromSlvs(const Platform::Path &filename, EntityList *le,
                                        SMesh *m, SShell *sh)
{
    SSurface srf = {};
    SCurve crv = {};

    fh = OpenFile(filename, "rb");
    if(!fh) return false;

    le->Clear();
    sv = {};

    char line[1024];
    while(fgets(line, (int)sizeof(line), fh)) {
        char *s = strchr(line, '\n');
        if(s) *s = '\0';
        // We should never get files with \r characters in them, but mailers
        // will sometimes mangle attachments.
        s = strchr(line, '\r');
        if(s) *s = '\0';

        if(*line == '\0') continue;

        char *e = strchr(line, '=');
        if(e) {
            *e = '\0';
            char *key = line, *val = e+1;
            LoadUsingTable(filename, key, val);
        } else if(strcmp(line, "AddGroup")==0) {
            // These get allocated whether we want them or not.
            sv.g.remap.clear();
            sv.g.loftSections.clear();
            sv.g.loftGuides.clear();
            sv.g.loftCenterline.clear();
            sv.g.loftConnectors.clear();
        } else if(strcmp(line, "AddParam")==0) {

        } else if(strcmp(line, "AddEntity")==0) {
            le->Add(&(sv.e));
            sv.e = {};
        } else if(strcmp(line, "AddRequest")==0) {

        } else if(strcmp(line, "AddConstraint")==0) {

        } else if(strcmp(line, "AddStyle")==0) {
            // Linked file contains a style that we don't have yet,
            // so import it.
            if (SK.style.FindByIdNoOops(sv.s.h) == nullptr) {
                SK.style.Add(&(sv.s));
            }
            sv.s = {};
            Style::FillDefaultStyle(&sv.s);
        } else if(strcmp(line, VERSION_STRING)==0) {

        } else if(StrStartsWith(line, "Triangle ")) {
            STriangle tr = {};
            unsigned int rgba = 0;
            if(sscanf(line, "Triangle %x %x  "
                             "%lf %lf %lf  %lf %lf %lf  %lf %lf %lf",
                &(tr.meta.face), &rgba,
                &(tr.a.x), &(tr.a.y), &(tr.a.z),
                &(tr.b.x), &(tr.b.y), &(tr.b.z),
                &(tr.c.x), &(tr.c.y), &(tr.c.z)) != 11) {
                ssassert(false, "Unexpected Triangle format");
            }
            tr.meta.color = RgbaColor::FromPackedInt((uint32_t)rgba);
            m->AddTriangle(&tr);
        } else if(StrStartsWith(line, "Surface ")) {
            unsigned int rgba = 0;
            if(sscanf(line, "Surface %x %x %x %d %d",
                &(srf.h.v), &rgba, &(srf.face),
                &(srf.degm), &(srf.degn)) != 5) {
                ssassert(false, "Unexpected Surface format");
            }
            srf.color = RgbaColor::FromPackedInt((uint32_t)rgba);
        } else if(StrStartsWith(line, "SCtrl ")) {
            int i, j;
            Vector c;
            double w;
            if(sscanf(line, "SCtrl %d %d %lf %lf %lf Weight %lf",
                                &i, &j, &(c.x), &(c.y), &(c.z), &w) != 6)
            {
                ssassert(false, "Unexpected SCtrl format");
            }
            srf.ctrl[i][j] = c;
            srf.weight[i][j] = w;
        } else if(StrStartsWith(line, "TrimBy ")) {
            STrimBy stb = {};
            int backwards;
            if(sscanf(line, "TrimBy %x %d  %lf %lf %lf  %lf %lf %lf",
                &(stb.curve.v), &backwards,
                &(stb.start.x), &(stb.start.y), &(stb.start.z),
                &(stb.finish.x), &(stb.finish.y), &(stb.finish.z)) != 8)
            {
                ssassert(false, "Unexpected TrimBy format");
            }
            stb.backwards = (backwards != 0);
            srf.trim.Add(&stb);
        } else if(strcmp(line, "AddSurface")==0) {
            sh->surface.Add(&srf);
            srf = {};
        } else if(StrStartsWith(line, "Curve ")) {
            int isExact;
            if(sscanf(line, "Curve %x %d %d %x %x",
                &(crv.h.v),
                &(isExact),
                &(crv.exact.deg),
                &(crv.surfA.v), &(crv.surfB.v)) != 5)
            {
                ssassert(false, "Unexpected Curve format");
            }
            crv.isExact = (isExact != 0);
        } else if(StrStartsWith(line, "CCtrl ")) {
            int i;
            Vector c;
            double w;
            if(sscanf(line, "CCtrl %d %lf %lf %lf Weight %lf",
                                &i, &(c.x), &(c.y), &(c.z), &w) != 5)
            {
                ssassert(false, "Unexpected CCtrl format");
            }
            crv.exact.ctrl[i] = c;
            crv.exact.weight[i] = w;
        } else if(StrStartsWith(line, "CurvePt ")) {
            SCurvePt scpt;
            int vertex;
            if(sscanf(line, "CurvePt %d %lf %lf %lf",
                &vertex,
                &(scpt.p.x), &(scpt.p.y), &(scpt.p.z)) != 4)
            {
                ssassert(false, "Unexpected CurvePt format");
            }
            scpt.vertex = (vertex != 0);
            crv.pts.Add(&scpt);
        } else if(strcmp(line, "AddCurve")==0) {
            sh->curve.Add(&crv);
            crv = {};
        } else ssassert(false, "Unexpected operation");
    }

    fclose(fh);
    return true;
}

static Platform::MessageDialog::Response LocateImportedFile(const Platform::Path &filename,
                                                            bool canCancel) {
    Platform::MessageDialogRef dialog = CreateMessageDialog(SS.GW.window);

    using Platform::MessageDialog;
    if(!dialog) {
        // When running the headless CLI version no dialog is possible, so
        // decline to locate the file.
        dbp("The linked file '%s' is not present; continuing without it.",
            filename.raw.c_str());
        return MessageDialog::Response::NO;
    }

    dialog->SetType(MessageDialog::Type::QUESTION);
    dialog->SetTitle(C_("title", "Missing File"));
    dialog->SetMessage(ssprintf(C_("dialog", "The linked file “%s” is not present."),
                                filename.raw.c_str()));
    dialog->SetDescription(C_("dialog", "Do you want to locate it manually?\n\n"
                                        "If you decline, any geometry that depends on "
                                        "the missing file will be permanently removed."));
    dialog->AddButton(C_("button", "&Yes"), MessageDialog::Response::YES,
                      /*isDefault=*/true);
    dialog->AddButton(C_("button", "&No"), MessageDialog::Response::NO);
    if(canCancel) {
        dialog->AddButton(C_("button", "&Cancel"), MessageDialog::Response::CANCEL);
    }

    // FIXME(async): asyncify this call
    return dialog->RunModal();
}

bool SolveSpaceUI::ReloadAllLinked(const Platform::Path &saveFile, bool canCancel) {
    Platform::SettingsRef settings = Platform::GetSettings();

    std::map<Platform::Path, Platform::Path, Platform::PathLess> linkMap;

    allConsistent = false;

    for(Group &g : SK.group) {
        if(g.type != Group::Type::LINKED) continue;

        g.impEntity.Clear();
        g.impMesh.Clear();
        g.impShell.Clear();

        // If we prompted for this specific file before, don't ask again.
        if(linkMap.count(g.linkFile)) {
            g.linkFile = linkMap[g.linkFile];
        }

try_again:
        // The values given to the linked sketch's parameters are those last
        // saved; if they have changed, generating the sketch loads it again.
        LinkValues values = SK.LinkValuesFor(&g, &SK.param, /*evaluate=*/false);
        if(LoadLinkedGroup(&g, values, /*checkFiles=*/true)) {
            // We loaded the data, good. Now import its dependencies as well.
            for(Entity &e : g.impEntity) {
                if(e.type != Entity::Type::IMAGE) continue;
                if(!ReloadLinkedImage(g.linkFile, &e.file, canCancel)) {
                    return false;
                }
            }
        } else if(linkMap.count(g.linkFile) == 0) {
            dbp("Missing file for group: %s", g.name.c_str());
            // The file was moved; prompt the user for its new location.
            const auto linkFileRelative = g.linkFile.RelativeTo(saveFile);
            switch(LocateImportedFile(linkFileRelative, canCancel)) {
                case Platform::MessageDialog::Response::YES: {
                    Platform::FileDialogRef dialog = Platform::CreateOpenFileDialog(SS.GW.window);
                    dialog->AddFilters(Platform::SolveSpaceLinkFileFilters);
                    dialog->ThawChoices(settings, "LinkSketch");
                    dialog->SuggestFilename(linkFileRelative);
                    if(dialog->RunModal()) {
                        dialog->FreezeChoices(settings, "LinkSketch");
                        linkMap[g.linkFile] = dialog->GetFilename();
                        g.linkFile = dialog->GetFilename();
                        goto try_again;
                    } else {
                        if(canCancel) return false;
                        break;
                    }
                }

                case Platform::MessageDialog::Response::NO:
                    linkMap[g.linkFile].Clear();
                    // Geometry will be pruned by GenerateAll().
                    break;

                case Platform::MessageDialog::Response::CANCEL:
                    return false;

                default:
                    ssassert(false, "Unexpected dialog response");
            }
        } else {
            // User was already asked to and refused to locate a missing linked file.
        }
    }

    for(Request &r : SK.request) {
        if(r.type != Request::Type::IMAGE) continue;

        if(!ReloadLinkedImage(saveFile, &r.file, canCancel)) {
            return false;
        }
    }

    return true;
}

bool SolveSpaceUI::ReloadLinkedImage(const Platform::Path &saveFile,
                                     Platform::Path *filename, bool canCancel) {
    Platform::SettingsRef settings = Platform::GetSettings();

    std::shared_ptr<Pixmap> pixmap;
    bool promptOpenFile = false;
    if(filename->IsEmpty()) {
        // We're prompting the user for a new image.
        promptOpenFile = true;
    } else {
        auto image = SS.images.find(*filename);
        if(image != SS.images.end()) return true;

        pixmap = Pixmap::ReadPng(*filename);
        if(pixmap == NULL) {
            // The file was moved; prompt the user for its new location.
            switch(LocateImportedFile(filename->RelativeTo(saveFile), canCancel)) {
                case Platform::MessageDialog::Response::YES:
                    promptOpenFile = true;
                    break;

                case Platform::MessageDialog::Response::NO:
                    // We don't know where the file is, record it as absent.
                    break;

                case Platform::MessageDialog::Response::CANCEL:
                    return false;

                default:
                    ssassert(false, "Unexpected dialog response");
            }
        }
    }

    if(promptOpenFile) {
        Platform::FileDialogRef dialog = Platform::CreateOpenFileDialog(SS.GW.window);
        dialog->AddFilters(Platform::RasterFileFilters);
        dialog->ThawChoices(settings, "LinkImage");
        dialog->SuggestFilename(filename->RelativeTo(saveFile));
        if(dialog->RunModal()) {
            dialog->FreezeChoices(settings, "LinkImage");
            *filename = dialog->GetFilename();
            pixmap = Pixmap::ReadPng(*filename);
            if(pixmap == NULL) {
                Error("The image '%s' is corrupted.", filename->raw.c_str());
            }
            // We know where the file is now, good.
        } else if(canCancel) {
            return false;
        }
    }

    // We loaded the data, good.
    SS.images[*filename] = pixmap;
    return true;
}

} // namespace SolveSpace
