/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <functional>
#include <numeric>
#include <unordered_set>

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <H5Cpp.h>

#include "ImageData/FileLoader.h"
#include "src/Frame/Frame.h"

#include "CommonTestUtilities.h"

using namespace carta;

// Allows testing of protected methods in Frame without polluting the original class
class TestFrame : public Frame {
public:
    TestFrame(uint32_t session_id, std::shared_ptr<carta::FileLoader> loader, const std::string& hdu, int default_z = DEFAULT_Z)
        : Frame(session_id, loader, hdu, default_z) {}
    FRIEND_TEST(Hdf5ImageTest, ExampleFriendTest);
};

class Hdf5ImageTest : public ::testing::Test {
public:
    // Copies a test image to the generated folder and changes its main group. Returns the path of the copy.
    static fs::path ChangedImage(const std::string& image, const std::string& name, std::function<void(H5::Group&)> change) {
        auto path = TestRoot() / "data" / "generated" / name;
        fs::copy_file(Hdf5Images() / image, path, fs::copy_options::overwrite_existing);
        H5::H5File file(path, H5F_ACC_RDWR);
        auto group = file.openGroup("0");
        change(group);
        return path;
    }

    // Stores the values of a dataset as another number type
    static void ChangeType(H5::Group& group, const std::string& name, const H5::PredType& type) {
        auto data_set = group.openDataSet(name);
        auto data_space = data_set.getSpace();
        std::vector<double> values(data_space.getSimpleExtentNpoints());
        data_set.read(values.data(), H5::PredType::NATIVE_DOUBLE);
        group.unlink(name);
        group.createDataSet(name, type, data_space).write(values.data(), H5::PredType::NATIVE_DOUBLE);
    }

    // Compares the statistics and the histogram of each plane with the pixels in the file
    static void CheckPlaneStatistics(const std::string& path) {
        auto loader = carta::FileLoader::GetLoader(path);
        Frame frame(0, loader, "0");
        ASSERT_TRUE(frame.IsValid());
        Hdf5DataReader reader(path);
        hsize_t width = frame.Width();
        hsize_t height = frame.Height();

        CARTA::SetStatsRequirements_StatsConfig stats_config;
        stats_config.set_coordinate("z");
        for (auto type : {CARTA::StatsType::NumPixels, CARTA::StatsType::Sum, CARTA::StatsType::Min, CARTA::StatsType::Max}) {
            stats_config.add_stats_types(type);
        }
        frame.SetStatsRequirements(IMAGE_REGION_ID, {stats_config});

        for (hsize_t stokes = 0; stokes < frame.NumStokes(); ++stokes) {
            for (hsize_t z = 0; z < frame.Depth(); ++z) {
                SCOPED_TRACE("stokes " + std::to_string(stokes) + " channel " + std::to_string(z));
                std::string message;
                frame.SetImageChannels(z, stokes, message);

                hsize_t axis2 = frame.StokesAxis() == 2 ? stokes : z;
                hsize_t axis3 = frame.StokesAxis() == 2 ? z : stokes;
                double count(0), sum(0), min(INFINITY), max(-INFINITY);
                for (double value : reader.ReadRegion({0, 0, axis2, axis3}, {width, height, axis2 + 1, axis3 + 1})) {
                    if (std::isfinite(value)) {
                        ++count;
                        sum += value;
                        min = std::min(min, value);
                        max = std::max(max, value);
                    }
                }

                std::map<CARTA::StatsType, double> stats;
                auto stats_callback = [&](CARTA::RegionStatsData data) {
                    for (auto& value : data.statistics()) {
                        stats[value.stats_type()] = value.value();
                    }
                };
                ASSERT_TRUE(frame.FillRegionStatsData(stats_callback, IMAGE_REGION_ID, 0));
                EXPECT_EQ(stats[CARTA::StatsType::NumPixels], count);
                EXPECT_NEAR(stats[CARTA::StatsType::Sum], sum, 1e-3 * count);
                EXPECT_FLOAT_EQ(stats[CARTA::StatsType::Min], min);
                EXPECT_FLOAT_EQ(stats[CARTA::StatsType::Max], max);

                CARTA::Histogram histogram;
                auto histogram_callback = [&](CARTA::RegionHistogramData data) { histogram = data.histograms(); };
                ASSERT_TRUE(frame.FillRegionHistogramData(histogram_callback, IMAGE_REGION_ID, 0, true));
                EXPECT_EQ(std::accumulate(histogram.bins().begin(), histogram.bins().end(), 0.0), count);
                EXPECT_NEAR(histogram.mean(), sum / count, 1e-3);
                EXPECT_NEAR(histogram.first_bin_center() - histogram.bin_width() / 2, min, 1e-3);
            }
        }
    }
};

