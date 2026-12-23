/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <algorithm>
#include <cmath>
#include <functional>

#include <gtest/gtest.h>

#include <fitsio.h>
#include <omp.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Fits/FitsLoader.h"
#include "ImageData/Fits/ReadThreadTuner.h"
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

namespace {
// Writes a FITS image with the given header cards and pixels, and returns its path in the generated folder
fs::path WriteFits(const std::string& name, int bitpix, const std::vector<long>& shape, const std::vector<double>& pixels,
    const std::vector<std::pair<std::string, std::string>>& string_cards = {},
    const std::vector<std::pair<std::string, double>>& number_cards = {}) {
    auto path = TestRoot() / "data" / "generated" / name;
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    std::vector<long> naxes(shape);
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, bitpix, naxes.size(), naxes.data(), &status);
    for (const auto& [key, value] : string_cards) {
        fits_update_key(fptr, TSTRING, key.c_str(), (void*)value.c_str(), nullptr, &status);
    }
    for (auto [key, value] : number_cards) {
        fits_update_key(fptr, TDOUBLE, key.c_str(), &value, nullptr, &status);
    }
    std::vector<double> values(pixels);
    fits_write_img(fptr, TDOUBLE, 1, values.size(), values.data(), &status);
    EXPECT_EQ(status, 0);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    return path;
}
} // namespace

TEST(FitsCursorSpectralProfileStepsTest, LongSpectrumIsReadInSteps) {
    // More than 1024 channels: the first step reads 1024 channels in parallel, and the rest are NaN until they are read
    auto path = CopyFitsWithShape(FitsImages() / "noise_3d.fits", 2, 2, 1500);
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());
    ASSERT_EQ(frame.Depth(), 1500);
    const auto expected = FitsCursorSpectralProfileTest::SliceProfile(frame, loader, 1, 1, 0, AxisRange(0, 1499));

    std::mutex image_mutex;
    std::vector<float> data;
    std::vector<std::size_t> done;
    ASSERT_TRUE(loader->GetCursorSpectralData(data, 0, 1, 1, 1, 1, image_mutex, [&](std::size_t channels_done, std::size_t) {
        if (done.empty()) {
            EXPECT_EQ(channels_done, 1024);
            for (size_t z = 0; z < data.size(); ++z) {
                if (z < channels_done) {
                    EXPECT_EQ(data[z], expected[z]) << "channel " << z;
                } else {
                    EXPECT_TRUE(std::isnan(data[z])) << "channel " << z;
                }
            }
        }
        done.push_back(channels_done);
        return true;
    }));
    ASSERT_GE(done.size(), 2);
    EXPECT_EQ(done.back(), 1500);
    FitsCursorSpectralProfileTest::ExpectSameValues(data, expected);

    // A read that stops at the first step gives no profile
    done.clear();
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 1, 1, 1, 1, image_mutex, [&](std::size_t channels_done, std::size_t) {
        done.push_back(channels_done);
        return false;
    }));
    EXPECT_EQ(done, std::vector<std::size_t>{1024});
    EXPECT_TRUE(data.empty());
}

