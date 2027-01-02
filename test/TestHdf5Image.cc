/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <unordered_set>

#include <casacore/images/Images/PagedImage.h>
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
    FRIEND_TEST(Hdf5ImageTest, ExampleFriendTest);
};

class Hdf5ImageTest : public ::testing::Test {};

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

// A stored mask of a hypercube would be a copy in memory for the whole of each file
TEST_F(Hdf5ImageTest, HypercubeMasksBlanksWithoutStoredMask) {
    CARTA::ConcatStokesFiles message;
    for (auto type : {CARTA::PolarizationType::I, CARTA::PolarizationType::Q}) {
        auto stokes_file = message.add_stokes_files();
        stokes_file->set_file("10x10x2_nans.hdf5");
        stokes_file->set_polarization_type(type);
    }

    StokesFilesConnector connector(Hdf5Images().string());
    CARTA::ConcatStokesFilesAck ack;
    std::shared_ptr<casacore::ImageConcat<float>> hypercube;
    std::string name;
    ASSERT_TRUE(connector.DoConcat(message, ack, hypercube, name)) << ack.message();

    EXPECT_FALSE(hypercube->hasPixelMask());
    EXPECT_TRUE(hypercube->isMasked());
    casacore::Array<bool> mask = hypercube->getMask();
    EXPECT_TRUE(anyEQ(mask, false));
    EXPECT_TRUE(allEQ(mask, isFinite(hypercube->get())));
}

TEST_F(Hdf5ImageTest, SavedCasaImageMasksBlanks) {
    auto folder = fs::temp_directory_path() / fmt::format("carta_hdf5_mask_{}", getpid());
    fs::create_directories(folder);

    Frame frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "10x10_nans.hdf5"), "0");
    CARTA::SaveFile save_file;
    save_file.set_output_file_directory(folder.string());
    save_file.set_output_file_name("saved.image");
    save_file.set_output_file_type(CARTA::FileType::CASA);
    save_file.set_rest_freq(NAN);
    save_file.set_keep_degenerate(true);
    CARTA::SaveFileAck ack;
    frame.SaveFile("/", save_file, ack, nullptr);
    ASSERT_TRUE(ack.success()) << ack.message();

    {
        casacore::PagedImage<float> saved((folder / "saved.image").string());
        casacore::Array<bool> mask = saved.getMask();
        EXPECT_TRUE(anyEQ(mask, false));
        EXPECT_TRUE(allEQ(mask, isFinite(saved.get())));
    }
    fs::remove_all(folder);
}
