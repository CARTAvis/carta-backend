/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <fstream>

#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"

using namespace carta;

TEST(ChangedImageFilesTest, DeletedImageStaysReadable) {
    auto path = TestRoot() / "data" / "generated" / "deleted.fits";
    fs::copy_file(FitsImages() / "10x10x10.fits", path, fs::copy_options::overwrite_existing);
    Frame frame(0, FileLoader::GetLoader(path), "0");
    ASSERT_TRUE(frame.IsValid());

    fs::remove(path);

    std::string message;
    EXPECT_TRUE(frame.SetImageChannels(5, 0, message)) << message;
}

TEST(ChangedImageFilesTest, MiriadMaskOfAnotherShapeIsNotRead) {
    auto path = TestRoot() / "data" / "generated" / "changed.miriad";
    fs::copy(MixedImages() / "M17_SWex_unit.miriad", path, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    auto edit_header = [&](const std::string& item, int offset, char value) {
        std::fstream header(path / "header", std::ios::binary | std::ios::in | std::ios::out);
        std::string items((std::istreambuf_iterator<char>(header)), std::istreambuf_iterator<char>());
        header.seekp(items.find(item) + offset);
        header.put(value);
    };
    edit_header("mask", 0, 'x'); // the header has a small mask: hide it

    auto image = FileLoader::GetLoader(path)->GetImage();
    ASSERT_FALSE(image->isMasked());

    // Mask with 180 good pixels, 31 in each number, added while the image is open
    std::string flags("\0\0\0\2", 4);
    for (int i = 0; i < 6; ++i) {
        flags += "\x7f\xff\xff\xff";
    }
    std::ofstream(path / "mask", std::ios::binary) << flags;
    std::unique_ptr<casacore::ImageInterface<float>> clone(image->cloneII());
    ASSERT_TRUE(clone->isMasked());
    casacore::Slicer slicer(casacore::IPosition(image->ndim(), 0), image->shape());
    casacore::Array<bool> mask;
    ASSERT_NO_THROW(std::unique_ptr<casacore::ImageInterface<float>>(image->cloneII())->getMaskSlice(mask, slicer));
    EXPECT_TRUE(allTrue(mask));

    edit_header("naxis1", 23, 3); // last byte of the value
    EXPECT_THROW(clone->getMaskSlice(mask, slicer), casacore::AipsError);
}
