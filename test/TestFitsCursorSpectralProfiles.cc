/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <fitsio.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Util/Message.h"
#include "src/Frame/Frame.h"

using namespace carta;

class FitsCursorSpectralProfileTest : public ::testing::TestWithParam<std::string> {
public:
    // The profile at one pixel, read as an image slice
    static std::vector<float> SliceProfile(Frame& frame, std::shared_ptr<FileLoader> loader, int x, int y, int stokes, AxisRange z_range) {
        auto stokes_slicer = frame.GetImageSlicer(AxisRange(x), AxisRange(y), z_range, stokes);
        std::vector<float> profile(stokes_slicer.slicer.length().product());
        casacore::Array<float> tmp(stokes_slicer.slicer.length(), profile.data(), casacore::StorageInitPolicy::SHARE);
        EXPECT_TRUE(loader->GetSlice(tmp, stokes_slicer));
        return profile;
    }

    static void ExpectSameValues(const std::vector<float>& actual, const std::vector<float>& expected) {
        ASSERT_EQ(actual.size(), expected.size());
        for (size_t i = 0; i < actual.size(); ++i) {
            if (std::isnan(expected[i])) {
                EXPECT_TRUE(std::isnan(actual[i])) << "at channel " << i;
            } else {
                EXPECT_EQ(actual[i], expected[i]) << "at channel " << i;
            }
        }
    }
};

TEST_P(FitsCursorSpectralProfileTest, LoaderPointDataMatchesImageSlice) {
    auto path = FitsImages() / GetParam();
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());

    std::mutex image_mutex;
    AxisRange all_z(0, frame.Depth() - 1);
    for (int stokes = 0; stokes < frame.NumStokes(); ++stokes) {
        for (auto [x, y] : std::vector<std::pair<int, int>>{{0, 0}, {3, 7}, {9, 9}}) {
            std::vector<float> actual;
            ASSERT_TRUE(loader->GetCursorSpectralData(actual, stokes, x, 1, y, 1, image_mutex, {}));
            ExpectSameValues(actual, SliceProfile(frame, loader, x, y, stokes, all_z));
        }
    }
}

TEST_P(FitsCursorSpectralProfileTest, LoaderReads64BitPixelsAs32BitFloats) {
    // A copy with 64-bit pixels gives the profile of the image, and of a slice of the copy, which casacore reads as floats
    auto path = FitsImages() / GetParam();
    auto double_path = CopyFitsAsDouble(path);
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    std::shared_ptr<FileLoader> double_loader(FileLoader::GetLoader(double_path));
    Frame frame(0, loader, "0");
    Frame double_frame(0, double_loader, "0");
    ASSERT_TRUE(frame.IsValid());
    ASSERT_TRUE(double_frame.IsValid());

    std::mutex image_mutex;
    AxisRange all_z(0, frame.Depth() - 1);
    for (int stokes = 0; stokes < frame.NumStokes(); ++stokes) {
        for (auto [x, y] : std::vector<std::pair<int, int>>{{0, 0}, {3, 7}, {9, 9}}) {
            std::vector<float> expected, actual;
            ASSERT_TRUE(loader->GetCursorSpectralData(expected, stokes, x, 1, y, 1, image_mutex, {}));
            ASSERT_TRUE(double_loader->GetCursorSpectralData(actual, stokes, x, 1, y, 1, image_mutex, {}));
            ExpectSameValues(actual, expected);
            ExpectSameValues(actual, SliceProfile(double_frame, double_loader, x, y, stokes, all_z));
        }
    }
}

TEST_P(FitsCursorSpectralProfileTest, LoaderReportsProgressAndStopsWhenAskedTo) {
    auto path = FitsImages() / GetParam();
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());

    std::mutex image_mutex;
    std::vector<float> data;
    std::vector<std::size_t> done;
    ASSERT_TRUE(loader->GetCursorSpectralData(data, 0, 3, 1, 7, 1, image_mutex, [&](std::size_t channels_done, std::size_t channels_total) {
        EXPECT_EQ(channels_total, frame.Depth());
        done.push_back(channels_done);
        return true;
    }));
    ASSERT_FALSE(done.empty());
    EXPECT_TRUE(std::is_sorted(done.begin(), done.end()));
    EXPECT_EQ(done.back(), frame.Depth());
    ExpectSameValues(data, SliceProfile(frame, loader, 3, 7, 0, AxisRange(0, frame.Depth() - 1)));

    // A read that is not wanted gives no profile
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 3, 1, 7, 1, image_mutex, [](std::size_t, std::size_t) { return false; }));
    EXPECT_TRUE(data.empty());
}

TEST_P(FitsCursorSpectralProfileTest, CursorProfileMatchesImageSlice) {
    auto path = FitsImages() / GetParam();
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());

    std::vector<CARTA::SetSpectralRequirements_SpectralConfig> configs(1);
    configs[0].set_coordinate("z");
    configs[0].add_stats_types(CARTA::StatsType::Sum);
    ASSERT_TRUE(frame.SetSpectralRequirements(CURSOR_REGION_ID, configs));
    frame.SetCursor(3, 7);

    std::vector<float> actual;
    ASSERT_TRUE(frame.FillSpectralProfileData(
        [&](CARTA::SpectralProfileData data) {
            if (data.progress() >= 1.0) {
                actual = GetSpectralProfileValues<float>(data.profiles(0));
            }
        },
        CURSOR_REGION_ID, false));

    ExpectSameValues(actual, SliceProfile(frame, loader, 3, 7, frame.CurrentStokes(), AxisRange(0, frame.Depth() - 1)));
}

INSTANTIATE_TEST_SUITE_P(FitsImages, FitsCursorSpectralProfileTest,
    ::testing::Values("10x10x10.fits", "10x10x2_nans.fits", "10x10x10x1.fits", "10x10x1x10.fits", "10x10x5x2.fits", "10x10x2x5.fits",
        "10x10x2x2_nans.fits"));

TEST(FitsCursorSpectralProfileFallbackTest, OutOfRangeAndSeveralPixelsAreRefused) {
    auto path = FitsImages() / "10x10x10.fits";
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());

    std::mutex image_mutex;
    std::vector<float> data;
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 10, 1, 0, 1, image_mutex, {}));
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 0, 1, -1, 1, image_mutex, {}));
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 1, 0, 1, 0, 1, image_mutex, {}));
    // Several pixels are left to the image
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 0, 2, 0, 1, image_mutex, {}));
}

TEST(FitsCursorSpectralProfileFallbackTest, IntegerImageIsRefused) {
    // Integer pixels need the scale, the offset and the blank value, so the loader leaves them to the image
    auto path = (fs::temp_directory_path() / "carta_cursor_spectral_int16.fits").string();
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[3] = {4, 4, 3};
    std::vector<short> pixels(4 * 4 * 3, 7);
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, SHORT_IMG, 3, naxes, &status);
    fits_write_img(fptr, TSHORT, 1, pixels.size(), pixels.data(), &status);
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    {
        std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
        Frame frame(0, loader, "0");
        ASSERT_TRUE(frame.IsValid());
        std::mutex image_mutex;
        std::vector<float> data;
        EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 1, 1, 1, 1, image_mutex, {}));
    }
    fs::remove(path);
}
