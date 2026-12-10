//-----------------------------------------------------------------------------
// The file format-specific stuff for all of the 2d vector output formats.
//
// Copyright 2008-2013 Jonathan Westhues.
//-----------------------------------------------------------------------------
#include <libdxfrw.h>
#include "solvespace.h"

namespace SolveSpace {

//-----------------------------------------------------------------------------
// Routines for DXF export
//-----------------------------------------------------------------------------
class DxfWriteInterface : public DRW_Interface {
public:
    DxfFileWriter *writer;
    dxfRW         *dxf;

    std::set<std::string> messages;

    static DRW_Coord toCoord(const Vector &v) {
        return DRW_Coord(v.x, v.y, v.z);
    }

    Vector xfrm(Vector v) {
        return writer->Transform(v);
    }

    void writeTextstyles() override {
        DRW_Textstyle ts;
        ts.name = "unicode";
        ts.font = "unicode";
        dxf->writeTextstyle(&ts);
    }

    void writeLayers() override {
        DRW_Layer layer;

        layer.name = "dimensions";
        dxf->writeLayer(&layer);
        layer.name = "text";
        dxf->writeLayer(&layer);

        std::set<uint32_t> usedStyles;

        for(DxfFileWriter::BezierPath &path : writer->paths) {
            for(SBezier *sb : path.beziers) {
                usedStyles.insert((uint32_t)sb->auxA);
            }
        }

        for(uint32_t v : usedStyles) {
            Style *s = Style::Get(hStyle{v});
            layer.name = s->DescriptionString();
            dxf->writeLayer(&layer);
        }
    }

    void writeLTypes() override {
        for(uint32_t i = 0; i <= (uint32_t)StipplePattern::LAST; i++) {
            StipplePattern st = (StipplePattern)i;
            DRW_LType type;
            // LibreCAD requires the line type to have one of these exact names,
            // or otherwise it overwrites it with its own (continuous) style.
            type.name = DxfFileWriter::lineTypeName(st);
            double sw = 1.0;
            switch(st) {
                case StipplePattern::CONTINUOUS:
                    break;

                case StipplePattern::SHORT_DASH:
                    type.path.push_back(sw);
                    type.path.push_back(-sw * 2.0);
                    break;

                case StipplePattern::DASH:
                    type.path.push_back(sw);
                    type.path.push_back(-sw);
                    break;

                case StipplePattern::LONG_DASH:
                    type.path.push_back(sw * 2.0);
                    type.path.push_back(-sw);
                    break;

                case StipplePattern::DASH_DOT:
                    type.path.push_back(sw);
                    type.path.push_back(-sw);
                    type.path.push_back(0.0);
                    type.path.push_back(-sw);
                    break;

                case StipplePattern::DOT:
                    type.path.push_back(sw);
                    type.path.push_back(0.0);
                    break;

                case StipplePattern::DASH_DOT_DOT:
                    type.path.push_back(sw);
                    type.path.push_back(-sw);
                    type.path.push_back(0.0);
                    type.path.push_back(-sw);
                    type.path.push_back(0.0);
                    type.path.push_back(-sw);
                    break;

                case StipplePattern::FREEHAND:
                case StipplePattern::ZIGZAG:
                    // Not implemented; exported as continuous.
                    break;
            }
            dxf->writeLineType(&type);
        }
    }

    void writePolylines() {
        PolylineBuilder builder;

        for(DxfFileWriter::BezierPath &path : writer->paths) {
            for(SBezier *sb : path.beziers) {
                if(sb->deg != 1) continue;
                builder.AddEdge(sb->ctrl[0], sb->ctrl[1], (uint32_t)sb->auxA);
            }
        }

        std::unique_ptr<DRW_Polyline> polyline;

        auto startFunc = [&](PolylineBuilder::Vertex *start,
                             PolylineBuilder::Vertex *next,
                             PolylineBuilder::Edge *e) {
            hStyle hs = { e->kind };
            polyline.reset(new DRW_Polyline());
            assignEntityDefaults(polyline.get(), hs);

            if(!(EXACT(start->pos.z == 0.0) && EXACT(next->pos.z == 0.0))) {
                polyline->flags |= 8 /* 3d polyline */;
            }
            polyline->vertlist.push_back(
                std::make_shared<DRW_Vertex>(start->pos.x, start->pos.y, start->pos.z, 0.0));
            polyline->vertlist.push_back(
                std::make_shared<DRW_Vertex>(next->pos.x, next->pos.y, next->pos.z, 0.0));
        };

        auto nextFunc = [&](PolylineBuilder::Vertex *next, PolylineBuilder::Edge *e) {
            if(!EXACT(next->pos.z == 0.0)) {
                polyline->flags |= 8 /* 3d polyline */;
            }
            polyline->vertlist.push_back(
                std::make_shared<DRW_Vertex>(next->pos.x, next->pos.y, next->pos.z, 0.0));
        };

        auto endFunc = [&]() {
            dxf->writePolyline(polyline.get());
        };

        auto aloneFunc = [&](PolylineBuilder::Edge *e) {
            hStyle hs = { e->kind };
            writeLine(e->a->pos, e->b->pos, hs);
        };

        builder.Generate(startFunc, nextFunc, aloneFunc, endFunc);
    }

    void writeEntities() override {
        writePolylines();

        for(DxfFileWriter::BezierPath &path : writer->paths) {
            for(SBezier *sb : path.beziers) {
                if(sb->deg == 1) continue;
                writeBezier(sb);
            }
        }

        if(writer->constraint) {
            for(Constraint &c : *writer->constraint) {
                if(!writer->NeedToOutput(&c)) continue;
                switch(c.type) {
                    case Constraint::Type::PT_PT_DISTANCE: {
                        Vector ap = SK.GetEntity(c.ptA)->PointGetNum();
                        Vector bp = SK.GetEntity(c.ptB)->PointGetNum();
                        Vector ref = ((ap.Plus(bp)).ScaledBy(0.5)).Plus(c.disp.offset);
                        writeAlignedDimension(xfrm(ap),  xfrm(bp), xfrm(ref),
                                              xfrm(ref), c.Label(), c.GetStyle(), c.valA);
                        break;
                    }

                    case Constraint::Type::PT_LINE_DISTANCE: {
                        Vector pt = SK.GetEntity(c.ptA)->PointGetNum();
                        Entity *line = SK.GetEntity(c.entityA);
                        Vector lA = SK.GetEntity(line->point[0])->PointGetNum();
                        Vector lB = SK.GetEntity(line->point[1])->PointGetNum();
                        Vector dl = lB.Minus(lA);

                        Vector closest = pt.ClosestPointOnLine(lA, dl);

                        if(pt.Equals(closest)) break;

                        Vector ref = ((closest.Plus(pt)).ScaledBy(0.5)).Plus(c.disp.offset);
                        Vector refClosest = ref.ClosestPointOnLine(lA, dl);

                        double ddl = dl.Dot(dl);
                        if(fabs(ddl) > LENGTH_EPS * LENGTH_EPS) {
                            double t = refClosest.Minus(lA).Dot(dl) / ddl;
                            if(t < 0.0) {
                                refClosest = lA;
                            } else if(t > 1.0) {
                                refClosest = lB;
                            }
                        }

                        Vector xdl = xfrm(lB).Minus(xfrm(lA));
                        writeLinearDimension(xfrm(pt), xfrm(refClosest), xfrm(ref),
                                             xfrm(ref), c.Label(),
                                             atan2(xdl.y, xdl.x) / PI * 180.0 + 90.0, 0.0,
                                             c.GetStyle(), c.valA);
                        break;
                    }

                    case Constraint::Type::DIAMETER: {
                        Entity *circle = SK.GetEntity(c.entityA);
                        Vector center = SK.GetEntity(circle->point[0])->PointGetNum();
                        Quaternion q = SK.GetEntity(circle->normal)->NormalGetNum();
                        Vector n = q.RotationN().WithMagnitude(1);
                        double r = circle->CircleGetRadiusNum();

                        Vector ref = center.Plus(c.disp.offset);
                        // Force the label into the same plane as the circle.
                        ref = ref.Minus(n.ScaledBy(n.Dot(ref) - n.Dot(center)));

                        Vector rad = ref.Minus(center).WithMagnitude(r);
                        if(/*isRadius*/c.other) {
                            writeRadialDimension(
                                xfrm(center), xfrm(center.Plus(rad)),
                                xfrm(ref), c.Label(), c.GetStyle(), c.valA);
                        } else {
                            writeDiametricDimension(
                                xfrm(center.Minus(rad)), xfrm(center.Plus(rad)),
                                xfrm(ref), c.Label(), c.GetStyle(), c.valA);
                        }
                        break;
                    }

                    case Constraint::Type::ANGLE: {
                        Entity *a = SK.GetEntity(c.entityA);
                        Entity *b = SK.GetEntity(c.entityB);

                        Vector a0 = a->VectorGetStartPoint();
                        Vector b0 = b->VectorGetStartPoint();
                        Vector da = a->VectorGetNum();
                        Vector db = b->VectorGetNum();
                        if(/*otherAngle*/c.other) {
                            a0 = a0.Plus(da);
                            da = da.ScaledBy(-1);
                        }

                        bool skew = false;
                        Vector ref = c.disp.offset;
                        Vector pi = Vector::AtIntersectionOfLines(a0, a0.Plus(da), b0, b0.Plus(db),
                                                                  &skew);
                        if(!skew) ref = pi.Plus(c.disp.offset);

                        Vector norm = da.Cross(db);
                        Vector dna = norm.Cross(da).WithMagnitude(1.0);

                        double thetaf = acos(da.DirectionCosineWith(db));

                        // Calculate median
                        Vector m = da.WithMagnitude(1.0).ScaledBy(cos(thetaf/2)).Plus(
                                   dna.ScaledBy(sin(thetaf/2)));
                        Vector rm = ref.Minus(pi);

                        // Test which side we have to place an arc
                        if(m.Dot(rm) < 0) {
                            da = da.ScaledBy(-1); dna = dna.ScaledBy(-1);
                            db = db.ScaledBy(-1);
                        }

                        Vector bisect = da.WithMagnitude(1.0).ScaledBy(cos(thetaf / 2.0)).Plus(
                                        dna.ScaledBy(sin(thetaf / 2.0)));

                        ref = pi.Plus(bisect.WithMagnitude(c.disp.offset.Magnitude()));

                        // Get lines again to write exact line.
                        a0 = a->VectorGetStartPoint();
                        b0 = b->VectorGetStartPoint();
                        da = a->VectorGetNum();
                        db = b->VectorGetNum();

                        writeAngularDimension(
                            xfrm(a0), xfrm(a0.Plus(da)), xfrm(b0), xfrm(b0.Plus(db)), xfrm(ref),
                            xfrm(ref), c.Label(), c.GetStyle(), c.valA);
                        break;
                    }

                    case Constraint::Type::RELATION:
                    case Constraint::Type::COMMENT: {
                        Style *st = SK.style.FindById(c.GetStyle());
                        writeText(xfrm(c.disp.offset), c.Label(),
                                  Style::TextHeight(c.GetStyle()) / SS.GW.scale,
                                  st->textAngle, st->textOrigin, c.GetStyle());
                        break;
                    }

                    default:
                        // Other types of constraints do not have a DXF dimension equivalent.
                        break;
                }
            }
        }
    }

