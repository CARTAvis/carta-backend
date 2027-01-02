/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionAnalysis/LineBoxRegions.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

class RegionSpatialProfileTest : public ::testing::Test {
public:
    static CARTA::SetSpatialRequirements_SpatialConfig SpatialConfig(
        std::string coordinate, int32_t start = 0, int32_t end = 0, int32_t mip = 0, int32_t width = 0) {
        CARTA::SetSpatialRequirements_SpatialConfig spatial_config;
        spatial_config.set_coordinate(coordinate);
        spatial_config.set_start(start);
        spatial_config.set_end(end);
        spatial_config.set_mip(mip);
        spatial_config.set_width(width);
        return spatial_config;
    }

    static bool SetRegion(carta::RegionHandler& region_handler, int file_id, int& region_id, const std::vector<float>& points,
        std::shared_ptr<casacore::CoordinateSystem> csys, bool is_annotation) {
        std::vector<CARTA::Point> control_points;
        for (auto i = 0; i < points.size(); i += 2) {
            control_points.push_back(Message::Point(points[i], points[i + 1]));
        }

        // Define RegionState for line region and set region (region_id updated)
        auto npoints(control_points.size());
        CARTA::RegionType region_type;
        if (npoints == 1) {
            if (is_annotation) {
                region_type = CARTA::RegionType::ANNPOINT;
            } else {
                region_type = CARTA::RegionType::POINT;
            }
        } else {
            region_type = CARTA::RegionType::LINE;
            if (is_annotation) {
                if (npoints > 2) {
                    region_type = CARTA::RegionType::ANNPOLYLINE;
                } else {
                    region_type = CARTA::RegionType::ANNLINE;
                }
            } else {
                if (npoints > 2) {
                    region_type = CARTA::RegionType::POLYLINE;
                } else {
                    region_type = CARTA::RegionType::LINE;
                }
            }
        }
        RegionState region_state(file_id, region_type, control_points, 0.0);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static bool SetRectangleRegion(carta::RegionHandler& region_handler, int file_id, int& region_id, const std::vector<float>& points,
        std::shared_ptr<casacore::CoordinateSystem> csys) {
        std::vector<CARTA::Point> control_points;
        for (auto i = 0; i < points.size(); i += 2) {
            control_points.push_back(Message::Point(points[i], points[i + 1]));
        }
        CARTA::RegionType region_type(CARTA::RECTANGLE);
        RegionState region_state(file_id, region_type, control_points, 0.0);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static bool RegionSpatialProfile(const std::string& image_path, const std::vector<float>& endpoints,
        const std::vector<CARTA::SetSpatialRequirements_SpatialConfig>& spatial_reqs, CARTA::SpatialProfileData& spatial_profile_message,
        bool is_annotation = false, std::string* error = nullptr) {
        auto loader = carta::FileLoader::GetLoader(image_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
        carta::RegionHandler region_handler;

        // Set line region
        int file_id(0), region_id(-1);
        auto csys = frame->CoordinateSystem();

        if (!SetRegion(region_handler, file_id, region_id, endpoints, csys, is_annotation)) {
            return false;
        }

        // Set spatial requirements
        if (!region_handler.SetSpatialRequirements(region_id, file_id, frame, spatial_reqs)) {
            return false;
        }

        // Get spatial profiles
        return region_handler.FillSpatialProfileData(
            [&](CARTA::SpatialProfileData profile_message) { spatial_profile_message = profile_message; }, file_id, region_id,
            [&](const std::string& message) {
                if (error) {
                    *error = message;
                }
            });
    }

    static std::vector<float> ProfileValues(CARTA::SpatialProfile& profile) {
        std::string buffer = profile.raw_values_fp32();
        std::vector<float> values(buffer.size() / sizeof(float));
        memcpy(values.data(), buffer.data(), buffer.size());
        return values;
    }

    void SetUp() {
        setenv("HDF5_USE_FILE_LOCKING", "FALSE", 0);
    }

    static void TestAveragingWidthRange(int width, bool expected_width_range) {
        auto image_path = FitsImages() / "noise_3d.fits";
        std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
        int start(0), end(0), mip(0);
        std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
            RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};
        CARTA::SpatialProfileData spatial_profile_message;

        if (expected_width_range) {
            ASSERT_TRUE(RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message));
            ASSERT_EQ(spatial_profile_message.profiles_size(), 1);
        } else {
            ASSERT_FALSE(RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message));
            ASSERT_EQ(spatial_profile_message.profiles_size(), 0);
        }
    }
};

