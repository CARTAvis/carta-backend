/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <carta-protobuf/enums.pb.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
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
    // Check that all regions were imported
    ASSERT_EQ(import_ack1.regions_size(), num_regions);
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

class Ds9ImportInvalidNumberTest : public ::testing::TestWithParam<std::tuple<std::string, std::string>> {};

TEST_P(Ds9ImportInvalidNumberTest, RejectsTheRegionAndImportsTheRest) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    auto [line, error] = GetParam();
    std::string contents = "image\n" + line + "\ncircle(5,5,2)\n";

    CARTA::ImportRegionAck import_ack;
    ASSERT_NO_THROW(region_handler.ImportRegion(0, frame, CARTA::DS9_REG, contents, false, import_ack));
    EXPECT_TRUE(import_ack.success());
    ASSERT_EQ(import_ack.regions_size(), 1);
    EXPECT_EQ(import_ack.regions().begin()->second.region_type(), CARTA::ELLIPSE); // a DS9 circle is imported as an ellipse
    EXPECT_NE(import_ack.message().find(error), std::string::npos) << import_ack.message();
    EXPECT_EQ(import_ack.message().find("syntax"), std::string::npos) << import_ack.message(); // one error for the number
}

INSTANTIATE_TEST_SUITE_P(RegionImportExportTest, Ds9ImportInvalidNumberTest,
    ::testing::Values(std::make_tuple("circle(5,5,1e999)", "out of range"), std::make_tuple("circle(5,5,1e-999)", "out of range"),
        std::make_tuple("circle(1e999,5,2)", "out of range"), std::make_tuple("ellipse(5,5,1e999,3)", "out of range"),
        std::make_tuple("box(5,5,1e999,3,0)", "out of range"), std::make_tuple("polygon(1,1,1e999,1,3,3)", "out of range"),
        std::make_tuple("circle(5,5,1e100)", "out of range"), std::make_tuple("point(1e39,5)", "out of range"),
        std::make_tuple("ellipse(5,5,3,2,1e100d)", "1e100d, out of range"), std::make_tuple("box(5,5,2,3,1e100)", "out of range"),
        std::make_tuple("circle(5,5,nan)", "not a finite value"), std::make_tuple("circle(inf,5,2)", "not a finite value"),
        std::make_tuple("box(5,5,2,3,inf)", "not a finite value"), std::make_tuple("# text(5,5) textangle=1e999 text={a}", "textangle"),
        std::make_tuple("# text(5,5) textangle=abc text={a}", "textangle"),
        std::make_tuple("# text(5,5) textangle=45abc text={a}", "textangle"),
        std::make_tuple("# text(5,5) textangle=inf text={a}", "textangle"),
        std::make_tuple("# text(5,5) textangle=nan text={a}", "textangle"),
        std::make_tuple("# text(5,5) textangle=1e100 text={a}", "textangle")));

class Ds9ImportTextAngleTest : public ::testing::TestWithParam<std::string> {};

TEST_P(Ds9ImportTextAngleTest, ReadsTheAngle) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    CARTA::ImportRegionAck import_ack;
    region_handler.ImportRegion(0, frame, CARTA::DS9_REG, "image\n# text(5,5) " + GetParam() + "\n", false, import_ack);
    ASSERT_EQ(import_ack.regions_size(), 1) << import_ack.message();
    EXPECT_FLOAT_EQ(import_ack.regions().begin()->second.rotation(), 45.0);
    EXPECT_TRUE(import_ack.message().empty()) << import_ack.message();
}

INSTANTIATE_TEST_SUITE_P(RegionImportExportTest, Ds9ImportTextAngleTest,
    ::testing::Values("textangle=45 text={a}", "textangle=+45 text={a}", "textangle= 45 text={a}", "textangle=4.5e1 text={a}",
        "text={a} textangle=45 background")); // a bare word after the angle was read as 45 before

TEST_F(RegionImportExportTest, Ds9FileWithOnlyAnInvalidNumber) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    CARTA::ImportRegionAck import_ack;
    ASSERT_NO_THROW(region_handler.ImportRegion(0, frame, CARTA::DS9_REG, "image\ncircle(10,10,1e999)\n", false, import_ack));
    EXPECT_FALSE(import_ack.success());
    EXPECT_EQ(import_ack.regions_size(), 0);
    EXPECT_NE(import_ack.message().find("out of range"), std::string::npos) << import_ack.message();
}

