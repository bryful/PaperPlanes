#include "design.h"

#include <algorithm>
#include <array>
#include <iomanip>
#include <locale>
#include <span>
#include <sstream>
#include <string_view>

namespace
{
    struct Point
    {
        double x;
        double y;
    };

    std::array<Point, 4> outline(const WingOutline& wing, double cg)
    {
        const auto& w = wing.dimensions;
        const double root = w.position - cg;
        const double tip = root + wing.tipOffset;
        const double outer = static_cast<double>(w.offset) + w.span;
        return {{{root, -w.offset}, {tip, -outer}, {tip + w.tip, -outer}, {root + w.root, -w.offset}}};
    }

    void startTable(std::ostream& out, std::string_view name, std::string_view handle, int count)
    {
        out << "0\nTABLE\n2\n" << name << "\n5\n" << handle << "\n330\n0\n100\nAcDbSymbolTable\n70\n" << count << '\n';
    }

    // Fusion requires all nine tables, the layer plot-style handle, and the OBJECTS dictionaries.
    void startDxf(std::ostream& out)
    {
        out << "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1015\n"
            << "9\n$INSUNITS\n70\n4\n9\n$MEASUREMENT\n70\n1\n9\n$HANDSEED\n5\n100\n"
            << "0\nENDSEC\n0\nSECTION\n2\nTABLES\n";

        startTable(out, "APPID", "32", 1);
        out << "0\nAPPID\n5\n33\n330\n32\n100\nAcDbSymbolTableRecord\n100\nAcDbRegAppTableRecord\n2\nACAD\n70\n0\n0\nENDTAB\n";
        startTable(out, "VPORT", "34", 1);
        out << "0\nVPORT\n5\n35\n330\n34\n100\nAcDbSymbolTableRecord\n100\nAcDbViewportTableRecord\n2\n*Active\n70\n0\n"
            << "10\n0\n20\n0\n11\n1\n21\n1\n12\n0\n22\n0\n40\n300\n41\n1\n0\nENDTAB\n";
        startTable(out, "LTYPE", "1", 3);
        constexpr std::array<std::string_view, 3> linetypes{"Continuous", "ByLayer", "ByBlock"};
        for (std::size_t i = 0; i < linetypes.size(); ++i)
        {
            out << "0\nLTYPE\n5\n" << i + 2 << "\n330\n1\n100\nAcDbSymbolTableRecord\n"
                << "100\nAcDbLinetypeTableRecord\n2\n" << linetypes[i]
                << "\n70\n0\n3\n\n72\n65\n73\n0\n40\n0\n";
        }
        out << "0\nENDTAB\n";
        startTable(out, "LAYER", "5", 1);
        out << "0\nLAYER\n5\n6\n330\n5\n100\nAcDbSymbolTableRecord\n100\nAcDbLayerTableRecord\n"
            << "2\n0\n70\n0\n62\n7\n6\nContinuous\n390\n0\n0\nENDTAB\n";
        startTable(out, "STYLE", "36", 1);
        out << "0\nSTYLE\n5\n37\n330\n36\n100\nAcDbSymbolTableRecord\n100\nAcDbTextStyleTableRecord\n"
            << "2\nStandard\n3\nsimplex.shx\n70\n0\n40\n0\n41\n1\n0\nENDTAB\n";
        startTable(out, "DIMSTYLE", "38", 1);
        out << "100\nAcDbDimStyleTable\n0\nDIMSTYLE\n105\n39\n330\n38\n100\nAcDbSymbolTableRecord\n"
            << "100\nAcDbDimStyleTableRecord\n2\nStandard\n70\n0\n0\nENDTAB\n";
        startTable(out, "VIEW", "3A", 0);
        out << "0\nENDTAB\n";
        startTable(out, "UCS", "3B", 0);
        out << "0\nENDTAB\n";
        startTable(out, "BLOCK_RECORD", "7", 2);
    }