TEST_F(Hdf5ImageTest, BasicLoadingTest) {
    auto path = Hdf5Images() / "10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    EXPECT_NE(loader.get(), nullptr);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_NE(frame.get(), nullptr);
    EXPECT_TRUE(frame->IsValid());
}

TEST_F(Hdf5ImageTest, ExampleFriendTest) {
    auto path = Hdf5Images() / "10x10.hdf5";
    // TestFrame used instead of Frame if access to protected values is required
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<TestFrame> frame(new TestFrame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());
    EXPECT_TRUE(frame->_open_image_error.empty());
}

TEST_F(Hdf5ImageTest, CorrectShape2dImage) {
    auto path = Hdf5Images() / "10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 2);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(frame->Depth(), 1);
    EXPECT_EQ(frame->NumStokes(), 1);
}

TEST_F(Hdf5ImageTest, CorrectShape3dImage) {
    auto path = Hdf5Images() / "10x10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 3);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 10);
    EXPECT_EQ(frame->Depth(), 10);
    EXPECT_EQ(frame->NumStokes(), 1);
    EXPECT_EQ(frame->StokesAxis(), -1);
}

TEST_F(Hdf5ImageTest, CorrectShapeDegenerate3dImages) {
    auto path = Hdf5Images() / "10x10x10x1.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 10);
    EXPECT_EQ(shape[3], 1);
    EXPECT_EQ(frame->Depth(), 10);
    EXPECT_EQ(frame->NumStokes(), 1);
    EXPECT_EQ(frame->StokesAxis(), 3);

    // CASA-generated images often have spectral and Stokes axes swapped
    path = Hdf5Images() / "10x10x1x10.hdf5";
    loader = carta::FileLoader::GetLoader(path);
    frame.reset(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 1);
    EXPECT_EQ(shape[3], 10);
    EXPECT_EQ(frame->Depth(), 10);
    EXPECT_EQ(frame->NumStokes(), 1);
    EXPECT_EQ(frame->StokesAxis(), 2);
}

TEST_F(Hdf5ImageTest, CorrectShape4dImages) {
    auto path = Hdf5Images() / "10x10x5x2.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 5);
    EXPECT_EQ(shape[3], 2);
    EXPECT_EQ(frame->Depth(), 5);
    EXPECT_EQ(frame->NumStokes(), 2);
    EXPECT_EQ(frame->StokesAxis(), 3);

    // CASA-generated images often have spectral and Stokes axes swapped
    path = Hdf5Images() / "10x10x2x5.hdf5";
    loader = carta::FileLoader::GetLoader(path);
    frame.reset(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 2);
    EXPECT_EQ(shape[3], 5);
    EXPECT_EQ(frame->Depth(), 5);
    EXPECT_EQ(frame->NumStokes(), 2);
    EXPECT_EQ(frame->StokesAxis(), 2);
}