    int findDxfColor(const RgbaColor &src) {
        int best = 0;
        double minDist = VERY_POSITIVE;
        Vector srcv = {src.redF(), src.greenF(), src.blueF()};
        for(int i = 1; i < 256; i++) {
            RgbaColor dst = RGBi(DRW::dxfColors[i][0], DRW::dxfColors[i][1], DRW::dxfColors[i][2]);
            Vector dstv = {dst.redF(), dst.greenF(), dst.blueF()};
            double dist = srcv.Minus(dstv).Magnitude();
            if(dist < minDist || best == 0) {
                best = i;
                minDist = dist;
            }
        }
        return best;
    }

    void assignEntityDefaults(DRW_Entity *entity, hStyle hs) {
        Style *s = Style::Get(hs);
        RgbaColor color = Style::Color(hs, /*forExport=*/true);
        entity->color24 = color.ToPackedIntBGRA();
        entity->color = findDxfColor(color);
        entity->layer = s->DescriptionString();
        entity->lineType = DxfFileWriter::lineTypeName(s->stippleType);
        entity->ltypeScale = Style::StippleScaleMm(s->h);
        entity->setWidthMm(Style::WidthMm(hs.v));

        if(s->stippleType == StipplePattern::FREEHAND) {
            messages.insert(_("freehand lines were replaced with continuous lines"));
        } else if(s->stippleType == StipplePattern::ZIGZAG) {
            messages.insert(_("zigzag lines were replaced with continuous lines"));
        }
    }

    void assignDimensionDefaults(DRW_Dimension *dimension, hStyle hs) {
        assignEntityDefaults(dimension, hs);
        dimension->layer = "dimensions";
    }

    void writeLine(const Vector &p0, const Vector &p1, hStyle hs) {
        DRW_Line line;
        assignEntityDefaults(&line, hs);
        line.basePoint = toCoord(p0);
        line.secPoint = toCoord(p1);
        dxf->writeLine(&line);
    }

    void writeArc(const Vector &c, double r, double sa, double ea, hStyle hs) {
        DRW_Arc arc;
        assignEntityDefaults(&arc, hs);
        arc.radious = r;
        arc.basePoint = toCoord(c);
        arc.staangle = sa;
        arc.endangle = ea;
        dxf->writeArc(&arc);
    }

    void writeBezierAsPwl(SBezier *sb) {
        List<Vector> lv = {};
        sb->MakePwlInto(&lv, SS.ExportChordTolMm());
        hStyle hs = { (uint32_t)sb->auxA };
        DRW_Polyline polyline;
        assignEntityDefaults(&polyline, hs);
        for(int i = 0; i < lv.n; i++) {
            Vector *v = &lv[i];
            polyline.vertlist.push_back(std::make_shared<DRW_Vertex>(v->x, v->y, v->z, 0.0));
        }
        dxf->writePolyline(&polyline);
        lv.Clear();
    }

    void makeKnotsFor(DRW_Spline *spline) {
        // QCad/LibreCAD require this for some reason.
        if(spline->degree == 3) {
            spline->nknots = 8;
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(1.0);
            spline->knotslist.push_back(1.0);
            spline->knotslist.push_back(1.0);
            spline->knotslist.push_back(1.0);
        } else if(spline->degree == 2) {
            spline->nknots = 6;
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(0.0);
            spline->knotslist.push_back(1.0);
            spline->knotslist.push_back(1.0);
            spline->knotslist.push_back(1.0);
        } else ssassert(false, "Unexpected degree of spline");
    }

    void writeSpline(SBezier *sb) {
        bool isRational = sb->IsRational();
        hStyle hs = { (uint32_t)sb->auxA };
        DRW_Spline spline;
        assignEntityDefaults(&spline, hs);
        spline.flags = (isRational) ? 0x04 : 0x08;
        spline.degree = sb->deg;
        spline.ncontrol = sb->deg + 1;
        makeKnotsFor(&spline);
        for(int i = 0; i <= sb->deg; i++) {
            spline.controllist.push_back(
                std::make_shared<DRW_Coord>(sb->ctrl[i].x, sb->ctrl[i].y, sb->ctrl[i].z));
            if(isRational) spline.weightlist.push_back(sb->weight[i]);
        }
        dxf->writeSpline(&spline);
    }

    void writeBezier(SBezier *sb) {
        hStyle hs = { (uint32_t)sb->auxA };
        Vector c;
        Vector n = {0.0, 0.0, 1.0};
        double r;

        if(sb->deg == 1) {
            // Line
            writeLine(sb->ctrl[0], sb->ctrl[1], hs);
        } else if(sb->IsInPlane(n, 0) && sb->IsCircle(n, &c, &r)) {
            // Circle perpendicular to camera
            double theta0 = atan2(sb->ctrl[0].y - c.y, sb->ctrl[0].x - c.x);
            double theta1 = atan2(sb->ctrl[2].y - c.y, sb->ctrl[2].x - c.x);
            double dtheta = WRAP_SYMMETRIC(theta1 - theta0, 2.0 * PI);
            if(dtheta < 0.0) swap(theta0, theta1);

            writeArc(c, r, theta0, theta1, hs);
        } else if(sb->IsRational()) {
            // Rational bezier
            // We'd like to export rational beziers exactly, but the resulting DXF
            // files can only be read by AutoCAD; LibreCAD/QCad simply do not
            // implement the feature. So, export as piecewise linear for compatibility.
            writeBezierAsPwl(sb);
        } else {
            // Any other curve
            writeSpline(sb);
        }
    }

    void writeAlignedDimension(Vector def1, Vector def2, Vector dimp,
                               Vector textp, const std::string &text, hStyle hs, double actual) {
        DRW_DimAligned dim;
        assignDimensionDefaults(&dim, hs);
        dim.setDef1Point(toCoord(def1));
        dim.setDef2Point(toCoord(def2));
        dim.setDimPoint(toCoord(dimp));
        dim.setTextPoint(toCoord(textp));
        dim.setText(text);
        dim.setActualMeasurement(actual);
        dxf->writeDimension(&dim);
    }

    void writeLinearDimension(Vector def1, Vector def2, Vector dimp,
                              Vector textp, const std::string &text,
                              double angle, double oblique, hStyle hs, double actual) {
        DRW_DimLinear dim;
        assignDimensionDefaults(&dim, hs);
        dim.setDef1Point(toCoord(def1));
        dim.setDef2Point(toCoord(def2));
        dim.setDimPoint(toCoord(dimp));
        dim.setTextPoint(toCoord(textp));
        dim.setText(text);
        dim.setAngle(angle);
        dim.setOblique(oblique);
        dim.setActualMeasurement(actual);
        dxf->writeDimension(&dim);
    }

