/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <H5Cpp.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Util/Message.h"
#include "src/Frame/Frame.h"

using namespace carta;

using ::testing::FloatNear;
using ::testing::Pointwise;

class CursorSpatialProfileTest : public ::testing::Test {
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

    static std::tuple<CARTA::SpatialProfile, CARTA::SpatialProfile> GetProfiles(CARTA::SpatialProfileData& data) {
        if (data.profiles(0).coordinate().back() == 'x') {
            return {data.profiles(0), data.profiles(1)};
        } else {
            return {data.profiles(1), data.profiles(0)};
        }
    }

    static std::vector<float> ProfileValues(CARTA::SpatialProfile& profile) {
        std::string buffer = profile.raw_values_fp32();
        std::vector<float> values(buffer.size() / sizeof(float));
        memcpy(values.data(), buffer.data(), buffer.size());
        return values;
    }

    static std::vector<float> Decimated(std::vector<float> full_resolution, int mip) {
        // Decimate profile in 1D
        size_t num_decimated_pairs = std::ceil((float)full_resolution.size() / (mip * 2));
        std::vector<float> result(num_decimated_pairs * 2);
        for (size_t i = 0; i < num_decimated_pairs; i++) {
            std::vector<float> segment(
                full_resolution.begin() + i * mip * 2, std::min(full_resolution.begin() + (i + 1) * mip * 2, full_resolution.end()));
            // Remove NaN elements
            segment.erase(
                std::remove_if(segment.begin(), segment.end(), [](const auto& value) { return std::isnan(value); }), segment.end());

            if (!segment.empty()) {
                // First occurrence of smallest element
                auto minpos = std::min_element(segment.begin(), segment.end());
                // Last occurrence of largest element (because the real code uses min_max_element)
                auto maxpos = (std::max_element(segment.rbegin(), segment.rend()) + 1).base();
                result[i * 2] = (minpos < maxpos) ? *minpos : *maxpos;
                result[i * 2 + 1] = (minpos < maxpos) ? *maxpos : *minpos;
            } else {
                result[i * 2] = result[i * 2 + 1] = std::numeric_limits<float>::quiet_NaN();
            }
        }
        return result;
    }

    static std::vector<float> Downsampled(std::vector<std::vector<float>> profiles) {
        // Downsample profile in 2D; autodetect mip from number of adjacent profiles provided
        int mip = profiles.size();
        size_t width = profiles[0].size();
        size_t num_downsampled = std::ceil((float)width / mip);
        std::vector<float> result(num_downsampled, 0);
        std::vector<float> count(num_downsampled, 0);

        for (size_t b = 0; b < num_downsampled; b++) {
            for (size_t i = b * mip; i < std::min((b + 1) * mip, width); i++) {
                for (size_t j = 0; j < mip; j++) {
                    if (!std::isnan(profiles[j][i])) {
                        result[b] += profiles[j][i];
                        count[b]++;
                    }
                }
            }
            if (count[b] > 0) {
                result[b] /= count[b];
            } else {
                result[b] = std::numeric_limits<float>::quiet_NaN();
            }
        }

        return result;
    }

    static std::vector<float> Segment(std::vector<float> profile, size_t start, size_t end) {
        std::vector<float> result;
        std::copy(profile.begin() + start, profile.begin() + end, std::back_inserter(result));
        return result;
    }

    void SetUp() {
        setenv("HDF5_USE_FILE_LOCKING", "FALSE", 0);
    }
};

TEST_F(CursorSpatialProfileTest, SmallFitsProfile) {
    auto path = FitsImages() / "10x10_nans.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    FitsDataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x"), CursorSpatialProfileTest::SpatialConfig("y")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(5, 5);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), 5);
        EXPECT_EQ(data.y(), 5);
        EXPECT_EQ(data.channel(), 0);
        EXPECT_EQ(data.stokes(), 0);
        CmpValues(data.value(), reader.ReadPointXY(5, 5));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 10);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 10);
        CmpVectors<float>(x_vals, reader.ReadProfileX(5));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 10);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 10);
        CmpVectors<float>(y_vals, reader.ReadProfileY(5));
    }
}

