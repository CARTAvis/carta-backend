/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <sys/resource.h>
#include <sys/stat.h>

#include <csignal>

#include <carta-protobuf/enums.pb.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "Region/RegionImportExport/CrtfImporter.h"
#include "src/Frame/Frame.h"

using namespace carta;

class RegionImportExportTest : public ::testing::Test {
public:
    static bool SetRegion(carta::RegionHandler& region_handler, int file_id, int& region_id, CARTA::RegionType type,
        const std::vector<float>& points, float rotation, std::shared_ptr<casacore::CoordinateSystem> csys) {
        std::vector<CARTA::Point> control_points;
        for (auto i = 0; i < points.size(); i += 2) {
            control_points.push_back(Message::Point(points[i], points[i + 1]));
        }

        // Define RegionState and set region (region_id updated)
        RegionState region_state(file_id, type, control_points, rotation);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static int SetAllRegions(carta::RegionHandler& region_handler, int file_id, std::shared_ptr<casacore::CoordinateSystem> csys) {
        std::vector<float> point_points = {5.0, 5.0};
        std::vector<float> line_rectangle_ellipse_points = {5.0, 5.0, 4.0, 3.0};
        std::vector<float> circle_points = {5.0, 5.0, 3.0, 3.0};
        std::vector<float> poly_points = {5.0, 5.0, 4.0, 3.0, 1.0, 6.0, 3.0, 8.0};
        std::unordered_map<CARTA::RegionType, std::vector<float>> region_points = {{CARTA::POINT, point_points},
            {CARTA::LINE, line_rectangle_ellipse_points}, {CARTA::POLYLINE, poly_points}, {CARTA::RECTANGLE, line_rectangle_ellipse_points},
            {CARTA::ELLIPSE, line_rectangle_ellipse_points}, {CARTA::POLYGON, poly_points}, {CARTA::ANNPOINT, point_points},
            {CARTA::ANNLINE, line_rectangle_ellipse_points}, {CARTA::ANNPOLYLINE, poly_points},
            {CARTA::ANNRECTANGLE, line_rectangle_ellipse_points}, {CARTA::ANNELLIPSE, line_rectangle_ellipse_points},
            {CARTA::ANNPOLYGON, poly_points}, {CARTA::ANNVECTOR, line_rectangle_ellipse_points},
            {CARTA::ANNRULER, line_rectangle_ellipse_points}, {CARTA::ANNTEXT, line_rectangle_ellipse_points},
            {CARTA::ANNCOMPASS, circle_points}};
        float rotation(0.0);
        int num_regions(0);

        // Add all region types
        int region_id(-1);
        for (int i = 0; i < CARTA::RegionType_ARRAYSIZE; ++i) {
            CARTA::RegionType type = static_cast<CARTA::RegionType>(i);
            if (type == CARTA::RegionType::ANNULUS) {
                continue;
            }
            auto points = region_points[type];
            if (!SetRegion(region_handler, file_id, region_id, type, points, rotation, csys)) {
                return 0;
            }
            num_regions++;
            region_id = -1;
        }

        // Add special region types: rotbox, circle (analytical and annotation)
        rotation = 30.0;
        if (!SetRegion(region_handler, file_id, region_id, CARTA::RECTANGLE, line_rectangle_ellipse_points, rotation, csys)) {
            return 0;
        }
        num_regions++;

        region_id = -1;
        if (!SetRegion(region_handler, file_id, region_id, CARTA::ANNRECTANGLE, line_rectangle_ellipse_points, rotation, csys)) {
            return 0;
        }
        num_regions++;

        region_id = -1;
        rotation = 0.0;
        if (!SetRegion(region_handler, file_id, region_id, CARTA::ELLIPSE, circle_points, 0.0, csys)) {
            return 0;
        }
        num_regions++;

        region_id = -1;
        if (!SetRegion(region_handler, file_id, region_id, CARTA::ANNELLIPSE, circle_points, 0.0, csys)) {
            return 0;
        }
        num_regions++;

        return num_regions;
    }

    static CARTA::RegionStyle GetRegionStyle(CARTA::RegionType type) {
        bool is_annotation = type > CARTA::POLYGON;
        std::string color = is_annotation ? "#FFBA01" : "#2EE6D6";

        CARTA::RegionStyle region_style;
        region_style.set_color(color);
        region_style.set_line_width(2);

        if (is_annotation) {
            // Default fields set by frontend
            auto annotation_style = region_style.mutable_annotation_style();
            if (type == CARTA::ANNPOINT) {
                annotation_style->set_point_shape(CARTA::PointAnnotationShape::SQUARE);
                annotation_style->set_point_width(6);
            } else if (type == CARTA::ANNTEXT || type == CARTA::ANNCOMPASS || type == CARTA::ANNRULER) {
                annotation_style->set_font("Helvetica");
                annotation_style->set_font_size(20);
                annotation_style->set_font_style("Normal");
                if (type == CARTA::ANNTEXT) {
                    annotation_style->set_text_label0("Text");
                    annotation_style->set_text_position(CARTA::TextAnnotationPosition::CENTER);
                } else if (type == CARTA::ANNCOMPASS) {
                    annotation_style->set_coordinate_system("PIXEL");
                    annotation_style->set_is_east_arrow(true);
                    annotation_style->set_is_north_arrow(true);
                    annotation_style->set_text_label0("N");
                    annotation_style->set_text_label1("E");
                } else if (type == CARTA::ANNRULER) {
                    annotation_style->set_coordinate_system("PIXEL");
                }
            }
        }
        return region_style;
    }

    static std::string ConcatContents(const std::vector<string>& string_vector) {
        std::string one_string;
        for (auto& item : string_vector) {
            one_string.append(item + "\n");
        }
        return one_string;
    }

    static RegionState GetRegionState(int file_id, CARTA::RegionInfo& region_info) {
        auto region_type = region_info.region_type();
        std::vector<CARTA::Point> control_points = {region_info.control_points().begin(), region_info.control_points().end()};
        auto rotation = region_info.rotation();
        return RegionState(file_id, region_type, control_points, rotation);
    }

    static bool RegionsEqual(const RegionState& rs0, const RegionState& rs1, CARTA::FileType region_file_type = CARTA::CRTF) {
        if (rs0.reference_file_id != rs1.reference_file_id) {
            return false;
        }
        if (rs0.type != rs1.type) {
            return false;
        }
        if (rs0.control_points.size() != rs1.control_points.size()) {
            return false;
        }
        if (std::fabs(rs0.rotation - rs1.rotation) > 1e-5) {
            return false;
        }

        for (size_t i = 0; i < rs0.control_points.size(); ++i) {
            float tolerance(1e-5);
            if (region_file_type == CARTA::DS9_REG && rs0.type == CARTA::ANNVECTOR && i == 1) {
                // DS9 vector control point is endpoint converted to length (export) converted to endpoint (import)
                tolerance = 1e-2;
            }
            if (std::fabs(rs0.control_points[i].x() - rs1.control_points[i].x()) > tolerance) {
                return false;
            }
            if (std::fabs(rs0.control_points[i].y() - rs1.control_points[i].y()) > tolerance) {
                return false;
            }
        }
        return true;
    }

    static CARTA::ImportRegionAck ImportContents(CARTA::FileType file_type, const std::string& contents) {
        std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits"), "0"));
        carta::RegionHandler region_handler;
        CARTA::ImportRegionAck import_ack;
        region_handler.ImportRegion(0, frame, file_type, contents, false, import_ack);
        return import_ack;
    }
};

TEST_F(RegionImportExportTest, TestCrtfPixExportImport) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set all region types in frame0
    carta::RegionHandler region_handler;
    int file_id(0);
    int num_regions = SetAllRegions(region_handler, file_id, frame0->CoordinateSystem());
    // All CARTA regions except ANNULUS (- 1) plus 2 rotbox and 2 circle (+ 4)
    ASSERT_EQ(num_regions, CARTA::RegionType_ARRAYSIZE - 1 + 4);