// Other programs than fits2idia store statistics in double precision, or counts in another type
TEST_F(Hdf5ImageTest, StatisticsOfOtherNumberTypes) {
    std::vector<std::pair<std::string, H5::PredType>> count_types = {{"int16", H5::PredType::NATIVE_INT16},
        {"uint64", H5::PredType::NATIVE_UINT64}, {"float", H5::PredType::NATIVE_FLOAT}, {"double", H5::PredType::NATIVE_DOUBLE}};

    // The statistics of the 2D image are single values
    for (std::string image : {"noise_iquv.hdf5", "noise_10px_10px.hdf5"}) {
        auto expected_loader = carta::FileLoader::GetLoader(Hdf5Images() / image);
        Frame expected_frame(0, expected_loader, "0");
        ASSERT_TRUE(expected_loader->GetImageStats(0, 0).full);

        for (auto& [type_name, count_type] : count_types) {
            SCOPED_TRACE(image + " " + type_name);
            auto path = ChangedImage(image, type_name + "_" + image, [&](H5::Group& group) {
                for (std::string stats : {"Statistics/XY/", "Statistics/XYZ/"}) {
                    if (stats == "Statistics/XYZ/" && expected_frame.Depth() == 1) {
                        continue;
                    }
                    for (auto name : {"MIN", "MAX", "SUM", "SUM_SQ"}) {
                        ChangeType(group, stats + name, H5::PredType::NATIVE_DOUBLE);
                    }
                    for (auto name : {"NAN_COUNT", "HISTOGRAM"}) {
                        ChangeType(group, stats + name, count_type);
                    }
                }
            });

            auto loader = carta::FileLoader::GetLoader(path);
            Frame frame(0, loader, "0");
            ASSERT_TRUE(frame.IsValid());
            std::vector<int> channels(frame.Depth());
            std::iota(channels.begin(), channels.end(), 0);
            if (frame.Depth() > 1) {
                channels.push_back(ALL_Z);
            }
            for (int stokes = 0; stokes < frame.NumStokes(); ++stokes) {
                for (int z : channels) {
                    auto& stats = loader->GetImageStats(stokes, z);
                    auto& expected = expected_loader->GetImageStats(stokes, z);
                    EXPECT_TRUE(stats.full);
                    for (auto& [type, value] : expected.basic_stats) {
                        EXPECT_THAT(stats.basic_stats[type], ::testing::NanSensitiveDoubleEq(value)) << CARTA::StatsType_Name(type);
                    }
                    EXPECT_EQ(stats.histogram_bins, expected.histogram_bins);
                }
            }
        }
    }
}

// The sum of squares needs double precision if the standard deviation is much smaller than the mean
TEST_F(Hdf5ImageTest, StatisticsKeepDoublePrecision) {
    auto path = ChangedImage("noise_10px_10px.hdf5", "double_precision.hdf5", [](H5::Group& group) {
        for (auto [name, value] : {std::pair("Statistics/XY/SUM", 1e5), {"Statistics/XY/SUM_SQ", 1e8 + 1}}) {
            ChangeType(group, name, H5::PredType::NATIVE_DOUBLE);
            group.openDataSet(name).write(&value, H5::PredType::NATIVE_DOUBLE);
        }
    });
    auto loader = carta::FileLoader::GetLoader(path);
    Frame frame(0, loader, "0");
    EXPECT_NEAR(loader->GetImageStats(0, 0).basic_stats[CARTA::StatsType::Sigma], 0.1, 0.001);
}

TEST_F(Hdf5ImageTest, StatisticsOfStokesBeforeFrequency) {
    CheckPlaneStatistics(Hdf5Images() / "10x10x2x5.hdf5");

    // With as many channels as Stokes the stored statistics have the right shape but the wrong order
    CheckPlaneStatistics(ChangedImage("1000x1000x2x2_nans.hdf5", "stokes_before_frequency.hdf5", [](H5::Group& group) {
        for (auto [name, value] : {std::pair("CTYPE1", "RA---SIN"), {"CTYPE2", "DEC--SIN"}, {"CTYPE3", "STOKES"}, {"CTYPE4", "FREQ"}}) {
            H5::StrType type(H5::PredType::C_S1, 9);
            group.createAttribute(name, type, H5::DataSpace()).write(type, std::string(value));
        }
    }));
}

TEST_F(Hdf5ImageTest, MissingStatistics) {
    for (std::string name : {"MIN", "MAX", "SUM", "SUM_SQ", "NAN_COUNT", "HISTOGRAM"}) {
        SCOPED_TRACE(name);
        auto path = ChangedImage("noise_iquv.hdf5", "missing_" + name + ".hdf5", [&](H5::Group& group) {
            group.unlink("Statistics/XY/" + name);
            group.unlink("Statistics/XYZ/" + name);
        });
        CheckPlaneStatistics(path);

        // The cube histogram is calculated if this isn't valid
        auto loader = carta::FileLoader::GetLoader(path);
        Frame frame(0, loader, "0");
        EXPECT_FALSE(loader->GetImageStats(0, ALL_Z).valid);
    }
}