TEST(FitsCursorSpectralProfileFallbackTest, LeadingStokesAxisIsLeftToTheImage) {
    // The render axes are the second and third axes, so the loader does not read the pixels itself
    std::vector<double> pixels(2 * 5 * 4 * 3);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = i;
    }
    auto path = WriteFits("leading_stokes.fits", FLOAT_IMG, {2, 5, 4, 3}, pixels,
        {{"CTYPE1", "STOKES"}, {"CTYPE2", "RA---SIN"}, {"CTYPE3", "DEC--SIN"}, {"CTYPE4", "FREQ"}, {"CUNIT2", "deg"}, {"CUNIT3", "deg"},
            {"CUNIT4", "Hz"}},
        {{"CRVAL1", 1}, {"CDELT1", 1}, {"CRPIX1", 1}, {"CRVAL2", 180}, {"CDELT2", -1e-4}, {"CRPIX2", 1}, {"CRVAL3", -30}, {"CDELT3", 1e-4},
            {"CRPIX3", 1}, {"CRVAL4", 1e9}, {"CDELT4", 1e5}, {"CRPIX4", 1}});
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());
    ASSERT_EQ(frame.Width(), 5);
    ASSERT_EQ(frame.Height(), 4);

    std::mutex image_mutex;
    std::vector<float> data;
    // (1, 1) is inside the first two axes too, so a loader that took them as x and y would read the wrong pixels
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 1, 1, 1, 1, image_mutex, {}));
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 1, 3, 1, 2, 1, image_mutex, {}));
    EXPECT_FALSE(frame.UseLoaderSpectralData(casacore::IPosition(2, 2, 2)));

    // The cursor profile comes from the image
    std::vector<CARTA::SetSpectralRequirements_SpectralConfig> configs(1);
    configs[0].set_coordinate("z");
    configs[0].add_stats_types(CARTA::StatsType::Sum);
    ASSERT_TRUE(frame.SetSpectralRequirements(CURSOR_REGION_ID, configs));
    frame.SetCursor(3, 2);
    std::vector<float> actual;
    ASSERT_TRUE(frame.FillSpectralProfileData(
        [&](CARTA::SpectralProfileData data) {
            if (data.progress() >= 1.0) {
                actual = GetSpectralProfileValues<float>(data.profiles(0));
            }
        },
        CURSOR_REGION_ID, false));
    // Pixel (stokes 0, x 3, y 2, z) is at 0 + 2 * (3 + 5 * (2 + 4 * z))
    ASSERT_EQ(actual.size(), 3);
    for (int z = 0; z < 3; ++z) {
        EXPECT_EQ(actual[z], 2 * (3 + 5 * (2 + 4 * z))) << "channel " << z;
    }
}

TEST(FitsCursorSpectralProfileFallbackTest, DoublePixelsBecomeFloats) {
    // 1 + 2^-26 is not a float. The loader gives the float that casacore gives, 1.
    const double not_a_float = 1.0 + std::ldexp(1.0, -26);
    auto path = WriteFits("double_pixels.fits", DOUBLE_IMG, {2, 2, 2}, {not_a_float, -1, 3, 0.5, 2, not_a_float, -1, 0.25});
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());
    std::mutex image_mutex;
    std::vector<float> data;
    ASSERT_TRUE(loader->GetCursorSpectralData(data, 0, 0, 1, 0, 1, image_mutex, {}));
    EXPECT_EQ(data, (std::vector<float>{1.0f, 2.0f}));
    FitsCursorSpectralProfileTest::ExpectSameValues(
        data, FitsCursorSpectralProfileTest::SliceProfile(frame, loader, 0, 0, 0, AxisRange(0, 1)));
}

TEST(FitsIoThreadsTest, SettingGivesTheThreadCount) {
    FitsLoader::SetIoThreads(0, 8);
    EXPECT_EQ(FitsLoader::IoThreads(), 16);
    FitsLoader::SetIoThreads(-1, 2);
    EXPECT_EQ(FitsLoader::IoThreads(), 4);
    FitsLoader::SetIoThreads(0, 0);
    EXPECT_EQ(FitsLoader::IoThreads(), 2);
    FitsLoader::SetIoThreads(0, 200);
    EXPECT_EQ(FitsLoader::IoThreads(), FITS_MAX_THREADS);
    FitsLoader::SetIoThreads(6, 2);
    EXPECT_EQ(FitsLoader::IoThreads(), 6);
    FitsLoader::SetIoThreads(1000, 8);
    EXPECT_EQ(FitsLoader::IoThreads(), FITS_MAX_THREADS);
    FitsLoader::SetIoThreads(0, omp_get_max_threads());
}

TEST(FitsIoThreadsTest, RegionReadsStartWithTheOpenMpThreads) {
    FitsLoader::SetIoThreads(0, 8);
    EXPECT_EQ(FitsLoader::RegionStartThreads(), 8);
    FitsLoader::SetIoThreads(0, 0);
    EXPECT_EQ(FitsLoader::RegionStartThreads(), 1);
    FitsLoader::SetIoThreads(6, 8);
    EXPECT_EQ(FitsLoader::RegionStartThreads(), 6);
    FitsLoader::SetIoThreads(32, 8);
    EXPECT_EQ(FitsLoader::RegionStartThreads(), 8);
    FitsLoader::SetIoThreads(0, omp_get_max_threads());
}