    // Set RegionStyle map for export
    std::map<int, CARTA::RegionStyle> region_style_map;
    for (int i = 0; i < num_regions; ++i) {
        int region_id = i + 1; // region 0 is cursor
        CARTA::RegionType region_type = region_handler.GetRegion(region_id)->GetRegionState().type;
        CARTA::RegionStyle style = GetRegionStyle(region_type);
        region_style_map[region_id] = style;
    }
    std::string filename; // do not export to file
    bool overwrite(false);

    // Export all regions in frame0 (reference image)
    CARTA::ExportRegionAck export_ack0;
    region_handler.ExportRegion(file_id, frame0, CARTA::CRTF, CARTA::PIXEL, region_style_map, filename, overwrite, export_ack0);
    // Check that all regions were exported
    ASSERT_EQ(export_ack0.contents_size(), num_regions + 2); // header, textbox for text

    // Import all regions in frame0 (reference image)
    std::vector<std::string> export_contents = {export_ack0.contents().begin(), export_ack0.contents().end()};
    auto contents_string = ConcatContents(export_contents);
    bool file_is_filename(false);
    CARTA::ImportRegionAck import_ack0;
    region_handler.ImportRegion(file_id, frame0, CARTA::CRTF, contents_string, file_is_filename, import_ack0);
    // Check that all regions were imported correctly and equal original regions
    ASSERT_EQ(import_ack0.regions_size(), num_regions);
    std::map<int, CARTA::RegionInfo> imported_regions = {import_ack0.regions().begin(), import_ack0.regions().end()};
    for (auto imported_region : imported_regions) {
        auto imported_region_id = imported_region.first;
        auto imported_region_state = GetRegionState(file_id, imported_region.second);
        auto original_region_state = region_handler.GetRegion(imported_region_id - num_regions)->GetRegionState();
        ASSERT_TRUE(RegionsEqual(imported_region_state, original_region_state));
    }

    // Export all regions in frame1 (matched image)
    file_id = 1;
    CARTA::ExportRegionAck export_ack1;
    region_handler.ExportRegion(file_id, frame1, CARTA::CRTF, CARTA::PIXEL, region_style_map, filename, overwrite, export_ack1);
    // Check that all regions were exported
    ASSERT_EQ(export_ack1.contents_size(), num_regions + 2); // header, textbox for text

    // Import all regions in frame1 (matched image)
    export_contents = {export_ack1.contents().begin(), export_ack1.contents().end()};
    contents_string = ConcatContents(export_contents);
    CARTA::ImportRegionAck import_ack1;
    region_handler.ImportRegion(file_id, frame1, CARTA::CRTF, contents_string, file_is_filename, import_ack1);
    // Check that all regions were imported
    ASSERT_EQ(import_ack1.regions_size(), num_regions);
}