    struct DxfSpace
    {
        std::string_view block, record, begin, end, layout, name;
    };

    constexpr DxfSpace model{"*Model_Space", "10", "11", "12", "13", "Model"};
    constexpr DxfSpace paper{"*Paper_Space", "20", "21", "22", "23", "Layout1"};

    void startDxfEntities(std::ostream& out)
    {
        for (const auto& space : {model, paper})
        {
            out << "0\nBLOCK_RECORD\n5\n" << space.record
                << "\n330\n7\n100\nAcDbSymbolTableRecord\n100\nAcDbBlockTableRecord\n2\n"
                << space.block << "\n340\n" << space.layout << '\n';
        }
        out << "0\nENDTAB\n0\nENDSEC\n0\nSECTION\n2\nBLOCKS\n";
        for (const auto& space : {model, paper})
        {
            out << "0\nBLOCK\n5\n" << space.begin << "\n330\n" << space.record
                << "\n100\nAcDbEntity\n8\n0\n100\nAcDbBlockBegin\n2\n" << space.block
                << "\n70\n0\n10\n0\n20\n0\n30\n0\n3\n" << space.block << "\n4\n\n"
                << "0\nENDBLK\n5\n" << space.end << "\n330\n" << space.record
                << "\n100\nAcDbEntity\n8\n0\n100\nAcDbBlockEnd\n";
        }
        out << "0\nENDSEC\n0\nSECTION\n2\nENTITIES\n";
    }

    void finishDxf(std::ostream& out)
    {
        out << "0\nENDSEC\n0\nSECTION\n2\nOBJECTS\n"
            << "0\nDICTIONARY\n5\n30\n330\n0\n100\nAcDbDictionary\n281\n1\n"
            << "3\nACAD_GROUP\n350\n3C\n3\nACAD_LAYOUT\n350\n31\n3\nACAD_MLINESTYLE\n350\n3D\n"
            << "0\nDICTIONARY\n5\n3C\n330\n30\n100\nAcDbDictionary\n281\n1\n"
            << "0\nDICTIONARY\n5\n3D\n330\n30\n100\nAcDbDictionary\n281\n1\n3\nStandard\n350\n3E\n"
            << "0\nMLINESTYLE\n5\n3E\n330\n3D\n100\nAcDbMlineStyle\n2\nStandard\n70\n0\n3\n\n62\n256\n51\n90\n52\n90\n"
            << "71\n2\n49\n0.5\n62\n256\n6\nByLayer\n49\n-0.5\n62\n256\n6\nByLayer\n"
            << "0\nDICTIONARY\n5\n31\n330\n30\n100\nAcDbDictionary\n281\n1\n";
        for (const auto& space : {model, paper})
        {
            out << "3\n" << space.name << "\n350\n" << space.layout << '\n';
        }
        int tab = 0;
        for (const auto& space : {model, paper})
        {
            out << "0\nLAYOUT\n5\n" << space.layout << "\n330\n31\n100\nAcDbPlotSettings\n"
                << "72\n1\n142\n1\n143\n1\n100\nAcDbLayout\n1\n" << space.name
                << "\n70\n1\n71\n" << tab++
                << "\n10\n0\n20\n0\n11\n210\n21\n297\n12\n0\n22\n0\n32\n0\n"
                << "16\n1\n26\n0\n36\n0\n17\n0\n27\n1\n37\n0\n330\n" << space.record << '\n';
        }
        out << "0\nENDSEC\n0\nEOF\n";
    }

    class DrawingWriter
    {
    public:
        DrawingWriter(std::ostream& stream, DrawingFormat format)
            : out(stream), svg(format == DrawingFormat::svg)
        {
        }