    void writeRadialDimension(Vector center, Vector radius,
                              Vector textp, const std::string &text, hStyle hs, double actual) {
        DRW_DimRadial dim;
        assignDimensionDefaults(&dim, hs);
        dim.setCenterPoint(toCoord(center));
        dim.setDiameterPoint(toCoord(radius));
        dim.setTextPoint(toCoord(textp));
        dim.setText(text);
        dim.setActualMeasurement(actual);
        dxf->writeDimension(&dim);
    }

    void writeDiametricDimension(Vector def1, Vector def2,
                                 Vector textp, const std::string &text, hStyle hs, double actual) {
        DRW_DimDiametric dim;
        assignDimensionDefaults(&dim, hs);
        dim.setDiameter1Point(toCoord(def1));
        dim.setDiameter2Point(toCoord(def2));
        dim.setTextPoint(toCoord(textp));
        dim.setText(text);
        dim.setActualMeasurement(actual);
        dxf->writeDimension(&dim);
    }

    void writeAngularDimension(Vector fl1, Vector fl2, Vector sl1, Vector sl2, Vector dimp,
                               Vector textp, const std::string &text, hStyle hs, double actual) {
        DRW_DimAngular dim;
        assignDimensionDefaults(&dim, hs);
        dim.setFirstLine1(toCoord(fl1));
        dim.setFirstLine2(toCoord(fl2));
        dim.setSecondLine1(toCoord(sl1));
        dim.setSecondLine2(toCoord(sl2));
        dim.setDimPoint(toCoord(dimp));
        dim.setTextPoint(toCoord(textp));
        dim.setText(text);
        dim.setActualMeasurement(actual * PI / 180.0);
        dxf->writeDimension(&dim);
    }

    void writeText(Vector textp, const std::string &text,
                   double height, double angle, Style::TextOrigin origin, hStyle hs) {
        DRW_Text txt;
        assignEntityDefaults(&txt, hs);
        txt.layer = "text";
        txt.style = "unicode";
        txt.basePoint = toCoord(textp);
        txt.secPoint = txt.basePoint;
        txt.text = text;
        txt.height = height;
        txt.angle = angle;
        txt.alignH = DRW_Text::HCenter;
        if((uint32_t)origin & (uint32_t)Style::TextOrigin::LEFT) {
            txt.alignH = DRW_Text::HLeft;
        } else if((uint32_t)origin & (uint32_t)Style::TextOrigin::RIGHT) {
            txt.alignH = DRW_Text::HRight;
        }
        txt.alignV = DRW_Text::VMiddle;
        if((uint32_t)origin & (uint32_t)Style::TextOrigin::TOP) {
            txt.alignV = DRW_Text::VTop;
        } else if((uint32_t)origin & (uint32_t)Style::TextOrigin::BOT) {
            txt.alignV = DRW_Text::VBaseLine;
        }
        dxf->writeText(&txt);
    }
};

bool DxfFileWriter::OutputConstraints(IdList<Constraint,hConstraint> *constraint) {
    this->constraint = constraint;
    return true;
}

void DxfFileWriter::StartFile() {
    paths.clear();
}

void DxfFileWriter::Background(RgbaColor color) {
}

void DxfFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                              bool filled, RgbaColor fillRgb, hStyle hs)
{
    BezierPath path = {};
    paths.push_back(path);
}
void DxfFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
}

void DxfFileWriter::Triangle(STriangle *tr) {
}

void DxfFileWriter::Bezier(SBezier *sb) {
    paths.back().beziers.push_back(sb);
}

void DxfFileWriter::FinishAndCloseFile() {
    dxfRW dxf;

    DxfWriteInterface interface = {};
    interface.writer = this;
    interface.dxf    = &dxf;

    std::stringstream stream;
    dxf.write(stream, &interface, DRW::AC1021, /*bin=*/false);
    paths.clear();
    constraint = NULL;

    if(!WriteFile(filename, stream.str())) {
        Error("Couldn't write to '%s'", filename.raw.c_str());
        return;
    }

    if(!interface.messages.empty()) {
        std::string text = _("Some aspects of the drawing have no DXF equivalent and "
                             "were not exported:\n");
        for(const std::string &message : interface.messages) {
            text += " * " + message + "\n";
        }
        Message(text.c_str());
    }
}

bool DxfFileWriter::NeedToOutput(Constraint *c) {
    switch(c->type) {
        case Constraint::Type::PT_PT_DISTANCE:
        case Constraint::Type::PT_LINE_DISTANCE:
        case Constraint::Type::DIAMETER:
        case Constraint::Type::ANGLE:
        case Constraint::Type::COMMENT:
        case Constraint::Type::RELATION:
            return c->IsVisible();

        default: // See writeEntities().
            break;
    }
    return false;
}

const char *DxfFileWriter::lineTypeName(StipplePattern stippleType) {
    switch(stippleType) {
        case StipplePattern::CONTINUOUS:   return "CONTINUOUS";
        case StipplePattern::SHORT_DASH:   return "DASHED";
        case StipplePattern::DASH:         return "DASHED";
        case StipplePattern::LONG_DASH:    return "DASHEDX2";
        case StipplePattern::DASH_DOT:     return "DASHDOT";
        case StipplePattern::DASH_DOT_DOT: return "DIVIDE";
        case StipplePattern::DOT:          return "DOT";

        case StipplePattern::FREEHAND:
        case StipplePattern::ZIGZAG:
            /* no corresponding DXF line type */
           break;
    }

    return "CONTINUOUS";
}

//-----------------------------------------------------------------------------
// Routines for EPS output
//-----------------------------------------------------------------------------

static std::string MakeStipplePattern(StipplePattern pattern, double scale, char delimiter,
                                      bool inkscapeWorkaround = false) {
    scale /= 2.0;

    // Inkscape ignores all elements that are exactly zero instead of drawing
    // them as dots.
    double zero = inkscapeWorkaround ? 1e-6 : 0;

    std::string result;
    switch(pattern) {
        case StipplePattern::CONTINUOUS:
            return "";

        case StipplePattern::SHORT_DASH:
            result = ssprintf("%.3f_%.3f", scale, scale * 2.0);
            break;
        case StipplePattern::DASH:
            result = ssprintf("%.3f_%.3f", scale, scale);
            break;
        case StipplePattern::DASH_DOT:
            result = ssprintf("%.3f_%.3f_%.6f_%.3f",
                              scale, scale * 0.5, zero, scale * 0.5);
            break;
        case StipplePattern::DASH_DOT_DOT:
            result = ssprintf("%.3f_%.3f_%.6f_%.3f_%.6f_%.3f",
                              scale, scale * 0.5, zero,
                              scale * 0.5, scale * 0.5, zero);
            break;
        case StipplePattern::DOT:
            result = ssprintf("%.6f_%.3f", zero, scale * 0.5);
            break;
        case StipplePattern::LONG_DASH:
            result = ssprintf("%.3f_%.3f", scale * 2.0, scale * 0.5);
            break;

        case StipplePattern::FREEHAND:
        case StipplePattern::ZIGZAG:
            dbp("Freehand and zigzag export not implemented; "
                "exporting as continuous line");
            break;
    }
    std::replace(result.begin(), result.end(), '_', delimiter);
    return result;
}

void EpsFileWriter::StartFile() {
    fprintf(f,
"%%!PS-Adobe-2.0\r\n"
"%%%%Creator: SolveSpace\r\n"
"%%%%Title: title\r\n"
"%%%%Pages: 0\r\n"
"%%%%PageOrder: Ascend\r\n"
"%%%%BoundingBox: 0 0 %d %d\r\n"
"%%%%HiResBoundingBox: 0 0 %.3f %.3f\r\n"
"%%%%EndComments\r\n"
"\r\n"
"gsave\r\n"
"\r\n",
            (int)ceil(MmToPts(ptMax.x - ptMin.x)),
            (int)ceil(MmToPts(ptMax.y - ptMin.y)),
            MmToPts(ptMax.x - ptMin.x),
            MmToPts(ptMax.y - ptMin.y));
}

void EpsFileWriter::Background(RgbaColor color) {
    double width  = ptMax.x - ptMin.x;
    double height = ptMax.y - ptMin.y;

    fprintf(f,
"%.3f %.3f %.3f setrgbcolor\r\n"
"newpath\r\n"
"    %.3f %.3f moveto\r\n"
"    %.3f %.3f lineto\r\n"
"    %.3f %.3f lineto\r\n"
"    %.3f %.3f lineto\r\n"
"    closepath\r\n"
"gsave fill grestore\r\n",
            color.redF(), color.greenF(), color.blueF(),
            MmToPts(0),     MmToPts(0),
            MmToPts(width), MmToPts(0),
            MmToPts(width), MmToPts(height),
            MmToPts(0),     MmToPts(height));

    // same issue with cracks, stroke it to avoid them
    double sw = max(width, height) / 1000;
    fprintf(f,
"1 setlinejoin\r\n"
"1 setlinecap\r\n"
"%.3f setlinewidth\r\n"
"gsave stroke grestore\r\n",
            MmToPts(sw));
}

void EpsFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                              bool filled, RgbaColor fillRgb, hStyle hs)
{
    fprintf(f, "newpath\r\n");
    prevPt = {VERY_POSITIVE, VERY_POSITIVE, VERY_POSITIVE};
}
void EpsFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
    StipplePattern pattern = Style::PatternType(hs);
    double stippleScale = MmToPts(Style::StippleScaleMm(hs));

    fprintf(f, "    %.3f setlinewidth\r\n"
               "    %.3f %.3f %.3f setrgbcolor\r\n"
               "    1 setlinejoin\r\n"  // rounded
               "    1 setlinecap\r\n"   // rounded
               "    [%s] 0 setdash\r\n"
               "    gsave stroke grestore\r\n",
        MmToPts(lineWidth),
        strokeRgb.redF(), strokeRgb.greenF(), strokeRgb.blueF(),
        MakeStipplePattern(pattern, stippleScale, ' ').c_str());
    if(filled) {
        fprintf(f, "    %.3f %.3f %.3f setrgbcolor\r\n"
                   "    gsave fill grestore\r\n",
            fillRgb.redF(), fillRgb.greenF(), fillRgb.blueF());
    }
}

void EpsFileWriter::MaybeMoveTo(Vector st, Vector fi) {
    if(!prevPt.Equals(st)) {
        fprintf(f, "    %.3f %.3f moveto\r\n",
            MmToPts(st.x - ptMin.x), MmToPts(st.y - ptMin.y));
    }
    prevPt = fi;
}

void EpsFileWriter::Triangle(STriangle *tr) {
    fprintf(f,
"%.3f %.3f %.3f setrgbcolor\r\n"
"newpath\r\n"
"    %.3f %.3f moveto\r\n"
"    %.3f %.3f lineto\r\n"
"    %.3f %.3f lineto\r\n"
"    closepath\r\n"
"gsave fill grestore\r\n",
            tr->meta.color.redF(), tr->meta.color.greenF(), tr->meta.color.blueF(),
            MmToPts(tr->a.x - ptMin.x), MmToPts(tr->a.y - ptMin.y),
            MmToPts(tr->b.x - ptMin.x), MmToPts(tr->b.y - ptMin.y),
            MmToPts(tr->c.x - ptMin.x), MmToPts(tr->c.y - ptMin.y));

    // same issue with cracks, stroke it to avoid them
    double sw = max(ptMax.x - ptMin.x, ptMax.y - ptMin.y) / 1000;
    fprintf(f,
"1 setlinejoin\r\n"
"1 setlinecap\r\n"
"%.3f setlinewidth\r\n"
"gsave stroke grestore\r\n",
            MmToPts(sw));
}

void EpsFileWriter::Bezier(SBezier *sb) {
    Vector c, n = {0, 0, 1};
    double r;
    if(sb->deg == 1) {
        MaybeMoveTo(sb->ctrl[0], sb->ctrl[1]);
        fprintf(f,     "    %.3f %.3f lineto\r\n",
                MmToPts(sb->ctrl[1].x - ptMin.x),
                MmToPts(sb->ctrl[1].y - ptMin.y));
    } else if(sb->IsCircle(n, &c, &r)) {
        Vector p0 = sb->ctrl[0], p1 = sb->ctrl[2];
        double theta0 = atan2(p0.y - c.y, p0.x - c.x),
               theta1 = atan2(p1.y - c.y, p1.x - c.x),
               dtheta = WRAP_SYMMETRIC(theta1 - theta0, 2*PI);
        MaybeMoveTo(p0, p1);
        fprintf(f,
"    %.3f %.3f %.3f %.3f %.3f %s\r\n",
            MmToPts(c.x - ptMin.x),  MmToPts(c.y - ptMin.y),
            MmToPts(r),
            theta0*180/PI, theta1*180/PI,
            dtheta < 0 ? "arcn" : "arc");
    } else if(sb->deg == 3 && !sb->IsRational()) {
        MaybeMoveTo(sb->ctrl[0], sb->ctrl[3]);
        fprintf(f,
"    %.3f %.3f %.3f %.3f %.3f %.3f curveto\r\n",
            MmToPts(sb->ctrl[1].x - ptMin.x), MmToPts(sb->ctrl[1].y - ptMin.y),
            MmToPts(sb->ctrl[2].x - ptMin.x), MmToPts(sb->ctrl[2].y - ptMin.y),
            MmToPts(sb->ctrl[3].x - ptMin.x), MmToPts(sb->ctrl[3].y - ptMin.y));
    } else {
        BezierAsNonrationalCubic(sb);
    }
}

void EpsFileWriter::FinishAndCloseFile() {
    fprintf(f,
"\r\n"
"grestore\r\n"
"\r\n");
    fclose(f);
}

//-----------------------------------------------------------------------------
// Routines for PDF output, some extra complexity because we have to generate
// a correct xref table.
//-----------------------------------------------------------------------------
void PdfFileWriter::StartFile() {
    if((ptMax.x - ptMin.x) > 200*25.4 ||
       (ptMax.y - ptMin.y) > 200*25.4)
    {
        Message(_("PDF page size exceeds 200 by 200 inches; many viewers may "
                  "reject this file."));
    }

    fprintf(f,
"%%PDF-1.1\r\n"
"%%%c%c%c%c\r\n",
        0xe2, 0xe3, 0xcf, 0xd3);

    xref[1] = (uint32_t)ftell(f);
    fprintf(f,
"1 0 obj\r\n"
"  << /Type /Catalog\r\n"
"     /Outlines 2 0 R\r\n"
"     /Pages 3 0 R\r\n"
"  >>\r\n"
"endobj\r\n");

    xref[2] = (uint32_t)ftell(f);
    fprintf(f,
"2 0 obj\r\n"
"  << /Type /Outlines\r\n"
"     /Count 0\r\n"
"  >>\r\n"
"endobj\r\n");

    xref[3] = (uint32_t)ftell(f);
    fprintf(f,
"3 0 obj\r\n"
"  << /Type /Pages\r\n"
"     /Kids [4 0 R]\r\n"
"     /Count 1\r\n"
"  >>\r\n"
"endobj\r\n");

    xref[4] = (uint32_t)ftell(f);
    fprintf(f,
"4 0 obj\r\n"
"  << /Type /Page\r\n"
"     /Parent 3 0 R\r\n"
"     /MediaBox [0 0 %.3f %.3f]\r\n"
"     /Contents 5 0 R\r\n"
"     /Resources << /ProcSet 7 0 R\r\n"
"                   /Font << /F1 8 0 R >>\r\n"
"                >>\r\n"
"  >>\r\n"
"endobj\r\n",
            MmToPts(ptMax.x - ptMin.x),
            MmToPts(ptMax.y - ptMin.y));

    xref[5] = (uint32_t)ftell(f);
    fprintf(f,
"5 0 obj\r\n"
"  << /Length 6 0 R >>\r\n"
"stream\r\n");
    bodyStart = (uint32_t)ftell(f);
}

void PdfFileWriter::FinishAndCloseFile() {
    uint32_t bodyEnd = (uint32_t)ftell(f);

    fprintf(f,
"endstream\r\n"
"endobj\r\n");

    xref[6] = (uint32_t)ftell(f);
    fprintf(f,
"6 0 obj\r\n"
"  %d\r\n"
"endobj\r\n",
        bodyEnd - bodyStart);

    xref[7] = (uint32_t)ftell(f);
    fprintf(f,
"7 0 obj\r\n"
"  [/PDF /Text]\r\n"
"endobj\r\n");

    xref[8] = (uint32_t)ftell(f);
    fprintf(f,
"8 0 obj\r\n"
"  << /Type /Font\r\n"
"     /Subtype /Type1\r\n"
"     /Name /F1\r\n"
"     /BaseFont /Helvetica\r\n"
"     /Encoding /WinAnsiEncoding\r\n"
"  >>\r\n"
"endobj\r\n");

    xref[9] = (uint32_t)ftell(f);
    fprintf(f,
"9 0 obj\r\n"
"  << /Creator (SolveSpace)\r\n"
"  >>\r\n");

    uint32_t xrefStart = (uint32_t)ftell(f);
    fprintf(f,
"xref\r\n"
"0 10\r\n"
"0000000000 65535 f\r\n");

    int i;
    for(i = 1; i <= 9; i++) {
        fprintf(f, "%010d %05d n\r\n", xref[i], 0);
    }

    fprintf(f,
"\r\n"
"trailer\r\n"
"  << /Size 10\r\n"
"     /Root 1 0 R\r\n"
"     /Info 9 0 R\r\n"
"  >>\r\n"
"startxref\r\n"
"%d\r\n"
"%%%%EOF\r\n",
        xrefStart);

    fclose(f);

}

void PdfFileWriter::Background(RgbaColor color) {
    double width  = ptMax.x - ptMin.x;
    double height = ptMax.y - ptMin.y;
    double sw     = max(width, height) / 1000;

    fprintf(f,
"1 J 1 j\r\n"
"%.3f %.3f %.3f RG\r\n"
"%.3f %.3f %.3f rg\r\n"
"%.3f w\r\n"
"%.3f %.3f m\r\n"
"%.3f %.3f l\r\n"
"%.3f %.3f l\r\n"
"%.3f %.3f l\r\n"
"b\r\n",
            color.redF(), color.greenF(), color.blueF(),
            color.redF(), color.greenF(), color.blueF(),
            MmToPts(sw),
            MmToPts(0),     MmToPts(0),
            MmToPts(width), MmToPts(0),
            MmToPts(width), MmToPts(height),
            MmToPts(0),     MmToPts(height));
}

void PdfFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                              bool filled, RgbaColor fillRgb, hStyle hs)
{
    StipplePattern pattern = Style::PatternType(hs);
    double stippleScale = MmToPts(Style::StippleScaleMm(hs));

    fprintf(f, "1 J 1 j " // round endcaps and joins
               "%.3f w [%s] 0 d "
               "%.3f %.3f %.3f RG\r\n",
        MmToPts(lineWidth),
        MakeStipplePattern(pattern, stippleScale, ' ').c_str(),
        strokeRgb.redF(), strokeRgb.greenF(), strokeRgb.blueF());
    if(filled) {
        fprintf(f, "%.3f %.3f %.3f rg\r\n",
            fillRgb.redF(), fillRgb.greenF(), fillRgb.blueF());
    }

    prevPt = {VERY_POSITIVE, VERY_POSITIVE, VERY_POSITIVE};
}
void PdfFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
    if(filled) {
        fprintf(f, "b\r\n");
    } else {
        fprintf(f, "S\r\n");
    }
}

void PdfFileWriter::MaybeMoveTo(Vector st, Vector fi) {
    if(!prevPt.Equals(st)) {
        fprintf(f, "%.3f %.3f m\r\n",
            MmToPts(st.x - ptMin.x), MmToPts(st.y - ptMin.y));
    }
    prevPt = fi;
}

void PdfFileWriter::Triangle(STriangle *tr) {
    double sw = max(ptMax.x - ptMin.x, ptMax.y - ptMin.y) / 1000;

    fprintf(f,
"1 J 1 j\r\n"
"%.3f %.3f %.3f RG\r\n"
"%.3f %.3f %.3f rg\r\n"
"%.3f w\r\n"
"%.3f %.3f m\r\n"
"%.3f %.3f l\r\n"
"%.3f %.3f l\r\n"
"b\r\n",
            tr->meta.color.redF(), tr->meta.color.greenF(), tr->meta.color.blueF(),
            tr->meta.color.redF(), tr->meta.color.greenF(), tr->meta.color.blueF(),
            MmToPts(sw),
            MmToPts(tr->a.x - ptMin.x), MmToPts(tr->a.y - ptMin.y),
            MmToPts(tr->b.x - ptMin.x), MmToPts(tr->b.y - ptMin.y),
            MmToPts(tr->c.x - ptMin.x), MmToPts(tr->c.y - ptMin.y));
}

void PdfFileWriter::Bezier(SBezier *sb) {
    if(sb->deg == 1) {
        MaybeMoveTo(sb->ctrl[0], sb->ctrl[1]);
        fprintf(f,
"%.3f %.3f l\r\n",
            MmToPts(sb->ctrl[1].x - ptMin.x), MmToPts(sb->ctrl[1].y - ptMin.y));
    } else if(sb->deg == 3 && !sb->IsRational()) {
        MaybeMoveTo(sb->ctrl[0], sb->ctrl[3]);
        fprintf(f,
"%.3f %.3f %.3f %.3f %.3f %.3f c\r\n",
            MmToPts(sb->ctrl[1].x - ptMin.x), MmToPts(sb->ctrl[1].y - ptMin.y),
            MmToPts(sb->ctrl[2].x - ptMin.x), MmToPts(sb->ctrl[2].y - ptMin.y),
            MmToPts(sb->ctrl[3].x - ptMin.x), MmToPts(sb->ctrl[3].y - ptMin.y));
    } else {
        BezierAsNonrationalCubic(sb);
    }
}

//-----------------------------------------------------------------------------
// Routines for SVG output
//-----------------------------------------------------------------------------
void SvgFileWriter::StartFile() {
    fprintf(f,
"<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.0//EN\" "
    "\"http://www.w3.org/TR/2001/REC-SVG-20010904/DTD/svg10.dtd\">\r\n"
"<svg xmlns=\"http://www.w3.org/2000/svg\"  "
    "xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
    "width='%.3fmm' height='%.3fmm' "
    "viewBox=\"0 0 %.3f %.3f\">\r\n"
"\r\n"
"<title>Exported SVG</title>\r\n"
"\r\n",
        (ptMax.x - ptMin.x), (ptMax.y - ptMin.y),
        (ptMax.x - ptMin.x), (ptMax.y - ptMin.y));

    fprintf(f, "<style><![CDATA[\r\n");
    fprintf(f, "polygon {\r\n");
    fprintf(f, "shape-rendering:crispEdges;\r\n");
    // crispEdges turns of anti-aliasing, which tends to cause hairline
    // cracks between triangles; but there still is some cracking, so
    // specify a stroke width too, hope for around a pixel
    double sw = max(ptMax.x - ptMin.x, ptMax.y - ptMin.y) / 1000;
    fprintf(f, "stroke-width:%f;\r\n", sw);
    fprintf(f, "}\r\n");

    auto export_style = [&](hStyle hs) {
        Style *s = Style::Get(hs);
        RgbaColor strokeRgb = Style::Color(hs, /*forExport=*/true);
        RgbaColor fillRgb = Style::FillColor(hs, /*forExport=*/true);
        StipplePattern pattern = Style::PatternType(hs);
        double stippleScale = Style::StippleScaleMm(hs);

        fprintf(f, ".s%x {\r\n", hs.v);
        fprintf(f, "stroke:#%02x%02x%02x;\r\n", strokeRgb.red, strokeRgb.green, strokeRgb.blue);
        // don't know why we have to take a half of the width
        fprintf(f, "stroke-width:%f;\r\n", Style::WidthMm(hs.v) / 2.0);
        fprintf(f, "stroke-linecap:round;\r\n");
        fprintf(f, "stroke-linejoin:round;\r\n");
        std::string patternStr = MakeStipplePattern(pattern, stippleScale, ',',
                                                    /*inkscapeWorkaround=*/true);
        if(!patternStr.empty()) {
            fprintf(f, "stroke-dasharray:%s;\r\n", patternStr.c_str());
        }
        if(s->filled) {
            fprintf(f, "fill:#%02x%02x%02x;\r\n", fillRgb.red, fillRgb.green, fillRgb.blue);
        }
        else {
            fprintf(f, "fill:none;\r\n");
        }
        fprintf(f, "}\r\n");
    };

    export_style({Style::NO_STYLE});
    for(auto &style : SK.style) {
        Style *s = &style;
        export_style(s->h);
    }
    fprintf(f, "]]></style>\r\n");
}

void SvgFileWriter::Background(RgbaColor color) {
    fprintf(f,
"<style><![CDATA[\r\n"
"svg {\r\n"
"background-color:#%02x%02x%02x;\r\n"
"}\r\n"
"]]></style>\r\n",
        color.red, color.green, color.blue);
}

void SvgFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                              bool filled, RgbaColor fillRgb, hStyle hs)
{
    fprintf(f, "<path d='");
    prevPt = {VERY_POSITIVE, VERY_POSITIVE, VERY_POSITIVE};
}
void SvgFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
    if(closed) {
      fprintf(f, " Z");
    }
    std::string fill;
    if(filled) {
        fill = ssprintf("fill='#%02x%02x%02x'",
            fillRgb.red, fillRgb.green, fillRgb.blue);
    }
    std::string cls = ssprintf("s%x", hs.v);
    fprintf(f, "' class='%s' %s/>\r\n", cls.c_str(), fill.c_str());
}

void SvgFileWriter::MaybeMoveTo(Vector st, Vector fi) {
    // SVG uses a coordinate system with the origin at top left, +y down
    if(!prevPt.Equals(st)) {
        fprintf(f, "M%.3f %.3f ", (st.x - ptMin.x), (ptMax.y - st.y));
    }
    prevPt = fi;
}

void SvgFileWriter::Triangle(STriangle *tr) {
    fprintf(f,
"<polygon points='%.3f,%.3f %.3f,%.3f %.3f,%.3f' "
    "stroke='#%02x%02x%02x' "
    "fill='#%02x%02x%02x'/>\r\n",
            (tr->a.x - ptMin.x), (ptMax.y - tr->a.y),
            (tr->b.x - ptMin.x), (ptMax.y - tr->b.y),
            (tr->c.x - ptMin.x), (ptMax.y - tr->c.y),
            tr->meta.color.red, tr->meta.color.green, tr->meta.color.blue,
            tr->meta.color.red, tr->meta.color.green, tr->meta.color.blue);
}