TEST_F(RegionImportExportTest, IncompleteLineKeepsOtherRegions) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    struct Line {
        CARTA::FileType file_type;
        std::string text;
        int num_regions; // with the circle after the line
        bool has_error;
    };
    std::vector<Line> lines = {{CARTA::CRTF, " ", 1, false}, {CARTA::CRTF, "color=red", 1, true}, {CARTA::CRTF, "ann", 1, true},
        {CARTA::CRTF, "ann symbol [5pix]", 1, true}, {CARTA::CRTF, "ann circle [[5pix, 5pix]]", 1, true},
        {CARTA::CRTF, "ellipse [[5pix, 5pix], [2pix, 3pix]]", 1, true}, {CARTA::CRTF, "ann box [[1pix, 1pix], [3pix]]", 1, true},
        {CARTA::CRTF, "rotbox [[5pix, 5pix], [2pix, 2pix]]", 1, true}, {CARTA::CRTF, "line [[1pix, 2pix], [3pix, 4pix], [5pix]]", 1, true},
        {CARTA::CRTF, "ann line [[1pix, 2pix], [3pix]]", 1, true}, {CARTA::CRTF, "circle [[5pix, 5pix], 2pix] color=", 2, false},
        {CARTA::DS9_REG, "circle", 1, true}, {CARTA::DS9_REG, "circle(5,5,2) # =", 2, false},
        {CARTA::DS9_REG, "circle(5,5,2) # color=", 2, false}, {CARTA::DS9_REG, "circle(5,5,2) # color =", 2, false},
        {CARTA::DS9_REG, "global color=", 1, false}, {CARTA::DS9_REG, "# text(5,5) textangle=", 2, false}};

    for (auto& line : lines) {
        bool is_crtf(line.file_type == CARTA::CRTF);
        std::string contents =
            (is_crtf ? "#CRTFv0\n" : "image\n") + line.text + (is_crtf ? "\ncircle [[5pix, 5pix], 2pix]" : "\ncircle(5,5,2)");
        carta::RegionHandler region_handler;
        CARTA::ImportRegionAck import_ack;
        region_handler.ImportRegion(0, frame, line.file_type, contents, false, import_ack);
        EXPECT_EQ(import_ack.regions_size(), line.num_regions) << line.text;
        EXPECT_EQ(!import_ack.message().empty(), line.has_error) << line.text << ": " << import_ack.message();
    }
}

TEST_F(RegionImportExportTest, TestCrtfWorldExportImport) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set all region types in frame0
    carta::RegionHandler region_handler;
    int file_id(0);
    int num_regions = SetAllRegions(region_handler, file_id, frame0->CoordinateSystem());
    // All CARTA regions except ANNULUS (- 1) plus 2 rotbox and 2 circle (+ 4)
    ASSERT_EQ(num_regions, CARTA::RegionType_ARRAYSIZE - 1 + 4);

    // Export all regions in frame0 (reference image)
    std::map<int, CARTA::RegionStyle> region_style_map;
    for (int i = 0; i < num_regions; ++i) {
        int region_id = i + 1; // region 0 is cursor
        CARTA::RegionType region_type = region_handler.GetRegion(region_id)->GetRegionState().type;
        CARTA::RegionStyle style = GetRegionStyle(region_type);
        region_style_map[region_id] = style;
    }
    std::string filename; // do not export to file
    bool overwrite(false);
    CARTA::ExportRegionAck export_ack0;
    region_handler.ExportRegion(file_id, frame0, CARTA::CRTF, CARTA::WORLD, region_style_map, filename, overwrite, export_ack0);
    // Check that all regions were exported
    ASSERT_EQ(export_ack0.contents_size(), num_regions + 2); // header, textbox for text

    // Import all regions in frame0 (reference image)
    std::vector<std::string> export_contents = {export_ack0.contents().begin(), export_ack0.contents().end()};
    auto contents_string = ConcatContents(export_contents);
    bool file_is_filename(false);
    CARTA::ImportRegionAck import_ack0;
    region_handler.ImportRegion(file_id, frame0, CARTA::CRTF, contents_string, file_is_filename, import_ack0);
    // Check that all regions were imported correctly and equal original regions
    ASSERT_EQ(import_ack0.regions_size(), num_regions);
    std::map<int, CARTA::RegionInfo> imported_regions = {import_ack0.regions().begin(), import_ack0.regions().end()};
    for (auto imported_region : imported_regions) {
        auto imported_region_id = imported_region.first;
        auto imported_region_state = GetRegionState(file_id, imported_region.second);
        auto original_region_state = region_handler.GetRegion(imported_region_id - num_regions)->GetRegionState();
        ASSERT_TRUE(RegionsEqual(imported_region_state, original_region_state));
    }

    // Export all regions in frame1 (matched image)
    file_id = 1;
    CARTA::ExportRegionAck export_ack1;
    region_handler.ExportRegion(file_id, frame1, CARTA::CRTF, CARTA::WORLD, region_style_map, filename, overwrite, export_ack1);
    // Check that all regions were exported
    ASSERT_EQ(export_ack1.contents_size(), num_regions + 2); // header, textbox for text

    // Import all regions in frame1 (matched image)
    export_contents = {export_ack1.contents().begin(), export_ack1.contents().end()};
    contents_string = ConcatContents(export_contents);
    CARTA::ImportRegionAck import_ack1;
    region_handler.ImportRegion(file_id, frame1, CARTA::CRTF, contents_string, file_is_filename, import_ack1);
    // Check that all regions were imported
    ASSERT_EQ(import_ack1.regions_size(), num_regions);
}