TEST_F(CursorSpatialProfileTest, SmallHdf5Profile) {
    auto path = Hdf5Images() / "10x10_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x"), CursorSpatialProfileTest::SpatialConfig("y")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(5, 5);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), 5);
        EXPECT_EQ(data.y(), 5);
        EXPECT_EQ(data.channel(), 0);
        EXPECT_EQ(data.stokes(), 0);
        CmpValues(data.value(), reader.ReadPointXY(5, 5));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 10);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 10);
        CmpVectors<float>(x_vals, reader.ReadProfileX(5));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 10);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 10);
        CmpVectors<float>(y_vals, reader.ReadProfileY(5));
    }
}

TEST_F(CursorSpatialProfileTest, LowResFitsProfile) {
    auto path = FitsImages() / "130x100_nans.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    FitsDataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 0, 0, 2), CursorSpatialProfileTest::SpatialConfig("y", 0, 0, 2)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(50, 50);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 130);
        EXPECT_EQ(x_profile.mip(), 2);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 66);
        CmpVectors<float>(x_vals, Decimated(reader.ReadProfileX(50), 2));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 100);
        EXPECT_EQ(y_profile.mip(), 2);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 50);
        CmpVectors<float>(y_vals, Decimated(reader.ReadProfileY(50), 2));
    }
}

TEST_F(CursorSpatialProfileTest, LowResHdf5ProfileExactMipAvailable) {
    auto path = Hdf5Images() / "130x100_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 0, 0, 2), CursorSpatialProfileTest::SpatialConfig("y", 0, 0, 2)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(50, 50);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 130);
        EXPECT_EQ(x_profile.mip(), 2);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 65);
        CmpVectors<float>(x_vals, Downsampled({reader.ReadProfileX(50), reader.ReadProfileX(51)}), 1e-5);

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 100);
        EXPECT_EQ(y_profile.mip(), 2);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 50);
        CmpVectors<float>(y_vals, Downsampled({reader.ReadProfileY(50), reader.ReadProfileY(51)}), 1e-5);
    }
}

TEST_F(CursorSpatialProfileTest, LowResHdf5ProfileLowerMipAvailable) {
    auto path = Hdf5Images() / "130x100_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    // mip 4 is requested, but the file only has a dataset for mip 2
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 0, 0, 4), CursorSpatialProfileTest::SpatialConfig("y", 0, 0, 4)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(50, 50);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        // the returned profiles should be mip 2
        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 130);
        EXPECT_EQ(x_profile.mip(), 2);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 65);
        CmpVectors<float>(x_vals, Downsampled({reader.ReadProfileX(50), reader.ReadProfileX(51)}), 1e-5);

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 100);
        EXPECT_EQ(y_profile.mip(), 2);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 50);
        CmpVectors<float>(y_vals, Downsampled({reader.ReadProfileY(50), reader.ReadProfileY(51)}), 1e-5);
    }
}

TEST_F(CursorSpatialProfileTest, LowResHdf5ProfileNoMipAvailable) {
    auto path = Hdf5Images() / "120x100_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    // mip 2 is requested, but this file is too small to have mipmaps
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 0, 0, 2), CursorSpatialProfileTest::SpatialConfig("y", 0, 0, 2)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(50, 50);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        // the returned profiles should be decimated, as for a FITS file
        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 120);
        EXPECT_EQ(x_profile.mip(), 2);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 60);
        CmpVectors<float>(x_vals, Decimated(reader.ReadProfileX(50), 2));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 100);
        EXPECT_EQ(y_profile.mip(), 2);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 50);
        CmpVectors<float>(y_vals, Decimated(reader.ReadProfileY(50), 2));
    }
}

