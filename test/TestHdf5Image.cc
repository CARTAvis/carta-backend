/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <unordered_set>

#include <gtest/gtest.h>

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

TEST_F(Hdf5ImageTest, OpensWithoutAttributeCreationOrder) {
    auto source_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto copy_path = CopyHdf5ImageToV18Format(source_path, "noise_10px_10px_v18_image.hdf5");

    // Open another image first: the backend crashed then, instead of failing (#1732)
    auto source_loader = carta::FileLoader::GetLoader(source_path);
    std::unique_ptr<Frame> source_frame(new Frame(0, source_loader, "0"));
    ASSERT_TRUE(source_frame->IsValid());

    auto copy_loader = carta::FileLoader::GetLoader(copy_path);
    std::unique_ptr<Frame> copy_frame(new Frame(0, copy_loader, "0"));
    ASSERT_TRUE(copy_frame->IsValid());

    auto source_csys = source_frame->CoordinateSystem();
    auto copy_csys = copy_frame->CoordinateSystem();
    EXPECT_EQ(copy_frame->ImageShape(), source_frame->ImageShape());
    EXPECT_TRUE(allNear(copy_csys->referenceValue(), source_csys->referenceValue(), 1e-12));
    EXPECT_TRUE(allNear(copy_csys->increment(), source_csys->increment(), 1e-12));
    EXPECT_TRUE(allEQ(copy_csys->worldAxisNames(), source_csys->worldAxisNames()));
}