TEST_F(RegionImportExportTest, TestDs9PixExportImport) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set all region types in frame0
    carta::RegionHandler region_handler;
    int file_id(0);
    int num_regions = SetAllRegions(region_handler, file_id, frame0->CoordinateSystem());
    // All CARTA regions except ANNULUS (- 1) plus 2 rotbox and 2 circle (+ 4)
    ASSERT_EQ(num_regions, CARTA::RegionType_ARRAYSIZE - 1 + 4);

    // Export all regions in frame0 (reference image)
    std::map<int, CARTA::RegionStyle> region_style_map;
    for (int i = 0; i < num_regions; ++i) {
        int region_id = i + 1; // region 0 is cursor
        CARTA::RegionType region_type = region_handler.GetRegion(region_id)->GetRegionState().type;
        CARTA::RegionStyle style = GetRegionStyle(region_type);
        region_style_map[region_id] = style;
    }
    std::string filename; // do not export to file
    bool overwrite(false);
    CARTA::ExportRegionAck export_ack0;
    region_handler.ExportRegion(file_id, frame0, CARTA::DS9_REG, CARTA::PIXEL, region_style_map, filename, overwrite, export_ack0);
    // Check that all regions were exported
    ASSERT_EQ(export_ack0.contents_size(), num_regions + 3); // header + globals, coord sys, textbox for text

    // Import all regions in frame0 (reference image)
    std::vector<std::string> export_contents = {export_ack0.contents().begin(), export_ack0.contents().end()};
    auto contents_string = ConcatContents(export_contents);
    bool file_is_filename(false);
    CARTA::ImportRegionAck import_ack0;
    region_handler.ImportRegion(file_id, frame0, CARTA::DS9_REG, contents_string, file_is_filename, import_ack0);
    // Check that all regions were imported correctly and equal original regions
    ASSERT_EQ(import_ack0.regions_size(), num_regions);
    std::map<int, CARTA::RegionInfo> imported_regions = {import_ack0.regions().begin(), import_ack0.regions().end()};
    for (auto imported_region : imported_regions) {
        auto imported_region_id = imported_region.first;
        auto imported_region_state = GetRegionState(file_id, imported_region.second);
        auto original_region_state = region_handler.GetRegion(imported_region_id - num_regions)->GetRegionState();
        ASSERT_TRUE(RegionsEqual(imported_region_state, original_region_state, CARTA::DS9_REG));
    }

    // Export all regions in frame1 (matched image)
    file_id = 1;
    CARTA::ExportRegionAck export_ack1;
    region_handler.ExportRegion(file_id, frame1, CARTA::DS9_REG, CARTA::PIXEL, region_style_map, filename, overwrite, export_ack1);
    // Check that all regions were exported
    ASSERT_EQ(export_ack1.contents_size(), num_regions + 2); // header + globals, coord sys (textbox + text in same string)

    // Import all regions in frame1 (matched image)
    export_contents = {export_ack1.contents().begin(), export_ack1.contents().end()};
    contents_string = ConcatContents(export_contents);
    CARTA::ImportRegionAck import_ack1;
    region_handler.ImportRegion(file_id, frame1, CARTA::DS9_REG, contents_string, file_is_filename, import_ack1);
    // Check that all regions were imported correctly and equal original regions
    ASSERT_EQ(import_ack1.regions_size(), num_regions);
    imported_regions = {import_ack1.regions().begin(), import_ack1.regions().end()};
    for (auto imported_region : imported_regions) {
        auto original_region_state = region_handler.GetRegion(imported_region.first - 2 * num_regions)->GetRegionState();
        auto imported_region_state = GetRegionState(original_region_state.reference_file_id, imported_region.second);
        EXPECT_TRUE(RegionsEqual(imported_region_state, original_region_state, CARTA::DS9_REG)) << "type " << original_region_state.type;
    }
}

TEST_F(RegionImportExportTest, TestDs9WorldExportImport) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set all region types in frame0
    carta::RegionHandler region_handler;
    int file_id(0);
    int num_regions = SetAllRegions(region_handler, file_id, frame0->CoordinateSystem());
    // All CARTA regions except ANNULUS (- 1) plus 2 rotbox and 2 circle (+ 4)
    ASSERT_EQ(num_regions, CARTA::RegionType_ARRAYSIZE - 1 + 4);

    // Export all regions in frame0 (reference image)
    std::map<int, CARTA::RegionStyle> region_style_map;
    for (int i = 0; i < num_regions; ++i) {
        int region_id = i + 1; // region 0 is cursor
        CARTA::RegionType region_type = region_handler.GetRegion(region_id)->GetRegionState().type;
        CARTA::RegionStyle style = GetRegionStyle(region_type);
        region_style_map[region_id] = style;
    }
    std::string filename; // do not export to file
    bool overwrite(false);
    CARTA::ExportRegionAck export_ack0;
    region_handler.ExportRegion(file_id, frame0, CARTA::DS9_REG, CARTA::WORLD, region_style_map, filename, overwrite, export_ack0);
    // Check that all regions were exported
    ASSERT_EQ(export_ack0.contents_size(), num_regions + 2); // header + globals, coord sys (textbox + text in same string)

    // Import all regions in frame0 (reference image)
    std::vector<std::string> export_contents = {export_ack0.contents().begin(), export_ack0.contents().end()};
    auto contents_string = ConcatContents(export_contents);
    bool file_is_filename(false);
    CARTA::ImportRegionAck import_ack0;
    region_handler.ImportRegion(file_id, frame0, CARTA::DS9_REG, contents_string, file_is_filename, import_ack0);
    // Check that all regions were imported correctly and equal original regions
    ASSERT_EQ(import_ack0.regions_size(), num_regions);
    std::map<int, CARTA::RegionInfo> imported_regions = {import_ack0.regions().begin(), import_ack0.regions().end()};
    for (auto imported_region : imported_regions) {
        auto imported_region_id = imported_region.first;
        auto imported_region_state = GetRegionState(file_id, imported_region.second);
        auto original_region_state = region_handler.GetRegion(imported_region_id - num_regions)->GetRegionState();
        ASSERT_TRUE(RegionsEqual(imported_region_state, original_region_state, CARTA::DS9_REG));
    }

    // Export all regions in frame1 (matched image)
    file_id = 1;
    CARTA::ExportRegionAck export_ack1;
    region_handler.ExportRegion(file_id, frame1, CARTA::DS9_REG, CARTA::WORLD, region_style_map, filename, overwrite, export_ack1);
    // Check that all regions were exported
    ASSERT_EQ(export_ack1.contents_size(), num_regions + 2); // header + globals, coord sys (textbox + text in same string)

    // Import all regions in frame1 (matched image)
    export_contents = {export_ack1.contents().begin(), export_ack1.contents().end()};
    contents_string = ConcatContents(export_contents);
    CARTA::ImportRegionAck import_ack1;
    region_handler.ImportRegion(file_id, frame1, CARTA::DS9_REG, contents_string, file_is_filename, import_ack1);
    // Check that all regions were imported
    ASSERT_EQ(import_ack1.regions_size(), num_regions);
}