TEST(FitsCursorSpectralProfileFallbackTest, ReplacedFileIsLeftToTheImage) {
    // The loader's descriptor still reads the old file after another file is moved to its path
    auto path = TestRoot() / "data" / "generated" / "replaced.fits";
    auto other = TestRoot() / "data" / "generated" / "replacement.fits";
    fs::remove(path);
    fs::copy_file(CopyFitsWithShape(FitsImages() / "noise_3d.fits", 4, 4, 3), path);
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());
    std::mutex image_mutex;
    std::vector<float> data;
    ASSERT_TRUE(loader->GetCursorSpectralData(data, 0, 1, 1, 1, 1, image_mutex, {}));
    ASSERT_TRUE(frame.UseLoaderSpectralData(casacore::IPosition(2, 2, 2)));

    fs::remove(other);
    fs::copy_file(path, other);
    fs::rename(other, path);
    EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 1, 1, 1, 1, image_mutex, {}));
    EXPECT_FALSE(frame.UseLoaderSpectralData(casacore::IPosition(2, 2, 2)));
}

TEST(FitsCursorSpectralProfileStepsTest, SpectralAxisBeforeASpatialAxis) {
    // A cube in the order RA, FREQ, DEC renders RA and FREQ, and its profile is along DEC
    std::vector<double> pixels(6 * 5 * 4);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = i;
    }
    auto path = WriteFits("ra_freq_dec.fits", FLOAT_IMG, {6, 5, 4}, pixels,
        {{"CTYPE1", "RA---SIN"}, {"CTYPE2", "FREQ"}, {"CTYPE3", "DEC--SIN"}, {"CUNIT1", "deg"}, {"CUNIT2", "Hz"}, {"CUNIT3", "deg"}},
        {{"CRVAL1", 180}, {"CDELT1", -1e-4}, {"CRPIX1", 1}, {"CRVAL2", 1e9}, {"CDELT2", 1e5}, {"CRPIX2", 1}, {"CRVAL3", -30},
            {"CDELT3", 1e-4}, {"CRPIX3", 1}});
    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());
    ASSERT_EQ(frame.Width(), 6);
    ASSERT_EQ(frame.Height(), 5);
    ASSERT_EQ(frame.Depth(), 4);

    std::mutex image_mutex;
    std::vector<float> data;
    ASSERT_TRUE(loader->GetCursorSpectralData(data, 0, 2, 1, 3, 1, image_mutex, {}));
    ASSERT_EQ(data.size(), 4);
    for (int z = 0; z < 4; ++z) {
        EXPECT_EQ(data[z], 2 + 6 * (3 + 5 * z)) << "channel " << z;
    }
    FitsCursorSpectralProfileTest::ExpectSameValues(
        data, FitsCursorSpectralProfileTest::SliceProfile(frame, loader, 2, 3, 0, AxisRange(0, 3)));
    ASSERT_TRUE(frame.UseLoaderSpectralData(casacore::IPosition(2, 2, 2)));

    // The 2 x 2 box at (1, 1) holds x + 6 * (y + 5 * z) for x and y of 1 and 2
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 2, 2), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(
        loader->GetRegionSpectralData(1, AxisRange(0, 3), 0, lattice, casacore::IPosition(2, 1, 1), image_mutex, profile, progress, {}));
    ASSERT_EQ(profile[CARTA::StatsType::Sum].size(), 4);
    for (int z = 0; z < 4; ++z) {
        EXPECT_EQ(profile[CARTA::StatsType::Sum][z], 42 + 120 * z) << "channel " << z;
    }
}

TEST(FitsCursorSpectralProfileFallbackTest, ScaledPixelsAreLeftToTheImage) {
    // The loader reads the pixels as they are in the file, so a scale or an offset leaves them to casacore
    const std::vector<double> pixels = {1, 2, 3, 4, 5, 6, 7, 8};
    for (auto [key, value] : std::vector<std::pair<std::string, double>>{{"BSCALE", 2.0}, {"BZERO", 5.0}}) {
        auto path = WriteFits(fmt::format("scaled_{}.fits", key), FLOAT_IMG, {2, 2, 2}, pixels, {}, {{key, value}});
        std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
        Frame frame(0, loader, "0");
        ASSERT_TRUE(frame.IsValid()) << key;
        std::mutex image_mutex;
        std::vector<float> data;
        EXPECT_FALSE(loader->GetCursorSpectralData(data, 0, 1, 1, 0, 1, image_mutex, {})) << key;
        EXPECT_FALSE(frame.UseLoaderSpectralData(casacore::IPosition(2, 2, 2))) << key;
    }
}

