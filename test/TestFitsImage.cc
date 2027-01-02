/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "ImageData/FileLoader.h"
#include "ImageData/StokesFilesConnector.h"
#include "src/Frame/Frame.h"

#include "CommonTestUtilities.h"

using namespace carta;

// Allows testing of protected methods in Frame without polluting the original class
class TestFrame : public Frame {
public:
    TestFrame(uint32_t session_id, std::shared_ptr<carta::FileLoader> loader, const std::string& hdu, int default_z = DEFAULT_Z)
        : Frame(session_id, loader, hdu, default_z) {}
    FRIEND_TEST(FitsImageTest, ExampleFriendTest);
};

class FitsImageTest : public ::testing::Test {};

TEST_F(FitsImageTest, BasicLoadingTest) {
    auto path = FitsImages() / "10x10.fits";
    auto loader = carta::FileLoader::GetLoader(path);
    EXPECT_NE(loader.get(), nullptr);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_NE(frame.get(), nullptr);
    EXPECT_TRUE(frame->IsValid());
}

TEST_F(FitsImageTest, ExampleFriendTest) {
    auto path = FitsImages() / "10x10.fits";
    // TestFrame used instead of Frame if access to protected values is required
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<TestFrame> frame(new TestFrame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());
    EXPECT_TRUE(frame->_open_image_error.empty());
}

TEST_F(FitsImageTest, HypercubeFilesInAnyOrder) {
    using CARTA::PolarizationType;
    auto concat = [](const std::vector<PolarizationType>& types) {
        CARTA::ConcatStokesFiles message;
        for (auto type : types) {
            auto* stokes_file = message.add_stokes_files();
            stokes_file->set_file("10x10.fits");
            stokes_file->set_polarization_type(type);
        }
        CARTA::ConcatStokesFilesAck response;
        std::shared_ptr<casacore::ImageConcat<float>> image;
        std::string name;
        StokesFilesConnector connector(FitsImages().string());
        return connector.DoConcat(message, response, image, name);
    };

    EXPECT_TRUE(concat({PolarizationType::XX, PolarizationType::XY, PolarizationType::YX, PolarizationType::YY}));
    EXPECT_TRUE(concat({PolarizationType::Q, PolarizationType::U, PolarizationType::I}));
    EXPECT_FALSE(concat({PolarizationType::I, PolarizationType::Q, PolarizationType::V}));
}

TEST_F(FitsImageTest, CorrectShape2dImage) {
    auto path = FitsImages() / "10x10.fits";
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

TEST_F(FitsImageTest, CorrectShape3dImage) {
    auto path = FitsImages() / "10x10x10.fits";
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

TEST_F(FitsImageTest, CorrectShapeDegenerate3dImages) {
    auto path = FitsImages() / "10x10x10x1.fits";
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
    path = FitsImages() / "10x10x1x10.fits";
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

TEST_F(FitsImageTest, CorrectShape4dImages) {
    auto path = FitsImages() / "10x10x5x2.fits";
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
    path = FitsImages() / "10x10x2x5.fits";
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

TEST_F(FitsImageTest, CompressedIntegerPixels) {
    // The first pixel of the signed image is blank
    struct IntegerImage {
        int bitpix;
        std::vector<int> pixels;
        std::vector<float> expected;
    };
    std::vector<IntegerImage> images = {
        {SHORT_IMG, {-32768, -5, 0, 32767}, {FLOAT_NAN, -5, 0, 32767}}, {USHORT_IMG, {0, 5, 32768, 65535}, {0, 5, 32768, 65535}}};

    for (auto& [bitpix, pixels, expected] : images) {
        auto path = (TestRoot() / "data" / "generated" / fmt::format("integer_pixels_{}.fits.gz", bitpix)).string();
        fitsfile* fptr(nullptr);
        int status(0);
        long naxes[] = {2, 2};
        fits_create_file(&fptr, ("!" + path).c_str(), &status);
        fits_create_img(fptr, bitpix, 2, naxes, &status);
        if (bitpix == SHORT_IMG) {
            int blank(-32768);
            fits_write_key(fptr, TINT, "BLANK", &blank, nullptr, &status);
        }
        fits_write_img(fptr, TINT, 1, pixels.size(), pixels.data(), &status);
        fits_close_file(fptr, &status);
        ASSERT_EQ(status, 0);

        auto loader = carta::FileLoader::GetLoader(path);
        loader->OpenFile("0");
        casacore::IPosition shape(2, 2, 2);
        casacore::Array<float> data(shape);
        casacore::Slicer slicer(casacore::IPosition(2, 0, 0), shape);
        ASSERT_TRUE(loader->GetSlice(data, StokesSlicer(StokesSource(), slicer)));
        CmpVectors(data.tovector(), expected);
    }
}