class Ds9ImportMalformedLineTest : public ::testing::TestWithParam<std::tuple<std::string, int, std::string>> {};

TEST_P(Ds9ImportMalformedLineTest, ImportsWithoutThrowing) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    auto [line, num_regions, error] = GetParam();
    std::string contents = "image\n" + line + "\ncircle(5,5,2)\n";

    CARTA::ImportRegionAck import_ack;
    ASSERT_NO_THROW(region_handler.ImportRegion(0, frame, CARTA::DS9_REG, contents, false, import_ack));
    EXPECT_TRUE(import_ack.success());
    EXPECT_EQ(import_ack.regions_size(), num_regions);
    if (error.empty()) {
        EXPECT_TRUE(import_ack.message().empty()) << import_ack.message();
    } else {
        EXPECT_NE(import_ack.message().find(error), std::string::npos) << import_ack.message();
    }
    for (const auto& [region_id, style] : import_ack.region_styles()) {
        EXPECT_EQ(style.color(), "#2EE6D6"); // an empty color uses the default
        EXPECT_TRUE(style.name().empty());   // an empty text sets no name
    }
}

INSTANTIATE_TEST_SUITE_P(EmptyPropertyOrNoParameters, Ds9ImportMalformedLineTest,
    ::testing::Values(std::make_tuple("circle(5,5,2) text=", 2, ""), std::make_tuple("circle(5,5,2) color=", 2, ""),
        std::make_tuple("global color=", 1, ""), std::make_tuple("circle(5,5,2) =", 2, ""),
        std::make_tuple("circle(5,5,2) text =", 1, "circle syntax error"), std::make_tuple("circle", 1, "circle syntax error"),
        std::make_tuple("ellipse", 1, "ellipse syntax error")));

TEST_F(RegionImportExportTest, Ds9TextboxKeepsStyleWhenTextIsRejected) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    std::string contents = "image\n# textbox(5,5,4,2,0) color=red\n# text(5,5) textangle=abc text={a} color=blue\n";

    CARTA::ImportRegionAck import_ack;
    region_handler.ImportRegion(0, frame, CARTA::DS9_REG, contents, false, import_ack);
    EXPECT_TRUE(import_ack.success());
    ASSERT_EQ(import_ack.region_styles_size(), 1);
    EXPECT_EQ(import_ack.region_styles().begin()->second.color(), "red");
    EXPECT_NE(import_ack.message().find("textangle"), std::string::npos) << import_ack.message();
}

class Ds9ImportTextboxTest : public ::testing::TestWithParam<std::tuple<std::string, std::vector<std::string>>> {};

TEST_P(Ds9ImportTextboxTest, PairsTextboxWithItsTextOnly) {
    // A textbox takes the style of the text line after it, at the same center. Any other line, or a rejected textbox, keeps its own
    // regions.
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    auto [lines, colors] = GetParam();
    CARTA::ImportRegionAck import_ack;
    ASSERT_NO_THROW(region_handler.ImportRegion(0, frame, CARTA::DS9_REG, "image\n" + lines + "\n", false, import_ack));
    EXPECT_EQ(import_ack.success(), !colors.empty());
    std::vector<std::string> imported;
    for (int region_id = 1; region_id <= import_ack.region_styles_size(); ++region_id) {
        ASSERT_EQ(import_ack.region_styles().count(region_id), 1);
        const auto& style = import_ack.region_styles().at(region_id);
        imported.push_back(
            style.color() + (style.annotation_style().text_label0().empty() ? "" : ":" + style.annotation_style().text_label0()));
    }
    EXPECT_EQ(imported, colors) << import_ack.message();
}