TEST(FitsCursorSpectralProfileStepsTest, ImageInAnExtension) {
    // A primary image, and the image in the first extension with other pixels
    auto path = TestRoot() / "data" / "generated" / "image_extension.fits";
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[3] = {3, 2, 4};
    std::vector<float> primary(24, -1.0f), extension(24);
    for (size_t i = 0; i < extension.size(); ++i) {
        extension[i] = 10.0f + i;
    }
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, FLOAT_IMG, 3, naxes, &status);
    fits_write_img(fptr, TFLOAT, 1, primary.size(), primary.data(), &status);
    fits_create_img(fptr, FLOAT_IMG, 3, naxes, &status);
    fits_write_img(fptr, TFLOAT, 1, extension.size(), extension.data(), &status);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    std::shared_ptr<FileLoader> loader(FileLoader::GetLoader(path));
    Frame frame(0, loader, "1");
    ASSERT_TRUE(frame.IsValid());
    std::mutex image_mutex;
    std::vector<float> data;
    ASSERT_TRUE(loader->GetCursorSpectralData(data, 0, 2, 1, 1, 1, image_mutex, {}));
    EXPECT_EQ(data, std::vector<float>({15, 21, 27, 33}));

    ASSERT_TRUE(frame.UseLoaderSpectralData(casacore::IPosition(2, 3, 2)));
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 3, 2), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(
        loader->GetRegionSpectralData(1, AxisRange(0, 3), 0, lattice, casacore::IPosition(2, 0, 0), image_mutex, profile, progress, {}));
    // The sum of 10 + 6z ... 15 + 6z
    EXPECT_EQ(profile[CARTA::StatsType::Sum], std::vector<double>({75, 111, 147, 183}));
}

namespace {
// Runs `steps` steps of a read whose rate in bytes per ms is `rate(threads)`, and returns the threads of each step,
// probes included
std::vector<int> TuneSteps(ReadThreadTuner& tuner, int initial, int max_threads, int steps, const std::function<double(int)>& rate) {
    std::vector<int> used;
    for (int i = 0; i < steps; ++i) {
        int threads = tuner.Threads(initial, max_threads, max_threads);
        tuner.Report(threads, rate(threads), 1.0);
        used.push_back(threads);
    }
    return used;
}

// The threads that the next read of the same pixels starts with, which tries no other threads at first
int SettledThreads(ReadThreadTuner& tuner, int max_threads) {
    tuner.Begin(100);
    return tuner.Threads(1, max_threads, max_threads);
}
} // namespace

TEST(ReadThreadTunerTest, MoreThreadsWhileTheyReadFaster) {
    // A disk that is not cached, which reads in proportion to the threads
    ReadThreadTuner tuner;
    tuner.Begin(100);
    auto used = TuneSteps(tuner, 2, 64, 20, [](int threads) { return 100.0 * threads; });
    EXPECT_LE(std::find(used.begin(), used.end(), 64) - used.begin(), 10);
    EXPECT_EQ(SettledThreads(tuner, 64), 64);
}

TEST(ReadThreadTunerTest, FewerThreadsWhenMoreReadSlower) {
    // A hard disk, which seeks between the reads of the threads
    ReadThreadTuner tuner;
    tuner.Begin(100);
    TuneSteps(tuner, 16, 64, 30, [](int threads) { return 1000.0 / threads; });
    EXPECT_EQ(SettledThreads(tuner, 64), 1);
}