void SvgFileWriter::Bezier(SBezier *sb) {
    Vector c, n = {0, 0, 1};
    double r;
    if(sb->deg == 1) {
        MaybeMoveTo(sb->ctrl[0], sb->ctrl[1]);
        fprintf(f, "L%.3f,%.3f ",
            (sb->ctrl[1].x - ptMin.x), (ptMax.y - sb->ctrl[1].y));
    } else if(sb->IsCircle(n, &c, &r)) {
        Vector p0 = sb->ctrl[0], p1 = sb->ctrl[2];
        double theta0 = atan2(p0.y - c.y, p0.x - c.x),
               theta1 = atan2(p1.y - c.y, p1.x - c.x),
               dtheta = WRAP_SYMMETRIC(theta1 - theta0, 2*PI);
        // The arc must be less than 180 degrees, or else it couldn't have
        // been represented as a single rational Bezier. So large-arc-flag
        // must be false. sweep-flag is determined by the sign of dtheta.
        // Note that clockwise and counter-clockwise are backwards in SVG's
        // mirrored csys.
        MaybeMoveTo(p0, p1);
        fprintf(f, "A%.3f,%.3f 0 0,%d %.3f,%.3f ",
                        r, r,
                        (dtheta < 0) ? 1 : 0,
                        p1.x - ptMin.x, ptMax.y - p1.y);
    } else if(!sb->IsRational()) {
        if(sb->deg == 2) {
            MaybeMoveTo(sb->ctrl[0], sb->ctrl[2]);
            fprintf(f, "Q%.3f,%.3f %.3f,%.3f ",
                sb->ctrl[1].x - ptMin.x, ptMax.y - sb->ctrl[1].y,
                sb->ctrl[2].x - ptMin.x, ptMax.y - sb->ctrl[2].y);
        } else if(sb->deg == 3) {
            MaybeMoveTo(sb->ctrl[0], sb->ctrl[3]);
            fprintf(f, "C%.3f,%.3f %.3f,%.3f %.3f,%.3f ",
                sb->ctrl[1].x - ptMin.x, ptMax.y - sb->ctrl[1].y,
                sb->ctrl[2].x - ptMin.x, ptMax.y - sb->ctrl[2].y,
                sb->ctrl[3].x - ptMin.x, ptMax.y - sb->ctrl[3].y);
        }
    } else {
        BezierAsNonrationalCubic(sb);
    }
}

void SvgFileWriter::FinishAndCloseFile() {
    fprintf(f, "\r\n</svg>\r\n");
    fclose(f);
}

//-----------------------------------------------------------------------------
// Routines for HPGL output
//-----------------------------------------------------------------------------
double HpglFileWriter::MmToHpglUnits(double mm) {
    return mm*40;
}

void HpglFileWriter::StartFile() {
    fprintf(f, "IN;\r\n");
    fprintf(f, "SP1;\r\n");
}

void HpglFileWriter::Background(RgbaColor color) {
}

void HpglFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs)
{
}
void HpglFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                                bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
}

void HpglFileWriter::Triangle(STriangle *tr) {
}

void HpglFileWriter::Bezier(SBezier *sb) {
    if(sb->deg == 1) {
        fprintf(f, "PU%d,%d;\r\n",
            (int)MmToHpglUnits(sb->ctrl[0].x),
            (int)MmToHpglUnits(sb->ctrl[0].y));
        fprintf(f, "PD%d,%d;\r\n",
            (int)MmToHpglUnits(sb->ctrl[1].x),
            (int)MmToHpglUnits(sb->ctrl[1].y));
    } else {
        BezierAsPwl(sb);
    }
}

void HpglFileWriter::FinishAndCloseFile() {
    fclose(f);
}

//-----------------------------------------------------------------------------
// Routines for G Code output. Slightly complicated by our ability to generate
// multiple passes, and to specify the feeds and depth; those parameters get
// set in the configuration screen. The paths are recorded as they come in and
// written at the end, once for each pass. Lines are written as G01 moves and
// circular arcs as G02 or G03 moves; other curves are broken into G01 moves.
//-----------------------------------------------------------------------------
static bool GCodeInInches() {
    return SS.viewUnits == Unit::INCHES || SS.viewUnits == Unit::FEET_INCHES;
}

// A length in the file's units (G20 inches or G21 mm), with a fixed number of
// digits, since the end point and center of an arc must agree closely.
std::string GCodeFileWriter::Number(double mm) const {
    int digits = 4;
    double v = mm;
    if(GCodeInInches()) {
        v = mm / 25.4;
        digits = 5;
    }
    double scale = pow(10.0, digits);
    v = round(v * scale) / scale;
    if(v == 0.0) v = 0.0; // and not -0.0
    return ssprintf("%.*f", digits, v);
}

void GCodeFileWriter::StartFile() {
    paths.clear();
}
void GCodeFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                                bool filled, RgbaColor fillRgb, hStyle hs)
{
    paths.push_back(Path());
}
void GCodeFileWriter::Background(RgbaColor color) {
}
void GCodeFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                               bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
    if(!paths.empty()) paths.back().closed = closed;
}
void GCodeFileWriter::Triangle(STriangle *tr) {
}

void GCodeFileWriter::Bezier(SBezier *sb) {
    if(paths.empty()) paths.push_back(Path());
    paths.back().beziers.push_back(*sb);
}

// Points closer than this are taken as the same point when joining up the
// offset moves; it is far finer than any machine can cut.
static const double GCODE_TOL = 1e-4;

typedef GCodeFileWriter::Move GCodeMove;

static GCodeMove GCodeLine(Vector a, Vector b) {
    GCodeMove m = {};
    m.arc = false;
    m.a = a;
    m.b = b;
    return m;
}

static GCodeMove GCodeArc(Vector a, Vector b, Vector c, bool ccw) {
    GCodeMove m = {};
    m.arc = true;
    m.ccw = ccw;
    m.a = a;
    m.b = b;
    m.c = c;
    return m;
}

// The unit tangent of a move at its start or end, in the direction of travel.
static Vector GCodeTangent(const GCodeMove &m, bool atEnd) {
    if(!m.arc) return (m.b.Minus(m.a)).WithMagnitude(1);
    Vector r = (atEnd ? m.b : m.a).Minus(m.c);
    Vector t = Vector::From(-r.y, r.x, 0);
    if(!m.ccw) t = t.ScaledBy(-1);
    return t.WithMagnitude(1);
}

// The angle an arc turns through from its start to its end, in [0, 2*pi).
static double GCodeSweep(const GCodeMove &m) {
    double ta = atan2(m.a.y - m.c.y, m.a.x - m.c.x),
           tb = atan2(m.b.y - m.c.y, m.b.x - m.c.x);
    double sweep = m.ccw ? (tb - ta) : (ta - tb);
    while(sweep < 0) sweep += 2*PI;
    while(sweep >= 2*PI) sweep -= 2*PI;
    return sweep;
}

// Where the line through m meets the circle with center c and radius r: the
// number of points, 0 or 2, in p and q.
static int GCodeLineCircle(const GCodeMove &m, Vector c, double r, Vector *p, Vector *q) {
    Vector u = (m.b.Minus(m.a)).WithMagnitude(1);
    Vector w = m.a.Minus(c);
    double b = w.Dot(u),
           disc = b*b - (w.Dot(w) - r*r);
    if(disc < 0) return 0;
    double root = sqrt(disc);
    *p = m.a.Plus(u.ScaledBy(-b + root));
    *q = m.a.Plus(u.ScaledBy(-b - root));
    return 2;
}

// Where the line or circle that move A lies on meets the one that move B lies
// on: the number of points, 0 to 2, in p and q.
static int GCodeIntersect(const GCodeMove &A, const GCodeMove &B, Vector *p, Vector *q) {
    if(!A.arc && !B.arc) {
        Vector u = A.b.Minus(A.a),
               v = B.b.Minus(B.a);
        double den = u.x*v.y - u.y*v.x;
        if(fabs(den) < 1e-12*u.Magnitude()*v.Magnitude()) return 0;
        Vector w = B.a.Minus(A.a);
        double t = (w.x*v.y - w.y*v.x) / den;
        *p = A.a.Plus(u.ScaledBy(t));
        return 1;
    } else if(!A.arc) {
        return GCodeLineCircle(A, B.c, B.a.Minus(B.c).Magnitude(), p, q);
    } else if(!B.arc) {
        return GCodeLineCircle(B, A.c, A.a.Minus(A.c).Magnitude(), p, q);
    } else {
        double ra = A.a.Minus(A.c).Magnitude(),
               rb = B.a.Minus(B.c).Magnitude();
        Vector dc = B.c.Minus(A.c);
        double dist = dc.Magnitude();
        if(dist < LENGTH_EPS) return 0;
        if(dist > ra + rb || dist < fabs(ra - rb)) return 0;
        double along = (ra*ra - rb*rb + dist*dist) / (2*dist),
               h = sqrt(max(0.0, ra*ra - along*along));
        Vector ud = dc.ScaledBy(1/dist),
               mid = A.c.Plus(ud.ScaledBy(along)),
               perp = Vector::From(-ud.y, ud.x, 0);
        *p = mid.Plus(perp.ScaledBy(h));
        *q = mid.Minus(perp.ScaledBy(h));
        return 2;
    }
}

// The distance from p to the arc m.
static double GCodeDistanceToArc(const GCodeMove &m, Vector p) {
    GCodeMove toP = m;
    toP.b = p;
    if(p.Minus(m.c).Magnitude() > LENGTH_EPS && GCodeSweep(toP) <= GCodeSweep(m)) {
        return fabs(p.Minus(m.c).Magnitude() - m.a.Minus(m.c).Magnitude());
    }
    return min(p.Minus(m.a).Magnitude(), p.Minus(m.b).Magnitude());
}