TEST_F(CursorSpatialProfileTest, LowResHdf5ComputedStokesProfile) {
    // No test image has both mipmaps and Stokes Q and U, so add an empty mipmap to a copy of one with IQUV
    auto path = TestRoot() / "data" / "generated" / "noise_iquv_mipmap.hdf5";
    fs::copy_file(Hdf5Images() / "noise_iquv.hdf5", path, fs::copy_options::overwrite_existing);
    {
        H5::H5File file(path, H5F_ACC_RDWR);
        file.createGroup("0/MipMaps");
        file.createGroup("0/MipMaps/DATA");
        hsize_t mip_shape[] = {4, 5, 5, 5};
        file.createDataSet("0/MipMaps/DATA/DATA_XY_2", H5::PredType::NATIVE_FLOAT, H5::DataSpace(4, mip_shape));
    }

    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    ASSERT_TRUE(loader->HasMip(2));
    Hdf5DataReader reader(path);

    frame->SetSpatialRequirements({SpatialConfig("Plinearx", 0, 0, 2), SpatialConfig("Plineary", 0, 0, 2)});
    frame->SetCursor(5, 5);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);
    ASSERT_EQ(data_vec[0].profiles_size(), 2);

    auto linear_polarization = [](std::vector<float> q, const std::vector<float>& u) {
        std::transform(q.begin(), q.end(), u.begin(), q.begin(), [](float a, float b) { return std::hypot(a, b); });
        return q;
    };

    // mipmaps have no computed stokes, so the profiles should be decimated, as for a FITS file
    auto [x_profile, y_profile] = GetProfiles(data_vec[0]);

    EXPECT_EQ(x_profile.mip(), 2);
    auto x_vals = ProfileValues(x_profile);
    EXPECT_EQ(x_vals.size(), 6);
    CmpVectors<float>(x_vals, Decimated(linear_polarization(reader.ReadProfileX(5, 0, 1), reader.ReadProfileX(5, 0, 2)), 2), 1e-5);

    EXPECT_EQ(y_profile.mip(), 2);
    auto y_vals = ProfileValues(y_profile);
    EXPECT_EQ(y_vals.size(), 6);
    CmpVectors<float>(y_vals, Decimated(linear_polarization(reader.ReadProfileY(5, 0, 1), reader.ReadProfileY(5, 0, 2)), 2), 1e-5);
}

TEST_F(CursorSpatialProfileTest, FullResFitsStartEnd) {
    auto path = FitsImages() / "400x300_nans.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    FitsDataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 100, 200, 0), CursorSpatialProfileTest::SpatialConfig("y", 100, 200, 0)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(150, 150);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 100);
        EXPECT_EQ(x_profile.end(), 200);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 100);
        CmpVectors<float>(x_vals, Segment(reader.ReadProfileX(150), 100, 200));

        EXPECT_EQ(y_profile.start(), 100);
        EXPECT_EQ(y_profile.end(), 200);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 100);
        CmpVectors<float>(y_vals, Segment(reader.ReadProfileY(150), 100, 200));
    }
}

TEST_F(CursorSpatialProfileTest, FullResHdf5StartEnd) {
    auto path = Hdf5Images() / "400x300_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 100, 200, 0), CursorSpatialProfileTest::SpatialConfig("y", 100, 200, 0)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(150, 150);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 100);
        EXPECT_EQ(x_profile.end(), 200);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 100);
        CmpVectors<float>(x_vals, Segment(reader.ReadProfileX(150), 100, 200));

        EXPECT_EQ(y_profile.start(), 100);
        EXPECT_EQ(y_profile.end(), 200);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 100);
        CmpVectors<float>(y_vals, Segment(reader.ReadProfileY(150), 100, 200));
    }
}

TEST_F(CursorSpatialProfileTest, StartEndAreLimitedToImage) {
    struct Range {
        int start, end, limited_start, limited_end;
    };

    // "Qx" and "Qy" are read from the file, the others from the image or tile cache
    for (const auto& path : {FitsImages() / "noise_iquv.fits", Hdf5Images() / "noise_iquv.hdf5"}) {
        FitsDataReader reader(FitsImages() / "noise_iquv.fits");
        std::unique_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(path), "0"));
        frame->SetCursor(3, 4);

        for (const std::string coordinate : {"x", "y", "Qx", "Qy"}) {
            int stokes = coordinate.size() - 1;
            auto full_profile = coordinate.back() == 'x' ? reader.ReadProfileX(4, 0, stokes) : reader.ReadProfileY(3, 0, stokes);

            for (const auto& range : {Range{0, 11, 0, 10}, Range{5, 4000000, 5, 10}, Range{12, 20, 10, 10}, Range{7, 3, 3, 3},
                     Range{4, 4, 4, 4}, Range{-5, 4, 0, 4}, Range{-5, -2, 0, 0}}) {
                SCOPED_TRACE(fmt::format("{} {} from {} to {}", path.filename().string(), coordinate, range.start, range.end));
                frame->SetSpatialRequirements({SpatialConfig(coordinate, range.start, range.end)});
                std::vector<CARTA::SpatialProfileData> data_vec;
                ASSERT_TRUE(frame->FillSpatialProfileData(data_vec));
                ASSERT_EQ(data_vec.size(), 1);
                ASSERT_EQ(data_vec[0].profiles_size(), 1);

                auto profile = data_vec[0].profiles(0);
                EXPECT_EQ(profile.start(), range.limited_start);
                EXPECT_EQ(profile.end(), range.limited_end);
                CmpVectors<float>(ProfileValues(profile), Segment(full_profile, range.limited_start, range.limited_end));
            }
        }
    }
}

