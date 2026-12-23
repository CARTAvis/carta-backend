/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <cmath>

#include <gtest/gtest.h>

#include <fitsio.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Fits/FitsLoader.h"
#include "src/Frame/Frame.h"

using namespace carta;

namespace {

class CountingSliceLoader : public FitsLoader {
public:
    using FitsLoader::FitsLoader;
    int direct_reads = 0;
    bool ReadSlice(float* data, const casacore::Slicer& slicer) override {
        const bool read = FitsLoader::ReadSlice(data, slicer);
        direct_reads += read;
        return read;
    }
};

// Expects the slice through the loader to hold the values that casacore reads from the image
void ExpectSliceOfTheImage(FileLoader& loader, const StokesSlicer& stokes_slicer) {
    casacore::Array<float> actual(stokes_slicer.slicer.length());
    ASSERT_TRUE(loader.GetSlice(actual, stokes_slicer));
    const casacore::Array<float> expected = loader.GetImage()->getSlice(stokes_slicer.slicer);
    ASSERT_EQ(actual.shape(), expected.shape());
    auto actual_value = actual.begin();
    size_t i(0);
    for (auto expected_value = expected.begin(); expected_value != expected.end(); ++expected_value, ++actual_value, ++i) {
        if (std::isnan(*expected_value)) {
            EXPECT_TRUE(std::isnan(*actual_value)) << "at pixel " << i;
        } else {
            EXPECT_EQ(*actual_value, *expected_value) << "at pixel " << i;
        }
    }
}

// Reads each plane and a box of each plane, and expects them all to be read from the file
void ExpectPlanesReadFromTheFile(const fs::path& path, const std::string& hdu = "0") {
    auto loader = std::make_shared<CountingSliceLoader>(path.string());
    Frame frame(0, loader, hdu);
    ASSERT_TRUE(frame.IsValid());
    // The frame loads its image cache from the file
    EXPECT_EQ(loader->direct_reads, 1);
    loader->direct_reads = 0;
    const int width = frame.Width(), height = frame.Height();
    int slices(0);
    for (int stokes = 0; stokes < frame.NumStokes(); ++stokes) {
        for (int z = 0; z < frame.Depth(); ++z) {
            ExpectSliceOfTheImage(*loader, frame.GetImageSlicer(AxisRange(z), stokes));
            ExpectSliceOfTheImage(
                *loader, frame.GetImageSlicer(AxisRange(width / 4, width - 2), AxisRange(1, height / 2 + 1), AxisRange(z), stokes));
            slices += 2;
        }
    }
    EXPECT_EQ(loader->direct_reads, slices);
}

} // namespace

class FitsSliceTest : public ::testing::TestWithParam<std::string> {};

TEST_P(FitsSliceTest, PlanesAreReadFromTheFile) {
    ExpectPlanesReadFromTheFile(FitsImages() / GetParam());
}

TEST_P(FitsSliceTest, PlanesOf64BitPixelsAreReadAs32BitFloats) {
    ExpectPlanesReadFromTheFile(CopyFitsAsDouble(FitsImages() / GetParam()));
}

INSTANTIATE_TEST_SUITE_P(FitsImages, FitsSliceTest,
    ::testing::Values("10x10.fits", "10x10_nans.fits", "10x10x10.fits", "10x10x2_nans.fits", "10x10x1x10.fits", "10x10x5x2.fits",
        "10x10x2x5.fits", "500x500_nans.fits", "noise_4d.fits"));

TEST(FitsSliceLargerTest, PlanesOfSeveralBlocksAreReadFromTheFile) {
    // A plane of 2.8 MB is 3 blocks of whole rows, and the box is 2 blocks of rows read one by one
    ExpectPlanesReadFromTheFile(CopyFitsWithShape(FitsImages() / "noise_3d.fits", 1000, 700, 2));
}

TEST(FitsSliceLargerTest, PlanesOfAnImageInAnExtension) {
    const int width(7), height(5), depth(2);
    auto path = TestRoot() / "data" / "generated" / "slice_in_extension.fits";
    fs::create_directory(path.parent_path());
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, FLOAT_IMG, 0, nullptr, &status);
    long naxes[3] = {width, height, depth};
    fits_create_img(fptr, FLOAT_IMG, 3, naxes, &status);
    std::vector<float> pixels(width * height * depth);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = 0.5f + (float)i;
    }
    fits_write_img(fptr, TFLOAT, 1, pixels.size(), pixels.data(), &status);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    ExpectPlanesReadFromTheFile(path, "1");
}

TEST(FitsSliceLargerTest, OtherSlicesAreLeftToTheImage) {
    auto path = FitsImages() / "10x10x10.fits";
    auto loader = std::make_shared<CountingSliceLoader>(path.string());
    Frame frame(0, loader, "0");
    ASSERT_TRUE(frame.IsValid());
    loader->direct_reads = 0;

    // Several channels, and a plane in steps of 2 pixels
    ExpectSliceOfTheImage(*loader, frame.GetImageSlicer(AxisRange(3), AxisRange(4), AxisRange(0, 9), 0));
    casacore::Slicer stepped(casacore::IPosition(3, 0, 0, 2), casacore::IPosition(3, 5, 5, 1), casacore::IPosition(3, 2, 2, 1));
    ExpectSliceOfTheImage(*loader, StokesSlicer(StokesSource(), stepped));
    EXPECT_EQ(loader->direct_reads, 0);

    // A gzip file goes through casacore
    auto gzip_loader = std::make_shared<CountingSliceLoader>(CopyFitsAsGzip(path).string(), true);
    Frame gzip_frame(0, gzip_loader, "0");
    ASSERT_TRUE(gzip_frame.IsValid());
    ExpectSliceOfTheImage(*gzip_loader, gzip_frame.GetImageSlicer(AxisRange(2), 0));
    EXPECT_EQ(gzip_loader->direct_reads, 0);
}