// Whether the outline turns away from the offset side, from direction tin to
// direction tout, so the tool must go around the corner.
static bool GCodeOutsideCorner(Vector tin, Vector tout, double d) {
    double cross = tin.x*tout.y - tin.y*tout.x;
    return (cross*d > 0) || (fabs(cross) < 1e-9 && tin.Dot(tout) < 0);
}

// The point a fraction t of the way along a move.
static Vector GCodePointOn(const GCodeMove &m, double t) {
    if(!m.arc) return m.a.Plus((m.b.Minus(m.a)).ScaledBy(t));
    double r  = m.a.Minus(m.c).Magnitude(),
           th = atan2(m.a.y - m.c.y, m.a.x - m.c.x) +
                    (m.ccw ? 1 : -1)*GCodeSweep(m)*t;
    return m.c.Plus(Vector::From(r*cos(th), r*sin(th), 0));
}

// The distance from p to a move.
static double GCodeDistanceTo(const GCodeMove &m, Vector p) {
    if(m.arc) return GCodeDistanceToArc(m, p);
    Vector dm = m.b.Minus(m.a);
    double t = (p.Minus(m.a)).Dot(dm) / dm.Dot(dm);
    t = max(0.0, min(1.0, t));
    return p.Minus(m.a.Plus(dm.ScaledBy(t))).Magnitude();
}

static double GCodeDistanceTo(const std::vector<GCodeMove> &ms, Vector p) {
    double dist = VERY_POSITIVE;
    for(const GCodeMove &m : ms) {
        dist = min(dist, GCodeDistanceTo(m, p));
    }
    return dist;
}

// Whether cutting the offset move m to new ends turned it around, against the
// direction of the original move orig.
static bool GCodeTurnedAround(const GCodeMove &orig, const GCodeMove &m) {
    if(!m.arc) return (m.b.Minus(m.a)).Dot(orig.b.Minus(orig.a)) <= 0;
    double sweep0 = GCodeSweep(orig);
    return GCodeSweep(m) >= sweep0 + (2*PI - sweep0)/2;
}

// Join the offset moves A and B across the moves that were left out between
// them, because their radius went to zero or the offset turned them around.
// The span is the original of A, the moves left out, and the original of B.
// Where the outline has an outside corner in the span the tool may have to go
// around it, on an arc of radius |d|; so try each set of those corner arcs,
// fewest first, cutting the pieces where they meet, and take the first that
// stays at the offset distance from the span all along. On success gives the
// new end of A, the new start of B and the corner arcs between them.
static bool GCodeJoinAcross(const std::vector<GCodeMove> &span,
                            const GCodeMove &A, const GCodeMove &B, double d,
                            Vector *aEnd, Vector *bStart, std::vector<GCodeMove> *arcs)
{
    const double tol = 10*GCODE_TOL;
    int ns = (int)span.size();
    std::vector<GCodeMove> corner;
    std::vector<int> cornerAt;
    for(int i = 0; i + 1 < ns; i++) {
        if(!GCodeOutsideCorner(GCodeTangent(span[i], true),
                               GCodeTangent(span[i+1], false), d)) continue;
        Vector v = span[i].b,
               onCircle = v.Plus(Vector::From(fabs(d), 0, 0));
        corner.push_back(GCodeArc(onCircle, onCircle, v, d > 0));
        cornerAt.push_back(i);
    }
    int nc = (int)corner.size();
    if(nc > 10) return false;

    for(int count = 0; count <= nc; count++) {
        for(int mask = 0; mask < (1 << nc); mask++) {
            int bits = 0;
            for(int i = 0; i < nc; i++) {
                if(mask & (1 << i)) bits++;
            }
            if(bits != count) continue;

            // The pieces in order, and where each one is at a corner of the span.
            std::vector<GCodeMove> piece;
            std::vector<int> at;
            piece.push_back(A);
            at.push_back(-1);
            for(int i = 0; i < nc; i++) {
                if(!(mask & (1 << i))) continue;
                piece.push_back(corner[i]);
                at.push_back(cornerAt[i]);
            }
            piece.push_back(B);
            at.push_back(-1);
            int np = (int)piece.size();

            // Cut them where each meets the next.
            bool valid = true;
            for(int j = 0; j + 1 < np && valid; j++) {
                Vector p;
                if(j == 0 && at[1] == 0) {
                    // Around the end of A, starting where A' ends.
                    p = A.b;
                } else if(j + 2 == np && at[j] == ns - 2) {
                    // Around the start of B, ending where B' starts.
                    p = B.a;
                } else {
                    Vector p1, p2;
                    int ni = GCodeIntersect(piece[j], piece[j+1], &p1, &p2);
                    if(ni == 0) {
                        valid = false;
                        break;
                    }
                    p = p1;
                    if(ni == 2 && GCodeDistanceTo(span, p2) > GCodeDistanceTo(span, p1)) {
                        p = p2;
                    }
                }
                piece[j].b = p;
                piece[j+1].a = p;
            }
            if(!valid) continue;

            // Check that A and B weren't turned around, that the corner arcs
            // go less than a half turn, and that the tool stays at the offset
            // distance from the span.
            if(GCodeTurnedAround(span[0], piece[0]) ||
               GCodeTurnedAround(span[ns-1], piece[np-1])) continue;
            for(int j = 1; j + 1 < np && valid; j++) {
                if(GCodeSweep(piece[j]) > PI + 1e-6) valid = false;
            }
            for(int j = 0; j < np && valid; j++) {
                for(int k = 0; k <= 8; k++) {
                    double dist = GCodeDistanceTo(span, GCodePointOn(piece[j], k / 8.0));
                    if(fabs(dist - fabs(d)) > tol) {
                        valid = false;
                        break;
                    }
                }
            }
            if(!valid) continue;

            *aEnd = piece[0].b;
            *bStart = piece[np-1].a;
            for(int j = 1; j + 1 < np; j++) {
                if(piece[j].b.Minus(piece[j].a).Magnitude() < GCODE_TOL) continue;
                arcs->push_back(piece[j]);
            }
            return true;
        }
    }
    return false;
}

// Break a path into lines and circular arcs; other curves become lines, at
// the export chord tolerance.
void GCodeFileWriter::MovesFromPath(const Path &path, std::vector<Move> *moves) const {
    for(const SBezier &sb : path.beziers) {
        Vector c;
        double r;
        if(sb.deg == 1) {
            if(sb.ctrl[0].Equals(sb.ctrl[1])) continue;
            moves->push_back(GCodeLine(sb.ctrl[0], sb.ctrl[1]));
        } else if(sb.IsCircle(Vector::From(0, 0, 1), &c, &r)) {
            Vector p0 = sb.ctrl[0],
                   p1 = sb.ctrl[1],
                   p2 = sb.ctrl[2];
            double turn = ((p1.Minus(p0)).Cross(p2.Minus(p1))).z;
            c.z = 0;
            moves->push_back(GCodeArc(p0, p2, c, turn > 0));
        } else {
            List<Vector> lv = {};
            sb.MakePwlInto(&lv, SS.ExportChordTolMm());
            for(int i = 1; i < lv.n; i++) {
                if(lv[i-1].Equals(lv[i])) continue;
                moves->push_back(GCodeLine(lv[i-1], lv[i]));
            }
            lv.Clear();
        }
    }
}