TEST_F(RegionSpatialProfileTest, TestSpatialRequirements) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set line region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    auto csys = frame->CoordinateSystem();
    bool is_annotation(false);
    bool ok = SetRegion(region_handler, file_id, region_id, endpoints, csys, is_annotation);
    ASSERT_TRUE(ok);

    // Set spatial requirements
    int start(0), end(0), mip(0), width(3);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};
    ok = region_handler.SetSpatialRequirements(region_id, file_id, frame, spatial_reqs);
    ASSERT_TRUE(ok);

    // Set rectangle region
    region_id = -1;
    endpoints = {5.0, 5.0, 3.0, 2.0};
    ok = SetRectangleRegion(region_handler, file_id, region_id, endpoints, csys);
    ASSERT_TRUE(ok);

    // Set spatial requirements for invalid region type
    ok = region_handler.SetSpatialRequirements(region_id, file_id, frame, spatial_reqs);
    ASSERT_FALSE(ok);
}

TEST_F(RegionSpatialProfileTest, FitsLineProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    int start(0), end(0), mip(0), width(3);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);

    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);
}

TEST_F(RegionSpatialProfileTest, Hdf5LineProfile) {
    auto image_path = Hdf5Images() / "noise_10px_10px.hdf5";
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    int start(0), end(0), mip(0), width(3);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);

    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);
}

TEST_F(RegionSpatialProfileTest, FitsHorizontalCutProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {9.0, 5.0, 1.0, 5.0}; // Set line region at y=5
    int start(0), end(0), mip(0), width(1);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);

    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);

    // Profile data
    auto profile = spatial_profile_message.profiles(0);
    std::vector<float> profile_data = ProfileValues(profile);
    EXPECT_EQ(profile_data.size(), 9);

    // Read image data slice for first channel
    // Each point of a horizontal line with width=1 is the mean of 3 pixels along the line
    FitsDataReader reader(image_path);
    auto means = MeansOfThree(reader.ReadRegion({0, 5, 0}, {10, 6, 1}));
    CmpVectors<float>(profile_data, {means.begin() + 1, means.end()}, 1e-5);
}

TEST_F(RegionSpatialProfileTest, FitsVerticalCutProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {5.0, 9.0, 5.0, 1.0}; // Set line region at x=5
    int start(0), end(0), mip(0), width(1);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("y", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);

    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);

    // Profile data
    auto profile = spatial_profile_message.profiles(0);
    std::vector<float> profile_data = ProfileValues(profile);
    EXPECT_EQ(profile_data.size(), 9);

    // Read image data slice for first channel
    // Each point of a vertical line with width=1 is the mean of 3 pixels along the line
    FitsDataReader reader(image_path);
    auto means = MeansOfThree(reader.ReadRegion({5, 0, 0}, {6, 10, 1}));
    CmpVectors<float>(profile_data, {means.begin() + 1, means.end()}, 1e-5);
}

TEST_F(RegionSpatialProfileTest, WidthAveragesAcrossLine) {
    // Line and polyline at y=5
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {SpatialConfig("x", 0, 0, 0, 3)};
    FitsDataReader reader(image_path);
    auto rows = reader.ReadRegion({0, 4, 0}, {10, 7, 1});
    std::vector<float> row_means;
    for (size_t i = 0; i < 10; ++i) {
        row_means.push_back((rows[i] + rows[i + 10] + rows[i + 20]) / 3.0f);
    }
    auto means = MeansOfThree(row_means);
    std::vector<float> expected(means.begin() + 1, means.end());

    for (const std::vector<float>& points : {std::vector<float>{9.0, 5.0, 1.0, 5.0}, std::vector<float>{1.0, 5.0, 5.0, 5.0, 9.0, 5.0}}) {
        CARTA::SpatialProfileData spatial_profile_message;
        ASSERT_TRUE(RegionSpatialProfile(image_path, points, spatial_reqs, spatial_profile_message));
        auto profile = spatial_profile_message.profiles(0);
        CmpVectors<float>(ProfileValues(profile), expected, 1e-5);
    }
}

TEST_F(RegionSpatialProfileTest, DiagonalLineWithWidthOneUsesOnlyPixelsOnLine) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {SpatialConfig("x", 0, 0, 0, 1)};
    CARTA::SpatialProfileData spatial_profile_message;
    ASSERT_TRUE(RegionSpatialProfile(image_path, {0.0, 0.0, 8.0, 8.0}, spatial_reqs, spatial_profile_message));

    // The box at the center of the line is 3 pixels long: (3, 3), (4, 4) and (5, 5)
    auto profile = spatial_profile_message.profiles(0);
    auto values = ProfileValues(profile);
    FitsDataReader reader(image_path);
    auto image = reader.ReadRegion({0, 0, 0}, {10, 10, 1});
    EXPECT_NEAR(values[values.size() / 2], (image[33] + image[44] + image[55]) / 3.0f, 1e-5);
}