TEST_F(RegionImportExportTest, CrtfBoxIsGivenByAnyTwoOppositeCorners) {
    // 1 arcsec pixels with the reference pixel (200, 200) at RA 0h, Dec 60 deg, where 1 arcsec of RA is half a pixel
    casacore::Matrix<casacore::Double> xform(2, 2, 0.0);
    xform.diagonal() = 1.0;
    double pixel(casacore::C::arcsec);
    casacore::DirectionCoordinate direction(casacore::MDirection::ICRS, casacore::Projection(casacore::Projection::TAN), 0.0,
        60.0 * casacore::C::degree, -pixel, pixel, xform, 200.0, 200.0);
    auto csys = std::make_shared<casacore::CoordinateSystem>();
    csys->addCoordinate(direction);

    struct Box {
        std::string corners;
        std::vector<float> points; // center x, center y, width, height
    };
    std::vector<Box> boxes = {{"[0.10deg, 59.99deg], [0.05deg, 60.01deg]", {65, 200, 90, 72}},
        {"[0.02deg, 59.99deg], [359.98deg, 60.01deg]", {200, 200, 72, 72}},
        {"[359.98deg, 60.01deg], [0.02deg, 59.99deg]", {200, 200, 72, 72}}, {"[100pix, 100pix], [120pix, 140pix]", {110, 120, 20, 40}},
        {"[120pix, 100pix], [100pix, 140pix]", {110, 120, 20, 40}}};

    for (auto& box : boxes) {
        carta::CrtfImporter importer(csys, 0, "#CRTFv0\nbox [" + box.corners + "] coord=ICRS", false);
        std::string error;
        auto regions = importer.GetRegions(error);
        ASSERT_EQ(regions.size(), 1) << box.corners << ": " << error;
        auto& points = regions[0].state.control_points;
        ASSERT_EQ(points.size(), 2) << box.corners;
        std::vector<float> found = {points[0].x(), points[0].y(), points[1].x(), points[1].y()};
        EXPECT_THAT(found, testing::Pointwise(testing::FloatNear(0.1), box.points)) << box.corners;
    }

    // Boxes with a corner outside the projection, or with corners 360 deg apart, are left out, but not silently
    for (std::string corners : {"[0deg, 60deg], [180deg, -60deg]", "[0deg, 59.99deg], [360deg, 60.01deg]"}) {
        carta::CrtfImporter importer(csys, 0, "#CRTFv0\nbox [" + corners + "] coord=ICRS", false);
        std::string error;
        EXPECT_TRUE(importer.GetRegions(error).empty()) << corners;
        EXPECT_NE(error.find("box import failed"), std::string::npos) << corners << ": " << error;
    }
}

TEST_F(RegionImportExportTest, ExportedTextStaysOnItsLine) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    std::string text = "x\"};circle(5,5,2)\nssh-ed25519 AAAA injected";

    for (auto file_type : {CARTA::CRTF, CARTA::DS9_REG}) {
        carta::RegionHandler region_handler;
        int file_id(0);
        int num_regions = SetAllRegions(region_handler, file_id, frame->CoordinateSystem());
        std::map<int, CARTA::RegionStyle> region_style_map;
        for (int region_id = 1; region_id <= num_regions; ++region_id) {
            auto style = GetRegionStyle(region_handler.GetRegion(region_id)->GetRegionState().type);
            style.set_name(text);
            if (style.has_annotation_style()) {
                style.mutable_annotation_style()->set_text_label0(text);
                style.mutable_annotation_style()->set_text_label1(text);
                style.mutable_annotation_style()->set_font(text);
            }
            region_style_map[region_id] = style;
        }
        std::string filename;
        CARTA::ExportRegionAck export_ack;
        region_handler.ExportRegion(file_id, frame, file_type, CARTA::PIXEL, region_style_map, filename, false, export_ack);
        ASSERT_TRUE(export_ack.success());

        auto contents = ConcatContents({export_ack.contents().begin(), export_ack.contents().end()});
        std::istringstream lines(contents);
        std::string line;
        while (std::getline(lines, line)) {
            EXPECT_NE(line.rfind("ssh-ed25519", 0), 0) << (file_type == CARTA::CRTF ? "CRTF" : "DS9") << " line: " << line;
        }

        CARTA::ImportRegionAck import_ack;
        region_handler.ImportRegion(file_id, frame, file_type, contents, false, import_ack);
        EXPECT_EQ(import_ack.regions_size(), num_regions) << (file_type == CARTA::CRTF ? "CRTF" : "DS9");
    }
}