        void path(const char* id, const char* color, std::span<const Point> points)
        {
            if (svg)
            {
                out << "  <polyline id=\"" << id << "\" stroke=\"" << color << "\" points=\"";
                for (const auto& p : points) out << p.x << ',' << p.y << ' ';
                out << "\"/>\n";
                return;
            }

            out << "0\n" << (points.size() == 2 ? "LINE" : "LWPOLYLINE")
                << "\n5\n" << std::hex << nextHandle++ << std::dec
                << "\n330\n" << model.record << "\n100\nAcDbEntity\n8\n0\n";
            if (points.size() == 2)
            {
                out << "100\nAcDbLine\n"
                    << "10\n" << points[0].x << "\n20\n" << -points[0].y << "\n30\n0\n"
                    << "11\n" << points[1].x << "\n21\n" << -points[1].y << "\n31\n0\n";
                return;
            }

            out << "100\nAcDbPolyline\n90\n"
                << points.size() << "\n70\n0\n";
            for (const auto& p : points) out << "10\n" << p.x << "\n20\n" << -p.y << '\n';
        }

    private:
        std::ostream& out;
        bool svg;
        unsigned nextHandle = 0x40;
    };
}

void exportDrawing(const Design& design, const std::filesystem::path& path, DrawingFormat format)
{
    const double cg = design.macCg;
    const auto main = outline(design.main, cg);
    const auto horizontal = outline(design.horizontal, cg);
    const auto vertical = outline(design.vertical, cg);
    const double halfWidth = std::max(cg, design.fuselageLength - cg) + 20;
    const double halfHeight = design.main.dimensions.span + 20;

    std::ostringstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(8);
    DrawingWriter writer(out, format);
    if (format == DrawingFormat::svg)
    {
        // Expand the PP page when a wing extends past its nominal drawing area.
        double width = halfWidth;
        double height = halfHeight;
        for (const auto& wing : {main, horizontal, vertical})
        {
            for (const auto& p : wing)
            {
                width = std::max(width, std::abs(p.x) + 1);
                height = std::max(height, std::abs(p.y) + 1);
            }
        }
        width = std::max(width, std::abs(design.estimatedCg - cg) + 1);
        out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << 2 * width
            << "mm\" height=\"" << 2 * height << "mm\" viewBox=\""
            << -width << ' ' << -height << ' ' << 2 * width << ' ' << 2 * height << "\">\n"
            << "<g fill=\"none\" stroke-width=\"0.212\">\n";
    }
    else
    {
        startDxf(out);
        startDxfEntities(out);
        const Point first[] = {{-halfWidth, halfHeight - 10}, {-halfWidth, halfHeight},
            {-halfWidth + 10, halfHeight}};
        const Point second[] = {{halfWidth, -halfHeight + 10}, {halfWidth, -halfHeight},
            {halfWidth - 10, -halfHeight}};
        writer.path("edge1", "#000000", first);
        writer.path("edge2", "#000000", second);
    }

    const double estimated = design.estimatedCg - cg;
    const Point cgMark[] = {{0, 10}, {0, 0}};
    const Point estimatedMark[] = {{estimated, 5}, {estimated, 0}};
    const Point body[] = {{-cg, 0}, {design.fuselageLength - cg, 0}};
    writer.path("cg", "#ff8080", cgMark);
    writer.path("cg-ex", "#ffc8c8", estimatedMark);
    writer.path("body", "#000000", body);
    writer.path("Main", "#000000", main);
    if (design.twin)
    {
        const Point fold[] = {horizontal[1], horizontal[2]};
        const Point tail[] = {horizontal[0], horizontal[1], vertical[1], vertical[2],
            horizontal[2], horizontal[3]};
        writer.path("Tail-ori", "#a0a0a0", fold);
        writer.path("tail", "#000000", tail);
    }
    else
    {
        writer.path("HTail", "#000000", horizontal);
        writer.path("VTail", "#000000", vertical);
    }

    if (format == DrawingFormat::svg) out << "</g>\n</svg>\n";
    else finishDxf(out);
    replaceFile(out.str(), path);
}
