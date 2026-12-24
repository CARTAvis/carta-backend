/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <casacore/casa/Arrays/ArrayLogical.h>
#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "ImageData/CartaMiriadImage.h"

using namespace carta;

// Saving Stokes I and U reads the mask with a stride of 2
TEST(MiriadImageTest, StridedMaskMatchesFullMask) {
    CartaMiriadImage image((MixedImages() / "M17_SWex_unit.miriad").string());
    ASSERT_TRUE(image.isMasked());
    casacore::IPosition shape(image.shape());
    ASSERT_EQ(shape, casacore::IPosition(4, 6, 6, 5, 1));

    casacore::Array<bool> full_mask = image.getMaskSlice(casacore::Slicer(casacore::IPosition(4, 0), shape));
    ASSERT_TRUE(casacore::anyEQ(full_mask, false));

    for (int axis = 0; axis < 3; ++axis) {
        casacore::IPosition start(4, 0), stride(4, 1);
        start(axis) = 1;
        stride(axis) = 2;
        casacore::Slicer section(start, shape - 1, stride, casacore::Slicer::endIsLast);
        casacore::Array<bool> strided_mask = image.getMaskSlice(section);
        EXPECT_TRUE(casacore::allEQ(strided_mask, full_mask(section))) << "stride on axis " << axis;
    }
}
