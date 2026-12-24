/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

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
