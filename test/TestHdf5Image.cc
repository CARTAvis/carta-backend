/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <thread>
#include <unordered_set>

#include <unistd.h>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/HDF5Image.h>
#include <gtest/gtest.h>

#include "FileList/FileInfoLoader.h"
#include "ImageData/CartaHdf5Image.h"
#include "ImageData/FileLoader.h"
#include "Util/Casacore.h"
#include "Util/Hdf5Lock.h"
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

// Creates an empty folder with a new name, and removes it at the end of the test
struct TempDirectory {
    fs::path path;
    TempDirectory() {
        std::string name = (fs::temp_directory_path() / "carta-hdf5-test-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path = name;
        }
    }
    ~TempDirectory() {
        std::error_code error;
        if (!path.empty()) {
            fs::remove_all(path, error);
        }
        if (error) {
            ADD_FAILURE() << "Cannot remove " << path << ": " << error.message();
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

// The HDF5 library may be built without its thread-safe option. Then only one thread may use it at a time, also for different
// files, and each image has its own mutex (#1773).
TEST_F(Hdf5ImageTest, ReadTwoImagesInSeveralThreads) {
    std::vector<std::shared_ptr<Frame>> frames;
    for (auto name : {"1000x1000x2_nans.hdf5", "1000x1000x2x2_nans.hdf5"}) {
        frames.push_back(std::make_shared<Frame>(0, carta::FileLoader::GetLoader(Hdf5Images() / name), "0"));
        ASSERT_TRUE(frames.back()->IsValid());
    }

    // Blocks of 250 x 250 pixels along the first rows of channel 0
    const int num_blocks(4);
    auto read_block = [&](int image, int block, std::vector<float>& data) {
        auto slicer = frames[image]->GetImageSlicer(AxisRange(block * 250, block * 250 + 249), AxisRange(0, 249), AxisRange(0), 0);
        data.resize(slicer.slicer.length().product());
        return frames[image]->GetSlicerData(slicer, data.data());
    };
    std::vector<std::vector<std::vector<float>>> expected(frames.size(), std::vector<std::vector<float>>(num_blocks));
    for (int image = 0; image < frames.size(); ++image) {
        for (int block = 0; block < num_blocks; ++block) {
            ASSERT_TRUE(read_block(image, block, expected[image][block]));
        }
    }

    const int num_threads(4);
    std::atomic<int> num_wrong(0), num_started(0);
    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&, t]() {
            // Start reading together, so that the reads overlap
            ++num_started;
            while (num_started < num_threads) {
                std::this_thread::yield();
            }
            std::vector<float> data;
            for (int i = 0; i < 40; ++i) {
                int image(t % frames.size()), block(i % num_blocks);
                const auto& block_data = expected[image][block];
                // Compare the bytes, so that NaN pixels compare equal
                if (!read_block(image, block, data) ||
                    std::memcmp(data.data(), block_data.data(), block_data.size() * sizeof(float)) != 0) {
                    ++num_wrong;
                }
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    EXPECT_EQ(num_wrong, 0);
}

// Opening an HDF5 image, listing its HDUs and closing it use the HDF5 library too
TEST_F(Hdf5ImageTest, OpenAndCloseImagesWhileAnotherIsRead) {
    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(Hdf5Images() / "1000x1000x2_nans.hdf5"), "0");
    ASSERT_TRUE(frame->IsValid());
    auto slicer = frame->GetImageSlicer(AxisRange(0, 499), AxisRange(0, 499), AxisRange(0), 0);
    std::vector<float> expected(slicer.slicer.length().product()), data(expected.size());
    ASSERT_TRUE(frame->GetSlicerData(slicer, expected.data()));

    std::atomic<bool> read_once(false), done(false);
    std::atomic<int> num_not_opened(0);
    std::thread thread([&]() {
        // Start after the first read, so that the reads and the opening overlap
        while (!read_once) {
            std::this_thread::yield();
        }
        for (int i = 0; i < 30; ++i) {
            auto path = (Hdf5Images() / "10x10x10.hdf5").string();
            CARTA::FileInfo file_info;
            carta::FileInfoLoader info_loader(path);
            auto opened = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(path), "0");
            if (!info_loader.FillFileInfo(file_info) || !opened->IsValid()) {
                ++num_not_opened;
            }
        }
        done = true;
    });

    // Read while the other thread opens and closes the images
    int num_wrong(0);
    while (!done) {
        if (!frame->GetSlicerData(slicer, data.data()) || std::memcmp(data.data(), expected.data(), expected.size() * sizeof(float)) != 0) {
            ++num_wrong;
        }
        read_once = true;
    }
    thread.join();
    EXPECT_EQ(num_wrong, 0);
    EXPECT_EQ(num_not_opened, 0);
}

// The mask is read one cursor at a time, so that each read holds the HDF5 lock briefly
TEST_F(Hdf5ImageTest, MaskOfSectionIsFinitePixels) {
    CartaHdf5Image image((Hdf5Images() / "1000x1000x2_nans.hdf5").string(), "DATA", "0");
    // Larger than a tile in x, with a start that is not at a tile edge, and a stride
    for (auto& section : {casacore::Slicer(casacore::IPosition(3, 100, 300, 1), casacore::IPosition(3, 700, 40, 1)),
             casacore::Slicer(casacore::IPosition(3, 3, 5, 0), casacore::IPosition(3, 300, 200, 2), casacore::IPosition(3, 3, 2, 1))}) {
        casacore::Array<float> data;
        casacore::Array<bool> mask;
        image.doGetSlice(data, section);
        EXPECT_FALSE(image.doGetMaskSlice(mask, section));
        ASSERT_EQ(mask.shape(), data.shape());
        EXPECT_TRUE(casacore::allEQ(mask, casacore::isFinite(data)));
        EXPECT_FALSE(casacore::allEQ(mask, true)); // the section has NaN pixels
    }
}

// An expression opens only IDIA HDF5 images. casacore would otherwise open another HDF5 file with its own HDF5Image, which reads
// without the HDF5 lock.
TEST_F(Hdf5ImageTest, AnExpressionRefusesAnHdf5FileThatIsNotIdia) {
    TempDirectory temp;
    ASSERT_FALSE(temp.path.empty());
    const auto& directory = temp.path;
    {
        casacore::HDF5Image<float> image(casacore::TiledShape(casacore::IPosition(2, 4, 4)), casacore::CoordinateUtil::defaultCoords2D(),
            (directory / "casacore.hdf5").string());
        image.set(1.0);
    }
    ASSERT_EQ(CasacoreImageType((directory / "casacore.hdf5").string()), casacore::ImageOpener::HDF5);

    auto loader = carta::FileLoader::GetLoader("'casacore.hdf5' * 2", directory.string());
    ASSERT_NE(loader, nullptr);
    EXPECT_THROW(loader->OpenFile(""), casacore::AipsError);
}

// The image type of a folder does not use the HDF5 library, so it does not wait while another thread holds the HDF5 lock
TEST_F(Hdf5ImageTest, TheTypeOfAFolderDoesNotWaitForTheHdf5Lock) {
    TempDirectory temp;
    ASSERT_FALSE(temp.path.empty());
    std::promise<void> locked;
    std::promise<void> release;
    std::thread holder([&]() {
        Hdf5Lock hdf5_lock;
        locked.set_value();
        release.get_future().wait();
    });
    locked.get_future().wait();
    auto type = std::async(std::launch::async, [&]() { return CasacoreImageType(temp.path.string()); });
    const auto status = type.wait_for(std::chrono::seconds(5));
    release.set_value();
    holder.join();
    EXPECT_EQ(status, std::future_status::ready);
    EXPECT_EQ(type.get(), casacore::ImageOpener::UNKNOWN);
}