TEST_F(RegionImportExportTest, Ds9CommentAfterRegion) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    auto import_region = [&](const std::string& line, CARTA::RegionInfo& region_info, CARTA::RegionStyle& region_style) {
        carta::RegionHandler region_handler;
        CARTA::ImportRegionAck import_ack;
        region_handler.ImportRegion(0, frame, CARTA::DS9_REG, "image\n" + line + "\n", false, import_ack);
        ASSERT_EQ(import_ack.regions_size(), 1) << line << ": " << import_ack.message();
        region_info = import_ack.regions().begin()->second;
        region_style = import_ack.region_styles().begin()->second;
    };

    // The comment does not change the region
    for (std::string region : {"point(5,5)", "circle(5,5,2)", "circle 5 5 2", "ellipse(5,5,3,2)", "ellipse(5,5,3,2,30)", "box(5,5,3,2)",
             "box(5,5,3,2,30)", "line(1,1,5,5)", "polygon(1,1,5,1,5,5)", "# vector(5,5,3,30)", "# circle(5,5,2)"}) {
        CARTA::RegionInfo expected_info, region_info;
        CARTA::RegionStyle expected_style, region_style;
        import_region(region, expected_info, expected_style);
        for (std::string comment : {" # comment", " # my source", " # 30", " # point", "# comment", " #"}) {
            import_region(region + comment, region_info, region_style);
            EXPECT_EQ(region_info.SerializeAsString(), expected_info.SerializeAsString()) << region << comment;
            EXPECT_EQ(region_style.SerializeAsString(), expected_style.SerializeAsString()) << region << comment;
        }

        // Properties are used, also after a comment
        for (std::string comment : {" # color=#FF0000 text={my source}", " # comment color=#FF0000 text={my source}"}) {
            import_region(region + comment, region_info, region_style);
            EXPECT_EQ(region_info.SerializeAsString(), expected_info.SerializeAsString()) << region << comment;
            EXPECT_EQ(region_style.color(), "#FF0000") << region << comment;
            EXPECT_EQ(region_style.name(), "my source") << region << comment;
        }
    }
}

TEST_F(RegionImportExportTest, Ds9BoxWithSexagesimalPosition) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;

    // The image has RA 0, Dec 30 at pixel (5, 5), and 10 arcsec pixels
    std::string contents = "icrs\nbox(00:00:00.0,+30:00:00.0,40\",20\",30)\n";
    CARTA::ImportRegionAck import_ack;
    region_handler.ImportRegion(0, frame, CARTA::DS9_REG, contents, false, import_ack);
    ASSERT_EQ(import_ack.regions_size(), 1);

    auto region_info = import_ack.regions().begin()->second;
    auto imported = GetRegionState(0, region_info);
    EXPECT_NEAR(imported.control_points[0].x(), 5.0, 1e-3);
    EXPECT_NEAR(imported.control_points[0].y(), 5.0, 1e-3);
    EXPECT_NEAR(imported.control_points[1].x(), 4.0, 1e-3);
    EXPECT_NEAR(imported.control_points[1].y(), 2.0, 1e-3);
    EXPECT_FLOAT_EQ(imported.rotation, 30.0);
}

TEST_F(RegionImportExportTest, IncompleteExportIsAnError) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits"), "0"));
    carta::RegionHandler region_handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::POINT, {5.0, 5.0}, 0.0, frame->CoordinateSystem()));
    std::map<int, CARTA::RegionStyle> region_style_map = {{region_id, GetRegionStyle(CARTA::POINT)}};

    auto folder = fs::temp_directory_path() / fmt::format("carta-region-export-{}", getpid());
    fs::create_directory(folder);
    std::string old_file = folder / "old", new_file = folder / "new";
    std::ofstream(old_file) << "old regions";
    fs::permissions(old_file, fs::perms(0640));
    auto read = [](const std::string& path) {
        std::ifstream file(path);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };

    for (auto file_type : {CARTA::CRTF, CARTA::DS9_REG}) {
        auto success = [&](std::string filename) {
            CARTA::ExportRegionAck export_ack;
            region_handler.ExportRegion(0, frame, file_type, CARTA::PIXEL, region_style_map, filename, true, export_ack);
            EXPECT_EQ(export_ack.message().empty(), export_ack.success());
            return export_ack.success();
        };

        // A file size limit stands in for a full disk
        rlimit old_limit;
        getrlimit(RLIMIT_FSIZE, &old_limit);
        rlimit small_limit = {16, old_limit.rlim_max};
        auto old_handler = std::signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &small_limit);
        bool old_exported = success(old_file), new_exported = success(new_file);
        setrlimit(RLIMIT_FSIZE, &old_limit);
        std::signal(SIGXFSZ, old_handler);

        EXPECT_FALSE(old_exported);
        EXPECT_FALSE(new_exported);
        EXPECT_EQ(read(old_file), "old regions");
        EXPECT_EQ(std::distance(fs::directory_iterator(folder), {}), 1); // no partial or temporary files
    }

    // A complete export replaces the contents, but keeps the permissions, also in a read-only folder
    fs::permissions(folder, fs::perms(0500));
    CARTA::ExportRegionAck export_ack;
    region_handler.ExportRegion(0, frame, CARTA::CRTF, CARTA::PIXEL, region_style_map, old_file, true, export_ack);
    fs::permissions(folder, fs::perms(0700));
    EXPECT_TRUE(export_ack.success());
    EXPECT_EQ(read(old_file).rfind("#CRTF", 0), 0);
    EXPECT_EQ(fs::status(old_file).permissions(), fs::perms(0640));
    fs::remove_all(folder);
}

