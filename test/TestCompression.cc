/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <limits>
#include <vector>

#include <gtest/gtest.h>

#include "DataStream/Compression.h"

using namespace carta;

TEST(CompressionTest, InfinitePixelKeepsNeighbours) {
    const int size(8);
    const int precision(11);
    const float inf(std::numeric_limits<float>::infinity());

    for (float infinite_value : {inf, -inf}) {
        std::vector<float> image(size * size);
        for (int i = 0; i < size * size; i++) {
            image[i] = 100 + 0.1f * i;
        }
        const auto expected = image;
        const int infinite_index(2 * size + 1);
        image[infinite_index] = infinite_value;

        // One blank pixel, given as the lengths of the alternating valid and blank runs
        EXPECT_EQ(GetNanEncodingsBlock(image, 0, size, size), (std::vector<int32_t>{infinite_index, 1, size * size - infinite_index - 1}));

        std::vector<char> buffer;
        size_t compressed_size;
        ASSERT_EQ(Compress(image, 0, buffer, compressed_size, size, size, precision), 0);
        std::vector<float> decompressed;
        ASSERT_EQ(Decompress(decompressed, buffer, size, size, precision), 0);

        for (int i = 0; i < size * size; i++) {
            if (i != infinite_index) {
                EXPECT_NEAR(decompressed[i], expected[i], 1) << "pixel " << i;
            }
        }
    }
}