TEST_F(CursorSpatialProfileTest, LowResStartEndAreLimitedToImage) {
    // Decimated from the image cache, decimated from the file, and read from mipmaps
    for (const auto& [path, coordinate, width] : {std::tuple(FitsImages() / "400x300_nans.fits", "x", 400),
             std::tuple(FitsImages() / "noise_iquv.fits", "Qx", 10), std::tuple(Hdf5Images() / "400x300_nans.hdf5", "x", 400)}) {
        SCOPED_TRACE(path.filename().string());
        std::unique_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(path), "0"));
        frame->SetCursor(3, 4);

        auto get_profile = [&](int start, int end) {
            frame->SetSpatialRequirements({SpatialConfig(coordinate, start, end, 4)});
            std::vector<CARTA::SpatialProfileData> data_vec;
            frame->FillSpatialProfileData(data_vec);
            return data_vec.at(0).profiles_size() ? data_vec[0].profiles(0) : CARTA::SpatialProfile();
        };

        auto full = get_profile(0, 0);
        EXPECT_FALSE(full.raw_values_fp32().empty());
        auto beyond = get_profile(0, width * 3);
        EXPECT_EQ(beyond.end(), width);
        CmpVectors<float>(ProfileValues(beyond), ProfileValues(full));

        auto outside = get_profile(width + 5, width + 50);
        EXPECT_EQ(outside.start(), width);
        EXPECT_EQ(outside.end(), width);
        EXPECT_TRUE(outside.raw_values_fp32().empty());

        // Inside the image, but both ends are rounded to the same pixel
        auto rounded = get_profile(1, 3);
        EXPECT_EQ(rounded.start(), 1);
        EXPECT_EQ(rounded.end(), 3);
        EXPECT_TRUE(rounded.raw_values_fp32().empty());
    }
}

TEST_F(CursorSpatialProfileTest, LowResFitsStartEnd) {
    auto path = FitsImages() / "400x300_nans.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    FitsDataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 100, 200, 4), CursorSpatialProfileTest::SpatialConfig("y", 100, 200, 4)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(150, 150);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 100);
        EXPECT_EQ(x_profile.end(), 200);
        EXPECT_EQ(x_profile.mip(), 4);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 24);
        // Data to decimate has endpoints rounded up to mip*2
        CmpVectors<float>(x_vals, Decimated(Segment(reader.ReadProfileX(150), 104, 200), 4));

        EXPECT_EQ(y_profile.start(), 100);
        EXPECT_EQ(y_profile.end(), 200);
        EXPECT_EQ(y_profile.mip(), 4);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 24);
        // Data to decimate has endpoints rounded up to mip*2
        CmpVectors<float>(y_vals, Decimated(Segment(reader.ReadProfileY(150), 104, 200), 4));
    }
}

TEST_F(CursorSpatialProfileTest, LowResHdf5StartEnd) {
    auto path = Hdf5Images() / "400x300_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 100, 200, 4), CursorSpatialProfileTest::SpatialConfig("y", 100, 200, 4)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(150, 150);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 100);
        EXPECT_EQ(x_profile.end(), 200);
        EXPECT_EQ(x_profile.mip(), 4);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 25);
        // Downsampled region is selected so that it includes the requested row
        CmpVectors<float>(x_vals,
            Segment(Downsampled({reader.ReadProfileX(148), reader.ReadProfileX(149), reader.ReadProfileX(150), reader.ReadProfileX(151)}),
                25, 50),
            1e-5);

        EXPECT_EQ(y_profile.start(), 100);
        EXPECT_EQ(y_profile.end(), 200);
        EXPECT_EQ(y_profile.mip(), 4);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 25);
        // Downsampled region is selected so that it includes the requested column
        CmpVectors<float>(y_vals,
            Segment(Downsampled({reader.ReadProfileY(148), reader.ReadProfileY(149), reader.ReadProfileY(150), reader.ReadProfileY(151)}),
                25, 50),
            1e-5);
    }
}