TEST_F(RegionImportExportTest, Ds9CompositeKeepsAllShapes) {
    // DS9 writes || after every shape of a composite region except the last one
    auto pixel_ack = ImportContents(CARTA::DS9_REG,
        "image\n# composite(5,5,0) || composite=1\ncircle(5,5,2) || # color=red\nbox(5,5,4,2,0)|| # color=red\n"
        "point(3,3) || # point=circle\npolygon(2,2,4,2,3,4) ||\nellipse(5,5,3,2,0)\n");
    EXPECT_EQ(pixel_ack.regions_size(), 5);
    EXPECT_EQ(pixel_ack.message(), "");

    auto world_ack = ImportContents(
        CARTA::DS9_REG, "icrs\n# composite(0,30,0) || composite=1\ncircle(0,30,20\") || # color=red\nbox(0,30,40\",20\",0)\n");
    EXPECT_EQ(world_ack.regions_size(), 2);
    EXPECT_EQ(world_ack.message(), "");

    auto text_ack = ImportContents(CARTA::DS9_REG, "image\n# text(5,5) text={a || b}\n");
    ASSERT_EQ(text_ack.region_styles_size(), 1);
    EXPECT_EQ(text_ack.region_styles().begin()->second.annotation_style().text_label0(), "a || b");
}

TEST_F(RegionImportExportTest, Ds9ErrorShowsTheLine) {
    for (std::string line : {"circle(7,3) # color=red", "circle(4,abc,2)", " - box(5,5,4,2,0)", "blob(1,2)", "annulus(5,5,1,2)"}) {
        auto import_ack = ImportContents(CARTA::DS9_REG, "image\ncircle(5,5,2)\n" + line + "\n");
        EXPECT_EQ(import_ack.regions_size(), 1) << line;
        EXPECT_THAT(import_ack.message(), testing::HasSubstr(line));
    }
}

TEST_F(RegionImportExportTest, SecondGlobalLineAddsToTheFirst) {
    auto crtf_ack =
        ImportContents(CARTA::CRTF, "#CRTFv0\nglobal linewidth=3, color=red\nglobal color=yellow\ncircle [[5pix, 5pix], 2pix]\n");
    auto ds9_ack = ImportContents(CARTA::DS9_REG, "global width=3 color=red\nglobal color=yellow\nimage\ncircle(5,5,2)\n");
    for (auto& import_ack : {crtf_ack, ds9_ack}) {
        ASSERT_EQ(import_ack.region_styles_size(), 1) << import_ack.message();
        auto style = import_ack.region_styles().begin()->second;
        EXPECT_EQ(style.line_width(), 3);
        EXPECT_EQ(style.color(), "yellow");
    }
}

TEST_F(RegionImportExportTest, CrtfGlobalFontAndSymbol) {
    std::string global = "#CRTFv0\nglobal font=Courier, fontsize=14, fontstyle=bold, symsize=7, symthick=0\n";
    auto text_ack = ImportContents(CARTA::CRTF, global + "text [[5pix, 5pix], 'hello'], fontsize=20\n");
    ASSERT_EQ(text_ack.region_styles_size(), 1) << text_ack.message();
    auto text_style = text_ack.region_styles().begin()->second.annotation_style();
    EXPECT_EQ(text_style.font(), "Courier");
    EXPECT_EQ(text_style.font_style(), "bold");
    EXPECT_EQ(text_style.font_size(), 20); // the setting on the region's own line wins

    auto symbol_ack = ImportContents(CARTA::CRTF, global + "ann symbol [[5pix, 5pix], o]\n");
    ASSERT_EQ(symbol_ack.region_styles_size(), 1) << symbol_ack.message();
    auto symbol_style = symbol_ack.region_styles().begin()->second.annotation_style();
    EXPECT_EQ(symbol_style.point_width(), 7);
    EXPECT_EQ(symbol_style.point_shape(), CARTA::PointAnnotationShape::CIRCLE_LINED);
}

TEST_F(RegionImportExportTest, CrtfExcludedRegionsAreRefused) {
    for (std::string region :
        {"centerbox [[5pix, 5pix], [4pix, 2pix]]", "box [[2pix, 2pix], [6pix, 4pix]]", "circle [[5pix, 5pix], 2pix]"}) {
        auto normal_ack = ImportContents(CARTA::CRTF, "#CRTFv0\n" + region + "\n");
        auto included_ack = ImportContents(CARTA::CRTF, "#CRTFv0\n+" + region + "\n");
        ASSERT_EQ(normal_ack.regions_size(), 1) << region;
        ASSERT_EQ(included_ack.regions_size(), 1) << region << ": " << included_ack.message();
        EXPECT_TRUE(RegionsEqual(GetRegionState(0, normal_ack.mutable_regions()->begin()->second),
            GetRegionState(0, included_ack.mutable_regions()->begin()->second)))
            << region;

        auto excluded_ack = ImportContents(CARTA::CRTF, "#CRTFv0\n-" + region + "\n" + region + "\n");
        EXPECT_EQ(excluded_ack.regions_size(), 1) << region;
        EXPECT_THAT(excluded_ack.message(), testing::HasSubstr("not supported")) << region;
    }
}