TEST(ReadThreadTunerTest, StaysAtTheFastestThreads) {
    // Fastest with 8 threads. The probes of 4 and 16 threads read slower, so the tuner goes back to 8.
    ReadThreadTuner tuner;
    tuner.Begin(100);
    auto rate = [](int threads) { return 1000.0 - 100.0 * std::pow(std::log2(threads) - 3, 2); };
    auto used = TuneSteps(tuner, 1, 64, 40, rate);
    EXPECT_GE(std::count(used.end() - 20, used.end(), 8), 10);
    for (int threads : std::vector<int>(used.end() - 20, used.end())) {
        EXPECT_TRUE((threads == 4) || (threads == 8) || (threads == 16)) << threads;
    }
    EXPECT_EQ(SettledThreads(tuner, 64), 8);
}

TEST(ReadThreadTunerTest, AboutAsFastKeepsTheThreads) {
    // A cached file that all the threads read at about the same rate, within 10%
    ReadThreadTuner tuner;
    tuner.Begin(100);
    TuneSteps(tuner, 32, 64, 30, [](int threads) { return 1000.0 + 5.0 * (threads % 3); });
    EXPECT_EQ(SettledThreads(tuner, 64), 32);
}

TEST(ReadThreadTunerTest, TheNextReadOfTheSameSizeStartsWhereTheLastEnded) {
    ReadThreadTuner tuner;
    tuner.Begin(100);
    TuneSteps(tuner, 2, 64, 20, [](int threads) { return 100.0 * threads; });
    EXPECT_EQ(SettledThreads(tuner, 64), 64);
    // At most the threads allowed now
    EXPECT_EQ(tuner.Threads(2, 8, 8), 8);
}

TEST(ReadThreadTunerTest, ReadsOfAboutTheSameSizeTuneTogether) {
    // Reads of two steps each, as the boxes of a PV image, still tune the threads. Their first steps are slower, and are
    // not compared.
    ReadThreadTuner tuner;
    for (int read = 0; read < 20; ++read) {
        tuner.Begin(100 + read);
        int threads = tuner.Threads(2, 64, 64);
        tuner.Report(threads, 10.0, 1.0);
        TuneSteps(tuner, 2, 64, 1, [](int threads) { return 100.0 * threads; });
    }
    EXPECT_EQ(SettledThreads(tuner, 64), 64);

    // A read of other pixels starts again
    tuner.Begin(1000);
    EXPECT_EQ(tuner.Threads(2, 64, 64), 2);
}

TEST(ReadThreadTunerTest, TriesLessOftenWhileTheyFail) {
    // A cached file, which all the threads read fastest. After the tries of fewer threads fail, few steps try them.
    ReadThreadTuner tuner;
    tuner.Begin(100);
    auto used = TuneSteps(tuner, 16, 16, 200, [](int threads) { return 100.0 * threads; });
    EXPECT_LE(std::count_if(used.end() - 100, used.end(), [](int threads) { return threads != 16; }), 5);
}

TEST(ReadThreadTunerTest, ReadsOfOneStepTune) {
    // The boxes of a PV image of a cube with up to 4096 channels are read in one step each
    ReadThreadTuner tuner;
    for (int read = 0; read < 40; ++read) {
        tuner.Begin(100);
        TuneSteps(tuner, 2, 64, 1, [](int threads) { return 100.0 * threads; });
    }
    EXPECT_EQ(SettledThreads(tuner, 64), 64);
}

TEST(ReadThreadTunerTest, ReadsThatGrowSlowlyStartAgain) {
    // Each read is less than twice the last, but the last is 4 times the first
    ReadThreadTuner tuner;
    tuner.Begin(100);
    TuneSteps(tuner, 2, 64, 20, [](int threads) { return 100.0 * threads; });
    for (double bytes : {160.0, 260.0, 420.0}) {
        tuner.Begin(bytes);
    }
    EXPECT_EQ(tuner.Threads(2, 64, 64), 2);
}

TEST(ReadThreadTunerTest, ATryThatAStepCannotUseIsDropped) {
    // Steps of 3 channels cannot use a try of 32 threads. The try must not wait for a larger step, where the limit may be
    // lower by then.
    ReadThreadTuner tuner;
    tuner.Begin(100);
    for (int usable : {1000, 1000, 1000, 3, 3, 3, 3}) {
        const int threads = tuner.Threads(16, 64, usable);
        tuner.Report(threads, 100.0 * threads, 1.0);
    }
    EXPECT_LE(tuner.Threads(16, 8, 1000), 8);
}