TEST_F(CursorSpatialProfileTest, Hdf5MultipleChunkFullRes) {
    auto path = Hdf5Images() / "3000x2000_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x"), CursorSpatialProfileTest::SpatialConfig("y")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(150, 150);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 3000);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 3000);
        CmpVectors<float>(x_vals, reader.ReadProfileX(150));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 2000);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 2000);
        CmpVectors<float>(y_vals, reader.ReadProfileY(150));
    }
}

TEST_F(CursorSpatialProfileTest, Hdf5MultipleChunkFullResStartEnd) {
    auto path = Hdf5Images() / "3000x2000_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x", 1000, 1500), CursorSpatialProfileTest::SpatialConfig("y", 1000, 1500)};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(1250, 1250);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 1000);
        EXPECT_EQ(x_profile.end(), 1500);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 500);
        CmpVectors<float>(x_vals, Segment(reader.ReadProfileX(1250), 1000, 1500));

        EXPECT_EQ(y_profile.start(), 1000);
        EXPECT_EQ(y_profile.end(), 1500);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 500);
        CmpVectors<float>(y_vals, Segment(reader.ReadProfileY(1250), 1000, 1500));
    }
}

TEST_F(CursorSpatialProfileTest, FitsChannelChange) {
    auto path = FitsImages() / "10x10x2_nans.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    FitsDataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x"), CursorSpatialProfileTest::SpatialConfig("y")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(5, 5);
    std::string msg;
    frame->SetImageChannels(1, 0, msg);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), 5);
        EXPECT_EQ(data.y(), 5);
        EXPECT_EQ(data.channel(), 1);
        EXPECT_EQ(data.stokes(), 0);
        CmpValues(data.value(), reader.ReadPointXY(5, 5, 1));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 10);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 10);
        CmpVectors<float>(x_vals, reader.ReadProfileX(5, 1));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 10);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 10);
        CmpVectors<float>(y_vals, reader.ReadProfileY(5, 1));
    }
}

TEST_F(CursorSpatialProfileTest, FitsChannelStokesChange) {
    auto path = FitsImages() / "10x10x2x2_nans.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    FitsDataReader reader(path);

    int x(5);
    int y(5);
    int channel(1);
    int stokes(0);                // set stokes channel as "I"
    int spatial_config_stokes(1); // set spatial config coordinate = {"Qx", "Qy"}

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("Qx"), CursorSpatialProfileTest::SpatialConfig("Qy")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(x, y);
    std::string msg;
    frame->SetImageChannels(channel, stokes, msg);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), x);
        EXPECT_EQ(data.y(), y);
        EXPECT_EQ(data.channel(), channel);
        EXPECT_EQ(data.stokes(), spatial_config_stokes);
        CmpValues(data.value(), reader.ReadPointXY(x, y, channel, spatial_config_stokes));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 10);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 10);
        CmpVectors<float>(x_vals, reader.ReadProfileX(y, channel, spatial_config_stokes));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 10);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 10);
        CmpVectors<float>(y_vals, reader.ReadProfileY(x, channel, spatial_config_stokes));
    }
}

TEST_F(CursorSpatialProfileTest, ContiguousHDF5ChannelChange) {
    auto path = Hdf5Images() / "10x10x2_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x"), CursorSpatialProfileTest::SpatialConfig("y")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(5, 5);
    std::string msg;
    frame->SetImageChannels(1, 0, msg);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), 5);
        EXPECT_EQ(data.y(), 5);
        EXPECT_EQ(data.channel(), 1);
        EXPECT_EQ(data.stokes(), 0);
        CmpValues(data.value(), reader.ReadPointXY(5, 5, 1));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 10);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 10);
        CmpVectors<float>(x_vals, reader.ReadProfileX(5, 1));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 10);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 10);
        CmpVectors<float>(y_vals, reader.ReadProfileY(5, 1));
    }
}