TEST_F(RegionSpatialProfileTest, LineFarOutsideImageIsRefused) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {SpatialConfig("x", 0, 0, 0, 1)};

    for (const std::vector<float>& points : {std::vector<float>{0.0, 0.0, 1e18, 0.0}, std::vector<float>{0.0, 0.0, 5.0, 0.0, 1e18, 0.0}}) {
        CARTA::SpatialProfileData spatial_profile_message;
        std::string error;
        EXPECT_FALSE(RegionSpatialProfile(image_path, points, spatial_reqs, spatial_profile_message, false, &error));
        EXPECT_NE(error.find("Line is too long"), std::string::npos);
    }
}

TEST_F(RegionSpatialProfileTest, LineWithTooManyAngularIncrementsIsRefused) {
    // Boxes are spaced by the increment of the y-axis, which is tiny here, so a line of 50 pixels has 5e10 of them
    casacore::Matrix<casacore::Double> xform(2, 2, 0.0);
    xform.diagonal() = 1.0;
    auto csys = std::make_shared<casacore::CoordinateSystem>();
    csys->addCoordinate(casacore::DirectionCoordinate(casacore::MDirection::J2000, casacore::Projection::SIN, casacore::Quantity(0, "deg"),
        casacore::Quantity(0, "deg"), casacore::Quantity(1, "deg"), casacore::Quantity(1e-9, "deg"), xform, 0.0, 0.0));

    for (const auto& type : {CARTA::RegionType::LINE, CARTA::RegionType::POLYLINE}) {
        std::vector<CARTA::Point> points = {Message::Point(0, 0), Message::Point(50, 0)};
        if (type == CARTA::RegionType::POLYLINE) {
            points.push_back(Message::Point(50, 1));
        }
        casacore::Quantity increment;
        std::vector<RegionState> boxes;
        std::string message;
        EXPECT_FALSE(LineBoxRegions().GetLineBoxRegions(RegionState(0, type, points, 0.0), csys, 1, increment, boxes, message));
        EXPECT_NE(message.find("Line is too long"), std::string::npos);
    }
}

TEST_F(RegionSpatialProfileTest, LinePartlyOffSky) {
    // All-sky map with pixels of 1 degree. There is no sky above y = 189.5.
    casacore::Matrix<casacore::Double> xform(2, 2, 0.0);
    xform.diagonal() = 1.0;
    auto csys = std::make_shared<casacore::CoordinateSystem>();
    csys->addCoordinate(casacore::DirectionCoordinate(casacore::MDirection::J2000, casacore::Projection::CAR, casacore::Quantity(0, "deg"),
        casacore::Quantity(0, "deg"), casacore::Quantity(-1, "deg"), casacore::Quantity(1, "deg"), xform, 179.5, 99.5));

    auto get_boxes = [&](const std::vector<CARTA::Point>& points, casacore::Quantity& increment, std::string& message) {
        std::vector<RegionState> boxes;
        auto type = points.size() == 2 ? CARTA::RegionType::LINE : CARTA::RegionType::POLYLINE;
        bool ok = LineBoxRegions().GetLineBoxRegions(RegionState(0, type, points, 0.0), csys, 1, increment, boxes, message);
        return ok ? boxes.size() : 0;
    };

    auto inside = Message::Point(180, 100), inside2 = Message::Point(180, 120);
    auto beyond = Message::Point(180, 195), beyond2 = Message::Point(185, 195);

    for (const auto& [points, num_boxes] :
        std::vector<std::pair<std::vector<CARTA::Point>, int>>{{{inside2, beyond}, 75}, {{beyond, inside2}, 75},
            {{beyond, inside2, inside}, 96}, {{inside, inside2, beyond, beyond2}, 101}, {{beyond2, beyond, inside2}, 81}}) {
        casacore::Quantity increment;
        std::string message;
        EXPECT_EQ(get_boxes(points, increment, message), num_boxes) << message;
        EXPECT_NEAR(increment.getValue("deg"), 1.0, 1e-6);
    }

    for (const auto& points : std::vector<std::vector<CARTA::Point>>{{beyond, beyond2}, {beyond, beyond2, beyond}}) {
        casacore::Quantity increment;
        std::string message;
        EXPECT_EQ(get_boxes(points, increment, message), 0);
        EXPECT_NE(message.find("do not have valid world coordinates"), std::string::npos);
    }
}