// Offset a closed loop of moves by d to the right of the direction of travel,
// which is away from the area it encloses, since outer loops come in
// counterclockwise and holes clockwise. Lines stay lines and arcs stay arcs
// about the same center. Where two moves meet at an outside corner they are
// joined by an arc about the corner, and at an inside corner they are cut
// where they cross. An arc whose radius would go to zero is left out, and so
// is a move that the cutting turns around; the moves on either side are then
// joined across it, and the joins worked out again. Returns false if some part
// of the loop could not be offset cleanly, as when the offset is larger than
// a feature of the loop; the moves are still joined up.
bool GCodeFileWriter::OffsetLoop(const std::vector<Move> &in, double d,
                                 std::vector<Move> *out) const
{
    bool ok = true;
    int n = (int)in.size();

    // Offset each move on its own.
    std::vector<Move> off = in;
    std::vector<bool> leftOut(n, false);
    for(int i = 0; i < n; i++) {
        const Move &m = in[i];
        if(!m.arc) {
            Vector t = GCodeTangent(m, false),
                   nrm = Vector::From(t.y, -t.x, 0).ScaledBy(d);
            off[i].a = m.a.Plus(nrm);
            off[i].b = m.b.Plus(nrm);
        } else {
            double r  = m.a.Minus(m.c).Magnitude(),
                   ro = m.ccw ? (r + d) : (r - d);
            if(ro < GCODE_TOL) {
                leftOut[i] = true;
                continue;
            }
            off[i].a = m.c.Plus(m.a.Minus(m.c).ScaledBy(ro / r));
            off[i].b = m.c.Plus(m.b.Minus(m.c).ScaledBy(ro / r));
        }
    }

    std::vector<Move> moves;
    for(int pass = 0; pass <= n; pass++) {
        std::vector<int> kept;
        for(int i = 0; i < n; i++) {
            if(!leftOut[i]) kept.push_back(i);
        }
        int nk = (int)kept.size();
        if(nk == 0) {
            // The whole loop is smaller than the offset.
            return false;
        }

        // Work out each join between a kept move and the next one. The start
        // of kept move k is start[k], its end is end[k], and the moves in
        // after[k] go between it and the next one.
        std::vector<Vector> start(nk), end(nk);
        std::vector<std::vector<Move>> after(nk);
        std::vector<bool> joined(nk, true);
        for(int k = 0; k < nk; k++) {
            start[k] = off[kept[k]].a;
            end[k]   = off[kept[k]].b;
        }
        for(int k = 0; k < nk; k++) {
            int ia = kept[k],
                ib = kept[(k + 1) % nk];
            const Move &A = off[ia],
                       &B = off[ib];

            if(ib != (ia + 1) % n || nk == 1) {
                // Some moves between them were left out.
                std::vector<Move> span;
                span.push_back(in[ia]);
                for(int i = (ia + 1) % n; i != ib; i = (i + 1) % n) {
                    span.push_back(in[i]);
                }
                span.push_back(in[ib]);
                Vector aEnd, bStart;
                if(GCodeJoinAcross(span, A, B, d, &aEnd, &bStart, &(after[k]))) {
                    end[k] = aEnd;
                    start[(k + 1) % nk] = bStart;
                } else {
                    // A straight line will join them below.
                    after[k].clear();
                    joined[k] = false;
                }
                continue;
            }

            if(A.b.Minus(B.a).Magnitude() < GCODE_TOL) {
                // Tangent, so the offset moves already meet.
                start[(k + 1) % nk] = end[k];
                continue;
            }
            Vector corner = in[ia].b;
            if(GCodeOutsideCorner(GCodeTangent(in[ia], true),
                                  GCodeTangent(in[ib], false), d)) {
                // The tool goes around the corner.
                after[k].push_back(GCodeArc(A.b, B.a, corner, d > 0));
                continue;
            }
            // An inside corner; cut both where they cross, nearest the corner.
            Vector p1, p2;
            int ni = GCodeIntersect(A, B, &p1, &p2);
            if(ni == 0) {
                // They don't meet; a straight line will join them below.
                joined[k] = false;
                continue;
            }
            Vector p = p1;
            if(ni == 2 && p2.Minus(corner).Magnitude() < p1.Minus(corner).Magnitude()) {
                p = p2;
            }
            end[k] = p;
            start[(k + 1) % nk] = p;
        }

        // Cut each kept move to its joins. If that turned any around, leave
        // them out and work out the joins again.
        bool turned = false;
        for(int k = 0; k < nk; k++) {
            Move m = off[kept[k]];
            m.a = start[k];
            m.b = end[k];
            if(m.b.Minus(m.a).Magnitude() >= GCODE_TOL &&
               GCodeTurnedAround(in[kept[k]], m))
            {
                leftOut[kept[k]] = true;
                turned = true;
            }
        }
        if(turned && pass < n) continue;

        for(int k = 0; k < nk; k++) {
            if(!joined[k]) ok = false;
            Move m = off[kept[k]];
            m.a = start[k];
            m.b = end[k];
            if(m.b.Minus(m.a).Magnitude() >= GCODE_TOL) {
                if(GCodeTurnedAround(in[kept[k]], m)) {
                    ok = false;
                } else {
                    moves.push_back(m);
                }
            }
            for(const Move &j : after[k]) {
                moves.push_back(j);
            }
        }
        break;
    }

    // And join the moves up, end to start, around the loop.
    int nm = (int)moves.size();
    for(int i = 0; i < nm; i++) {
        Move &m = moves[i];
        out->push_back(m);
        Vector next = moves[(i + 1) % nm].a;
        double gap = m.b.Minus(next).Magnitude();
        if(gap >= GCODE_TOL) {
            out->push_back(GCodeLine(m.b, next));
            ok = false;
        } else if(gap > LENGTH_EPS) {
            moves[(i + 1) % nm].a = m.b;
        }
    }
    // The first move may have been snapped to the last one's end after it
    // was written out.
    if(nm > 0) (*out)[0].a = moves[0].a;
    return ok;
}

// Write the cutting move, with the tool already at its start.
void GCodeFileWriter::WriteMove(const Move &m) {
    std::string feed = Number(SS.gCode.feed);
    if(!m.arc) {
        fprintf(f, "G01 X%s Y%s F%s\r\n",
                Number(m.b.x).c_str(), Number(m.b.y).c_str(), feed.c_str());
    } else {
        // Counterclockwise seen from +z is G03, clockwise is G02; I and J
        // are the center relative to the start point.
        fprintf(f, "%s X%s Y%s I%s J%s F%s\r\n",
                m.ccw ? "G03" : "G02",
                Number(m.b.x).c_str(), Number(m.b.y).c_str(),
                Number(m.c.x - m.a.x).c_str(), Number(m.c.y - m.a.y).c_str(),
                feed.c_str());
    }
}

void GCodeFileWriter::FinishAndCloseFile() {
    // The arcs are in the XY plane.
    fprintf(f, "G17\r\n");
    fprintf(f, "%s\r\n", GCodeInInches() ? "G20" : "G21");

    // Break the paths into moves, and apply the cutter radius offset to the
    // closed ones. Open paths are cut along their centerline.
    double offset = SS.exportOffset / SS.exportScale;
    bool offsetOk = true;
    bool openNotOffset = false;
    std::vector<std::vector<Move>> toolPaths;
    for(const Path &path : paths) {
        std::vector<Move> moves;
        MovesFromPath(path, &moves);
        if(moves.empty()) continue;
        if(path.closed && fabs(offset) > LENGTH_EPS) {
            std::vector<Move> offsetMoves;
            if(!OffsetLoop(moves, offset, &offsetMoves)) offsetOk = false;
            moves = offsetMoves;
        } else if(!path.closed && fabs(offset) > LENGTH_EPS) {
            openNotOffset = true;
        }
        toolPaths.push_back(moves);
    }

    // Start at the clearance plane, wherever the tool was left.
    std::string safe = Number(SS.gCode.safeHeight);
    fprintf(f, "G00 Z%s\r\n", safe.c_str());

    for(int i = 0; i < SS.gCode.passes; i++) {
        double depth = (SS.gCode.depth / SS.gCode.passes)*(i+1);

        for(const std::vector<Move> &moves : toolPaths) {
            bool down = false;
            Vector at = {};
            for(const Move &m : moves) {
                if(!down || !m.a.Equals(at)) {
                    // Not continuing from the last move; so move up to the
                    // clearance plane if needed, over the start, and down.
                    if(down) {
                        fprintf(f, "G00 Z%s\r\n", safe.c_str());
                    }
                    fprintf(f, "G00 X%s Y%s\r\n",
                            Number(m.a.x).c_str(), Number(m.a.y).c_str());
                    fprintf(f, "G01 Z%s F%s\r\n",
                            Number(depth).c_str(), Number(SS.gCode.plungeFeed).c_str());
                    down = true;
                }
                WriteMove(m);
                at = m.b;
            }
            if(down) {
                // Move up to a clearance plane above the work.
                fprintf(f, "G00 Z%s\r\n", safe.c_str());
            }
        }
    }

    paths.clear();
    fclose(f);

    std::string warning;
    if(!offsetOk) {
        warning += _("The cutter radius offset is too large for some features of "
                     "the exported paths; the G code may cut into the part there, "
                     "or leave out a closed path that is smaller than the cutter.");
    }
    if(openNotOffset) {
        if(!warning.empty()) warning += "\n\n";
        warning += _("Some of the exported paths are not closed, so the cutter "
                     "radius offset was not applied to them; they are cut along "
                     "their centerline. A closed contour whose edges have "
                     "different styles is exported as open paths.");
    }
    if(!warning.empty()) {
        Message("%s", warning.c_str());
    }
}


//-----------------------------------------------------------------------------
// Routine for STEP output; just a wrapper around the general STEP stuff that
// can also be used for surfaces or 3d curves.
//-----------------------------------------------------------------------------
void Step2dFileWriter::StartFile() {
    sfw = {};
    sfw.f = f;
    sfw.WriteHeader();
}

void Step2dFileWriter::Background(RgbaColor color) {
}

void Step2dFileWriter::Triangle(STriangle *tr) {
}

void Step2dFileWriter::StartPath(RgbaColor strokeRgb, double lineWidth,
                                 bool filled, RgbaColor fillRgb, hStyle hs)
{
}
void Step2dFileWriter::FinishPath(RgbaColor strokeRgb, double lineWidth,
                                  bool filled, RgbaColor fillRgb, hStyle hs, bool closed)
{
}

void Step2dFileWriter::Bezier(SBezier *sb) {
    int c = sfw.ExportCurve(sb);
    sfw.curves.Add(&c);
}

void Step2dFileWriter::FinishAndCloseFile() {
    sfw.WriteWireframe();
    sfw.WriteFooter();
    fclose(f);
}

} // namespace SolveSpace