TEST_F(CursorSpatialProfileTest, ChunkedHDF5ChannelChange) {
    auto path = Hdf5Images() / "1000x1000x2_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("x"), CursorSpatialProfileTest::SpatialConfig("y")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(5, 5);
    std::string msg;
    frame->SetImageChannels(1, 0, msg);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), 5);
        EXPECT_EQ(data.y(), 5);
        EXPECT_EQ(data.channel(), 1);
        EXPECT_EQ(data.stokes(), 0);
        CmpValues(data.value(), reader.ReadPointXY(5, 5, 1));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 1000);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 1000);
        CmpVectors<float>(x_vals, reader.ReadProfileX(5, 1));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 1000);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 1000);
        CmpVectors<float>(y_vals, reader.ReadProfileY(5, 1));
    }
}

TEST_F(CursorSpatialProfileTest, ChunkedHDF5ChannelStokesChange) {
    auto path = Hdf5Images() / "1000x1000x2x2_nans.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    int x(5);
    int y(5);
    int channel(1);
    int stokes(0);                // set stokes channel as "I"
    int spatial_config_stokes(1); // set spatial config coordinate = {"Qx", "Qy"}

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
        CursorSpatialProfileTest::SpatialConfig("Qx"), CursorSpatialProfileTest::SpatialConfig("Qy")};
    frame->SetSpatialRequirements(profiles);
    frame->SetCursor(x, y);
    std::string msg;
    frame->SetImageChannels(channel, stokes, msg);

    std::vector<CARTA::SpatialProfileData> data_vec;
    frame->FillSpatialProfileData(data_vec);

    ASSERT_EQ(data_vec.size(), 1);

    for (auto& data : data_vec) {
        EXPECT_EQ(data.file_id(), 0);
        EXPECT_EQ(data.region_id(), CURSOR_REGION_ID);
        EXPECT_EQ(data.x(), x);
        EXPECT_EQ(data.y(), y);
        EXPECT_EQ(data.channel(), channel);
        EXPECT_EQ(data.stokes(), spatial_config_stokes);
        CmpValues(data.value(), reader.ReadPointXY(x, y, channel, spatial_config_stokes));
        EXPECT_EQ(data.profiles_size(), 2);

        auto [x_profile, y_profile] = GetProfiles(data);

        EXPECT_EQ(x_profile.start(), 0);
        EXPECT_EQ(x_profile.end(), 1000);
        EXPECT_EQ(x_profile.mip(), 0);
        auto x_vals = ProfileValues(x_profile);
        EXPECT_EQ(x_vals.size(), 1000);
        CmpVectors<float>(x_vals, reader.ReadProfileX(y, channel, spatial_config_stokes));

        EXPECT_EQ(y_profile.start(), 0);
        EXPECT_EQ(y_profile.end(), 1000);
        EXPECT_EQ(y_profile.mip(), 0);
        auto y_vals = ProfileValues(y_profile);
        EXPECT_EQ(y_vals.size(), 1000);
        CmpVectors<float>(y_vals, reader.ReadProfileY(x, channel, spatial_config_stokes));
    }
}

TEST_F(CursorSpatialProfileTest, ChunkedHDF5WithoutMipMapsChannelChange) {
    auto path = TestRoot() / "data" / "generated" / "chunked_without_mipmaps.hdf5";
    fs::copy_file(Hdf5Images() / "1000x1000x2_nans.hdf5", path, fs::copy_options::overwrite_existing);
    H5::H5File(path, H5F_ACC_RDWR).unlink("0/MipMaps");
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    Hdf5DataReader reader(path);

    frame->SetSpatialRequirements({SpatialConfig("x"), SpatialConfig("y")});
    frame->SetCursor(5, 5);

    for (int channel : {0, 1, 0}) {
        SCOPED_TRACE(channel);
        std::string msg;
        frame->SetImageChannels(channel, 0, msg);
        std::vector<CARTA::SpatialProfileData> data_vec;
        frame->FillSpatialProfileData(data_vec);
        ASSERT_EQ(data_vec.size(), 1);
        auto [x_profile, y_profile] = GetProfiles(data_vec[0]);
        CmpVectors<float>(ProfileValues(x_profile), reader.ReadProfileX(5, channel));
        CmpVectors<float>(ProfileValues(y_profile), reader.ReadProfileY(5, channel));
    }
}