TEST_F(RegionSpatialProfileTest, FitsPolylineProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {1.0, 1.0, 9.0, 1.0, 9.0, 5.0};
    int start(0), end(0), mip(0), width(1);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);
    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);

    // Profile data
    auto profile = spatial_profile_message.profiles(0);
    std::vector<float> profile_data = ProfileValues(profile);
    EXPECT_EQ(profile_data.size(), 13);

    // Read image data slice for first channel
    FitsDataReader reader(image_path);
    auto line0_means = MeansOfThree(reader.ReadRegion({0, 1, 0}, {10, 2, 1}));
    auto line1_means = MeansOfThree(reader.ReadRegion({9, 0, 0}, {10, 10, 1}));
    std::vector<float> expected(line0_means.begin() + 1, line0_means.end());
    // Trim line 1: [9, 1] already covered by line 0
    expected.insert(expected.end(), line1_means.begin() + 2, line1_means.begin() + 6);

    // Each point of a polyline with width=1 is the mean of 3 pixels along its segment
    CmpVectors<float>(profile_data, expected, 1e-5);
}

TEST_F(RegionSpatialProfileTest, AveragingWidthRange) {
    TestAveragingWidthRange(0, false);
    TestAveragingWidthRange(1, true);
    TestAveragingWidthRange(20, true);
    TestAveragingWidthRange(21, false);
}

TEST_F(RegionSpatialProfileTest, FitsAnnotationLineProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    int start(0), end(0), mip(0), width(3);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool is_annotation(true);
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message, is_annotation);
    ASSERT_FALSE(ok);
}

TEST_F(RegionSpatialProfileTest, FitsPointProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {0.0, 0.0};
    int start(0), end(0), mip(0), width(1);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width),
        RegionSpatialProfileTest::SpatialConfig("y", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);

    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 2);

    // Profile data for 10 x 10 image frame
    auto profile = spatial_profile_message.profiles(0);
    std::vector<float> profile_data = ProfileValues(profile);
    EXPECT_EQ(profile_data.size(), 10);

    // Read image data slice for first channel
    // Profile data of point is same as slice
    FitsDataReader reader(image_path);
    auto image_data = reader.ReadRegion({0, 0, 0}, {10, 1, 1});
    CmpVectors<float>(profile_data, image_data);
}

TEST_F(RegionSpatialProfileTest, Hdf5PointProfile) {
    auto image_path = Hdf5Images() / "noise_10px_10px.hdf5";
    std::vector<float> points = {0.0, 0.0};
    int start(0), end(0), mip(0), width(1);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, points, spatial_reqs, spatial_profile_message);

    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);

    // Profile data for 10 x 10 image frame
    auto profile = spatial_profile_message.profiles(0);
    std::vector<float> profile_data = ProfileValues(profile);
    EXPECT_EQ(profile_data.size(), 10);

    // Read image data slice for first channel
    // Profile data of point is same as slice
    Hdf5DataReader reader(image_path);
    auto image_data = reader.ReadRegion({0, 0, 0}, {10, 1, 1});
    CmpVectors<float>(profile_data, image_data);
}

TEST_F(RegionSpatialProfileTest, FitsPointProfileOutsideImage) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {-2.0, -2.0};
    int start(0), end(0), mip(0), width(1);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool ok = RegionSpatialProfile(image_path, endpoints, spatial_reqs, spatial_profile_message);

    ASSERT_FALSE(ok);
}

TEST_F(RegionSpatialProfileTest, FitsAnnotationPointProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> point = {0.0, 0.0};
    int start(0), end(0), mip(0), width(3);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};

    CARTA::SpatialProfileData spatial_profile_message;
    bool is_annotation(true);
    bool ok = RegionSpatialProfile(image_path, point, spatial_reqs, spatial_profile_message, is_annotation);

    ASSERT_FALSE(ok);
}

TEST_F(RegionSpatialProfileTest, FitsMovePointProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set point region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0};
    auto csys = frame->CoordinateSystem();
    bool is_annotation(false);
    bool ok = SetRegion(region_handler, file_id, region_id, endpoints, csys, is_annotation);
    ASSERT_TRUE(ok);

    // Set spatial requirements
    int start(0), end(0), mip(0), width(3);
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> spatial_reqs = {
        RegionSpatialProfileTest::SpatialConfig("x", start, end, mip, width)};
    ok = region_handler.SetSpatialRequirements(region_id, file_id, frame, spatial_reqs);
    ASSERT_TRUE(ok);

    // Get spatial profile
    CARTA::SpatialProfileData spatial_profile_message;
    ok = region_handler.FillSpatialProfileData(
        [&](CARTA::SpatialProfileData profile_message) { spatial_profile_message = profile_message; }, file_id, region_id);
    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);

    // Move point
    endpoints = {9.0, 9.0};
    ok = SetRegion(region_handler, file_id, region_id, endpoints, csys, is_annotation);
    ASSERT_TRUE(ok);

    // Get spatial profile
    ok = region_handler.FillSpatialProfileData(
        [&](CARTA::SpatialProfileData profile_message) { spatial_profile_message = profile_message; }, file_id, region_id);
    ASSERT_TRUE(ok);
    ASSERT_EQ(spatial_profile_message.profiles_size(), 1);
}