INSTANTIATE_TEST_SUITE_P(RegionImportExportTest, Ds9ImportTextboxTest,
    ::testing::Values(
        std::make_tuple("# textbox(5,5,4,2,0) color=red\n# text(5,5) text={a} color=blue", std::vector<std::string>{"blue:a"}),
        std::make_tuple("# textbox(5,5,1e999,2,0) color=red\ncircle(5,5,2) color=blue", std::vector<std::string>{"blue"}),
        std::make_tuple("# textbox(5,5,4,2,0) color=red\ncircle(5,5,2) color=blue", std::vector<std::string>{"red", "blue"}),
        std::make_tuple("# textbox(5,5,1e999,2,0) color=red\n# text(5,5) text={a} color=blue", std::vector<std::string>{}),
        std::make_tuple("circle(5,5,2) color=blue\n# textbox(5,5,4,2,0) color=red", std::vector<std::string>{"blue", "red"}),
        std::make_tuple("# textbox(5,5,4,2,0) color=red\nglobal color=green\nimage\n-circle(5,5,2)\n# text(5,5) text={a} color=blue",
            std::vector<std::string>{"blue:a"}),
        std::make_tuple("# textbox(5,5,4,2,0) color=red\n# textbox(6,6,4,2,0) color=green\n# text(6,6) text={b} color=blue",
            std::vector<std::string>{"red", "blue:b"}),
        std::make_tuple("# textbox(5,5,4,2,0) color=red\n# text(5,5) text={a} color=blue\n# text(6,6) text={b} color=green",
            std::vector<std::string>{"blue:a", "green:b"}),
        std::make_tuple("# textbox(5,5,4,2,0) color=red\n# text(5.0,5.00) text={a} color=blue", std::vector<std::string>{"blue:a"}),
        std::make_tuple("# textbox(5i,5i,4,2,0) color=red\n# text(5.0i,5.0i) text={a} color=blue", std::vector<std::string>{"blue:a"}),
        std::make_tuple("# textbox(5d,5d,4,2,0) color=red\n# text(5.00d,5.00d) text={a} color=blue", std::vector<std::string>{"blue:a"}),
        std::make_tuple(
            "# textbox(0:0:5,0:0:5,4,2,0) color=red\n# text(0:0:5.0,0:0:5.0) text={a} color=blue", std::vector<std::string>{"blue:a"}),
        std::make_tuple("# textbox(5i,5i,4,2,0) color=red\n# text(8i,8i) text={b} color=blue", std::vector<std::string>{"red", "blue:b"}),
        std::make_tuple("# textbox(5i,5i,4,2,0) color=red\n# text(5d,5d) text={b} color=blue", std::vector<std::string>{"red", "blue:b"}),
        std::make_tuple("# textbox(5,5,4,2,0) color=red\n# text(8,8) text={b} color=blue", std::vector<std::string>{"red", "blue:b"}),
        std::make_tuple("# textbox(5,5,1e999,2,0) color=red\n# text(8,8) text={b} color=blue\ncircle(3,3,1) color=green",
            std::vector<std::string>{"blue:b", "green"})));

TEST_F(RegionImportExportTest, Ds9TextboxStyleSurvivesExportAndImport) {
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits");
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    for (auto coord_type : {CARTA::PIXEL, CARTA::WORLD}) {
        carta::RegionHandler region_handler;
        int file_id(0), region_id(-1);
        carta::RegionState state(file_id, CARTA::ANNTEXT, {Message::Point(5, 5), Message::Point(4, 2)}, 30.0);
        ASSERT_TRUE(region_handler.SetRegion(region_id, state, frame->CoordinateSystem()));
        auto style = GetRegionStyle(CARTA::ANNTEXT);
        style.set_color("#FF0000");
        style.mutable_annotation_style()->set_text_label0("hello");
        std::map<int, CARTA::RegionStyle> region_style_map{{region_id, style}};

        std::string filename;
        CARTA::ExportRegionAck export_ack;
        region_handler.ExportRegion(file_id, frame, CARTA::DS9_REG, coord_type, region_style_map, filename, false, export_ack);
        ASSERT_TRUE(export_ack.success());
        auto contents = ConcatContents({export_ack.contents().begin(), export_ack.contents().end()});

        CARTA::ImportRegionAck import_ack;
        region_handler.ImportRegion(file_id, frame, CARTA::DS9_REG, contents, false, import_ack);
        ASSERT_EQ(import_ack.regions_size(), 1) << contents << import_ack.message();
        const auto& imported = import_ack.region_styles().begin()->second;
        EXPECT_EQ(imported.color(), "#FF0000") << contents;
        EXPECT_EQ(imported.annotation_style().text_label0(), "hello") << contents;
        EXPECT_EQ(imported.annotation_style().font(), "Helvetica") << contents;
        EXPECT_EQ(imported.annotation_style().font_size(), 20) << contents;
        EXPECT_NEAR(import_ack.regions().begin()->second.rotation(), 30.0, 1e-3) << contents;
    }
}
