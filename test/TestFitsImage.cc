/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "FileList/FileExtInfoLoader.h"
#include "ImageData/CartaFitsImage.h"
#include "ImageData/FileLoader.h"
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

class FitsImageTest : public ::testing::Test {
public:
    // Opens a 4 x 4 image with two Stokes planes. As in files written by astropy, CTYPE3 comes after the other cards of its axis.
    static std::unique_ptr<Frame> OpenTwoStokesPlanes(double first_stokes) {
        auto path = (TestRoot() / "data" / "generated" / "two_stokes_planes.fits").string();
        fitsfile* fptr(nullptr);
        int status(0);
        long shape[] = {4, 4, 2};
        double one(1.0);
        fits_create_file(&fptr, ("!" + path).c_str(), &status);
        fits_create_img(fptr, FLOAT_IMG, 3, shape, &status);
        fits_write_key(fptr, TDOUBLE, "CRPIX3", &one, nullptr, &status);
        fits_write_key(fptr, TDOUBLE, "CDELT3", &one, nullptr, &status);
        fits_write_key(fptr, TDOUBLE, "CRVAL3", &first_stokes, nullptr, &status);
        fits_write_key_str(fptr, "CTYPE1", "RA---SIN", nullptr, &status);
        fits_write_key_str(fptr, "CTYPE2", "DEC--SIN", nullptr, &status);
        fits_write_key_str(fptr, "CTYPE3", "STOKES", nullptr, &status);
        fits_write_key_str(fptr, "CTYPE3A", "STOKES", nullptr, &status);
        fits_close_file(fptr, &status);
        EXPECT_EQ(status, 0);

        auto loader = FileLoader::GetLoader(path);
        CARTA::FileInfoExtended info;
        std::string message;
        EXPECT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(info, path, "0", message)) << message;
        return std::make_unique<Frame>(0, loader, "0");
    }
};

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

TEST_F(FitsImageTest, StokesAxisTypeAfterItsOtherCards) {
    auto frame = OpenTwoStokesPlanes(2); // Q and U
    int index(-1);
    EXPECT_TRUE(frame->GetStokesTypeIndex("Q", index));
    EXPECT_EQ(index, 0);
    EXPECT_TRUE(frame->GetStokesTypeIndex("U", index));
    EXPECT_EQ(index, 1);
    EXPECT_FALSE(frame->GetStokesTypeIndex("I", index));
}

TEST_F(FitsImageTest, VectorOverlayWithoutStokesU) {
    auto frame = OpenTwoStokesPlanes(1); // I and Q
    CARTA::SetVectorOverlayParameters parameters;
    parameters.set_smoothing_factor(2);
    parameters.set_threshold(NAN);
    parameters.set_stokes_intensity(1);
    parameters.set_stokes_angle(1);
    ASSERT_TRUE(frame->SetVectorOverlayParameters(parameters));
    EXPECT_FALSE(frame->CalculateVectorField([](CARTA::VectorOverlayTileData&) { FAIL(); }));
}

TEST_F(FitsImageTest, FractionalVectorOverlayWithoutStokesI) {
    auto frame = OpenTwoStokesPlanes(2); // Q and U
    CARTA::SetVectorOverlayParameters parameters;
    parameters.set_smoothing_factor(2);
    parameters.set_threshold(NAN);
    parameters.set_stokes_intensity(1);
    parameters.set_stokes_angle(1);
    parameters.set_fractional(true);
    ASSERT_TRUE(frame->SetVectorOverlayParameters(parameters));
    EXPECT_FALSE(frame->CalculateVectorField([](CARTA::VectorOverlayTileData&) { FAIL(); }));
}

TEST_F(FitsImageTest, StokesTypesOfOtherHduAreForgotten) {
    auto path = (TestRoot() / "data" / "generated" / "stokes_hdus.fits").string();
    fitsfile* fptr(nullptr);
    int status(0);
    long shape[] = {4, 4, 1};
    double one(1.0);
    fits_create_file(&fptr, ("!" + path).c_str(), &status);
    for (double stokes : {1.0, 2.0}) { // I and Q
        fits_create_img(fptr, FLOAT_IMG, 3, shape, &status);
        fits_write_key_str(fptr, "CTYPE3", "STOKES", nullptr, &status);
        fits_write_key(fptr, TDOUBLE, "CRPIX3", &one, nullptr, &status);
        fits_write_key(fptr, TDOUBLE, "CDELT3", &one, nullptr, &status);
        fits_write_key(fptr, TDOUBLE, "CRVAL3", &stokes, nullptr, &status);
    }
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    auto loader = FileLoader::GetLoader(path);
    std::string message;
    for (std::string hdu : {"1", "0"}) {
        CARTA::FileInfoExtended info;
        ASSERT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(info, path, hdu, message)) << message;
    }
    Frame frame(0, loader, "0");
    int index(-1);
    EXPECT_TRUE(frame.GetStokesTypeIndex("I", index));
    EXPECT_FALSE(frame.GetStokesTypeIndex("Q", index));
}

TEST_F(FitsImageTest, IntegerMaskReadsOnlySection) {
    // The file ends after the first of two channels, so reading more than the section fails
    auto path = fs::temp_directory_path() / "carta-integer-mask-test.fits";
    for (int bitpix : {BYTE_IMG, SHORT_IMG, LONG_IMG, LONGLONG_IMG}) {
        fs::remove(path);
        fitsfile* fptr;
        int status(0), blank(99);
        long naxes[] = {100, 100, 2};
        std::vector<int> pixels(20000, 1);
        pixels[5 * 100 + 4] = blank;
        fits_create_diskfile(&fptr, path.c_str(), &status);
        fits_create_img(fptr, bitpix, 3, naxes, &status);
        fits_write_key(fptr, TINT, "BLANK", &blank, nullptr, &status);
        fits_write_img(fptr, TINT, 1, pixels.size(), pixels.data(), &status);
        fits_close_file(fptr, &status);
        ASSERT_EQ(status, 0);
        fs::resize_file(path, 2880 + 100 * 100 * bitpix / 8);

        CartaFitsImage image(path.string());
        casacore::Array<bool> mask;
        casacore::Slicer section(casacore::IPosition(3, 2, 5, 0), casacore::IPosition(3, 3, 2, 1), casacore::IPosition(3, 2, 1, 1));
        image.getMaskSlice(mask, section);
        ASSERT_TRUE(mask.shape().isEqual(casacore::IPosition(3, 3, 2, 1))) << "BITPIX " << bitpix;
        EXPECT_EQ(mask.tovector(), std::vector<bool>({true, false, true, true, true, true})) << "BITPIX " << bitpix;
        // The mask of the whole image can't be read, which hypercubes rely on being told
        EXPECT_THROW(image.pixelMask(), casacore::AipsError) << "BITPIX " << bitpix;
    }
    fs::remove(path);
}