TEST_F(RegionImportExportTest, TextKeepsLineWidthAndDashes) {
    // The exporters write the line style on the text line, not on the textbox line
    auto crtf_ack = ImportContents(
        CARTA::CRTF, "#CRTFv0\n# textbox [[5pix, 5pix], [4pix, 2pix]]\ntext [[5pix, 5pix], \"hello\"], linewidth=4, linestyle=:\n");
    ASSERT_EQ(crtf_ack.region_styles_size(), 1) << crtf_ack.message();
    auto crtf_style = crtf_ack.region_styles().begin()->second;
    EXPECT_EQ(crtf_style.line_width(), 4);
    EXPECT_THAT(crtf_style.dash_list(), testing::ElementsAre(1));

    std::string textbox = "image\n# textbox(5,5,4,2,0) width=3\n";
    auto ds9_ack = ImportContents(CARTA::DS9_REG, textbox + "# text(5,5) width=4 dash=1 dashlist=8 3 text={hello}\n");
    ASSERT_EQ(ds9_ack.region_styles_size(), 1) << ds9_ack.message();
    auto ds9_style = ds9_ack.region_styles().begin()->second;
    EXPECT_EQ(ds9_style.line_width(), 4);
    EXPECT_THAT(ds9_style.dash_list(), testing::ElementsAre(8, 3));

    // A text line that can't be read has no style to copy
    auto bad_ack = ImportContents(CARTA::DS9_REG, textbox + "# text(5,abc) width=4 text={hello}\n");
    ASSERT_EQ(bad_ack.region_styles_size(), 1) << bad_ack.message();
    EXPECT_EQ(bad_ack.region_styles().begin()->second.line_width(), 3);
}

TEST_F(RegionImportExportTest, LineWithManySpaces) {
    // Took minutes, or crashed on Linux
    std::string spaces(100000, ' ');
    auto start = std::chrono::steady_clock::now();
    auto import_ack = ImportContents(CARTA::DS9_REG, "image\ncircle(5,5,2)" + spaces + "# color" + spaces + "=" + spaces + "red\n");
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(10));
    ASSERT_EQ(import_ack.region_styles_size(), 1) << import_ack.message();
    EXPECT_EQ(import_ack.region_styles().begin()->second.color(), "red");
}

TEST_F(RegionImportExportTest, ExportReplacesLinkButNotItsTarget) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits"), "0"));
    carta::RegionHandler region_handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::POINT, {5.0, 5.0}, 0.0, frame->CoordinateSystem()));
    std::map<int, CARTA::RegionStyle> region_style_map = {{region_id, GetRegionStyle(CARTA::POINT)}};

    auto folder = fs::temp_directory_path() / fmt::format("carta-region-export-link-{}", getpid());
    auto target_folder = folder / "target";
    fs::create_directories(target_folder);
    auto target = target_folder / "notes.txt";
    std::ofstream(target) << "notes";
    // The new file must have the target's group, so use another one than new files get, if there is one
    std::vector<gid_t> groups(std::max(getgroups(0, nullptr), 0));
    groups.resize(std::max(getgroups(groups.size(), groups.data()), 0));
    auto group = [](const fs::path& path) {
        struct stat info;
        return stat(path.c_str(), &info) == 0 ? info.st_gid : gid_t(-1);
    };
    for (auto gid : groups) {
        if (gid != group(target) && chown(target.c_str(), -1, gid) == 0) {
            break;
        }
    }
    fs::permissions(target, fs::perms(0660));
    fs::create_symlink(target, folder / "symlink");
    fs::create_hard_link(target, folder / "hard_link");
    auto read = [](const fs::path& path) {
        std::ifstream file(path);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    auto success = [&](const std::string& name) {
        std::string filename = folder / name;
        CARTA::ExportRegionAck export_ack;
        region_handler.ExportRegion(0, frame, CARTA::CRTF, CARTA::PIXEL, region_style_map, filename, true, export_ack);
        return export_ack.success();
    };

    // A link that can't be replaced is an error, but root can always replace it
    if (geteuid() != 0) {
        fs::permissions(folder, fs::perms(0500));
        EXPECT_FALSE(success("symlink"));
        fs::permissions(folder, fs::perms(0700));
        EXPECT_TRUE(fs::is_symlink(folder / "symlink"));
        EXPECT_EQ(read(target), "notes");
    }

    for (auto name : {"symlink", "hard_link"}) {
        EXPECT_TRUE(success(name)) << name;
        EXPECT_FALSE(fs::is_symlink(folder / name)) << name;
        EXPECT_EQ(read(folder / name).rfind("#CRTF", 0), 0) << name;
        EXPECT_EQ(fs::status(folder / name).permissions(), fs::perms(0660)) << name;
        EXPECT_EQ(group(folder / name), group(target)) << name;
        EXPECT_EQ(read(target), "notes") << name;
    }
    EXPECT_EQ(std::distance(fs::directory_iterator(folder), {}), 3); // no temporary files
    fs::remove_all(folder);
}
